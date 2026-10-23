//! Getting an access token out of Spotify's accounts service.
//!
//! Spotify no longer accepts a username and password from third-party
//! clients: librespot still has `Credentials::with_password` (and Login5's
//! password method), but the access point answers them with BadCredentials,
//! and librespot's own binary refuses `--password` for that reason. What does
//! work is OAuth, in two forms, both implemented here:
//!
//! * Authorization code with PKCE. The user signs in on accounts.spotify.com
//!   in a browser -- in the Windows 10 Mobile app, its built-in Gecko view --
//!   which is then redirected to `http://127.0.0.1:8898/login?code=...`. The
//!   shell catches that navigation and hands the URL back to
//!   [`PkceFlow::finish`]. (The Windows Phone 8.1 app has no browser engine
//!   accounts.spotify.com still works in, and signs in by device code only.) librespot's `OAuthClient` cannot be used for this
//!   directly: it only prints the authorization URL and insists on receiving
//!   the redirect itself, on a socket or on stdin.
//!
//! * Device authorization (RFC 8628), via librespot-oauth's
//!   `DeviceAuthClient`: the phone shows a short code, the user enters it at
//!   spotify.com/pair on any other device. No browser on the phone at all.
//!
//! Either way the result is an access token that librespot turns into
//! reusable credentials on the first connect (stored by its `Cache`), plus a
//! refresh token, kept here for the Web API calls the UI makes.

use std::path::PathBuf;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use base64::Engine as _;
use base64::engine::general_purpose::URL_SAFE_NO_PAD;
use log::{info, warn};
use parking_lot::Mutex;
use rand::RngCore;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

pub const AUTHORIZE_URL: &str = "https://accounts.spotify.com/authorize";
pub const TOKEN_URL: &str = "https://accounts.spotify.com/api/token";

/// The redirect Spotify has registered for the desktop client ID librespot
/// uses. It never has to be reachable: the navigation to it is caught before
/// a request is made.
pub const REDIRECT_URI: &str = "http://127.0.0.1:8898/login";

/// The scopes librespot's own binary asks for, all of which the desktop
/// client ID accepts (librespot docs/device-authorization.md).
pub const SCOPES: &[&str] = &[
    "app-remote-control",
    "playlist-modify",
    "playlist-modify-private",
    "playlist-modify-public",
    "playlist-read",
    "playlist-read-collaborative",
    "playlist-read-private",
    "streaming",
    "ugc-image-upload",
    "user-follow-modify",
    "user-follow-read",
    "user-library-modify",
    "user-library-read",
    "user-modify",
    "user-modify-playback-state",
    "user-modify-private",
    "user-personalized",
    "user-read-birthdate",
    "user-read-currently-playing",
    "user-read-email",
    "user-read-play-history",
    "user-read-playback-position",
    "user-read-playback-state",
    "user-read-private",
    "user-read-recently-played",
    "user-top-read",
];

fn now_unix() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs()
}

