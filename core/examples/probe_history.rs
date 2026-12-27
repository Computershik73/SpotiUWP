//! Investigation tool, host only: what Spotify has recorded as played for
//! this account -- recently played, and the play-history (track) list --
//! to see whether plays through librespot are counted at all.
//!
//!   cargo run --example probe_history -- <LocalState dir>

use std::path::PathBuf;

use http::Method;
use librespot_core::{cache::Cache, config::SessionConfig, session::Session};

#[tokio::main(flavor = "multi_thread", worker_threads = 2)]
async fn main() {
    let dir = PathBuf::from(std::env::args().nth(1).expect("LocalState dir"));
    let device_id = std::fs::read_to_string(dir.join("device_id")).unwrap().trim().to_owned();
    let cache = Cache::new(Some(dir.clone()), None, None, None).unwrap();
    let creds = cache.credentials().expect("no stored credentials");
    let session = Session::new(SessionConfig { device_id, ..SessionConfig::default() }, None);
    session.connect(creds, false).await.expect("connect");
    let user = session.username();
    let sp = session.spclient();
    for path in [
        format!("/recently-played/v3/user/{user}/recently-played?format=json&offset=0&limit=10&filter=default"),
        format!("/recently-played/v3/user/{user}/recently-played?format=json&offset=0&limit=10&filter=track"),
    ] {
        match sp.request(&Method::GET, &path, None, None).await {
            Ok(bytes) => {
                let v: serde_json::Value = serde_json::from_slice(&bytes).unwrap_or_default();
                println!("== {path}");
                if let Some(items) = v["playContexts"].as_array().or(v["items"].as_array()) {
                    for it in items.iter().take(10) {
                        println!("  {} {}", it["uri"], it["lastPlayedTime"]);
                    }
                } else {
                    println!("  {}", String::from_utf8_lossy(&bytes).chars().take(600).collect::<String>());
                }
            }
            Err(e) => println!("== {path}: {e}"),
        }
    }
}
