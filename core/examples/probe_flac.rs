//! Investigation tool, host only: does Spotify serve lossless (FLAC) files
//! to this account the way it serves Ogg Vorbis -- listed in the track's
//! metadata, resolvable on the CDN, and decryptable with an audio key?
//!
//!     cargo +nightly run --release --example probe_flac --target x86_64-pc-windows-msvc -- <LocalState dir> [track uri]
//!
//! Read-only; downloads 64 KB of one file.

use std::io::Read;
use std::path::PathBuf;

use librespot_audio::AudioDecrypt;
use librespot_core::{
    FileId, SpotifyId, SpotifyUri, cache::Cache, cdn_url::CdnUrl, config::SessionConfig,
    session::Session,
};
use librespot_protocol::metadata::{Track, audio_file::Format};
use protobuf::Message;

#[tokio::main(flavor = "multi_thread", worker_threads = 2)]
async fn main() {
    let dir = PathBuf::from(std::env::args().nth(1).expect("LocalState dir"));
    let uri = std::env::args().nth(2).unwrap_or("spotify:track:4uLU6hMCjMI75M1A2tKUQC".into());
    let device_id = std::fs::read_to_string(dir.join("device_id")).unwrap().trim().to_owned();
    let cache = Cache::new(Some(dir.clone()), None, None, None).unwrap();
    let creds = cache.credentials().expect("no stored credentials");
    let session = Session::new(SessionConfig { device_id, ..SessionConfig::default() }, None);
    session.connect(creds, false).await.expect("connect");
    println!("account type {:?}, country {}", session.get_user_attribute("type"), session.country());
    for key in ["streaming-rules", "high-bitrate", "lossless", "audio-quality", "hifi-status", "type", "catalogue"] {
        if let Some(v) = session.get_user_attribute(key) {
            println!("  attribute {key} = {v}");
        }
    }

    let track_uri = SpotifyUri::from_uri(&uri).unwrap();
    let bytes = session.spclient().get_track_metadata(&track_uri).await.expect("metadata");
    let track = Track::parse_from_bytes(&bytes).unwrap();
    let mut files: Vec<_> = track.file.iter().map(|f| (f.format(), f.file_id().to_vec())).collect();
    for alt in &track.alternative {
        files.extend(alt.file.iter().map(|f| (f.format(), f.file_id().to_vec())));
    }
    // The AUDIO_FILES extension is where the official clients get files from.
    match session
        .spclient()
        .get_metadata(librespot_protocol::extension_kind::ExtensionKind::AUDIO_FILES, &track_uri)
        .await
    {
        Ok(b) => {
            use spotifycore::pb::{Field, for_each_field};
            let mut n = 0;
            for_each_field(&b, |f, v| {
                if let (1, Field::Bytes(ext)) = (f, v) {
                    for_each_field(ext, |f2, v2| {
                        if let (1, Field::Bytes(file)) = (f2, v2) {
                            let (mut id, mut fmt) = (Vec::new(), 0u64);
                            for_each_field(file, |f3, v3| match (f3, v3) {
                                (1, Field::Bytes(x)) => id = x.to_vec(),
                                (2, Field::Varint(x)) => fmt = x,
                                _ => {}
                            });
                            n += 1;
                            if let Some(format) = <Format as protobuf::Enum>::from_i32(fmt as i32) {
                                files.push((format, id));
                            }
                        }
                    });
                }
            });
            println!("AUDIO_FILES extension: {n} files");
        }
        Err(e) => println!("AUDIO_FILES extension: {e}"),
    }
    println!("{} '{}': {} files", uri, track.name(), files.len());
    for (format, id) in &files {
        println!("  {:?} {}", format, FileId::from(id.as_slice()).to_base16());
    }
    let Some((format, id)) = files
        .iter()
        .find(|(f, _)| matches!(f, Format::FLAC_FLAC | Format::FLAC_FLAC_24BIT))
        .cloned()
    else {
        println!("no FLAC file listed for this track");
        return;
    };
    let file_id = FileId::from(id.as_slice());
    let track_id = SpotifyId::from_base62(uri.rsplit(':').next().unwrap()).unwrap();
    println!("trying {format:?} {}", file_id.to_base16());

    match CdnUrl::new(file_id).resolve_audio(&session).await {
        Ok(cdn) => match cdn.try_get_url() {
            Ok(url) => {
                println!("CDN url resolved");
                let key = session.audio_key().request(track_id, file_id).await;
                println!("audio key: {}", if key.is_ok() { "granted" } else { "REFUSED" });
                if let Err(e) = &key {
                    println!("  {e}");
                }
                let resp = reqwest::Client::new()
                    .get(url)
                    .header("Range", "bytes=0-65535")
                    .send()
                    .await
                    .expect("cdn");
                println!("CDN status {}", resp.status());
                let body = resp.bytes().await.unwrap().to_vec();
                println!("raw head: {:02x?}", &body[..16.min(body.len())]);
                if let Ok(key) = key {
                    let mut dec = AudioDecrypt::new(Some(key), std::io::Cursor::new(body));
                    let mut head = vec![0u8; 256];
                    dec.read_exact(&mut head).unwrap();
                    let pos = head.windows(4).position(|w| w == b"fLaC");
                    println!("decrypted head: {:02x?}", &head[..16]);
                    println!("fLaC magic at {:?}", pos);
                }
            }
            Err(e) => println!("no CDN url: {e}"),
        },
        Err(e) => println!("storage-resolve refused: {e}"),
    }
    session.shutdown();
}
