//! The one librespot instance the app runs: a Session, a Player that plays
//! into the shell's audio queue, and a Spirc on top that makes the phone a
//! Spotify Connect device and keeps the play queue.
//!
//! The session is supervised: when the connection to the access point drops
//! (a phone changes networks all the time) the whole stack is rebuilt from
//! the reusable credentials librespot stored on the first connect.

use std::path::PathBuf;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

use librespot_connect::{
    ConnectConfig, LoadContextOptions, LoadRequest, LoadRequestOptions, Options, PlayingTrack,
    Spirc,
};
use librespot_core::{
    Error, SpotifyUri, authentication::Credentials, cache::Cache, config::DeviceType,
    config::SessionConfig, error::ErrorKind, session::Session,
};
use librespot_metadata::audio::UniqueFields;
use librespot_playback::{
    config::{Bitrate, PlayerConfig},
    mixer::{Mixer, MixerConfig},
    player::{Player, PlayerEvent, PlayerEventChannel},
};
use log::{error, info, warn};
use parking_lot::Mutex;
use serde::Deserialize;
use serde_json::{Value, json};
use tokio::runtime::Runtime;
use tokio::task::JoinHandle;

use crate::audio::{AudioQueue, UwpSink};
use crate::auth::{PkceFlow, StoredToken, TokenStore};
use crate::dj::{self, DjState};
use crate::events::EventSink;
use crate::graphql::Pathfinder;

#[derive(Debug, Clone, Deserialize)]
#[serde(default)]
pub struct Settings {
    /// The name other Spotify apps show for this phone.
    pub device_name: String,
    /// 96, 160 or 320 kbit/s.
    pub bitrate: u32,
    pub normalisation: bool,
    pub gapless: bool,
    /// Size limit of the audio file cache, in megabytes. 0 disables it.
    pub cache_mb: u64,
    /// The app's language ("ru", "en", "pt-BR"...): the core's own words
    /// (i18n.rs) and Accept-Language for what the servers write.
    pub language: String,
    pub verbose_log: bool,
    /// "" for the system's proxy settings, "direct" for none, or an
    /// http://host:port proxy for everything the app sends: the access
    /// point, the audio CDN, the accounts service and the Web API.
    pub proxy: String,
    /// IANA time zone of the phone ("Europe/Moscow"), for the home feed.
    pub time_zone: String,
    /// Keep played tracks, with their keys, for listening without a
    /// connection (offline.rs).
    pub offline: bool,
}

impl Settings {
    fn proxy_url(&self) -> Option<url::Url> {
        let p = self.proxy.trim();
        if p.is_empty() || p.eq_ignore_ascii_case("direct") {
            return None;
        }
        let with_scheme = if p.contains("://") { p.to_owned() } else { format!("http://{p}") };
        url::Url::parse(&with_scheme).ok()
    }

    /// reqwest -- here and inside librespot-oauth, whose clients cannot be
    /// configured from outside -- takes its proxy from the environment, so
    /// that is where the setting goes, before any client is made.
    fn apply_proxy_to_environment(&self) {
        // Safety: called once from sc_init, before the runtime or any other
        // thread of the core exists.
        unsafe {
            match self.proxy_url() {
                Some(url) => {
                    std::env::set_var("HTTPS_PROXY", url.as_str());
                    std::env::set_var("HTTP_PROXY", url.as_str());
                    std::env::remove_var("NO_PROXY");
                }
                None if self.proxy.trim().eq_ignore_ascii_case("direct") => {
                    std::env::remove_var("HTTPS_PROXY");
                    std::env::remove_var("HTTP_PROXY");
                    std::env::set_var("NO_PROXY", "*");
                }
                None => {}
            }
        }
    }
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            device_name: "Windows Phone".into(),
            bitrate: 160,
            normalisation: true,
            gapless: true,
            cache_mb: 256,
            language: "ru".into(),
            verbose_log: false,
            proxy: String::new(),
            time_zone: "Europe/Moscow".into(),
            offline: false,
        }
    }
}

/// What is playing, as far as a reconnect needs to know: the last load
/// request, the track within it, where it was heard and whether it played.
#[derive(Default)]
struct PlaybackCell {
    state: Playback,
    /// Set when a session ends with something loaded; taken by the next.
    resume: Option<Value>,
}

#[derive(Default)]
struct Playback {
    request: Option<Value>,
    uri: String,
    position_ms: u32,
    at: Option<std::time::Instant>,
    playing: bool,
    duration_ms: u32,
}

impl Playback {
    /// The request that picks up where this left off.
    fn resume(&self) -> Option<Value> {
        let mut request = self.request.clone()?;
        if self.uri.is_empty() {
            return None;
        }
        let elapsed = match (self.playing, self.at) {
            (true, Some(at)) => at.elapsed().as_millis() as u32,
            _ => 0,
        };
        request["uri"] = json!(self.uri);
        if let Some(o) = request.as_object_mut() {
            o.remove("index");
        }
        // The clock also ran while the app was suspended: a position past the
        // end means the track is long over; it starts again.
        let mut position = self.position_ms.saturating_add(elapsed);
        if self.duration_ms > 0 && position >= self.duration_ms {
            position = 0;
        }
        request["position_ms"] = json!(position);
        request["paused"] = json!(!self.playing);
        Some(request)
    }
}

