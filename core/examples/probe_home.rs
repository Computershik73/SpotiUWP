//! Investigation tool, host only: the home feed over Spotify's GraphQL
//! ("pathfinder", persisted query "home"), and the AI DJ's context.
//!
//!     cargo +nightly run --release --example probe_home --target x86_64-pc-windows-msvc -- <LocalState dir>

use std::path::PathBuf;

use librespot_core::{cache::Cache, config::SessionConfig, session::Session};
use serde_json::{Value, json};

#[tokio::main(flavor = "multi_thread", worker_threads = 2)]
async fn main() {
    let dir = PathBuf::from(std::env::args().nth(1).expect("LocalState dir"));
    let device_id = std::fs::read_to_string(dir.join("device_id")).unwrap().trim().to_owned();
    let cache = Cache::new(Some(dir.clone()), None, None, None).unwrap();
    let creds = cache.credentials().expect("no stored credentials");
    let session = Session::new(SessionConfig { device_id, ..SessionConfig::default() }, None);
    session.connect(creds, false).await.expect("connect");

    // --- DJ
    match session.spclient().get_context("spotify:playlist:37i9dQZF1EYkqdzj48dyYq").await {
        Ok(ctx) => {
            let n: usize = ctx.pages.iter().map(|p| p.tracks.len()).sum();
            println!("DJ context: {} pages, {n} tracks, metadata {:?}", ctx.pages.len(), ctx.metadata);
            for t in ctx.pages.iter().flat_map(|p| p.tracks.iter()).take(6) {
                println!("  {} {:?}", t.uri(), t.metadata);
            }
            if let Some(p) = ctx.pages.first() {
                println!("  page_url {:?} next {:?}", p.page_url(), p.next_page_url());
            }
        }
        Err(e) => println!("DJ context: {e}"),
    }

    for path in [
        "/lexicon-session-provider/context-resolve/v2/session?contextUri=spotify:playlist:37i9dQZF1EYkqdzj48dyYq",
    ] {
        match session.spclient().request(&http::Method::GET, path, None, None).await {
            Ok(b) => {
                let text = String::from_utf8_lossy(&b).into_owned();
                std::fs::write(std::env::temp_dir().join("dj.json"), &text).unwrap();
                println!("lexicon: {} bytes: {}", b.len(), text.chars().take(1500).collect::<String>());
            }
            Err(e) => println!("lexicon: {e}"),
        }
    }

    // --- home
    let http = reqwest::Client::new();
    let hash = "76243c78b0e20ecdbe41b794dec8cbe73f75e585b0a7201b8d2e84578412847a".to_owned();
    println!("home hash {hash}");
    let token = session.login5().auth_token().await.unwrap().access_token;
    let client_token = session.spclient().client_token().await.unwrap();
    let body = json!({
        "variables": {"homeEndUserIntegration": "INTEGRATION_WEB_PLAYER", "timeZone": "Europe/Moscow", "sp_t": "", "facet": std::env::args().nth(2).unwrap_or_default(), "sectionItemsLimit": 10, "includeEpisodeContentRatingsV2": false},
        "operationName": "home",
        "extensions": {"persistedQuery": {"version": 1, "sha256Hash": hash}}
    });
    let resp = http
        .post("https://api-partner.spotify.com/pathfinder/v2/query")
        .bearer_auth(&token)
        .header("client-token", &client_token)
        .header("Accept-Language", "ru")
        .json(&body)
        .send()
        .await
        .unwrap();
    println!("pathfinder status {}", resp.status());
    let v: Value = resp.json().await.unwrap_or(Value::Null);
    std::fs::write(std::env::temp_dir().join("home.json"), serde_json::to_vec_pretty(&v).unwrap()).unwrap();
    let sections = &v["data"]["home"]["sectionContainer"]["sections"]["items"];
    for s in sections.as_array().into_iter().flatten() {
        let title = s["data"]["title"]["transformedLabel"].as_str().or(s["data"]["title"]["text"].as_str()).unwrap_or("?");
        let items = s["sectionItems"]["items"].as_array().map(|a| a.len()).unwrap_or(0);
        println!("  section '{title}' {} items, typename {}", items, s["data"]["__typename"]);
    }
    let sec_uri = sections[1]["uri"].as_str().unwrap_or("").to_owned();
    let body = json!({
        "variables": {"homeEndUserIntegration": "INTEGRATION_WEB_PLAYER", "timeZone": "Europe/Moscow", "sp_t": "",
                      "uri": sec_uri, "sectionItemsOffset": 0, "sectionItemsLimit": 20, "includeEpisodeContentRatingsV2": false},
        "operationName": "homeSection",
        "extensions": {"persistedQuery": {"version": 1, "sha256Hash": hash}}
    });
    let r = http.post("https://api-partner.spotify.com/pathfinder/v2/query").bearer_auth(&token)
        .header("client-token", &client_token).header("Accept-Language", "ru").json(&body).send().await.unwrap();
    let st = r.status();
    let t = r.text().await.unwrap();
    std::fs::write(std::env::temp_dir().join("section.json"), &t).unwrap();
    println!("homeSection {st}: {}", t.chars().take(500).collect::<String>());
    if sections.is_null() {
        println!("{}", v.to_string().chars().take(600).collect::<String>());
    }
    session.shutdown();
}

fn regex_find(s: &str, prefix: &str, suffix: &str) -> Option<String> {
    let at = s.find(prefix)?;
    let end = s[at..].find(suffix)? + at + suffix.len();
    Some(s[at..end].to_owned())
}
