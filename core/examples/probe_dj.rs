//! Investigation tool, host only: is the AI DJ available to this account,
//! and what does its session look like with different request parameters?
//!
//!     cargo +nightly run --release --example probe_dj --target x86_64-pc-windows-msvc -- <LocalState dir>
//!
//! Read-only.

use std::path::PathBuf;
use std::time::Duration;

use librespot_core::{cache::Cache, config::SessionConfig, session::Session};
use serde_json::Value;

#[tokio::main(flavor = "multi_thread", worker_threads = 2)]
async fn main() {
    let dir = PathBuf::from(std::env::args().nth(1).expect("LocalState dir"));
    let device_id = std::fs::read_to_string(dir.join("device_id")).unwrap().trim().to_owned();
    let cache = Cache::new(Some(dir.clone()), None, None, None).unwrap();
    let creds = cache.credentials().expect("no stored credentials");
    let session = Session::new(SessionConfig { device_id, ..SessionConfig::default() }, None);
    session.connect(creds, false).await.expect("connect");
    // Attributes arrive in a packet after the welcome.
    tokio::time::sleep(Duration::from_secs(3)).await;
    let data = session.user_data();
    println!("country {:?}", data.country);
    let mut keys: Vec<_> = data.attributes.iter().collect();
    keys.sort();
    for (k, v) in keys {
        let lower = k.to_lowercase();
        if ["dj", "lexicon", "type", "catalogue", "product", "narrat", "language", "locale", "country", "ai", "your"]
            .iter()
            .any(|w| lower.contains(w))
        {
            println!("  {k} = {}", v.chars().take(120).collect::<String>());
        }
    }
    println!("({} attributes in all)", data.attributes.len());

    let base = "/lexicon-session-provider/context-resolve/v2/session?contextUri=spotify:playlist:37i9dQZF1EYkqdzj48dyYq";
    for extra in ["", "&locale=en", "&language=en&locale=en-US"] {
        let path = format!("{base}{extra}");
        match session.spclient().request(&http::Method::GET, &path, None, None).await {
            Ok(b) => {
                let v: Value = serde_json::from_slice(&b).unwrap_or(Value::Null);
                let m = &v["metadata"];
                let tracks: Vec<String> = v["pages"][0]["tracks"]
                    .as_array()
                    .map(|a| {
                        a.iter()
                            .map(|t| {
                                format!(
                                    "{} seg={} sub={}",
                                    t["uri"].as_str().unwrap_or(""),
                                    t["metadata"]["segment"].as_str().unwrap_or(""),
                                    t["metadata"]["station_subtitle"].as_str().unwrap_or("")
                                )
                            })
                            .collect()
                    })
                    .unwrap_or_default();
                println!("\n[{extra}] set_type={} agentic={} correlation={}", m["lexicon_set_type"], m["agentic_product_type"], m["correlation-id"]);
                for (k, val) in m.as_object().into_iter().flatten() {
                    if k.contains("fallback") || k.contains("cold") || k.contains("reason") || k.contains("language") || k.contains("locale") {
                        println!("  meta {k} = {val}");
                    }
                }
                for t in tracks.iter().take(6) {
                    println!("  {t}");
                }
            }
            Err(e) => println!("[{extra}] {e}"),
        }
    }
    session.shutdown();
}