struct Connection {
    session: Session,
    spirc: Arc<Spirc>,
}

pub struct Core {
    pub rt: Runtime,
    pub events: EventSink,
    pub http: reqwest::Client,
    pub tokens: TokenStore,
    pub audio: Arc<AudioQueue>,
    data_dir: PathBuf,
    settings: Mutex<Settings>,
    cache: Cache,
    device_id: String,
    client_id: String,
    conn: Mutex<Option<Connection>>,
    pkce: Mutex<Option<Arc<PkceFlow>>>,
    login_task: Mutex<Option<JoinHandle<()>>>,
    supervisor: Mutex<Option<JoinHandle<()>>>,
    logging_out: AtomicBool,
    /// The last track played to its end; the next Loading keeps its tail.
    track_ended: AtomicBool,
    /// The serial (audio.rs) a Loading gave the track that TrackChanged
    /// then announces; 0 when none is waiting.
    pending_serial: std::sync::atomic::AtomicU32,
    username: Mutex<String>,
    /// URI lists being paged through by the UI (views.rs).
    pub lists: Mutex<std::collections::HashMap<String, Arc<Vec<String>>>>,
    pub pathfinder: Pathfinder,
    /// The DJ session being played, if any.
    dj: Mutex<Option<DjState>>,
    /// Which playlists turned out to be a DJ (their session path), or not.
    dj_urls: Mutex<std::collections::HashMap<String, Option<String>>>,
    /// The DJ segment the DJ screen fetched, kept briefly: the session takes
    /// seconds to answer, and "Включить DJ" usually follows at once.
    pub dj_prefetch: Mutex<Option<(String, std::time::Instant, dj::Segment)>>,
    /// Whether each DJ playlist is personal for this account (false: Spotify
    /// answers with its stock session, and the DJ is not offered).
    dj_status: Mutex<std::collections::HashMap<String, bool>>,
    /// The liked tracks, with when they were read (views.rs, liked_state).
    pub(crate) liked: Mutex<Option<(std::time::Instant, std::collections::HashSet<String>)>>,
    playback: Mutex<PlaybackCell>,
    pub(crate) offline: crate::offline::Offline,
    /// Plays made here (history.rs): Spotify does not record librespot's.
    pub(crate) history: crate::history::History,
}

/// Some phone networks (carriers, VPNs) close a TCP connection that has
/// carried nothing for about 50 seconds. The access point's own keep-alive
/// leaves 60 seconds of silence after its first Ping, so on such a network
/// the connection dropped every minute or two -- and with it the player,
/// for the seconds a reconnect takes. A small request every 20 seconds (the
/// first entry of the user's playlist list: about a hundred bytes back)
/// keeps it from ever looking idle.
async fn keep_alive(session: Session) {
    let uri = format!("hm://playlist/user/{}/rootlist?from=0&length=1", session.username());
    loop {
        tokio::time::sleep(Duration::from_secs(20)).await;
        if session.is_invalid() {
            return;
        }
        match session.mercury().get(uri.clone()) {
            Ok(reply) => {
                if let Err(e) = tokio::time::timeout(Duration::from_secs(10), reply).await.unwrap_or_else(|_| {
                    Err(librespot_core::Error::deadline_exceeded("no answer in 10 s"))
                }) {
                    log::debug!("keep-alive: {e}");
                }
            }
            Err(_) => return,
        }
    }
}

fn read_or_create_device_id(path: &PathBuf) -> String {
    if let Ok(id) = std::fs::read_to_string(path) {
        let id = id.trim().to_owned();
        if !id.is_empty() {
            return id;
        }
    }
    // The same identity across launches: Connect shows one device, not a new
    // one per start, and stored credentials stay tied to it.
    let id = SessionConfig::default().device_id;
    let _ = std::fs::write(path, &id);
    id
}

