//! Investigation tool, host only: the shape of spclient's lyrics answer.
//! Prints structure only (keys, counts, timings), never the lyric text.
//!
//!     cargo +nightly run --release --example probe_lyrics --target x86_64-pc-windows-msvc -- <LocalState dir> [track id]

use std::path::PathBuf;

use librespot_core::{SpotifyId, cache::Cache, config::SessionConfig, session::Session};
use serde_json::Value;

#[tokio::main(flavor = "multi_thread", worker_threads = 2)]
async fn main() {
    let dir = PathBuf::from(std::env::args().nth(1).expect("LocalState dir"));
    let id = std::env::args().nth(2).unwrap_or("4uLU6hMCjMI75M1A2tKUQC".into());
    let device_id = std::fs::read_to_string(dir.join("device_id")).unwrap().trim().to_owned();
    let cache = Cache::new(Some(dir.clone()), None, None, None).unwrap();
    let creds = cache.credentials().expect("no stored credentials");
    let session = Session::new(SessionConfig { device_id, ..SessionConfig::default() }, None);
    session.connect(creds, false).await.expect("connect");
    let track = SpotifyId::from_base62(&id).unwrap();
    match session.spclient().get_lyrics(&track).await {
        Ok(b) => {
            let v: Value = serde_json::from_slice(&b).unwrap_or(Value::Null);
            let l = &v["lyrics"];
            println!("top keys {:?}", v.as_object().map(|o| o.keys().collect::<Vec<_>>()));
            println!("lyrics keys {:?}", l.as_object().map(|o| o.keys().collect::<Vec<_>>()));
            println!("syncType {} provider {} language {}", l["syncType"], l["provider"], l["language"]);
            let lines = l["lines"].as_array().cloned().unwrap_or_default();
            println!("{} lines; first line keys {:?}", lines.len(), lines.first().and_then(|x| x.as_object().map(|o| o.keys().cloned().collect::<Vec<_>>())));
            let times: Vec<_> = lines.iter().take(5).map(|x| x["startTimeMs"].clone()).collect();
            println!("first start times {times:?}");
        }
        Err(e) => println!("lyrics: {e}"),
    }
    session.shutdown();
}
