//! The audio path out of librespot.
//!
//! librespot decodes on its player thread and hands PCM to a `Sink`. Windows
//! 10 Mobile has no audio API a Rust crate could open from inside the app
//! container (cpal's WASAPI needs IMMDeviceEnumerator, which UWP does not
//! have), so the sink here is only a bounded queue. The shell drains it from a
//! MediaStreamSource feeding a MediaPlayer -- the one audio path the phone
//! keeps running with the screen off and the app in the background, and the
//! one the system media controls attach to.
//!
//! Format: 44.1 kHz, 2 channels, signed 16-bit, interleaved. That is what
//! Spotify's Vorbis streams decode to, so nothing is resampled.

use std::collections::VecDeque;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::time::{Duration, Instant};

use librespot_playback::audio_backend::{Sink, SinkError, SinkResult};
use librespot_playback::convert::Converter;
use librespot_playback::decoder::AudioPacket;
use log::warn;
use parking_lot::{Condvar, Mutex};

pub const SAMPLE_RATE: u32 = 44_100;
pub const CHANNELS: u32 = 2;

/// A second and a half of audio: enough to ride out the decoder being held
/// up on a slow phone (images decoding, a page being built). Pausing is not
/// late for it -- the output stops at once and the queue waits -- and a new
/// track or a seek empties it.
const CAPACITY: usize = (SAMPLE_RATE * CHANNELS * 3 / 2) as usize;

/// How long the player thread may be held up by an output that is not
/// draining before the packet is dropped. The player thread is also where
/// librespot handles commands, so it must never wait indefinitely.
const PUSH_TIMEOUT: Duration = Duration::from_millis(2500);

/// While the shell holds the output (paused at once, before librespot has
/// heard of it), the queue may grow this much larger: librespot keeps
/// decoding until the pause reaches it, and that audio must neither be
/// thrown away nor block the thread the pause has to arrive on.
const HOLD_CAPACITY: usize = CAPACITY * 8;

/// Where a track's audio begins in the stream of samples: the sample index
/// (counted from the start of the app), which track, and the position in
/// that track of the sample.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
struct Mark {
    at: u64,
    serial: u32,
    base_ms: u32,
}

#[derive(Default)]
struct State {
    samples: VecDeque<i16>,
    /// Samples ever written and ever read.
    written: u64,
    read: u64,
    /// Marks not reached by the reader yet, oldest first.
    marks: VecDeque<Mark>,
    /// The mark the reader is in.
    current: Mark,
}

pub struct AudioQueue {
    state: Mutex<State>,
    space: Condvar,
    data: Condvar,
    active: AtomicBool,
    hold: AtomicBool,
    dropped: AtomicU64,
    serial: std::sync::atomic::AtomicU32,
}

impl AudioQueue {
    pub fn new() -> Arc<Self> {
        Arc::new(Self {
            state: Mutex::new(State {
                samples: VecDeque::with_capacity(CAPACITY),
                ..State::default()
            }),
            space: Condvar::new(),
            data: Condvar::new(),
            active: AtomicBool::new(false),
            hold: AtomicBool::new(false),
            dropped: AtomicU64::new(0),
            serial: std::sync::atomic::AtomicU32::new(0),
        })
    }

    pub fn is_active(&self) -> bool {
        self.active.load(Ordering::Acquire)
    }

    pub(crate) fn set_active(&self, active: bool) {
        self.active.store(active, Ordering::Release);
        self.data.notify_all();
        self.space.notify_all();
    }

    /// The shell has paused (or resumed) its output ahead of librespot.
    pub fn set_hold(&self, hold: bool) {
        self.hold.store(hold, Ordering::Release);
        self.space.notify_all();
    }

    /// Drops whatever is queued: a new track or a stop should not be preceded
    /// by the old one.
    pub fn flush(&self) {
        let mut s = self.state.lock();
        s.samples.clear();
        s.read = s.written;
        s.marks.clear();
        self.space.notify_all();
    }

    /// A new track starts at the end of what is written: after a flush (the
    /// user moved on), or after the last track's tail (gapless). Returns its
    /// serial, which the shell matches against what it hears.
    pub fn begin_track(&self, flush: bool, base_ms: u32) -> u32 {
        let serial = self.serial.fetch_add(1, Ordering::AcqRel) + 1;
        let mut s = self.state.lock();
        if flush {
            s.samples.clear();
            s.read = s.written;
            s.marks.clear();
        }
        let mark = Mark { at: s.written, serial, base_ms };
        if s.read == s.written && s.marks.is_empty() {
            s.current = mark;
        } else {
            s.marks.push_back(mark);
        }
        self.space.notify_all();
        serial
    }