impl Core {
    pub fn new(data_dir: PathBuf, settings: Settings, events: EventSink) -> Result<Self, String> {
        std::fs::create_dir_all(&data_dir).map_err(|e| format!("{}: {e}", data_dir.display()))?;
        // A phone's network stalls for seconds at a time (and some reset
        // connections to the audio CDN). librespot keeps 5 s downloaded ahead
        // and gives a track up after 8 s without data -- a skipped track. With
        // 20 s ahead, a stall is played through from what is already here;
        // and it is waited out for as long before the track is given up.
        let _ = librespot_audio::AudioFetchParams::set(librespot_audio::AudioFetchParams {
            read_ahead_during_playback: Duration::from_secs(20),
            download_timeout: Duration::from_secs(20),
            ..librespot_audio::AudioFetchParams::default()
        });
        crate::i18n::set_language(&settings.language);
        let offline = crate::offline::Offline::new(&data_dir);
        let history = crate::history::History::new(&data_dir);
        let audio_dir = data_dir.join("audio");
        let tmp_dir = data_dir.join("tmp");
        // librespot streams each track into a temporary file there and
        // deletes it when done -- unless the process was killed first, which
        // on a phone (swiped away, dropped from memory, crashed) is the usual
        // end. Nothing uses the folder yet, so what is left is litter.
        let _ = std::fs::remove_dir_all(&tmp_dir);
        let _ = std::fs::create_dir_all(&tmp_dir);
        let cache = Cache::new(
            Some(data_dir.clone()),
            Some(data_dir.clone()),
            (settings.cache_mb > 0).then_some(audio_dir),
            (settings.cache_mb > 0).then_some(settings.cache_mb * 1024 * 1024),
        )
        .map_err(|e| format!("cache: {e}"))?;
        let rt = tokio::runtime::Builder::new_multi_thread()
            // Four cores at most on these phones, and most of the work is I/O.
            .worker_threads(2)
            .thread_name("spotifycore")
            .thread_stack_size(1024 * 1024)
            .enable_all()
            .build()
            .map_err(|e| format!("tokio runtime: {e}"))?;
        let client_id = SessionConfig::default().client_id;
        let device_id = read_or_create_device_id(&data_dir.join("device_id"));
        let tokens = TokenStore::load(data_dir.join("webapi-token.json"), &client_id);
        let pathfinder_path = data_dir.join("pathfinder.json");
        // reqwest's client has to be built inside the runtime's context.
        settings.apply_proxy_to_environment();
        let http = rt.block_on(async { crate::auth::http_client() });
        Ok(Self {
            rt,
            events,
            http,
            tokens,
            audio: AudioQueue::new(),
            data_dir,
            settings: Mutex::new(settings),
            cache,
            device_id,
            client_id,
            conn: Mutex::new(None),
            pkce: Mutex::new(None),
            login_task: Mutex::new(None),
            supervisor: Mutex::new(None),
            logging_out: AtomicBool::new(false),
            track_ended: AtomicBool::new(false),
            pending_serial: std::sync::atomic::AtomicU32::new(0),
            username: Mutex::new(String::new()),
            lists: Mutex::new(std::collections::HashMap::new()),
            pathfinder: Pathfinder::load(pathfinder_path),
            dj: Mutex::new(None),
            dj_urls: Mutex::new(std::collections::HashMap::new()),
            dj_prefetch: Mutex::new(None),
            dj_status: Mutex::new(std::collections::HashMap::new()),
            liked: Mutex::new(None),
            playback: Mutex::new(PlaybackCell::default()),
            offline,
            history,
        })
    }

    pub fn language(&self) -> String {
        self.settings.lock().language.clone()
    }

    pub fn time_zone(&self) -> String {
        self.settings.lock().time_zone.clone()
    }

    pub fn username(&self) -> String {
        self.username.lock().clone()
    }

    pub fn session(&self) -> Option<Session> {
        self.conn.lock().as_ref().map(|c| c.session.clone())
    }

    pub(crate) fn settings_snapshot(&self) -> Settings {
        self.settings.lock().clone()
    }

    pub(crate) fn audio_cache(&self) -> &Cache {
        &self.cache
    }

    pub(crate) fn spirc(&self) -> Option<Arc<Spirc>> {
        self.conn.lock().as_ref().map(|c| c.spirc.clone())
    }

    pub fn update_settings(&self, settings: Settings) {
        crate::i18n::set_language(&settings.language);
        *self.settings.lock() = settings;
    }

    pub fn has_stored_credentials(&self) -> bool {
        self.cache.credentials().is_some()
    }

    fn session_config(&self) -> SessionConfig {
        SessionConfig {
            device_id: self.device_id.clone(),
            tmp_dir: self.data_dir.join("tmp"),
            proxy: self.settings.lock().proxy_url(),
            ..SessionConfig::default()
        }
    }

    fn player_config(&self) -> PlayerConfig {
        let s = self.settings.lock();
        PlayerConfig {
            bitrate: match s.bitrate {
                96 => Bitrate::Bitrate96,
                320 => Bitrate::Bitrate320,
                _ => Bitrate::Bitrate160,
            },
            gapless: s.gapless,
            normalisation: s.normalisation,
            position_update_interval: Some(Duration::from_millis(1000)),
            ..PlayerConfig::default()
        }
    }

    fn connect_config(&self) -> ConnectConfig {
        let s = self.settings.lock();
        ConnectConfig {
            name: s.device_name.clone(),
            device_type: DeviceType::Smartphone,
            // Full: the phone's own volume is the one people reach for; a
            // quieter Connect volume from last time would only confuse it.
            initial_volume: u16::MAX,
            emit_set_queue_events: true,
            ..ConnectConfig::default()
        }
    }

    // ---- signing in ------------------------------------------------------

    fn cancel_login_task(&self) {
        if let Some(task) = self.login_task.lock().take() {
            task.abort();
        }
    }

    pub fn login_stored(&'static self) -> bool {
        match self.cache.credentials() {
            Some(creds) => {
                info!("signing in with stored credentials");
                self.start_session(creds);
                true
            }
            None => false,
        }
    }

    /// Starts an authorization-code flow and returns the URL the browser
    /// should open.
    pub fn oauth_begin(&self) -> String {
        self.cancel_login_task();
        let flow = Arc::new(PkceFlow::new(&self.client_id));
        let url = flow.url.clone();
        *self.pkce.lock() = Some(flow);
        info!("oauth: authorization URL issued");
        url
    }

    pub fn is_oauth_redirect(url: &str) -> bool {
        PkceFlow::is_redirect(url)
    }

