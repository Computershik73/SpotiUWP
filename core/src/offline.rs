//! Tracks kept for listening without a connection ("Без интернета").
//!
//! librespot already keeps what it downloads in its audio cache
//! (LocalState/audio), but the files there are encrypted, and the key to
//! each comes from Spotify's access point every time it is played -- so
//! without a connection nothing plays, cached or not.
//!
//! With the setting on, every track that plays is noted here with what a
//! screen needs to show it (name, artist, cover). Once librespot has saved
//! its file, the key to that file is asked for, as the player asks for it,
//! and kept beside it (LocalState/offline.json). The file stays encrypted
//! in the cache; the key never leaves the app's own storage.
//!
//! A track with both is shown in the list and played by the player here:
//! the cached file, decrypted with its key, decoded by librespot's own
//! Symphonia decoder, into the same queue the shell drains. It needs no
//! session, so it plays with no network at all.

use std::io::{self, Read, Seek, SeekFrom};
use std::path::PathBuf;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Receiver, RecvTimeoutError, Sender};
use std::time::Duration;

use librespot_audio::AudioDecrypt;
use librespot_core::audio_key::AudioKey;
use librespot_core::{FileId, SpotifyId};
use librespot_metadata::audio::{AudioFileFormat, AudioItem, UniqueFields};
use librespot_playback::convert::Converter;
use librespot_playback::decoder::{AudioDecoder, AudioPacket, SymphoniaDecoder};
use log::{info, warn};
use parking_lot::Mutex;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use symphonia::core::io::MediaSource;
use symphonia::core::probe::Hint;

use crate::state::Core;

/// Spotify's Ogg files start with a header of their own before the Ogg data.
const SPOTIFY_OGG_HEADER_END: u64 = 0xa7;

/// The context a tap in the offline list plays.
pub const CONTEXT: &str = "spotify:offline";

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Entry {
    pub uri: String,
    pub title: String,
    pub artist: String,
    pub album: String,
    pub cover: String,
    pub duration_ms: u32,
    /// The Ogg files librespot may have picked, hex, best first.
    pub files: Vec<String>,
    /// The one found in the cache, and its key; empty until both are known.
    pub file: String,
    pub key: String,
}

impl Entry {
    fn ready(&self) -> bool {
        !self.file.is_empty() && self.key.len() == 32
    }
}

pub struct Offline {
    path: PathBuf,
    entries: Mutex<Vec<Entry>>,
    player: Mutex<Option<PlayerHandle>>,
}

impl Offline {
    pub fn new(data_dir: &std::path::Path) -> Self {
        let path = data_dir.join("offline.json");
        let entries = std::fs::read(&path)
            .ok()
            .and_then(|b| serde_json::from_slice(&b).ok())
            .unwrap_or_default();
        Self { path, entries: Mutex::new(entries), player: Mutex::new(None) }
    }

    fn save(&self, entries: &[Entry]) {
        if let Ok(bytes) = serde_json::to_vec(entries) {
            let tmp = self.path.with_extension("json.part");
            if std::fs::write(&tmp, bytes).is_ok() {
                let _ = std::fs::rename(&tmp, &self.path);
            }
        }
    }

    pub fn forget_all(&self) {
        let mut entries = self.entries.lock();
        entries.clear();
        self.save(&entries);
    }

    /// Whether the offline player is the one playing (commands go to it).
    pub fn active(&self) -> bool {
        self.player.lock().as_ref().map(|p| p.alive.load(Ordering::Acquire)).unwrap_or(false)
    }

    pub fn stop(&self) {
        if let Some(p) = self.player.lock().take() {
            let _ = p.tx.send(Cmd::Stop);
        }
    }