fn random_urlsafe(bytes: usize) -> String {
    let mut buf = vec![0u8; bytes];
    rand::rng().fill_bytes(&mut buf);
    URL_SAFE_NO_PAD.encode(buf)
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct StoredToken {
    pub access_token: String,
    pub refresh_token: String,
    /// Unix seconds.
    pub expires_at: u64,
    #[serde(default)]
    pub scope: String,
}

impl StoredToken {
    fn fresh(&self) -> bool {
        self.expires_at > now_unix() + 60
    }

    pub fn from_oauth(token: &librespot_oauth::OAuthToken) -> Self {
        let left = token
            .expires_at
            .checked_duration_since(Instant::now())
            .unwrap_or_default();
        Self {
            access_token: token.access_token.clone(),
            refresh_token: token.refresh_token.clone(),
            expires_at: now_unix() + left.as_secs(),
            scope: token.scopes.join(" "),
        }
    }
}

#[derive(Deserialize)]
struct TokenResponse {
    access_token: String,
    #[serde(default)]
    refresh_token: Option<String>,
    #[serde(default)]
    expires_in: Option<u64>,
    #[serde(default)]
    scope: Option<String>,
}

#[derive(Deserialize)]
struct TokenErrorResponse {
    error: String,
    #[serde(default)]
    error_description: Option<String>,
}

async fn token_request(
    http: &reqwest::Client,
    form: &[(&str, &str)],
    previous_refresh: Option<&str>,
) -> Result<StoredToken, String> {
    let resp = http
        .post(TOKEN_URL)
        .form(form)
        .send()
        .await
        .map_err(|e| format!("token endpoint unreachable: {e}"))?;
    let status = resp.status();
    let body = resp
        .bytes()
        .await
        .map_err(|e| format!("token endpoint read failed: {e}"))?;
    if !status.is_success() {
        let detail = serde_json::from_slice::<TokenErrorResponse>(&body)
            .map(|e| match e.error_description {
                Some(d) => format!("{} ({d})", e.error),
                None => e.error,
            })
            .unwrap_or_else(|_| String::from_utf8_lossy(&body).into_owned());
        return Err(format!("token endpoint answered {status}: {detail}"));
    }
    let token: TokenResponse =
        serde_json::from_slice(&body).map_err(|e| format!("bad token response: {e}"))?;
    Ok(StoredToken {
        access_token: token.access_token,
        refresh_token: token
            .refresh_token
            .or_else(|| previous_refresh.map(str::to_owned))
            .unwrap_or_default(),
        expires_at: now_unix() + token.expires_in.unwrap_or(3600),
        scope: token.scope.unwrap_or_default(),
    })
}

/// One authorization-code attempt: the PKCE verifier and the CSRF state live
/// between building the URL and seeing the redirect.
pub struct PkceFlow {
    client_id: String,
    verifier: String,
    state: String,
    pub url: String,
}

impl PkceFlow {
    pub fn new(client_id: &str) -> Self {
        // 64 random bytes give an 86-character verifier, inside RFC 7636's
        // 43..128.
        let verifier = random_urlsafe(64);
        let challenge = URL_SAFE_NO_PAD.encode(Sha256::digest(verifier.as_bytes()));
        let state = random_urlsafe(16);
        let scope = SCOPES.join(" ");
        let query = form_urlencoded::Serializer::new(String::new())
            .append_pair("response_type", "code")
            .append_pair("client_id", client_id)
            .append_pair("redirect_uri", REDIRECT_URI)
            .append_pair("code_challenge_method", "S256")
            .append_pair("code_challenge", &challenge)
            .append_pair("state", &state)
            .append_pair("scope", &scope)
            .finish();
        Self {
            client_id: client_id.to_owned(),
            verifier,
            state,
            url: format!("{AUTHORIZE_URL}?{query}"),
        }
    }

    /// Whether a URL the browser is about to load is the end of this flow.
    pub fn is_redirect(url: &str) -> bool {
        url.starts_with(REDIRECT_URI)
    }

    pub async fn finish(&self, http: &reqwest::Client, redirect: &str) -> Result<StoredToken, String> {
        let url = url::Url::parse(redirect).map_err(|e| format!("bad redirect URL: {e}"))?;
        let mut code = None;
        let mut state = None;
        let mut error = None;
        for (k, v) in url.query_pairs() {
            match &*k {
                "code" => code = Some(v.into_owned()),
                "state" => state = Some(v.into_owned()),
                "error" => error = Some(v.into_owned()),
                _ => {}
            }
        }
        if let Some(error) = error {
            return Err(if error == "access_denied" {
                "access_denied".into()
            } else {
                format!("accounts.spotify.com: {error}")
            });
        }
        if state.as_deref() != Some(self.state.as_str()) {
            return Err("state mismatch in the redirect, refusing it".into());
        }
        let code = code.ok_or("no authorization code in the redirect")?;
        info!("oauth: exchanging the authorization code");
        token_request(
            http,
            &[
                ("grant_type", "authorization_code"),
                ("code", &code),
                ("redirect_uri", REDIRECT_URI),
                ("client_id", &self.client_id),
                ("code_verifier", &self.verifier),
            ],
            None,
        )
        .await
    }
}

/// The Web API token, persisted beside librespot's credentials so a restart
/// does not need a new sign-in to list playlists.
pub struct TokenStore {
    path: PathBuf,
    client_id: String,
    token: Mutex<Option<StoredToken>>,
    refresh_lock: tokio::sync::Mutex<()>,
}

impl TokenStore {
    pub fn load(path: PathBuf, client_id: &str) -> Self {
        let token = std::fs::read(&path)
            .ok()
            .and_then(|b| serde_json::from_slice::<StoredToken>(&b).ok());
        Self {
            path,
            client_id: client_id.to_owned(),
            token: Mutex::new(token),
            refresh_lock: tokio::sync::Mutex::new(()),
        }
    }

    pub fn set(&self, token: StoredToken) {
        if let Ok(json) = serde_json::to_vec_pretty(&token) {
            if let Err(e) = std::fs::write(&self.path, json) {
                warn!("could not save the Web API token: {e}");
            }
        }
        *self.token.lock() = Some(token);
    }

    pub fn clear(&self) {
        *self.token.lock() = None;
        let _ = std::fs::remove_file(&self.path);
    }

    pub fn has_refresh_token(&self) -> bool {
        self.token
            .lock()
            .as_ref()
            .map(|t| !t.refresh_token.is_empty())
            .unwrap_or(false)
    }

    /// A current access token, refreshed if it is about to run out.
    pub async fn access_token(&self, http: &reqwest::Client) -> Option<String> {
        if let Some(t) = self.token.lock().as_ref().filter(|t| t.fresh()) {
            return Some(t.access_token.clone());
        }
        let _guard = self.refresh_lock.lock().await;
        // Someone else may have refreshed while we waited.
        let current = self.token.lock().clone()?;
        if current.fresh() {
            return Some(current.access_token);
        }
        if current.refresh_token.is_empty() {
            return None;
        }
        info!("oauth: refreshing the Web API token");
        match token_request(
            http,
            &[
                ("grant_type", "refresh_token"),
                ("refresh_token", &current.refresh_token),
                ("client_id", &self.client_id),
            ],
            Some(&current.refresh_token),
        )
        .await
        {
            Ok(token) => {
                let access = token.access_token.clone();
                self.set(token);
                Some(access)
            }
            Err(e) => {
                warn!("oauth: refresh failed: {e}");
                None
            }
        }
    }

    /// Forget the access token but keep the refresh token, after the Web API
    /// turned the current one down.
    pub fn invalidate_access(&self) {
        if let Some(t) = self.token.lock().as_mut() {
            t.expires_at = 0;
        }
    }
}

/// Runs the device authorization flow to completion. `announce` is called
/// once the code is known, with the code and the URL to show the user.
pub async fn device_flow(
    client_id: &str,
    announce: impl FnOnce(&str, &str, &str),
) -> Result<StoredToken, String> {
    let client = librespot_oauth::DeviceAuthClientBuilder::new(client_id, SCOPES.to_vec())
        .build()
        .map_err(|e| e.to_string())?;
    let auth = client
        .request_device_code_async()
        .await
        .map_err(|e| e.to_string())?;
    info!("device auth: code issued, waiting for approval");
    announce(auth.user_code(), auth.verification_uri(), auth.url());
    // Right after issuing a code the token endpoint sometimes does not know
    // it yet and answers the first poll with invalid_request (seen
    // 2026-09-25, 160 ms after the code). That is retried; a code that is
    // still unknown after a few rounds really is bad.
    let mut attempts = 0;
    loop {
        match client.poll_for_token_async(&auth).await {
            Ok(token) => return Ok(StoredToken::from_oauth(&token)),
            Err(e) => {
                let text = e.to_string();
                attempts += 1;
                if text.contains("invalid_request") && attempts < 4 {
                    warn!("device auth: the code is not known yet, polling again");
                    tokio::time::sleep(Duration::from_secs(5)).await;
                    continue;
                }
                return Err(text);
            }
        }
    }
}

pub fn http_client() -> reqwest::Client {
    reqwest::Client::builder()
        .connect_timeout(Duration::from_secs(15))
        .timeout(Duration::from_secs(30))
        .build()
        .unwrap_or_default()
}

#[cfg(test)]
mod tests {
    use super::*;

    const CLIENT: &str = "65b708073fc0480ea92a077233ca87bd";

    #[test]
    fn the_authorization_url_carries_pkce_and_state() {
        let flow = PkceFlow::new(CLIENT);
        let url = url::Url::parse(&flow.url).unwrap();
        assert_eq!(url.host_str(), Some("accounts.spotify.com"));
        let q: std::collections::HashMap<_, _> = url.query_pairs().into_owned().collect();
        assert_eq!(q["response_type"], "code");
        assert_eq!(q["client_id"], CLIENT);
        assert_eq!(q["redirect_uri"], REDIRECT_URI);
        assert_eq!(q["code_challenge_method"], "S256");
        assert_eq!(q["state"], flow.state);
        // S256 of the verifier, base64url without padding.
        let expected = URL_SAFE_NO_PAD.encode(Sha256::digest(flow.verifier.as_bytes()));
        assert_eq!(q["code_challenge"], expected);
        assert!(flow.verifier.len() >= 43 && flow.verifier.len() <= 128);
        assert!(q["scope"].contains("streaming"));
    }

    #[test]
    fn redirects_are_recognised() {
        assert!(PkceFlow::is_redirect("http://127.0.0.1:8898/login?code=x&state=y"));
        assert!(!PkceFlow::is_redirect("https://accounts.spotify.com/login"));
    }

    #[test]
    fn a_redirect_with_a_foreign_state_is_refused() {
        let flow = PkceFlow::new(CLIENT);
        let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
        let http = rt.block_on(async { http_client() });
        let err = rt
            .block_on(flow.finish(&http, "http://127.0.0.1:8898/login?code=abc&state=forged"))
            .unwrap_err();
        assert!(err.contains("state mismatch"), "{err}");
        let err = rt
            .block_on(flow.finish(&http, "http://127.0.0.1:8898/login?error=access_denied"))
            .unwrap_err();
        assert_eq!(err, "access_denied");
    }
}