    /// Takes the redirect the browser was sent to and finishes signing in.
    pub fn oauth_finish(&'static self, redirect: String) {
        let Some(flow) = self.pkce.lock().take() else {
            warn!("oauth: a redirect arrived with no flow in progress");
            self.events
                .emit("auth", 0, &json!({"state": "error", "message": "no sign-in in progress"}));
            return;
        };
        self.events.emit("auth", 0, &json!({"state": "exchanging"}));
        let task = self.rt.spawn(async move {
            match flow.finish(&self.http, &redirect).await {
                Ok(token) => self.signed_in(token),
                Err(e) => {
                    error!("oauth: {e}");
                    self.events.emit("auth", 0, &json!({"state": "error", "message": e}));
                }
            }
        });
        *self.login_task.lock() = Some(task);
    }

    pub fn device_auth_begin(&'static self) {
        self.cancel_login_task();
        self.events.emit("auth", 0, &json!({"state": "requesting_code"}));
        let task = self.rt.spawn(async move {
            let result = crate::auth::device_flow(&self.client_id, |code, uri, complete| {
                self.events.emit(
                    "auth",
                    0,
                    &json!({"state": "device_code", "code": code, "uri": uri, "complete_uri": complete}),
                );
            })
            .await;
            match result {
                Ok(token) => self.signed_in(token),
                Err(e) => {
                    error!("device auth: {e}");
                    self.events.emit("auth", 0, &json!({"state": "error", "message": e}));
                }
            }
        });
        *self.login_task.lock() = Some(task);
    }

    pub fn login_cancel(&self) {
        self.cancel_login_task();
        *self.pkce.lock() = None;
        self.events.emit("auth", 0, &json!({"state": "cancelled"}));
    }

    fn signed_in(&'static self, token: StoredToken) {
        info!("oauth: access token obtained, connecting");
        let creds = Credentials::with_access_token(token.access_token.clone());
        self.tokens.set(token);
        self.events.emit("auth", 0, &json!({"state": "authorized"}));
        self.start_session(creds);
    }

    pub fn logout(&'static self) {
        info!("signing out");
        self.logging_out.store(true, Ordering::Release);
        self.cancel_login_task();
        if let Some(conn) = self.conn.lock().take() {
            let _ = conn.spirc.shutdown();
            conn.session.shutdown();
        }
        if let Some(task) = self.supervisor.lock().take() {
            // Give Spirc a moment to tell the servers this device is gone.
            self.rt.spawn(async move {
                tokio::time::sleep(Duration::from_secs(2)).await;
                task.abort();
            });
        }
        let creds = self.data_dir.join("credentials.json");
        let _ = std::fs::remove_file(creds);
        self.tokens.clear();
        self.audio.flush();
        *self.playback.lock() = PlaybackCell::default();
        self.username.lock().clear();
        self.events.emit("session", 0, &json!({"state": "logged_out"}));
    }

    // ---- the session -------------------------------------------------------

    fn start_session(&'static self, creds: Credentials) {
        self.logging_out.store(false, Ordering::Release);
        if let Some(old) = self.supervisor.lock().take() {
            old.abort();
        }
        if let Some(conn) = self.conn.lock().take() {
            let _ = conn.spirc.shutdown();
            conn.session.shutdown();
        }
        let task = self.rt.spawn(async move { self.supervise(creds).await });
        *self.supervisor.lock() = Some(task);
    }

    async fn supervise(&'static self, mut creds: Credentials) {
        let mut failures: u32 = 0;
        loop {
            self.events.emit("session", 0, &json!({"state": "connecting"}));
            match self.run_once(creds.clone()).await {
                Ok(()) => {
                    failures = 0;
                    if self.logging_out.load(Ordering::Acquire) {
                        return;
                    }
                    warn!("session ended, reconnecting");
                    self.events.emit("session", 0, &json!({"state": "reconnecting"}));
                }
                Err(e) => {
                    if self.logging_out.load(Ordering::Acquire) {
                        return;
                    }
                    error!("session failed: {e}");
                    if e.kind == ErrorKind::PermissionDenied {
                        // The access point turned the credentials down;
                        // retrying the same ones will not help.
                        let _ = std::fs::remove_file(self.data_dir.join("credentials.json"));
                        self.events.emit(
                            "session",
                            0,
                            &json!({"state": "auth_failed", "message": e.to_string()}),
                        );
                        return;
                    }
                    failures += 1;
                    self.events.emit(
                        "session",
                        0,
                        &json!({"state": "offline", "message": e.to_string(), "retry": failures}),
                    );
                }
            }
            // The first connect turns an access token into reusable
            // credentials, which is what every reconnect uses.
            if let Some(stored) = self.cache.credentials() {
                creds = stored;
            }
            // A dropped connection is picked up again at once: the music is
            // silent until it is.
            let wait_ms = match failures {
                0 => 200,
                1 => 3_000,
                2 => 8_000,
                3 => 15_000,
                _ => 30_000,
            };
            tokio::time::sleep(Duration::from_millis(wait_ms)).await;
        }
    }