    pub fn command(&self, cmd: &str, arg: i64) -> bool {
        let guard = self.player.lock();
        let Some(p) = guard.as_ref().filter(|p| p.alive.load(Ordering::Acquire)) else {
            return false;
        };
        let cmd = match cmd {
            "play" => Cmd::Play,
            "pause" => Cmd::Pause,
            "toggle" => Cmd::Toggle,
            "next" => Cmd::Next,
            "prev" => Cmd::Prev,
            "seek" => Cmd::Seek(arg.max(0) as u32),
            // Shuffle, repeat and volume have nothing to say to this player.
            _ => return true,
        };
        p.tx.send(cmd).is_ok()
    }
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

fn unhex(s: &str) -> Option<Vec<u8>> {
    if s.len() % 2 != 0 {
        return None;
    }
    (0..s.len()).step_by(2).map(|i| u8::from_str_radix(&s[i..i + 2], 16).ok()).collect()
}

/// The cached file's Ogg data: past Spotify's header, decrypted.
struct Subfile<T: Read + Seek> {
    stream: T,
    offset: u64,
    length: u64,
}

impl<T: Read + Seek> Subfile<T> {
    fn new(mut stream: T, offset: u64, length: u64) -> io::Result<Self> {
        stream.seek(SeekFrom::Start(offset))?;
        Ok(Self { stream, offset, length })
    }
}

impl<T: Read + Seek> Read for Subfile<T> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        self.stream.read(buf)
    }
}

impl<T: Read + Seek> Seek for Subfile<T> {
    fn seek(&mut self, pos: SeekFrom) -> io::Result<u64> {
        let pos = match pos {
            SeekFrom::Start(offset) => SeekFrom::Start(offset + self.offset),
            SeekFrom::End(offset) => {
                if (self.length as i64 - offset) < self.offset as i64 {
                    return Err(io::Error::new(io::ErrorKind::InvalidInput, "seek before start"));
                }
                SeekFrom::End(offset)
            }
            other => other,
        };
        let at = self.stream.seek(pos)?;
        Ok(at.saturating_sub(self.offset))
    }
}

impl<T: Read + Seek + Send + Sync> MediaSource for Subfile<T> {
    fn is_seekable(&self) -> bool {
        true
    }

    fn byte_len(&self) -> Option<u64> {
        Some(self.length.saturating_sub(self.offset))
    }
}

enum Cmd {
    Play,
    Pause,
    Toggle,
    Next,
    Prev,
    Seek(u32),
    Stop,
}

struct PlayerHandle {
    tx: Sender<Cmd>,
    alive: Arc<AtomicBool>,
}

fn ogg(format: AudioFileFormat) -> Option<u8> {
    // Best first; MP3 and the rest need other decoding than Spotify's Ogg.
    match format {
        AudioFileFormat::OGG_VORBIS_320 => Some(0),
        AudioFileFormat::OGG_VORBIS_160 => Some(1),
        AudioFileFormat::OGG_VORBIS_96 => Some(2),
        _ => None,
    }
}

impl Core {
    /// A track started playing (online): note it, if keeping tracks is on.
    pub(crate) fn offline_note(&'static self, item: &AudioItem) {
        if !self.settings_offline() || !item.uri.starts_with("spotify:track:") {
            return;
        }
        let mut files: Vec<(u8, String)> = item
            .files
            .iter()
            .filter_map(|(format, id)| ogg(*format).map(|rank| (rank, hex(&id.0))))
            .collect();
        files.sort();
        if files.is_empty() {
            return;
        }
        let artist = match &item.unique_fields {
            UniqueFields::Track { artists, .. } => {
                artists.0.iter().map(|a| a.name.clone()).collect::<Vec<_>>().join(", ")
            }
            _ => String::new(),
        };
        let album = match &item.unique_fields {
            UniqueFields::Track { album, .. } => album.clone(),
            _ => String::new(),
        };
        let cover = item
            .covers
            .iter()
            .filter(|c| c.width >= 250)
            .min_by_key(|c| c.width)
            .or_else(|| item.covers.iter().max_by_key(|c| c.width))
            .map(|c| c.url.clone())
            .unwrap_or_default();
        {
            let mut entries = self.offline.entries.lock();
            if let Some(e) = entries.iter_mut().find(|e| e.uri == item.uri) {
                // Played again: first in the list.
                let e = e.clone();
                entries.retain(|x| x.uri != e.uri);
                entries.insert(0, e);
            } else {
                entries.insert(
                    0,
                    Entry {
                        uri: item.uri.clone(),
                        title: item.name.clone(),
                        artist,
                        album,
                        cover,
                        duration_ms: item.duration_ms,
                        files: files.into_iter().map(|(_, f)| f).collect(),
                        ..Entry::default()
                    },
                );
            }
            self.offline.save(&entries);
        }
        // librespot saves the file once it is whole, some seconds from now;
        // the earlier tracks' files are there by now.
        self.rt.spawn(async move {
            tokio::time::sleep(Duration::from_secs(20)).await;
            self.offline_resolve().await;
        });
    }

