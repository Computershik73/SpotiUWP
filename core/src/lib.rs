//! spotifycore: librespot for the Windows Phone 8.1 Spotify client.
//!
//! Everything the C++/WinRT shell needs goes through the plain C functions
//! below (declared in include/spotifycore.h). Strings cross as NUL-terminated
//! UTF-8. Anything that talks to the network returns at once and answers
//! later through the event callback given to `sc_init`, on a thread of the
//! core's own -- never the caller's.

mod audio;
mod auth;
mod dj;
mod graphql;
mod history;
mod i18n;
mod events;
mod logging;
mod offline;
pub mod pb;
mod state;
pub mod views;

use std::ffi::{CStr, CString, c_char, c_void};
use std::path::PathBuf;
use std::sync::OnceLock;
use std::time::Duration;

use log::{error, info};
use serde_json::{Value, json};

use crate::events::{EventFn, EventSink};
use crate::state::{Core, Settings};

static CORE: OnceLock<Core> = OnceLock::new();

fn core() -> Option<&'static Core> {
    CORE.get()
}

unsafe fn str_arg<'a>(p: *const c_char) -> &'a str {
    if p.is_null() {
        return "";
    }
    unsafe { CStr::from_ptr(p) }.to_str().unwrap_or("")
}

fn to_c(s: String) -> *mut c_char {
    CString::new(s.replace('\0', ""))
        .map(CString::into_raw)
        .unwrap_or(std::ptr::null_mut())
}

/// Starts the core. `data_dir` is where credentials, the audio cache and the
/// log go (the app's LocalState); `settings_json` is a JSON object with the
/// fields of `Settings`, any of which may be left out.
///
/// Returns 0 on success, 1 if already started, negative on failure.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_init(
    data_dir: *const c_char,
    settings_json: *const c_char,
    on_event: Option<EventFn>,
    user: *mut c_void,
) -> i32 {
    if CORE.get().is_some() {
        return 1;
    }
    let dir = PathBuf::from(unsafe { str_arg(data_dir) });
    let settings: Settings = serde_json::from_str(unsafe { str_arg(settings_json) }).unwrap_or_default();
    let _ = std::fs::create_dir_all(&dir);
    logging::init(dir.join("spotifycore.log"), settings.verbose_log);
    info!(
        "spotifycore {} starting, librespot {}",
        env!("CARGO_PKG_VERSION"),
        librespot_core::version::SEMVER
    );
    let sink = EventSink::new(on_event, user);
    match Core::new(dir, settings, sink) {
        Ok(core) => {
            let _ = CORE.set(core);
            0
        }
        Err(e) => {
            error!("init failed: {e}");
            logging::flush();
            -1
        }
    }
}

/// Replaces the settings. Bitrate, normalisation and the device name take
/// effect on the next (re)connect.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_update_settings(settings_json: *const c_char) {
    if let Some(core) = core() {
        if let Ok(s) = serde_json::from_str::<Settings>(unsafe { str_arg(settings_json) }) {
            core.update_settings(s);
        }
    }
}

