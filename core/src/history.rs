//! Local play history, as Spotifast keeps it.
//!
//! Spotify does not record playback from librespot clients: nothing played
//! here reaches the account's recently-played list (checked 2026-09-27 -- the
//! server's last entry predates every play through this app). So the plays
//! are kept here, in LocalState/history.json, and shown together with the
//! server's list, which covers the official apps on other devices.
//!
//! A track counts once it has been listened to for 30 seconds, or half of it
//! if it is shorter: listening time, not the position, so skipping through a
//! track does not put it in the history. Nothing is sent anywhere.

use std::path::PathBuf;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use parking_lot::Mutex;
use serde::{Deserialize, Serialize};

/// A play counts after 30 seconds, or halfway through a shorter track.
const COUNTS_AFTER: Duration = Duration::from_secs(30);

/// How many plays are kept.
const KEPT: usize = 500;

/// When a track has been listened to long enough to count.
pub fn counts_after(duration_ms: u32) -> Duration {
    let half = Duration::from_millis(u64::from(duration_ms) / 2);
    COUNTS_AFTER.min(half).max(Duration::from_secs(1))
}

#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq)]
#[serde(default)]
pub struct Play {
    pub uri: String,
    pub title: String,
    pub artist: String,
    pub album: String,
    pub cover: String,
    pub duration_ms: u32,
    /// What it was played from (a playlist, an album...), if anything.
    pub context: String,
    /// Milliseconds since 1970, when it was started.
    pub played_at: i64,
}

/// The track being listened to now, until it counts.
struct Listen {
    play: Play,
    heard: Duration,
    since: Option<Instant>,
    counted: bool,
}

pub struct History {
    path: PathBuf,
    plays: Mutex<Vec<Play>>,
    listen: Mutex<Option<Listen>>,
}

pub fn now_ms() -> i64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_millis() as i64).unwrap_or(0)
}

impl History {
    pub fn new(data_dir: &std::path::Path) -> Self {
        let path = data_dir.join("history.json");
        let plays = std::fs::read(&path)
            .ok()
            .and_then(|b| serde_json::from_slice(&b).ok())
            .unwrap_or_default();
        Self { path, plays: Mutex::new(plays), listen: Mutex::new(None) }
    }

    /// The plays made here, newest first.
    pub fn plays(&self) -> Vec<Play> {
        self.plays.lock().clone()
    }

    pub fn clear(&self) {
        let mut plays = self.plays.lock();
        plays.clear();
        self.save(&plays);
    }

    fn save(&self, plays: &[Play]) {
        if let Ok(bytes) = serde_json::to_vec(plays) {
            let tmp = self.path.with_extension("json.part");
            if std::fs::write(&tmp, bytes).is_ok() {
                let _ = std::fs::rename(&tmp, &self.path);
            }
        }
    }

    /// A track has started (from the start, or from wherever it was put).
    pub fn begin(&self, mut play: Play) {
        play.played_at = now_ms();
        *self.listen.lock() = Some(Listen { play, heard: Duration::ZERO, since: None, counted: false });
    }

    /// Called as playback goes on or stops: adds the time listened since the
    /// last call, and records the track once it has been heard long enough.
    pub fn tick(&self, playing: bool) {
        let recorded = {
            let mut guard = self.listen.lock();
            let Some(listen) = guard.as_mut() else { return };
            let now = Instant::now();
            if let Some(since) = listen.since {
                listen.heard += now.saturating_duration_since(since);
            }
            listen.since = playing.then_some(now);
            if !listen.counted && listen.heard >= counts_after(listen.play.duration_ms) {
                listen.counted = true;
                Some(listen.play.clone())
            } else {
                None
            }
        };
        if let Some(play) = recorded {
            let mut plays = self.plays.lock();
            // The same track begun again within its own length (a reconnect
            // reloads it where it was) is the same play, not another.
            if let Some(last) = plays.first() {
                let window = i64::from(play.duration_ms) + 60_000;
                if last.uri == play.uri && play.played_at - last.played_at < window {
                    return;
                }
            }
            plays.insert(0, play);
            plays.truncate(KEPT);
            self.save(&plays);
        }
    }
}