    fn settings_offline(&self) -> bool {
        self.settings_snapshot().offline
    }

    /// Finds the cached file and asks for its key, for every track noted
    /// but not yet kept. Needs the session; does nothing without it.
    pub(crate) async fn offline_resolve(&'static self) {
        let Some(session) = self.session() else { return };
        let pending: Vec<Entry> =
            self.offline.entries.lock().iter().filter(|e| !e.ready()).cloned().collect();
        for entry in pending {
            let Some(file) = entry.files.iter().find(|f| {
                unhex(f)
                    .map(|raw| self.audio_cache().file_path(FileId::from_raw(&raw)).map(|p| p.exists()).unwrap_or(false))
                    .unwrap_or(false)
            }) else {
                continue;
            };
            let Some(id) = entry.uri.rsplit(':').next().and_then(|b62| SpotifyId::from_base62(b62).ok()) else {
                continue;
            };
            let Some(raw) = unhex(file) else { continue };
            match session.audio_key().request(id, FileId::from_raw(&raw)).await {
                Ok(key) => {
                    let mut entries = self.offline.entries.lock();
                    if let Some(e) = entries.iter_mut().find(|e| e.uri == entry.uri) {
                        e.file = file.clone();
                        e.key = hex(&key.0);
                    }
                    self.offline.save(&entries);
                    info!("offline: kept {}", entry.uri);
                }
                Err(e) => warn!("offline: no key for {}: {e}", entry.uri),
            }
        }
    }

    /// The tracks that play without a connection: kept, and still cached
    /// (the cache drops the oldest files when it is full).
    fn offline_playable(&self) -> Vec<Entry> {
        self.offline
            .entries
            .lock()
            .iter()
            .filter(|e| e.ready())
            .filter(|e| {
                unhex(&e.file)
                    .and_then(|raw| self.audio_cache().file_path(FileId::from_raw(&raw)))
                    .map(|p| p.exists())
                    .unwrap_or(false)
            })
            .cloned()
            .collect()
    }

    /// The "Без интернета" screen.
    pub(crate) async fn view_offline(&'static self) -> Value {
        // Online, the tracks noted since last time get their keys first.
        if self.session().is_some() {
            self.offline_resolve().await;
        }
        let list = self.offline_playable();
        let items: Vec<Value> = list
            .iter()
            .enumerate()
            .map(|(i, e)| {
                json!({
                    "kind": "track",
                    "uri": e.uri,
                    "title": e.title,
                    "subtitle": e.artist,
                    "album": e.album,
                    "image": if e.cover.is_empty() { Value::Null } else { json!(e.cover) },
                    "duration_ms": e.duration_ms,
                    "playable": true,
                    "index": i,
                })
            })
            .collect();
        let subtitle = if !self.settings_offline() {
            crate::i18n::tr("Сохранение выключено: включите его в настройках")
        } else if items.is_empty() {
            crate::i18n::tr("Здесь появятся прослушанные треки")
        } else {
            crate::views::tracks_word(items.len())
        };
        json!({
            "title": crate::i18n::tr("Без интернета"),
            "subtitle": subtitle,
            "image": "ms-appx:///Assets/Offline.png",
            "context": CONTEXT,
            "items": items,
            "next": Value::Null,
            "more_kind": "",
        })
    }

    /// Plays from the offline list. `request` is the shell's play request.
    pub(crate) fn offline_play(&'static self, request: &Value) -> Result<(), String> {
        let mut list = self.offline_playable();
        if list.is_empty() {
            return Err("nothing kept for offline listening".into());
        }
        let mut index = request["index"].as_u64().unwrap_or(0) as usize;
        if let Some(uri) = request["uri"].as_str() {
            if let Some(i) = list.iter().position(|e| e.uri == uri) {
                index = i;
            }
        }
        if request["shuffle"].as_bool().unwrap_or(false) {
            // Fisher-Yates on a clock seed: no need for anything better.
            let mut seed = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_nanos() as u64)
                .unwrap_or(1)
                | 1;
            for i in (1..list.len()).rev() {
                seed ^= seed << 13;
                seed ^= seed >> 7;
                seed ^= seed << 17;
                list.swap(i, (seed % (i as u64 + 1)) as usize);
            }
            index = 0;
        }
        index = index.min(list.len() - 1);