/// Frees a string returned by this library.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_free(s: *mut c_char) {
    if !s.is_null() {
        drop(unsafe { CString::from_raw(s) });
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn sc_flush_log() {
    logging::flush();
}

// ---- signing in ------------------------------------------------------------

/// 1 if librespot has reusable credentials from an earlier sign-in.
#[unsafe(no_mangle)]
pub extern "C" fn sc_has_stored_credentials() -> i32 {
    core().map(|c| c.has_stored_credentials() as i32).unwrap_or(0)
}

/// Connects with the stored credentials. Returns 0 if there were none.
#[unsafe(no_mangle)]
pub extern "C" fn sc_login_stored() -> i32 {
    core().map(|c| c.login_stored() as i32).unwrap_or(0)
}

/// Begins an authorization-code (PKCE) sign-in and returns the URL to open
/// in the browser. Free it with `sc_free`.
#[unsafe(no_mangle)]
pub extern "C" fn sc_oauth_begin() -> *mut c_char {
    match core() {
        Some(c) => to_c(c.oauth_begin()),
        None => std::ptr::null_mut(),
    }
}

/// 1 if `url` is the redirect that ends the sign-in -- the browser should
/// not load it, but hand it to `sc_oauth_finish`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_oauth_is_redirect(url: *const c_char) -> i32 {
    Core::is_oauth_redirect(unsafe { str_arg(url) }) as i32
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_oauth_finish(redirect_url: *const c_char) {
    if let Some(c) = core() {
        c.oauth_finish(unsafe { str_arg(redirect_url) }.to_owned());
    }
}

/// Begins a device-code sign-in: an "auth" event with state "device_code"
/// carries the code to show.
#[unsafe(no_mangle)]
pub extern "C" fn sc_device_auth_begin() {
    if let Some(c) = core() {
        c.device_auth_begin();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn sc_login_cancel() {
    if let Some(c) = core() {
        c.login_cancel();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn sc_logout() {
    if let Some(c) = core() {
        c.logout();
    }
}

// ---- playback ---------------------------------------------------------------

/// Plays something; see `Core::play` for the JSON. Returns 0 on success.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_play(request_json: *const c_char) -> i32 {
    let Some(c) = core() else { return -1 };
    let Ok(req) = serde_json::from_str::<Value>(unsafe { str_arg(request_json) }) else {
        return -2;
    };
    match c.play(&req) {
        Ok(()) => 0,
        Err(e) => {
            error!("play: {e}");
            -3
        }
    }
}

/// play, pause, toggle, next, prev, seek (arg = ms), volume (arg = 0..65535),
/// shuffle / repeat / repeat_track (arg = 0 or 1), activate, disconnect,
/// clear_queue. Returns 0 on success.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_command(cmd: *const c_char, arg: i64) -> i32 {
    let Some(c) = core() else { return -1 };
    match c.command(unsafe { str_arg(cmd) }, arg) {
        Ok(()) => 0,
        Err(e) => {
            log::warn!("command: {e}");
            -3
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_add_to_queue(uri: *const c_char) -> i32 {
    let Some(c) = core() else { return -1 };
    match c.add_to_queue(unsafe { str_arg(uri) }) {
        Ok(()) => 0,
        Err(e) => {
            log::warn!("queue: {e}");
            -3
        }
    }
}

// ---- audio ------------------------------------------------------------------

/// The PCM format of `sc_audio_read`: 44100 Hz, 2 channels, 16-bit signed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_audio_format(sample_rate: *mut u32, channels: *mut u32, bits: *mut u32) {
    unsafe {
        if !sample_rate.is_null() {
            *sample_rate = audio::SAMPLE_RATE;
        }
        if !channels.is_null() {
            *channels = audio::CHANNELS;
        }
        if !bits.is_null() {
            *bits = 16;
        }
    }
}

/// Reads up to `samples` interleaved 16-bit samples into `dst`, waiting at
/// most `timeout_ms` for the first. Returns the number read; the caller pads
/// with silence.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_audio_read(dst: *mut i16, samples: u32, timeout_ms: u32) -> u32 {
    let Some(c) = core() else { return 0 };
    if dst.is_null() || samples == 0 {
        return 0;
    }
    let out = unsafe { std::slice::from_raw_parts_mut(dst, samples as usize) };
    c.audio
        .read(out, Duration::from_millis(timeout_ms as u64)) as u32
}

/// 1 while librespot is producing audio (between its sink's start and stop).
#[unsafe(no_mangle)]
pub extern "C" fn sc_audio_active() -> i32 {
    core().map(|c| c.audio.is_active() as i32).unwrap_or(0)
}

/// Samples waiting in the queue.
#[unsafe(no_mangle)]
pub extern "C" fn sc_audio_queued() -> u32 {
    core().map(|c| c.audio.queued() as u32).unwrap_or(0)
}

/// Where the next sample to be read belongs: the track's serial (as in the
/// "track" event) into `serial`, the position in it in ms as the result.
/// The shell pairs this with its own clock to know what is being heard.
///
/// # Safety
/// `serial` must be null or point to a writable u32.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_audio_position(serial: *mut u32) -> u32 {
    let (s, ms) = core().map(|c| c.audio.read_position()).unwrap_or((0, 0));
    if !serial.is_null() {
        unsafe { *serial = s };
    }
    ms
}

/// The shell has paused its output ahead of librespot (1) or resumed it (0):
/// see AudioQueue::set_hold.
#[unsafe(no_mangle)]
pub extern "C" fn sc_audio_hold(hold: i32) {
    if let Some(c) = core() {
        c.audio.set_hold(hold != 0);
    }
}

// ---- data -------------------------------------------------------------------

/// Builds a screen (see views.rs). The answer arrives as a "view" event with
/// the same `request_id`; on failure the payload has an "error" field.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_view(request_id: u32, kind: *const c_char, arg: *const c_char) {
    let Some(c) = core() else { return };
    let kind = unsafe { str_arg(kind) }.to_owned();
    let arg = unsafe { str_arg(arg) }.to_owned();
    c.rt.spawn(async move {
        let payload = match c.view(&kind, &arg).await {
            Ok(v) => v,
            Err(e) => {
                log::warn!("view {kind} failed: {:?}", e.to_json());
                e.to_json()
            }
        };
        c.events.emit("view", request_id, &payload);
    });
}

/// Saves to (or removes from) the user's library: `set` is "collection"
/// for tracks and albums, "artist" for followed artists. Answers with an
/// "api" event carrying {"status": 200} or an error.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_library_write(request_id: u32, set: *const c_char, uri: *const c_char, remove: i32) {
    let Some(c) = core() else { return };
    let set = unsafe { str_arg(set) }.to_owned();
    let uri = unsafe { str_arg(uri) }.to_owned();
    c.rt.spawn(async move {
        let payload = match c.library_write(&set, &uri, remove != 0).await {
            Ok(()) => json!({"status": 200}),
            Err(e) => e.to_json(),
        };
        c.events.emit("api", request_id, &payload);
    });
}

/// A raw GET on the Web API, for anything views.rs does not shape. Answers
/// with an "api" event carrying the response body.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn sc_api_get(request_id: u32, path: *const c_char) {
    let Some(c) = core() else { return };
    let path = unsafe { str_arg(path) }.to_owned();
    c.rt.spawn(async move {
        let payload = match c.api_get(&path).await {
            Ok(v) => v,
            Err(e) => e.to_json(),
        };
        c.events.emit("api", request_id, &payload);
    });
}
