//! Spotify's GraphQL API ("pathfinder"), for the one thing spclient does not
//! have: the personalised home feed ("Только для тебя", "Новинки по
//! пятницам", mixes, stations...).
//!
//! Pathfinder only runs persisted queries, named by the SHA-256 of a query
//! document that ships inside the web player's JavaScript and changes when
//! Spotify redeploys it. So the hash is:
//!   1. the one remembered in LocalState (pathfinder.json), else
//!   2. the one built in below (current on 2026-09-25), and
//!   3. when the server answers PersistedQueryNotFound, looked up afresh in
//!      the web player's bundle and remembered.
//!
//! It accepts the desktop client's Login5 token, which is what the session
//! already has, plus the session's client token.

use std::path::PathBuf;

use log::{info, warn};
use parking_lot::Mutex;
use serde_json::{Value, json};

use crate::views::ApiError;
use librespot_core::session::Session;

const ENDPOINT: &str = "https://api-partner.spotify.com/pathfinder/v2/query";
const BUILTIN_HOME_HASH: &str = "76243c78b0e20ecdbe41b794dec8cbe73f75e585b0a7201b8d2e84578412847a";
const WEB_PLAYER: &str = "https://open.spotify.com/";
const BUNDLE_PREFIX: &str = "https://open.spotifycdn.com/cdn/build/web-player/web-player.";
const BROWSER_UA: &str = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0.0.0 Safari/537.36";

pub struct Pathfinder {
    path: PathBuf,
    hashes: Mutex<serde_json::Map<String, Value>>,
}

impl Pathfinder {
    pub fn load(path: PathBuf) -> Self {
        let hashes = std::fs::read(&path)
            .ok()
            .and_then(|b| serde_json::from_slice::<Value>(&b).ok())
            .and_then(|v| v.as_object().cloned())
            .unwrap_or_default();
        Self {
            path,
            hashes: Mutex::new(hashes),
        }
    }

    fn hash(&self, operation: &str) -> String {
        self.hashes
            .lock()
            .get(operation)
            .and_then(Value::as_str)
            .map(str::to_owned)
            .unwrap_or_else(|| BUILTIN_HOME_HASH.to_owned())
    }

    /// Finds the operation's hash in the web player's bundle. The page does
    /// not always name the bundle (it sometimes serves a landing page
    /// instead), so it is asked a few times.
    async fn refresh(&self, http: &reqwest::Client, operation: &str) -> Option<String> {
        let needle = format!("\"{operation}\",\"query\",\"");
        for attempt in 0..4 {
            let page = http
                .get(WEB_PLAYER)
                .header("User-Agent", BROWSER_UA)
                .header("Accept", if attempt % 2 == 0 { "*/*" } else { "text/html" })
                .send()
                .await
                .ok()?
                .text()
                .await
                .ok()?;
            let Some(start) = page.find(BUNDLE_PREFIX) else { continue };
            let Some(len) = page[start..].find(".js") else { continue };
            let bundle_url = &page[start..start + len + 3];
            let bundle = http
                .get(bundle_url)
                .header("User-Agent", BROWSER_UA)
                .send()
                .await
                .ok()?
                .text()
                .await
                .ok()?;
            let at = bundle.find(&needle)? + needle.len();
            let hash = bundle.get(at..at + 64)?.to_owned();
            if !hash.chars().all(|c| c.is_ascii_hexdigit()) {
                return None;
            }
            info!("pathfinder: {operation} is now {hash}");
            let mut hashes = self.hashes.lock();
            // The three home operations live in one document.
            for op in ["home", "homeSection", "homePinnedSections", operation] {
                hashes.insert(op.to_owned(), json!(hash));
            }
            let _ = std::fs::write(&self.path, serde_json::to_vec_pretty(&*hashes).unwrap_or_default());
            return Some(hash);
        }
        None
    }

    pub async fn query(
        &self,
        http: &reqwest::Client,
        session: &Session,
        language: &str,
        operation: &str,
        variables: Value,
    ) -> Result<Value, ApiError> {
        let token = session.login5().auth_token().await?.access_token;
        let client_token = session.spclient().client_token().await?;
        let mut hash = self.hash(operation);
        for round in 0..2 {
            let body = json!({
                "variables": variables,
                "operationName": operation,
                "extensions": {"persistedQuery": {"version": 1, "sha256Hash": hash}},
            });
            let resp = http
                .post(ENDPOINT)
                .bearer_auth(&token)
                .header("client-token", &client_token)
                .header("Accept-Language", language)
                .header("app-platform", "WebPlayer")
                .json(&body)
                .send()
                .await
                .map_err(|e| ApiError::Network(e.to_string()))?;
            let status = resp.status().as_u16();
            let value: Value = resp.json().await.unwrap_or(Value::Null);
            let stale = value["errors"]
                .as_array()
                .map(|errors| {
                    errors.iter().any(|e| {
                        let text = e.to_string();
                        text.contains("PersistedQueryNotFound") || text.contains("PERSISTED_QUERY_NOT_FOUND")
                    })
                })
                .unwrap_or(false);
            if (stale || status == 404) && round == 0 {
                warn!("pathfinder: the {operation} hash is out of date, looking it up");
                match self.refresh(http, operation).await {
                    Some(h) => {
                        hash = h;
                        continue;
                    }
                    None => return Err(ApiError::Status(404, "persisted query not found".into())),
                }
            }
            if !(200..300).contains(&status) || value["data"].is_null() {
                let text: String = value.to_string().chars().take(300).collect();
                return Err(ApiError::Status(status.max(500), text));
            }
            return Ok(value["data"].clone());
        }
        Err(ApiError::Status(404, "persisted query not found".into()))
    }
}

/// The variables the web player sends with the home queries.
pub fn home_variables(time_zone: &str, limit: u32) -> Value {
    json!({
        "homeEndUserIntegration": "INTEGRATION_WEB_PLAYER",
        "timeZone": time_zone,
        "sp_t": "",
        "facet": "",
        "sectionItemsLimit": limit,
        "includeEpisodeContentRatingsV2": false,
    })
}
