//! Host-side smoke test of the C interface, against the real Spotify
//! accounts service: starts the core, asks for a device code, and cancels.
//! No account is needed and nothing is signed in.
//!
//!     cargo +nightly run --release --example smoke --target x86_64-pc-windows-msvc

use std::ffi::{CStr, CString, c_char, c_void};
use std::sync::mpsc;
use std::time::Duration;

static mut TX: Option<mpsc::Sender<(String, String)>> = None;

unsafe extern "C" fn on_event(_: *mut c_void, kind: *const c_char, _id: u32, json: *const c_char) {
    let kind = unsafe { CStr::from_ptr(kind) }.to_string_lossy().into_owned();
    let json = unsafe { CStr::from_ptr(json) }.to_string_lossy().into_owned();
    #[allow(static_mut_refs)]
    if let Some(tx) = unsafe { TX.as_ref() } {
        let _ = tx.send((kind, json));
    }
}

fn main() {
    let (tx, rx) = mpsc::channel();
    unsafe { TX = Some(tx) };
    let dir = std::env::temp_dir().join("spotifycore-smoke");
    let dir_c = CString::new(dir.to_string_lossy().as_bytes()).unwrap();
    let settings = CString::new(r#"{"device_name":"smoke"}"#).unwrap();
    let rc = unsafe { spotifycore::sc_init(dir_c.as_ptr(), settings.as_ptr(), Some(on_event), std::ptr::null_mut()) };
    println!("sc_init -> {rc}");
    assert_eq!(rc, 0);
    println!("stored credentials: {}", spotifycore::sc_has_stored_credentials());

    let url = spotifycore::sc_oauth_begin();
    let url_s = unsafe { CStr::from_ptr(url) }.to_string_lossy().into_owned();
    println!("oauth url: {}...", &url_s[..90]);
    unsafe { spotifycore::sc_free(url) };

    spotifycore::sc_device_auth_begin();
    let deadline = std::time::Instant::now() + Duration::from_secs(20);
    let mut got_code = false;
    while std::time::Instant::now() < deadline {
        if let Ok((kind, json)) = rx.recv_timeout(Duration::from_secs(1)) {
            println!("event {kind}: {json}");
            if json.contains("device_code") {
                got_code = true;
                break;
            }
            if json.contains("\"error\"") {
                break;
            }
        }
    }
    spotifycore::sc_login_cancel();
    // A view without a token must fail cleanly, not hang.
    let kind = CString::new("playlists").unwrap();
    let arg = CString::new("").unwrap();
    unsafe { spotifycore::sc_view(7, kind.as_ptr(), arg.as_ptr()) };
    while let Ok((kind, json)) = rx.recv_timeout(Duration::from_secs(5)) {
        println!("event {kind}: {json}");
        if kind == "view" {
            break;
        }
    }
    spotifycore::sc_flush_log();
    println!("device code issued: {got_code}");
    std::process::exit(if got_code { 0 } else { 1 });
}
