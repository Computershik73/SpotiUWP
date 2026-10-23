//! Investigation tool, host only: which small Mercury request over the
//! access-point connection answers quickly, to keep that connection from
//! looking idle (see state.rs, keep_alive).
//!
//!   cargo run --example probe_keepalive -- <LocalState dir>

use std::path::PathBuf;
use std::time::{Duration, Instant};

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
    for uri in [
        "hm://keepalive".to_owned(),
        format!("hm://playlist/user/{user}/rootlist?from=0&length=1"),
        "hm://searchview/km/v4/search/a?limit=1".to_owned(),
    ] {
        for _ in 0..2 {
            let started = Instant::now();
            let f = session.mercury().get(uri.clone()).expect("mercury");
            match tokio::time::timeout(Duration::from_secs(10), f).await {
                Ok(Ok(r)) => println!(
                    "{uri}: status {} parts {} bytes {} in {:?}",
                    r.status_code,
                    r.payload.len(),
                    r.payload.iter().map(|p| p.len()).sum::<usize>(),
                    started.elapsed()
                ),
                Ok(Err(e)) => println!("{uri}: error {e} in {:?}", started.elapsed()),
                Err(_) => println!("{uri}: no answer in 10 s"),
            }
        }
    }
    // The session must still be fine afterwards.
    tokio::time::sleep(Duration::from_secs(3)).await;
    println!("session invalid: {}", session.is_invalid());
}