    /// The same track from another position (a seek).
    pub fn reposition(&self, base_ms: u32) {
        let mut s = self.state.lock();
        s.samples.clear();
        s.read = s.written;
        // A seek lands in the track the stream last began.
        let serial = s.marks.back().map(|m| m.serial).unwrap_or(s.current.serial);
        s.marks.clear();
        s.current = Mark { at: s.written, serial, base_ms };
        self.space.notify_all();
    }

    /// Which track, and where in it, the next sample to be read is.
    pub fn read_position(&self) -> (u32, u32) {
        let s = self.state.lock();
        let offset = s.read.saturating_sub(s.current.at);
        let ms = offset * 1000 / (SAMPLE_RATE * CHANNELS) as u64;
        (s.current.serial, s.current.base_ms.saturating_add(ms as u32))
    }

    pub(crate) fn push(&self, mut samples: &[i16]) {
        let deadline = Instant::now() + PUSH_TIMEOUT;
        let mut s = self.state.lock();
        while !samples.is_empty() {
            let capacity = if self.hold.load(Ordering::Acquire) { HOLD_CAPACITY } else { CAPACITY };
            let room = capacity.saturating_sub(s.samples.len());
            if room == 0 {
                if self.space.wait_until(&mut s, deadline).timed_out() {
                    let n = self.dropped.fetch_add(1, Ordering::Relaxed);
                    if n % 50 == 0 {
                        warn!("audio output is not draining, dropped {} packets", n + 1);
                    }
                    return;
                }
                continue;
            }
            let take = room.min(samples.len());
            s.samples.extend(&samples[..take]);
            s.written += take as u64;
            samples = &samples[take..];
            self.data.notify_all();
        }
    }

    /// Fills `out` with up to `out.len()` samples, waiting at most `timeout`
    /// for the first of them. Returns how many were written; the caller pads
    /// the rest with silence. A read never crosses into the next track: the
    /// caller asks again, and `read_position` then tells where that begins.
    pub fn read(&self, out: &mut [i16], timeout: Duration) -> usize {
        let deadline = Instant::now() + timeout;
        let mut s = self.state.lock();
        while s.samples.is_empty() {
            if self.data.wait_until(&mut s, deadline).timed_out() {
                return 0;
            }
        }
        // Into the next track's mark, if the reader has reached it.
        while let Some(m) = s.marks.front().copied() {
            if m.at > s.read {
                break;
            }
            s.current = m;
            s.marks.pop_front();
        }
        let mut n = out.len().min(s.samples.len());
        if let Some(m) = s.marks.front() {
            n = n.min((m.at - s.read) as usize);
        }
        for (dst, src) in out[..n].iter_mut().zip(s.samples.drain(..n)) {
            *dst = src;
        }
        s.read += n as u64;
        self.space.notify_all();
        n
    }

    pub fn queued(&self) -> usize {
        self.state.lock().samples.len()
    }

    /// How far what is queued runs ahead of what is heard.
    pub fn queued_ms(&self) -> u32 {
        (self.queued() as u64 * 1000 / (SAMPLE_RATE * CHANNELS) as u64) as u32
    }
}

/// librespot's player thread decodes, normalises and dithers every sample.
/// On a phone it competes with the UI thread decoding images; it must win,
/// or the queue runs dry and the music stutters.
pub(crate) fn raise_priority() {
    #[cfg(windows)]
    unsafe {
        use windows_sys::Win32::System::Threading::{
            GetCurrentThread, SetThreadPriority, THREAD_PRIORITY_HIGHEST,
        };
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    }
}

/// Spotify Connect's volume, kept for librespot and applied by the shell to
/// the MediaPlayer (the "volume" event). librespot's own software volume
/// scales samples as they are decoded, so a change was only heard once the
/// buffered second and a half had played out, and it stacked on top of the
/// phone's own volume.
pub struct OutputMixer {
    volume: std::sync::atomic::AtomicU16,
}

impl librespot_playback::mixer::Mixer for OutputMixer {
    fn open(_: librespot_playback::mixer::MixerConfig) -> Result<Self, librespot_core::Error> {
        Ok(Self { volume: std::sync::atomic::AtomicU16::new(u16::MAX) })
    }

    fn volume(&self) -> u16 {
        self.volume.load(Ordering::Relaxed)
    }