        // One player at a time: librespot's stops, the previous offline one ends.
        self.offline.stop();
        if let Some(spirc) = self.spirc() {
            let _ = spirc.pause();
        }
        self.audio.flush();

        let (tx, rx) = mpsc::channel();
        let alive = Arc::new(AtomicBool::new(true));
        *self.offline.player.lock() = Some(PlayerHandle { tx, alive: alive.clone() });
        std::thread::Builder::new()
            .name("offline player".into())
            .spawn(move || {
                crate::audio::raise_priority();
                self.offline_run(list, index, rx);
                alive.store(false, Ordering::Release);
            })
            .map_err(|e| e.to_string())?;
        Ok(())
    }

    fn open_offline(&self, e: &Entry) -> Result<SymphoniaDecoder, String> {
        let raw = unhex(&e.file).ok_or("bad file id")?;
        let key = unhex(&e.key).filter(|k| k.len() == 16).ok_or("bad key")?;
        let mut key16 = [0u8; 16];
        key16.copy_from_slice(&key);
        let file = self.audio_cache().file(FileId::from_raw(&raw)).ok_or("not in the cache any more")?;
        let length = file.metadata().map(|m| m.len()).map_err(|e| e.to_string())?;
        let decrypted = AudioDecrypt::new(Some(AudioKey(key16)), file);
        let data = Subfile::new(decrypted, SPOTIFY_OGG_HEADER_END, length).map_err(|e| e.to_string())?;
        let mut hint = Hint::new();
        hint.with_extension("ogg");
        SymphoniaDecoder::new(data, hint).map_err(|e| e.to_string())
    }

    fn offline_track_event(&self, e: &Entry, continues: bool, serial: u32) {
        self.events.emit(
            "track",
            0,
            &json!({
                "uri": e.uri,
                "kind": "track",
                "title": e.title,
                "artist": e.artist,
                "artist_uri": "",
                "album": e.album,
                "cover": e.cover,
                "cover_small": e.cover,
                "duration_ms": e.duration_ms,
                "explicit": false,
                "continues": continues,
                "serial": serial,
            }),
        );
    }

    fn offline_state(&self, state: &str, e: &Entry, decoded_ms: u32) {
        let heard = decoded_ms.saturating_sub(self.audio.queued_ms());
        self.events.emit("state", 0, &json!({"state": state, "uri": e.uri, "position_ms": heard}));
    }

    fn offline_run(&'static self, list: Vec<Entry>, mut index: usize, rx: Receiver<Cmd>) {
        let mut converter = Converter::new(None);
        let mut playing = true;
        let mut continues = false;
        'tracks: while index < list.len() {
            let entry = &list[index];
            let mut decoder = match self.open_offline(entry) {
                Ok(d) => d,
                Err(e) => {
                    warn!("offline: {} will not play: {e}", entry.uri);
                    index += 1;
                    continue;
                }
            };
            let serial = self.audio.begin_track(!continues, 0);
            info!("offline: playing {} from the cache", entry.uri);
            self.history.begin(crate::history::Play {
                uri: entry.uri.clone(),
                title: entry.title.clone(),
                artist: entry.artist.clone(),
                album: entry.album.clone(),
                cover: entry.cover.clone(),
                duration_ms: entry.duration_ms,
                context: CONTEXT.to_owned(),
                played_at: 0,
            });
            self.history.tick(playing);
            let mut last_tick = std::time::Instant::now();
            self.offline_track_event(entry, continues, serial);
            self.audio.set_active(true);
            let mut position: u32 = 0;
            self.offline_state(if playing { "playing" } else { "paused" }, entry, 0);
            loop {
                // Commands: waited for while paused, polled while playing.
                let cmd = if playing {
                    match rx.try_recv() {
                        Ok(c) => Some(c),
                        Err(mpsc::TryRecvError::Empty) => None,
                        Err(mpsc::TryRecvError::Disconnected) => break 'tracks,
                    }
                } else {
                    match rx.recv_timeout(Duration::from_secs(3600)) {
                        Ok(c) => Some(c),
                        Err(RecvTimeoutError::Timeout) => continue,
                        Err(RecvTimeoutError::Disconnected) => break 'tracks,
                    }
                };
                if let Some(cmd) = cmd {
                    match cmd {
                        Cmd::Stop => break 'tracks,
                        Cmd::Play | Cmd::Pause | Cmd::Toggle => {
                            let want = match cmd {
                                Cmd::Play => true,
                                Cmd::Pause => false,
                                _ => !playing,
                            };
                            if want != playing {
                                playing = want;
                                self.history.tick(playing);
                                self.audio.set_active(playing);
                                self.offline_state(if playing { "playing" } else { "paused" }, entry, position);
                            }
                        }
                        Cmd::Next => {
                            continues = false;
                            index += 1;
                            continue 'tracks;
                        }
                        Cmd::Prev => {
                            let heard = position.saturating_sub(self.audio.queued_ms());
                            continues = false;
                            if heard > 3000 || index == 0 {
                                if decoder.seek(0).is_ok() {
                                    self.audio.reposition(0);
                                    position = 0;
                                    self.events.emit("position", 0, &json!({"uri": entry.uri, "position_ms": 0, "seeked": true}));
                                }
                            } else {
                                index -= 1;
                                continue 'tracks;
                            }
                        }
                        Cmd::Seek(ms) => match decoder.seek(ms) {
                            Ok(at) => {
                                self.audio.reposition(at);
                                position = at;
                                self.events.emit("position", 0, &json!({"uri": entry.uri, "position_ms": at, "seeked": true}));
                            }
                            Err(e) => warn!("offline: seek failed: {e}"),
                        },
                    }
                    continue;
                }
                match decoder.next_packet() {
                    Ok(Some((at, AudioPacket::Samples(samples)))) => {
                        position = at.position_ms;
                        if last_tick.elapsed() >= Duration::from_secs(1) {
                            last_tick = std::time::Instant::now();
                            self.history.tick(true);
                        }
                        let pcm = converter.f64_to_s16(&samples);
                        self.audio.push(&pcm);
                    }
                    Ok(Some(_)) => {}
                    Ok(None) => {
                        // Gapless into the next one; its start follows this one's tail.
                        continues = true;
                        index += 1;
                        continue 'tracks;
                    }
                    Err(e) => {
                        warn!("offline: {} stopped decoding: {e}", entry.uri);
                        continues = false;
                        index += 1;
                        continue 'tracks;
                    }
                }
            }
        }
        // The end of the list, or stopped: the tail plays out first.
        for _ in 0..30 {
            if self.audio.queued() == 0 {
                break;
            }
            std::thread::sleep(Duration::from_millis(100));
        }
        if index >= list.len() {
            self.events.emit("state", 0, &json!({"state": "stopped"}));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hex_round_trips() {
        let bytes = [0u8, 1, 0xab, 0xff];
        assert_eq!(hex(&bytes), "0001abff");
        assert_eq!(unhex("0001abff").unwrap(), bytes);
        assert!(unhex("abc").is_none());
        assert!(unhex("zz").is_none());
    }

    #[test]
    fn subfile_hides_the_header() {
        let data: Vec<u8> = (0..=255u8).collect();
        let mut s = Subfile::new(io::Cursor::new(data), 0xa7, 256).unwrap();
        let mut first = [0u8; 1];
        s.read_exact(&mut first).unwrap();
        assert_eq!(first[0], 0xa7);
        assert_eq!(s.seek(SeekFrom::Start(2)).unwrap(), 2);
        s.read_exact(&mut first).unwrap();
        assert_eq!(first[0], 0xa9);
        assert_eq!(s.byte_len(), Some(256 - 0xa7));
    }

    #[test]
    fn entries_are_ready_only_with_file_and_key() {
        let mut e = Entry { uri: "spotify:track:x".into(), ..Entry::default() };
        assert!(!e.ready());
        e.file = "00".repeat(20);
        assert!(!e.ready());
        e.key = "11".repeat(16);
        assert!(e.ready());
    }
}