    async fn run_once(&'static self, creds: Credentials) -> Result<(), Error> {
        let session = Session::new(self.session_config(), Some(self.cache.clone()));
        let mixer: Arc<dyn Mixer> = Arc::new(crate::audio::OutputMixer::open(MixerConfig::default())?);
        let queue = self.audio.clone();
        let player = Player::new(
            self.player_config(),
            session.clone(),
            mixer.get_soft_volume(),
            move || Box::new(UwpSink::new(queue)),
        );
        let forwarder = self
            .rt
            .spawn(self.forward_player_events(player.get_player_event_channel()));

        let result = Spirc::new(self.connect_config(), session.clone(), creds, player, mixer).await;
        let (spirc, task) = match result {
            Ok(ok) => ok,
            Err(e) => {
                forwarder.abort();
                session.shutdown();
                return Err(e);
            }
        };
        let spirc = Arc::new(spirc);
        *self.conn.lock() = Some(Connection {
            session: session.clone(),
            spirc: spirc.clone(),
        });
        let username = session.username();
        *self.username.lock() = username.clone();
        info!("connected as {username}, country {}", session.country());
        self.events.emit(
            "session",
            0,
            &json!({
                "state": "connected",
                "username": username,
                "country": session.country(),
                "has_webapi_token": self.tokens.has_refresh_token(),
            }),
        );
        // librespot 0.8 ends the whole process for a Free account; the copy
        // in third_party only logs it (tools/prepare-third-party.sh), so the
        // shell is told instead why nothing will play. The account's type
        // comes in its own packet, a moment after the connection.
        let account = session.clone();
        self.rt.spawn(async move {
            for _ in 0..20 {
                if let Some(product) = account.get_user_attribute("type") {
                    if product != "premium" {
                        warn!("the account is {product:?}: playback needs Premium");
                        self.events.emit("session", 0, &json!({"state": "not_premium", "product": product}));
                    }
                    return;
                }
                tokio::time::sleep(Duration::from_millis(500)).await;
            }
        });

        // The connection dropped while something was loaded (on a phone
        // this happens: the access point closes the socket): carry on
        // where it was, as the official apps do, rather than stopping.
        let resume = self.playback.lock().resume.take().filter(|_| !self.offline.active());
        if let Some(request) = resume {
            info!("resuming {} at {} ms", request["uri"], request["position_ms"]);
            if let Err(e) = self.load(&request) {
                warn!("could not resume playback: {e}");
            }
        }

        let keep_alive = self.rt.spawn(keep_alive(session.clone()));

        task.await;

        keep_alive.abort();
        // Remembered for the next session, unless this is a logout.
        if !self.logging_out.load(Ordering::Acquire) {
            let mut p = self.playback.lock();
            p.resume = p.state.resume();
        }

        forwarder.abort();
        let mut conn = self.conn.lock();
        if conn.as_ref().map(|c| Arc::ptr_eq(&c.spirc, &spirc)).unwrap_or(false) {
            *conn = None;
        }
        drop(conn);
        if !session.is_invalid() {
            session.shutdown();
        }
        self.events.emit("state", 0, &json!({"state": "stopped"}));
        Ok(())
    }

