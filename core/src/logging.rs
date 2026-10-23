//! librespot logs through the `log` crate; on the phone that goes to a file
//! in LocalState, where the Device Portal's file explorer can reach it.
//! The file is started afresh past 2 MB, keeping the previous one as `.1`.

use std::fs::{self, File, OpenOptions};
use std::io::Write;
use std::path::PathBuf;

use log::{Level, LevelFilter, Log, Metadata, Record};
use parking_lot::Mutex;

const MAX_BYTES: u64 = 2 * 1024 * 1024;

struct FileLogger {
    path: PathBuf,
    file: Mutex<Option<File>>,
    level: LevelFilter,
}

impl FileLogger {
    fn open(&self) -> Option<File> {
        if let Ok(meta) = fs::metadata(&self.path) {
            if meta.len() > MAX_BYTES {
                let _ = fs::rename(&self.path, self.path.with_extension("log.1"));
            }
        }
        OpenOptions::new()
            .create(true)
            .append(true)
            .open(&self.path)
            .ok()
    }
}

impl Log for FileLogger {
    fn enabled(&self, metadata: &Metadata) -> bool {
        if metadata.level() > self.level {
            return false;
        }
        // The chattiest modules outside librespot are only interesting when
        // something is wrong with them.
        let target = metadata.target();
        !(metadata.level() >= Level::Debug
            && (target.starts_with("hyper")
                || target.starts_with("reqwest")
                || target.starts_with("h2")
                || target.starts_with("tungstenite")
                || target.starts_with("mio")
                || target.starts_with("symphonia")))
    }

    fn log(&self, record: &Record) {
        if !self.enabled(record.metadata()) {
            return;
        }
        // Local time, as the shell's log has it, so the two read side by side.
        let mut t = unsafe { std::mem::zeroed() };
        unsafe { windows_sys::Win32::System::SystemInformation::GetLocalTime(&mut t) };
        let t: windows_sys::Win32::Foundation::SYSTEMTIME = t;
        let line = format!(
            "{:02}:{:02}:{:02}.{:03} {:<5} {}: {}\r\n",
            t.wHour,
            t.wMinute,
            t.wSecond,
            t.wMilliseconds,
            record.level(),
            record.target(),
            record.args()
        );
        let mut guard = self.file.lock();
        if guard.is_none() {
            *guard = self.open();
        }
        if let Some(file) = guard.as_mut() {
            if file.write_all(line.as_bytes()).is_err() {
                *guard = None;
            } else if file.metadata().map(|m| m.len() > MAX_BYTES).unwrap_or(false) {
                *guard = None;
            }
        }
    }

    fn flush(&self) {
        if let Some(file) = self.file.lock().as_mut() {
            let _ = file.flush();
        }
    }
}

pub fn init(path: PathBuf, verbose: bool) {
    let level = if verbose {
        LevelFilter::Debug
    } else {
        LevelFilter::Info
    };
    let logger = FileLogger {
        path,
        file: Mutex::new(None),
        level,
    };
    if log::set_boxed_logger(Box::new(logger)).is_ok() {
        log::set_max_level(level);
    }
    // panic = "abort" ends the process with __fastfail, past every handler
    // the shell has, so a panic would leave no trace at all; this writes it
    // down first.
    std::panic::set_hook(Box::new(|info| {
        let message = info
            .payload()
            .downcast_ref::<&str>()
            .map(|s| (*s).to_owned())
            .or_else(|| info.payload().downcast_ref::<String>().cloned())
            .unwrap_or_default();
        let place = info
            .location()
            .map(|l| format!("{}:{}", l.file(), l.line()))
            .unwrap_or_default();
        let thread = std::thread::current();
        log::error!("PANIC in thread {}: {message} at {place}", thread.name().unwrap_or("?"));
        flush();
    }));
}

pub fn flush() {
    log::logger().flush();
}
