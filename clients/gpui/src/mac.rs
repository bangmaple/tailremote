//! macOS keyboard capture and two-way clipboard sync.

use block2::RcBlock;
use clipboard_rs::common::RustImage;
use clipboard_rs::{Clipboard, ClipboardContext, RustImageData};
use futures::channel::mpsc::UnboundedSender;
use objc2::MainThreadMarker;
use objc2_app_kit::{NSApplication, NSEvent, NSEventMask, NSEventModifierFlags, NSEventType, NSPasteboard};
use serde_json::json;
use std::collections::HashSet;
use std::path::PathBuf;
use std::ptr::NonNull;
use std::sync::atomic::{AtomicBool, AtomicU8, Ordering};
use std::sync::{Arc, Mutex, OnceLock, mpsc};
use std::time::Duration;

use crate::api::{Api, Result};
use crate::net::{ToNet, Ui};

pub enum Clip {
    /// The window got focus: send what was copied here.
    Push,
    /// The window lost focus or the user copied: fetch what was copied there.
    Pull,
}

/// DOM `KeyboardEvent.code` for a macOS virtual key code.
pub fn dom_code(key: u16) -> Option<&'static str> {
    const TABLE: [&str; 127] = [
        "KeyA", "KeyS", "KeyD", "KeyF", "KeyH", "KeyG", "KeyZ", "KeyX", "KeyC", "KeyV", "IntlBackslash", "KeyB", "KeyQ",
        "KeyW", "KeyE", "KeyR", "KeyY", "KeyT", "Digit1", "Digit2", "Digit3", "Digit4", "Digit6", "Digit5", "Equal",
        "Digit9", "Digit7", "Minus", "Digit8", "Digit0", "BracketRight", "KeyO", "KeyU", "BracketLeft", "KeyI", "KeyP",
        "Enter", "KeyL", "KeyJ", "Quote", "KeyK", "Semicolon", "Backslash", "Comma", "Slash", "KeyN", "KeyM", "Period",
        "Tab", "Space", "Backquote", "Backspace", "", "Escape", "MetaRight", "MetaLeft", "ShiftLeft", "CapsLock",
        "AltLeft", "ControlLeft", "ShiftRight", "AltRight", "ControlRight", "", "", "NumpadDecimal", "",
        "NumpadMultiply", "", "NumpadAdd", "", "NumLock", "", "", "", "NumpadDivide", "NumpadEnter", "",
        "NumpadSubtract", "", "", "NumpadEqual", "Numpad0", "Numpad1", "Numpad2", "Numpad3", "Numpad4", "Numpad5",
        "Numpad6", "Numpad7", "", "Numpad8", "Numpad9", "", "", "", "F5", "F6", "F7", "F3", "F8", "F9", "", "F11", "",
        "F13", "", "F14", "", "F10", "", "F12", "", "F15", "Insert", "Home", "PageUp", "Delete", "F4", "End", "F2",
        "PageDown", "F1", "ArrowLeft", "ArrowRight", "ArrowDown", "ArrowUp",
    ];
    TABLE.get(key as usize).copied().filter(|c| !c.is_empty())
}

/// Keys keep their PC meaning on the Linux host: Ctrl is Ctrl, Windows is Super, Alt is Alt.
/// A Mac set up for a PC keyboard swaps Option and Command, so undo that for the host.
fn alt_cmd_swapped() -> bool {
    static SWAPPED: OnceLock<bool> = OnceLock::new();
    *SWAPPED.get_or_init(|| {
        std::process::Command::new("defaults").args(["-currentHost", "read", "-g"]).output().is_ok_and(|o| {
            let text: String = String::from_utf8_lossy(&o.stdout).split_whitespace().collect();
            text.contains("HIDKeyboardModifierMappingDst=30064771298;HIDKeyboardModifierMappingSrc=30064771299;")
        })
    })
}

/// Wire modifier bits: Shift 1, Ctrl 2, Alt 4, Meta 8.
pub fn wire_mods(shift: bool, control: bool, alt: bool, command: bool) -> u8 {
    mods_bits(alt_cmd_swapped(), shift, control, alt, command)
}

fn mods_bits(swapped: bool, shift: bool, control: bool, option: bool, command: bool) -> u8 {
    let (alt, meta) = if swapped { (command, option) } else { (option, command) };
    (shift as u8) | ((control as u8) << 1) | ((alt as u8) << 2) | ((meta as u8) << 3)
}