    fn forward_player_events(
        &'static self,
        mut rx: PlayerEventChannel,
    ) -> impl std::future::Future<Output = ()> + Send + 'static {
        async move {
            while let Some(event) = rx.recv().await {
                self.on_player_event(event);
            }
        }
    }

    fn on_player_event(&'static self, event: PlayerEvent) {
        // librespot reports where the decoder is; what is heard is behind it
        // by what waits in the queue.
        let heard = |position_ms: u32| position_ms.saturating_sub(self.audio.queued_ms());
        let state = |state: &str, uri: &SpotifyUri, position_ms: u32| {
            json!({"state": state, "uri": uri.to_uri(), "position_ms": heard(position_ms)})
        };
        match event {
            PlayerEvent::TrackChanged { audio_item } => {
                let item = &*audio_item;
                // Played into from the end of the last track (gapless): the
                // last one's tail is still queued and plays out. Otherwise the
                // user moved on, and what is queued is not to be heard.
                let continues = self.track_ended.load(Ordering::Acquire);
                // Where its audio begins in the stream: marked by the Loading
                // that preceded it, or here (a preloaded track: the user's
                // next, or gapless after the last one's tail).
                let serial = match self.pending_serial.swap(0, Ordering::AcqRel) {
                    0 => self.audio.begin_track(!continues, 0),
                    s => s,
                };
                {
                    let mut p = self.playback.lock();
                    p.state.uri = item.uri.clone();
                    p.state.duration_ms = item.duration_ms;
                    p.state.position_ms = 0;
                    p.state.at = Some(std::time::Instant::now());
                }
                self.dj_track_started(&item.uri);
                self.offline_note(item);
                let cover = item
                    .covers
                    .iter()
                    .max_by_key(|c| c.width)
                    .map(|c| c.url.clone());
                let small = item
                    .covers
                    .iter()
                    .filter(|c| c.width >= 200)
                    .min_by_key(|c| c.width)
                    .or_else(|| item.covers.first())
                    .map(|c| c.url.clone());
                let (artists, album, kind) = match &item.unique_fields {
                    UniqueFields::Track { artists, album, .. } => (
                        artists.iter().map(|a| a.name.clone()).collect::<Vec<_>>().join(", "),
                        album.clone(),
                        "track",
                    ),
                    UniqueFields::Episode { show_name, .. } => {
                        (show_name.clone(), String::new(), "episode")
                    }
                    UniqueFields::Local { artists, album, .. } => (
                        artists.clone().unwrap_or_default(),
                        album.clone().unwrap_or_default(),
                        "local",
                    ),
                };
                let artist_uri = match &item.unique_fields {
                    UniqueFields::Track { artists, .. } => {
                        artists.first().map(|a| a.id.to_uri())
                    }
                    _ => None,
                };
                let context = self
                    .playback
                    .lock()
                    .state
                    .request
                    .as_ref()
                    .and_then(|r| r["context"].as_str().map(str::to_owned))
                    .unwrap_or_default();
                self.history.begin(crate::history::Play {
                    uri: item.uri.clone(),
                    title: item.name.clone(),
                    artist: artists.clone(),
                    album: album.clone(),
                    cover: small.clone().unwrap_or_default(),
                    duration_ms: item.duration_ms,
                    context,
                    played_at: 0,
                });
                self.events.emit(
                    "track",
                    0,
                    &json!({
                        "uri": item.uri,
                        "kind": kind,
                        "title": item.name,
                        "artist": artists,
                        "artist_uri": artist_uri,
                        "album": album,
                        "cover": cover,
                        "cover_small": small,
                        "duration_ms": item.duration_ms,
                        "explicit": item.is_explicit,
                        "continues": continues,
                        "serial": serial,
                    }),
                );
            }
            PlayerEvent::Playing {
                track_id,
                position_ms,
                ..
            } => {
                self.offline.stop();
                self.history.tick(true);
                // The next track came from the preload: no Loading to keep a tail for.
                self.track_ended.store(false, Ordering::Release);
                self.note_position(heard(position_ms), Some(true));
                self.events.emit("state", 0, &state("playing", &track_id, position_ms))
            }
            PlayerEvent::Paused {
                track_id,
                position_ms,
                ..
            } => {
                self.history.tick(false);
                self.note_position(heard(position_ms), Some(false));
                self.events.emit("state", 0, &state("paused", &track_id, position_ms))
            }
            PlayerEvent::Loading {
                track_id,
                position_ms,
                ..
            } => {
                // A track that just ended still has its last second queued:
                // it plays out. Anything else loading replaces what is heard.
                let continues = self.track_ended.load(Ordering::Acquire);
                let serial = self.audio.begin_track(!continues, position_ms);
                self.pending_serial.store(serial, Ordering::Release);
                let mut v = state("loading", &track_id, position_ms);
                v["continues"] = json!(continues);
                self.events.emit("state", 0, &v)
            }
            PlayerEvent::Stopped { track_id, .. } => {
                self.history.tick(false);
                self.track_ended.store(false, Ordering::Release);
                self.audio.flush();
                self.events.emit("state", 0, &state("stopped", &track_id, 0))
            }
            PlayerEvent::Seeked {
                track_id,
                position_ms,
                ..
            } => {
                // The old position must not be heard after the new one.
                self.audio.reposition(position_ms);
                self.note_position(position_ms, None);
                self.events.emit(
                    "position",
                    0,
                    &json!({"uri": track_id.to_uri(), "position_ms": position_ms, "seeked": true}),
                )
            }
            PlayerEvent::PositionCorrection {
                track_id,
                position_ms,
                ..
            }
            | PlayerEvent::PositionChanged {
                track_id,
                position_ms,
                ..
            } => {
                // Every second while playing (position_update_interval).
                let playing = self.playback.lock().state.playing;
                self.history.tick(playing);
                self.note_position(heard(position_ms), None);
                self.events.emit(
                    "position",
                    0,
                    &json!({"uri": track_id.to_uri(), "position_ms": heard(position_ms)}),
                )
            }
            PlayerEvent::EndOfTrack { track_id, .. } => {
                self.history.tick(false);
                self.track_ended.store(true, Ordering::Release);
                let uri = track_id.to_uri();
                let line = self.dj.lock().as_ref().and_then(|d| d.outro.get(&uri).cloned());
                if let Some(line) = line {
                    self.events.emit("narration", 0, &json!({"text": line.text, "lang": line.lang, "when": "outro"}));
                }
            }
            PlayerEvent::Unavailable { track_id, .. } => self.events.emit(
                "unavailable",
                0,
                &json!({"uri": track_id.to_uri()}),
            ),
            PlayerEvent::VolumeChanged { volume } => {
                self.events.emit("volume", 0, &json!({"volume": volume}))
            }
            PlayerEvent::ShuffleChanged { shuffle } => {
                self.events.emit("modes", 0, &json!({"shuffle": shuffle}))
            }
            PlayerEvent::RepeatChanged { context, track } => self.events.emit(
                "modes",
                0,
                &json!({"repeat_context": context, "repeat_track": track}),
            ),
            PlayerEvent::SessionClientChanged {
                client_name,
                client_brand_name,
                client_model_name,
                ..
            } => self.events.emit(
                "controller",
                0,
                &json!({"name": client_name, "brand": client_brand_name, "model": client_model_name}),
            ),
            PlayerEvent::SetQueue {
                context_uri,
                current_track,
                next_tracks,
                ..
            } => {
                let row = |t: &librespot_playback::player::QueueTrack| {
                    json!({"uri": t.uri, "provider": t.provider})
                };
                self.events.emit(
                    "queue",
                    0,
                    &json!({
                        "context": context_uri,
                        "current": current_track.as_ref().map(row),
                        "next": next_tracks.iter().take(50).map(row).collect::<Vec<_>>(),
                    }),
                );
            }
            _ => {}
        }
    }

    // ---- playback commands -------------------------------------------------

    /// `{"context": "spotify:playlist:..." | null, "uris": [...] | null,
    ///   "uri": "spotify:track:...", "index": 3, "shuffle": false}`
    fn note_position(&self, position_ms: u32, playing: Option<bool>) {
        let mut p = self.playback.lock();
        p.state.position_ms = position_ms;
        p.state.at = Some(std::time::Instant::now());
        if let Some(playing) = playing {
            p.state.playing = playing;
        }
    }

    /// LocalState: credentials, caches, the log.
    pub fn data_dir(&self) -> &std::path::Path {
        &self.data_dir
    }

    pub fn dj_known(&self, uri: &str) -> Option<bool> {
        self.dj_status.lock().get(uri).copied()
    }

    pub fn set_dj_known(&self, uri: &str, available: bool) {
        self.dj_status.lock().insert(uri.to_owned(), available);
    }

    pub fn remember_dj(&self, url: &str, context: &str, seg: &dj::Segment) {
        self.dj_urls.lock().insert(context.to_owned(), Some(url.to_owned()));
        *self.dj_prefetch.lock() = Some((url.to_owned(), std::time::Instant::now(), seg.clone()));
    }

    pub fn play(&'static self, request: &Value) -> Result<(), String> {
        if request["context"] == crate::offline::CONTEXT {
            return self.offline_play(request);
        }
        self.spirc().ok_or("not connected")?;
        self.offline.stop();
        // Whatever is queued belongs to the track being replaced: without
        // this, a paused track's last second plays before the new one.
        self.audio.flush();
        self.track_ended.store(false, Ordering::Release);
        if let Some(context) = request["context"].as_str().filter(|c| c.starts_with("spotify:playlist:")) {
            if self.dj_known(context) == Some(false) {
                self.events.emit("unavailable", 0, &json!({"uri": context, "message": "dj"}));
                return Ok(());
            }
            let known = self.dj_urls.lock().get(context).cloned();
            match known {
                Some(None) => {}
                Some(Some(url)) => {
                    self.start_dj(context.to_owned(), url, request["uri"].as_str().map(str::to_owned));
                    return Ok(());
                }
                None => {
                    // Not known yet whether this playlist is a DJ: ask, then play.
                    let context = context.to_owned();
                    let request = request.clone();
                    self.rt.spawn(async move {
                        let url = match self.session() {
                            Some(s) => dj::lexicon_url(&s, &context).await,
                            None => None,
                        };
                        self.dj_urls.lock().insert(context.clone(), url.clone());
                        match url {
                            Some(url) => self.start_dj(context, url, request["uri"].as_str().map(str::to_owned)),
                            None => {
                                if let Err(e) = self.load(&request) {
                                    error!("play: {e}");
                                }
                            }
                        }
                    });
                    return Ok(());
                }
            }
        }
        self.load(request)
    }

    /// Resolves a DJ session and plays it as a list of tracks.
    fn start_dj(&'static self, context: String, url: String, from: Option<String>) {
        // Said at once: the session takes a moment to answer.
        self.events.emit("dj", 0, &json!({"state": "starting", "context": context}));
        self.rt.spawn(async move {
            let Some(session) = self.session() else { return };
            let mut state = DjState { context: context.clone(), base: url.clone(), ..DjState::default() };
            let prefetched = self
                .dj_prefetch
                .lock()
                .take()
                .filter(|(u, at, _)| *u == url && at.elapsed() < Duration::from_secs(120))
                .map(|(_, _, seg)| seg);
            let seg = match prefetched {
                Some(seg) => Ok(seg),
                None => dj::fetch(&session, &url).await,
            };
            match seg {
                Ok(seg) if seg.generic || seg.uris.is_empty() => {
                    self.set_dj_known(&context, false);
                    self.events.emit("unavailable", 0, &json!({"uri": context, "message": "dj"}));
                    return;
                }
                Ok(seg) => {
                    state.absorb(seg);
                }
                Err(e) => {
                    error!("dj: {:?}", e.to_json());
                    self.events.emit("unavailable", 0, &json!({"uri": context, "message": "dj"}));
                    return;
                }
            }
            // Not the next segment as well: the session holds that request
            // open for several seconds. It is fetched in the background once
            // the queue runs low (dj_track_started).
            let index = from
                .as_ref()
                .and_then(|u| state.uris.iter().position(|x| x == u))
                .unwrap_or(0);
            let request = json!({"uris": state.uris, "index": index});
            let generic = state.generic;
            info!("dj: playing {} tracks{}", state.uris.len(), if generic { ", stock session" } else { "" });
            *self.dj.lock() = Some(state);
            if let Err(e) = self.load_tracks(&request) {
                error!("dj: {e}");
            }
            self.events.emit("dj", 0, &json!({"state": "playing", "context": context, "generic": generic}));
        });
    }

    fn dj_track_started(&'static self, uri: &str) {
        let (line, top_up) = {
            let mut guard = self.dj.lock();
            let Some(dj) = guard.as_mut() else { return };
            if !dj.uris.iter().any(|u| u == uri) {
                // Something else is playing now; the DJ session is over.
                *guard = None;
                return;
            }
            let top_up = if dj.running_low(uri) && !dj.fetching {
                dj.fetching = true;
                Some((dj.next.clone().unwrap_or_else(|| dj.base.clone()), dj.base.clone()))
            } else {
                None
            };
            (dj.intro.get(uri).cloned(), top_up)
        };
        if let Some(line) = line {
            self.events.emit("narration", 0, &json!({"text": line.text, "lang": line.lang, "when": "intro"}));
        }
        if let Some((next, base)) = top_up {
            self.rt.spawn(async move {
                let Some(session) = self.session() else { return };
                let mut fresh = Vec::new();
                // The next segment; if it repeats what is queued, the session
                // itself, which moves on as tracks are played.
                for path in [next, base] {
                    let seg = dj::fetch(&session, &path).await;
                    let mut guard = self.dj.lock();
                    let Some(dj) = guard.as_mut() else { return };
                    if let Ok(seg) = seg {
                        fresh = dj.absorb(seg);
                    }
                    if !fresh.is_empty() {
                        break;
                    }
                }
                if let Some(dj) = self.dj.lock().as_mut() {
                    dj.fetching = false;
                }
                for uri in fresh {
                    if let Err(e) = self.add_to_queue(&uri) {
                        warn!("dj: could not queue {uri}: {e}");
                    }
                }
            });
        }
    }

    fn load_tracks(&self, request: &Value) -> Result<(), String> {
        self.load(request)
    }

    /// Hands a play request to Spirc.
    fn load(&self, request: &Value) -> Result<(), String> {
        let spirc = self.spirc().ok_or("not connected")?;
        if request["context"].is_string() {
            // A context of its own ends any DJ session.
            *self.dj.lock() = None;
        }
        let index = request["index"].as_u64().map(|i| i as u32);
        let uri = request["uri"].as_str().map(str::to_owned);
        let context = request["context"].as_str().map(str::to_owned);
        let shuffle = request["shuffle"].as_bool().unwrap_or(false);
        let playing_track = match (&context, &uri, index) {
            // An artist context is its top tracks, whose order the view only
            // approximates: find the track by URI.
            (Some(c), Some(u), _) if c.starts_with("spotify:artist:") => {
                Some(PlayingTrack::Uri(u.clone()))
            }
            (_, _, Some(i)) => Some(PlayingTrack::Index(i)),
            (_, Some(u), None) => Some(PlayingTrack::Uri(u.clone())),
            _ => None,
        };
        self.playback.lock().state.request = Some(request.clone());
        let options = LoadRequestOptions {
            start_playing: !request["paused"].as_bool().unwrap_or(false),
            seek_to: request["position_ms"].as_u64().unwrap_or(0) as u32,
            context_options: shuffle.then(|| {
                LoadContextOptions::Options(Options {
                    shuffle: true,
                    ..Options::default()
                })
            }),
            playing_track,
        };
        let load = match (context, request["uris"].as_array()) {
            (Some(context), _) => LoadRequest::from_context_uri(context, options),
            (None, Some(uris)) => LoadRequest::from_tracks(
                uris.iter()
                    .filter_map(|u| u.as_str().map(str::to_owned))
                    .collect(),
                options,
            ),
            (None, None) => match uri {
                Some(u) => LoadRequest::from_tracks(vec![u], options),
                None => return Err("nothing to play".into()),
            },
        };
        // Loading is ignored unless this device is the active one; activating
        // an already active device is a no-op.
        spirc.activate().map_err(|e| e.to_string())?;
        spirc.load(load).map_err(|e| e.to_string())
    }

    pub fn command(&self, cmd: &str, arg: i64) -> Result<(), String> {
        if self.offline.command(cmd, arg) {
            return Ok(());
        }
        let spirc = self.spirc().ok_or("not connected")?;
        let r = match cmd {
            "play" => spirc.play(),
            "pause" => spirc.pause(),
            "toggle" => spirc.play_pause(),
            "next" => spirc.next(),
            "prev" => spirc.prev(),
            "seek" => spirc.set_position_ms(arg.max(0) as u32),
            "volume" => spirc.set_volume(arg.clamp(0, u16::MAX as i64) as u16),
            "shuffle" => spirc.shuffle(arg != 0),
            "repeat" => spirc.repeat(arg != 0),
            "repeat_track" => spirc.repeat_track(arg != 0),
            "activate" => spirc.activate(),
            "disconnect" => spirc.disconnect(true),
            "clear_queue" => spirc.clear_queue(),
            _ => return Err(format!("unknown command {cmd}")),
        };
        r.map_err(|e| e.to_string())
    }

    pub fn add_to_queue(&self, uri: &str) -> Result<(), String> {
        let spirc = self.spirc().ok_or("not connected")?;
        let uri = SpotifyUri::from_uri(uri).map_err(|e| e.to_string())?;
        spirc.add_to_queue(uri).map_err(|e| e.to_string())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn playback_resumes_at_the_track_and_position() {
        let p = Playback {
            request: Some(json!({"context": "spotify:playlist:x", "index": 3, "shuffle": false})),
            uri: "spotify:track:a".into(),
            position_ms: 5000,
            at: None,
            playing: false,
            duration_ms: 200_000,
        };
        let r = p.resume().unwrap();
        assert_eq!(r["uri"], "spotify:track:a");
        assert_eq!(r["position_ms"], 5000);
        assert_eq!(r["paused"], true);
        assert!(r.get("index").is_none());
        assert_eq!(r["context"], "spotify:playlist:x");
        assert!(Playback::default().resume().is_none());
        let past = Playback { position_ms: 858_095, duration_ms: 236_786, ..p };
        assert_eq!(past.resume().unwrap()["position_ms"], 0);
    }
}
