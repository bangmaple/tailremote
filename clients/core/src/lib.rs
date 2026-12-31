//! The connection to a TailRemote host, for the phone apps. The interface is in include/tailremote_core.h.

#[cfg(target_os = "android")]
mod android;
mod connection;
mod sound;

use std::ffi::{CStr, CString, c_char, c_void};
use std::sync::Mutex;
use std::sync::atomic::Ordering;
use std::thread::JoinHandle;

use connection::{Channel, Connection, Event, Sender};

pub type Handler = unsafe extern "C" fn(user: *mut c_void, event: i32, data: *const u8, length: usize, flag: i32);

#[derive(Clone, Copy)]
struct Listener(Handler, *mut c_void);
// SAFETY: the header asks for a handler that may be called on the connection's thread.
unsafe impl Send for Listener {}

impl Listener {
    fn tell(self, event: Event) {
        let (kind, data, flag) = match event {
            Event::Open => (0, &[][..], 0),
            Event::Closed(why) => (1, why.as_bytes(), 0),
            Event::Video(frame, whole) => (2, frame, whole as i32),
            // SAFETY: floats have no padding, and any byte may be read.
            Event::Sound(s) => (3, unsafe { std::slice::from_raw_parts(s.as_ptr().cast(), size_of_val(s)) }, 0),
            Event::Text(text) => (4, text, 0),
            Event::Binary(data) => (5, data, 0),
        };
        // SAFETY: the data lives until the handler returns.
        unsafe { (self.0)(self.1, kind, data.as_ptr(), data.len(), flag) }
    }
}

pub struct Core {
    offer: CString,
    ready: Mutex<Option<Connection>>,
    sender: Sender,
    listener: Listener,
    voice: Mutex<Option<sound::Voice>>,
    thread: Mutex<Option<JoinHandle<()>>>,
}

/// # Safety
/// `host` and `codec` are C strings.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn tr_core_open(host: *const c_char, codec: *const c_char, handler: Handler, user: *mut c_void) -> *mut Core {
    // SAFETY: promised by the caller.
    let (host, codec) = unsafe { (CStr::from_ptr(host), CStr::from_ptr(codec)) };
    let made = Connection::new(&host.to_string_lossy(), codec.to_bytes() == b"H265");
    let Ok((connection, offer, sender)) = made.map_err(|e| eprintln!("tailremote: {e}")) else { return std::ptr::null_mut() };
    let core = Core {
        offer: CString::new(offer).unwrap_or_default(),
        ready: Mutex::new(Some(connection)),
        sender,
        listener: Listener(handler, user),
        voice: Mutex::new(None),
        thread: Mutex::new(None),
    };
    Box::into_raw(Box::new(core))
}

/// # Safety
/// `core` comes from `tr_core_open` and is not closed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn tr_core_offer(core: *const Core) -> *const c_char {
    // SAFETY: promised by the caller.
    unsafe { &*core }.offer.as_ptr()
}

/// # Safety
/// As for `tr_core_offer`; `sdp` is a C string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn tr_core_answer(core: *mut Core, sdp: *const c_char) -> bool {
    // SAFETY: promised by the caller.
    let (core, sdp) = unsafe { (&*core, CStr::from_ptr(sdp)) };
    let Some(mut connection) = core.ready.lock().unwrap().take() else { return false };
    match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| connection.answer(&sdp.to_string_lossy()))) {
        Ok(Ok(())) => {}
        Ok(Err(e)) => {
            eprintln!("tailremote: {e}");
            return false;
        }
        Err(_) => return false,
    }
    let listener = core.listener;
    let run = move || {
        let listener = listener;
        let ran = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| connection.run(&mut |event| listener.tell(event))));
        let why = ran.unwrap_or_else(|_| Err("internal error".into())).map_or_else(|e| e.to_string(), |why| why.into());
        listener.tell(Event::Closed(&why));
    };
    let started = std::thread::Builder::new().name("tailremote".into()).spawn(run);
    *core.thread.lock().unwrap() = started.map_err(|e| eprintln!("tailremote: {e}")).ok();
    core.thread.lock().unwrap().is_some()
}

/// # Safety
/// As for `tr_core_offer`; `data` has `length` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn tr_core_send(core: *mut Core, channel: i32, data: *const u8, length: usize) {
    let channel = match channel {
        0 => Channel::Input,
        1 => Channel::Mouse,
        2 => Channel::Media,
        3 => Channel::Camera,
        _ => return,
    };
    if length > 0 {
        // SAFETY: promised by the caller.
        unsafe { (*core).sender.send(channel, std::slice::from_raw_parts(data, length).to_vec()) }
    }
}

/// # Safety
/// As for `tr_core_offer`; `samples` has `count` floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn tr_core_voice(core: *mut Core, samples: *const f32, count: usize) {
    if count == 0 {
        return;
    }
    // SAFETY: promised by the caller.
    let (core, samples) = unsafe { (&*core, std::slice::from_raw_parts(samples, count)) };
    let mut voice = core.voice.lock().unwrap();
    if voice.is_none() {
        *voice = sound::Voice::new();
    }
    if let Some(voice) = voice.as_mut() {
        voice.push(samples, |message| core.sender.send(Channel::Media, message));
    }
}

/// # Safety
/// As for `tr_core_offer`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn tr_core_camera_waiting(core: *const Core) -> usize {
    // SAFETY: promised by the caller.
    unsafe { &*core }.sender.camera_waiting.load(Ordering::Relaxed)
}

/// # Safety
/// `core` comes from `tr_core_open`; nobody uses it afterwards.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn tr_core_close(core: *mut Core) {
    if core.is_null() {
        return;
    }
    // SAFETY: promised by the caller.
    let core = unsafe { Box::from_raw(core) };
    core.sender.stop();
    if let Some(thread) = core.thread.lock().unwrap().take() {
        let _ = thread.join();
    }
}