fn host_code(swapped: bool, code: &'static str) -> &'static str {
    match code {
        "MetaLeft" if swapped => "AltLeft",
        "MetaRight" if swapped => "AltRight",
        "AltLeft" if swapped => "MetaLeft",
        "AltRight" if swapped => "MetaRight",
        other => other,
    }
}

fn key_message(op: u8, mods: u8, repeat: bool, code: &str) -> ToNet {
    let mut m = vec![op, mods, repeat as u8, code.len() as u8];
    m.extend_from_slice(code.as_bytes());
    ToNet::Input(m)
}

#[derive(Default)]
pub struct Held(Mutex<HashSet<&'static str>>);

impl Held {
    /// Key-ups are lost when the window loses focus, so send them now.
    pub fn release(&self, tx: &mpsc::Sender<ToNet>) {
        for code in self.0.lock().unwrap().drain() {
            let _ = tx.send(key_message(0x06, 0, false, code));
        }
    }
}

#[link(name = "CoreGraphics", kind = "framework")]
unsafe extern "C" {
    fn CGAssociateMouseAndMouseCursorPosition(connected: i32) -> i32;
    fn CGMainDisplayID() -> u32;
    fn CGDisplayHideCursor(display: u32) -> i32;
    fn CGDisplayShowCursor(display: u32) -> i32;
}

#[link(name = "Carbon", kind = "framework")]
unsafe extern "C" {
    fn EnableSecureEventInput() -> i32;
    fn DisableSecureEventInput() -> i32;
}

/// While this window is focused, macOS keeps key presses from event taps, so no Mac input method
/// (PHTV, OpenKey, EVKey or a later one) rewrites what the host's own input method composes.
pub fn raw_keyboard(on: bool) {
    static ON: AtomicBool = AtomicBool::new(false);
    if ON.swap(on, Ordering::Relaxed) != on {
        // SAFETY: the calls are counted by macOS; the swap above keeps them balanced.
        unsafe { if on { EnableSecureEventInput() } else { DisableSecureEventInput() } };
    }
}

/// Game mode stays on until the user turns it off. The pointer is locked and hidden, and the host
/// gets raw mouse movement, only while this window is in front.
#[derive(Default)]
pub struct Game {
    on: AtomicBool,
    locked: AtomicBool,
    buttons: AtomicU8,
}

impl Game {
    pub fn on(&self) -> bool {
        self.on.load(Ordering::Relaxed)
    }

    fn locked(&self) -> bool {
        self.locked.load(Ordering::Relaxed)
    }

    pub fn set(&self, on: bool) {
        self.on.store(on, Ordering::Relaxed);
    }

    /// Locks or frees the pointer to match the mode and where the window is.
    pub fn sync(&self, in_front: bool, tx: &mpsc::Sender<ToNet>) {
        let lock = self.on() && in_front;
        if self.locked.swap(lock, Ordering::Relaxed) == lock {
            return;
        }
        eprintln!("game pointer {}", if lock { "locked" } else { "free" });
        // SAFETY: plain CoreGraphics calls; the swap above keeps hide and show balanced.
        unsafe {
            CGAssociateMouseAndMouseCursorPosition(!lock as i32);
            if lock { CGDisplayHideCursor(CGMainDisplayID()) } else { CGDisplayShowCursor(CGMainDisplayID()) };
        }
        let held = self.buttons.load(Ordering::Relaxed);
        for button in (0..3).filter(|b| !lock && held & (1 << b) != 0) {
            self.button(button, false, tx);
        }
    }

    fn button(&self, button: u8, down: bool, tx: &mpsc::Sender<ToNet>) {
        if down {
            self.buttons.fetch_or(1 << button, Ordering::Relaxed);
        } else {
            self.buttons.fetch_and(!(1 << button), Ordering::Relaxed);
        }
        let _ = tx.send(ToNet::Input(vec![0x0A, button, down as u8]));
    }

    /// Returns false for events that are not the mouse's.
    fn mouse(&self, e: &NSEvent, tx: &mpsc::Sender<ToNet>) -> bool {
        let kind = e.r#type();
        match kind {
            NSEventType::MouseMoved | NSEventType::LeftMouseDragged | NSEventType::RightMouseDragged | NSEventType::OtherMouseDragged => {
                let _ = tx.send(ToNet::Mouse(motion(e.deltaX() as f32, e.deltaY() as f32)));
            }
            NSEventType::LeftMouseDown | NSEventType::LeftMouseUp => self.button(0, kind == NSEventType::LeftMouseDown, tx),
            NSEventType::RightMouseDown | NSEventType::RightMouseUp => self.button(2, kind == NSEventType::RightMouseDown, tx),
            NSEventType::OtherMouseDown | NSEventType::OtherMouseUp => {
                if e.buttonNumber() == 2 {
                    self.button(1, kind == NSEventType::OtherMouseDown, tx);
                }
            }
            _ => return false,
        }
        true
    }
}

fn motion(dx: f32, dy: f32) -> Vec<u8> {
    let mut m = vec![0x09, 0];
    m.extend_from_slice(&dx.to_le_bytes());
    m.extend_from_slice(&dy.to_le_bytes());
    m
}

/// Takes every key press of this app before menus and widgets, unless `local` is set.
pub fn capture_keyboard(tx: mpsc::Sender<ToNet>, ui: UnboundedSender<Ui>, clip: mpsc::Sender<Clip>, local: Arc<AtomicBool>, held: Arc<Held>, game: Arc<Game>) {
    let block = RcBlock::new(move |event: NonNull<NSEvent>| -> *mut NSEvent {
        // SAFETY: AppKit passes a live event to the monitor.
        let e = unsafe { event.as_ref() };
        let pass = event.as_ptr();
        // Mouse events come first: asking one of them for a key code throws.
        if !matches!(e.r#type(), NSEventType::KeyDown | NSEventType::KeyUp | NSEventType::FlagsChanged) {
            return if game.locked() && game.mouse(e, &tx) { std::ptr::null_mut() } else { pass };
        }
        let flags = e.modifierFlags();
        let has = |f: NSEventModifierFlags| flags.contains(f);
        let shift = has(NSEventModifierFlags::Shift);
        let control = has(NSEventModifierFlags::Control);
        let alt = has(NSEventModifierFlags::Option);
        let command = has(NSEventModifierFlags::Command);
        let kind = e.r#type();
        let key = e.keyCode();

        // Ctrl+Option+C/F/G/M/Return are ours; Cmd+Q quits this app, not a remote one.
        if kind == NSEventType::KeyDown && control && alt {
            if let Some(c) = match key { 3 => Some('f'), 46 => Some('m'), 36 => Some('s'), 5 => Some('g'), 8 => Some('c'), _ => None } {
                held.release(&tx);
                let _ = ui.unbounded_send(Ui::Hotkey(c));
                return std::ptr::null_mut();
            }
        }
        if kind == NSEventType::KeyDown && command && key == 12 {
            held.release(&tx);
            let _ = ui.unbounded_send(Ui::Hotkey('q'));
            return std::ptr::null_mut();
        }
        if local.load(Ordering::Relaxed) {
            return pass;
        }
        let Some(code) = dom_code(key) else { return pass };
        let mods = wire_mods(shift, control, alt, command);
        let wire = host_code(alt_cmd_swapped(), code);

        if kind == NSEventType::FlagsChanged {
            let down = match code {
                "ShiftLeft" | "ShiftRight" => shift,
                "ControlLeft" | "ControlRight" => control,
                "AltLeft" | "AltRight" => alt,
                "MetaLeft" | "MetaRight" => command,
                "CapsLock" => {
                    let _ = tx.send(key_message(0x05, mods, false, code));
                    let _ = tx.send(key_message(0x06, mods, false, code));
                    return pass;
                }
                _ => return pass,
            };
            if down {
                held.0.lock().unwrap().insert(wire);
            } else {
                held.0.lock().unwrap().remove(wire);
            }
            let _ = tx.send(key_message(if down { 0x05 } else { 0x06 }, mods, false, wire));
            return pass;
        }

        if kind == NSEventType::KeyDown {
            // Outside game mode a key goes as one whole stroke, so a slow network cannot make the
            // host repeat it; this Mac does the repeating. In game mode keys stay held down.
            let stroke = command || !game.on.load(Ordering::Relaxed);
            if e.isARepeat() && held.0.lock().unwrap().contains(wire) {
                return std::ptr::null_mut();
            }
            // Typing tools post composed characters on a fake key: send the text.
            if !control && !command && !alt {
                let text = e.characters().map(|s| s.to_string()).unwrap_or_default();
                let mut chars = text.chars();
                if let (Some(c), None) = (chars.next(), chars.next()) {
                    let composed = (c as u32 > 127 && !(0xF700..0xF900).contains(&(c as u32)))
                        || (code == "KeyA" && !c.eq_ignore_ascii_case(&'a'));
                    if composed {
                        let mut m = vec![0x07];
                        m.extend_from_slice(&(text.len() as u16).to_le_bytes());
                        m.extend_from_slice(text.as_bytes());
                        let _ = tx.send(ToNet::Input(m));
                        return std::ptr::null_mut();
                    }
                }
            }
            // macOS does not report key-up while Cmd is down, so those are whole strokes too.
            let _ = tx.send(key_message(if stroke { 0x0C } else { 0x05 }, mods, e.isARepeat(), wire));
            if control && (code == "KeyC" || code == "KeyX") {
                let _ = clip.send(Clip::Pull);
            }
            if !stroke {
                held.0.lock().unwrap().insert(wire);
            }
        } else if held.0.lock().unwrap().remove(wire) {
            let _ = tx.send(key_message(0x06, mods, false, wire));
        }
        std::ptr::null_mut()
    });
    // SAFETY: the block stays alive with the monitor, which lives as long as the app.
    let monitor = unsafe {
        NSEvent::addLocalMonitorForEventsMatchingMask_handler(
            NSEventMask::KeyDown
                | NSEventMask::KeyUp
                | NSEventMask::FlagsChanged
                | NSEventMask::MouseMoved
                | NSEventMask::LeftMouseDragged
                | NSEventMask::RightMouseDragged
                | NSEventMask::OtherMouseDragged
                | NSEventMask::LeftMouseDown
                | NSEventMask::LeftMouseUp
                | NSEventMask::RightMouseDown
                | NSEventMask::RightMouseUp
                | NSEventMask::OtherMouseDown
                | NSEventMask::OtherMouseUp,
            &block,
        )
    };
    std::mem::forget(monitor);
}

/// The host takes a clipboard picture up to 4 MB.
const MAX_PICTURE: usize = 4 << 20;

fn picture(files: &[PathBuf]) -> Option<Vec<u8>> {
    let [file] = files else { return None };
    let ext = file.extension()?.to_str()?.to_ascii_lowercase();
    if !["png", "jpg", "jpeg", "gif", "webp", "bmp", "tif", "tiff"].contains(&ext.as_str()) {
        return None;
    }
    let png = RustImageData::from_path(file.to_str()?).ok()?.to_png().ok()?;
    Some(png.get_bytes().to_vec()).filter(|p| p.len() <= MAX_PICTURE)
}

/// The app is active and its window is the one being typed into, on the desktop being shown.
/// Switching desktops does not always tell the window it lost focus, so this is asked repeatedly.
pub fn in_front() -> bool {
    let Some(main) = MainThreadMarker::new() else { return false };
    let app = NSApplication::sharedApplication(main);
    let front = app.isActive() && app.keyWindow().is_some_and(|w| w.isOnActiveSpace());
    static LAST: AtomicBool = AtomicBool::new(false);
    if LAST.swap(front, Ordering::Relaxed) != front {
        eprintln!("window in front: {front}");
    }
    front
}

pub fn left_button_event() -> bool {
    let Some(main) = MainThreadMarker::new() else { return false };
    NSApplication::sharedApplication(main)
        .currentEvent()
        .is_some_and(|e| matches!(e.r#type(), NSEventType::LeftMouseDown | NSEventType::LeftMouseUp))
}

fn change_count() -> isize {
    NSPasteboard::generalPasteboard().changeCount()
}

struct Sync {
    api: Api,
    ui: UnboundedSender<Ui>,
    local_count: isize,
    remote_seen: String,
}

impl Sync {
    fn note(&self, s: String) {
        let _ = self.ui.unbounded_send(Ui::Status(s));
    }

    fn remote_state(&self) -> Result<(serde_json::Value, Vec<u8>, String)> {
        let v = self.api.get_json("/api/clipboard")?;
        let image = if v["image"].as_bool() == Some(true) {
            self.api.get_bytes("/api/clipboard/image")?
        } else {
            Vec::new()
        };
        let signature = if image.is_empty() {
            v.to_string()
        } else {
            let sum = image.iter().fold(0u64, |h, &b| h.wrapping_mul(1099511628211) ^ b as u64);
            format!("image {} {sum}", image.len())
        };
        Ok((v, image, signature))
    }

    fn push(&mut self) -> Result<()> {
        let count = change_count();
        if count == self.local_count {
            return Ok(());
        }
        self.local_count = count;
        let board = ClipboardContext::new()?;
        let files: Vec<PathBuf> = board
            .get_files()
            .unwrap_or_default()
            .iter()
            .map(|f| PathBuf::from(f.strip_prefix("file://").unwrap_or(f)))
            .filter(|p| p.exists())
            .collect();
        // A copied picture file is sent as a picture, so it pastes as one instead of a file:// path.
        if let Some(png) = picture(&files) {
            self.api.post_bytes("/api/clipboard/image", &png)?;
        } else if !files.is_empty() {
            let progress = |name: &str| self.note(format!("Copying to host: {name}"));
            let names = files.iter().map(|f| self.api.upload(f, "clipboard", "", &progress)).collect::<Result<Vec<_>>>()?;
            self.api.set_clipboard_files(&names)?;
            self.note(String::new());
        } else if let Ok(image) = board.get_image() {
            let png = image.to_png()?;
            if png.get_bytes().len() > MAX_PICTURE {
                return Err("picture is over 4 MB".into());
            }
            self.api.post_bytes("/api/clipboard/image", png.get_bytes())?;
        } else if let Ok(text) = board.get_text() {
            if text.is_empty() {
                return Ok(());
            }
            self.api.post_json("/api/clipboard", &json!({ "text": text }))?;
        }
        self.remote_seen = self.remote_state()?.2;
        Ok(())
    }

    fn pull(&mut self) -> Result<()> {
        let (v, image, signature) = self.remote_state()?;
        if signature == self.remote_seen {
            return Ok(());
        }
        let board = ClipboardContext::new()?;
        let files: Vec<&str> = v["files"].as_array().into_iter().flatten().filter_map(|f| f.as_str()).collect();
        if !files.is_empty() {
            // shortcut: files are fetched when copied, not when pasted; big copies cost that time up front.
            let cache = PathBuf::from(std::env::var("HOME")?).join("Library/Caches/TailRemote");
            let dir = cache.join(format!("clip-{}", std::time::UNIX_EPOCH.elapsed()?.as_millis()));
            let _ = std::fs::remove_dir_all(&cache);
            std::fs::create_dir_all(&dir)?;
            let progress = |name: &str| self.note(format!("Copying from host: {name}"));
            let mut got = Vec::new();
            for f in files {
                let is_dir = self.api.list(f).is_ok();
                got.push(self.api.download(f, is_dir, &dir, &progress)?.to_string_lossy().into_owned());
            }
            board.set_files(got)?;
            self.note(String::new());
        } else if !image.is_empty() {
            board.set_image(RustImageData::from_bytes(&image)?)?;
        } else if let Some(text) = v["text"].as_str().filter(|t| !t.is_empty()) {
            board.set_text(text.to_string())?;
        }
        self.remote_seen = signature;
        self.local_count = change_count();
        Ok(())
    }
}

pub fn clipboard_sync(api: Api, ui: UnboundedSender<Ui>, rx: mpsc::Receiver<Clip>, active: Arc<AtomicBool>) {
    std::thread::spawn(move || {
        let mut sync = Sync { api, ui, local_count: -1, remote_seen: String::new() };
        // The host clipboard at startup counts as seen: never overwrite what is on this Mac.
        sync.remote_seen = sync.remote_state().map(|s| s.2).unwrap_or_default();
        loop {
            let result = match rx.recv_timeout(Duration::from_millis(400)) {
                Ok(Clip::Push) => sync.push(),
                Ok(Clip::Pull) => {
                    std::thread::sleep(Duration::from_millis(250)); // let the host app copy first
                    sync.pull()
                }
                Err(mpsc::RecvTimeoutError::Timeout) if active.load(Ordering::Relaxed) => sync.push(),
                Err(mpsc::RecvTimeoutError::Timeout) => continue,
                Err(mpsc::RecvTimeoutError::Disconnected) => break,
            };
            if let Err(e) = result {
                sync.note(format!("Clipboard: {e}"));
            }
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn keys() {
        assert_eq!(dom_code(0), Some("KeyA"));
        assert_eq!(motion(1.0, -1.0), [0x09, 0, 0, 0, 0x80, 0x3f, 0, 0, 0x80, 0xbf]);
        assert_eq!(dom_code(29), Some("Digit0"));
        assert_eq!(dom_code(55), Some("MetaLeft"));
        assert_eq!(dom_code(122), Some("F1"));
        assert_eq!(dom_code(126), Some("ArrowUp"));
        assert_eq!(mods_bits(false, false, true, false, false), 2); // Ctrl stays Ctrl
        assert_eq!(mods_bits(false, false, false, false, true), 8); // Cmd is Super
        assert_eq!(mods_bits(true, false, false, false, true), 4); // swapped: Cmd is the Alt key
        assert_eq!(host_code(true, "AltLeft"), "MetaLeft");
        assert_eq!(host_code(false, "ControlLeft"), "ControlLeft");
    }
}