    fn set_volume(&self, volume: u16) {
        self.volume.store(volume, Ordering::Relaxed);
    }
}

pub struct UwpSink {
    queue: Arc<AudioQueue>,
    raised: bool,
}

impl UwpSink {
    pub fn new(queue: Arc<AudioQueue>) -> Self {
        Self { queue, raised: false }
    }
}

impl Sink for UwpSink {
    fn start(&mut self) -> SinkResult<()> {
        // Called on the player thread, like write().
        if !self.raised {
            self.raised = true;
            raise_priority();
        }
        self.queue.set_active(true);
        Ok(())
    }

    fn stop(&mut self) -> SinkResult<()> {
        // Paused, not finished: what is queued stays and plays on resume, so
        // the position librespot reports keeps matching what is heard.
        self.queue.set_active(false);
        Ok(())
    }

    fn write(&mut self, packet: AudioPacket, converter: &mut Converter) -> SinkResult<()> {
        match packet {
            AudioPacket::Samples(samples) => {
                let pcm = converter.f64_to_s16(&samples);
                self.queue.push(&pcm);
                Ok(())
            }
            AudioPacket::Raw(_) => Err(SinkError::InvalidParams(
                "passthrough is not supported by this sink".into(),
            )),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn samples_come_out_in_order() {
        let q = AudioQueue::new();
        q.push(&[1, 2, 3, 4]);
        let mut out = [0i16; 3];
        assert_eq!(q.read(&mut out, Duration::from_millis(10)), 3);
        assert_eq!(out, [1, 2, 3]);
        let mut rest = [0i16; 8];
        assert_eq!(q.read(&mut rest, Duration::from_millis(10)), 1);
        assert_eq!(rest[0], 4);
    }

    #[test]
    fn an_empty_queue_times_out() {
        let q = AudioQueue::new();
        let mut out = [0i16; 16];
        assert_eq!(q.read(&mut out, Duration::from_millis(5)), 0);
    }

    #[test]
    fn a_full_queue_drops_rather_than_blocks_forever() {
        let q = AudioQueue::new();
        let big = vec![7i16; CAPACITY];
        q.push(&big);
        let started = Instant::now();
        q.push(&[1, 2, 3]);
        assert!(started.elapsed() < PUSH_TIMEOUT * 2);
        assert_eq!(q.queued(), CAPACITY);
    }

    #[test]
    fn flush_empties() {
        let q = AudioQueue::new();
        q.push(&[1, 2, 3]);
        q.flush();
        assert_eq!(q.queued(), 0);
    }

    #[test]
    fn positions_follow_tracks_and_seeks() {
        // Samples in 10 ms; `k * MS / 10` below is k milliseconds, exactly.
        const MS: usize = (SAMPLE_RATE * CHANNELS / 100) as usize;
        let q = AudioQueue::new();
        let a = q.begin_track(true, 0);
        q.push(&vec![1; 100 * MS / 10]);
        // Gapless: the next track begins after this one's tail.
        let b = q.begin_track(false, 0);
        q.push(&vec![2; 50 * MS / 10]);
        assert_eq!(q.read_position(), (a, 0));
        let mut out = vec![0i16; 60 * MS / 10];
        let n = q.read(&mut out, Duration::from_millis(1));
        assert_eq!(n, 60 * MS / 10);
        assert_eq!(q.read_position(), (a, 60));
        // A read stops at the next track's start.
        let n = q.read(&mut out, Duration::from_millis(1));
        assert_eq!(n, 40 * MS / 10);
        assert_eq!(out[0], 1);
        assert_eq!(q.read_position(), (a, 100));
        let n = q.read(&mut out, Duration::from_millis(1));
        assert_eq!(n, 50 * MS / 10);
        assert_eq!(out[0], 2);
        assert_eq!(q.read_position(), (b, 50));
        // A seek: the same track, another position.
        q.reposition(30_000);
        q.push(&vec![3; 10 * MS / 10]);
        q.read(&mut out, Duration::from_millis(1));
        assert_eq!(q.read_position(), (b, 30_010));
    }

    #[test]
    fn a_held_output_takes_more() {
        let q = AudioQueue::new();
        q.set_hold(true);
        let big = vec![7i16; CAPACITY * 2];
        let started = Instant::now();
        q.push(&big);
        assert!(started.elapsed() < Duration::from_millis(500));
        assert_eq!(q.queued(), CAPACITY * 2);
    }
}