/// Merges the contexts played here with the server's list: one entry per
/// context, at the time it was last played in either, newest first.
pub fn merged_contexts(local: &[Play], remote: &[(String, i64)]) -> Vec<(String, i64)> {
    let mut last: std::collections::HashMap<String, i64> = std::collections::HashMap::new();
    let mut add = |uri: &str, at: i64| {
        if uri.is_empty() || uri.starts_with("spotify:offline") {
            return;
        }
        let entry = last.entry(uri.to_owned()).or_insert(at);
        *entry = (*entry).max(at);
    };
    for p in local {
        add(&p.context, p.played_at);
    }
    for (uri, at) in remote {
        add(uri, *at);
    }
    let mut out: Vec<(String, i64)> = last.into_iter().collect();
    out.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.cmp(&b.0)));
    out
}

/// "5 мин назад", "3 ч назад", "вчера", "4 дн. назад".
pub fn ago(at_ms: i64, now_ms: i64) -> String {
    let minutes = ((now_ms - at_ms).max(0) / 60_000) as u64;
    match minutes {
        0 => crate::i18n::tr("только что"),
        1..=59 => crate::i18n::trf("{0} мин назад", &[&minutes.to_string()]),
        60..=1439 => crate::i18n::trf("{0} ч назад", &[&(minutes / 60).to_string()]),
        1440..=2879 => crate::i18n::tr("вчера"),
        _ => crate::i18n::trf("{0} дн. назад", &[&(minutes / 1440).to_string()]),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_track_counts_after_half_a_minute_or_half_of_it() {
        assert_eq!(counts_after(240_000).as_secs(), 30);
        assert_eq!(counts_after(40_000).as_secs(), 20);
        assert!(counts_after(0) >= Duration::from_secs(1));
    }

    #[test]
    fn only_listening_time_counts() {
        let dir = std::env::temp_dir().join(format!("spotifycore-history-{}", now_ms()));
        std::fs::create_dir_all(&dir).unwrap();
        let h = History::new(&dir);
        // A two-second track counts after one second of listening.
        h.begin(Play { uri: "spotify:track:a".into(), duration_ms: 2_000, ..Play::default() });
        h.tick(true);
        std::thread::sleep(Duration::from_millis(600));
        h.tick(false); // paused: the pause does not count
        std::thread::sleep(Duration::from_millis(800));
        h.tick(false);
        assert!(h.plays().is_empty());
        h.tick(true);
        std::thread::sleep(Duration::from_millis(500));
        h.tick(true);
        assert_eq!(h.plays().len(), 1);
        // Once per listen.
        std::thread::sleep(Duration::from_millis(100));
        h.tick(true);
        assert_eq!(h.plays().len(), 1);
        // And it was saved.
        assert_eq!(History::new(&dir).plays().len(), 1);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn contexts_merge_by_latest_play() {
        let local = vec![
            Play { context: "spotify:playlist:a".into(), played_at: 300, ..Play::default() },
            Play { context: "spotify:offline".into(), played_at: 400, ..Play::default() },
            Play { context: String::new(), played_at: 500, ..Play::default() },
        ];
        let remote = vec![("spotify:playlist:a".to_owned(), 100), ("spotify:album:b".to_owned(), 200)];
        let merged = merged_contexts(&local, &remote);
        assert_eq!(merged, vec![("spotify:playlist:a".to_owned(), 300), ("spotify:album:b".to_owned(), 200)]);
    }

    #[test]
    fn times_read_as_the_apps_put_them() {
        assert_eq!(ago(0, 30_000), "только что");
        assert_eq!(ago(0, 5 * 60_000), "5 мин назад");
        assert_eq!(ago(0, 3 * 3_600_000), "3 ч назад");
        assert_eq!(ago(0, 30 * 3_600_000), "вчера");
        assert_eq!(ago(0, 4 * 86_400_000), "4 дн. назад");
    }
}
