//! Events travel to the shell as (kind, id, JSON payload) triples through one
//! C callback. The callback may be invoked from any thread; the shell marshals
//! to its UI thread itself.

use std::ffi::{CString, c_char, c_void};

use serde_json::Value;

/// `void callback(void* user, const char* kind, uint32_t id, const char* json)`
pub type EventFn =
    unsafe extern "C" fn(user: *mut c_void, kind: *const c_char, id: u32, json: *const c_char);

#[derive(Clone, Copy)]
pub struct EventSink {
    callback: Option<EventFn>,
    user: usize,
}

// The user pointer is opaque to us and only ever handed back to the shell,
// which is responsible for making it safe to use from any thread.
unsafe impl Send for EventSink {}
unsafe impl Sync for EventSink {}

impl EventSink {
    pub fn new(callback: Option<EventFn>, user: *mut c_void) -> Self {
        Self {
            callback,
            user: user as usize,
        }
    }

    pub fn emit(&self, kind: &str, id: u32, payload: &Value) {
        self.emit_raw(kind, id, &payload.to_string());
    }

    pub fn emit_raw(&self, kind: &str, id: u32, json: &str) {
        let Some(cb) = self.callback else { return };
        let (Ok(kind), Ok(json)) = (CString::new(kind), CString::new(json.replace('\0', ""))) else {
            return;
        };
        unsafe { cb(self.user as *mut c_void, kind.as_ptr(), id, json.as_ptr()) };
    }
}
