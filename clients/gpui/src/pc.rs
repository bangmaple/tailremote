//! Keyboard and clipboard details for Linux and Windows.

use clipboard_rs::{ClipboardHandler, ClipboardWatcher, ClipboardWatcherContext};
use futures::channel::mpsc::UnboundedSender;
use gpui::{KeyDownEvent, Modifiers, ModifiersChangedEvent};
use std::sync::atomic::{AtomicIsize, Ordering};
use std::sync::{Once, mpsc};

use crate::clipboard::Clip;
use crate::net::{ToNet, Ui};

pub const CHORD: &str = "Ctrl+Alt+";
pub const HERE: &str = "This computer";

/// DOM `KeyboardEvent.code` for a GPUI key name.
// shortcut: symbols are placed as on a US keyboard; use scan codes if another layout must match.
fn dom_code(key: &str) -> Option<String> {
    let mut chars = key.chars();
    if let (Some(c), None) = (chars.next(), chars.next()) {
        if c.is_ascii_alphabetic() {
            return Some(format!("Key{}", c.to_ascii_uppercase()));
        }
        if c.is_ascii_digit() {
            return Some(format!("Digit{c}"));
        }
        if let Some(i) = ")!@#$%^&*(".find(c) {
            return Some(format!("Digit{i}"));
        }
    }
    let number = key.strip_prefix('f').and_then(|n| n.parse::<u8>().ok());
    if number.is_some_and(|n| (1..=24).contains(&n)) {
        return Some(key.to_uppercase());
    }
    Some(
        match key {
            "-" | "_" => "Minus",
            "=" | "+" => "Equal",
            "[" | "{" => "BracketLeft",
            "]" | "}" => "BracketRight",
            "\\" | "|" => "Backslash",
            ";" | ":" => "Semicolon",
            "'" | "\"" => "Quote",
            "`" | "~" => "Backquote",
            "," | "<" => "Comma",
            "." | ">" => "Period",
            "/" | "?" => "Slash",
            "space" => "Space",
            "enter" => "Enter",
            "tab" => "Tab",
            "escape" => "Escape",
            "backspace" => "Backspace",
            "delete" => "Delete",
            "insert" => "Insert",
            "home" => "Home",
            "end" => "End",
            "pageup" => "PageUp",
            "pagedown" => "PageDown",
            "up" => "ArrowUp",
            "down" => "ArrowDown",
            "left" => "ArrowLeft",
            "right" => "ArrowRight",
            "menu" => "ContextMenu",
            "print" => "PrintScreen",
            "pause" => "Pause",
            "scroll_lock" => "ScrollLock",
            "num_lock" => "NumLock",
            "multiply" => "NumpadMultiply",
            "add" => "NumpadAdd",
            "subtract" => "NumpadSubtract",
            "decimal" => "NumpadDecimal",
            "divide" => "NumpadDivide",
            _ => return None,
        }
        .into(),
    )
}

/// Wire modifier bits: Shift 1, Ctrl 2, Alt 4, Meta 8.
pub fn wire_mods(shift: bool, control: bool, alt: bool, platform: bool) -> u8 {
    (shift as u8) | ((control as u8) << 1) | ((alt as u8) << 2) | ((platform as u8) << 3)
}

fn bits(m: Modifiers) -> u8 {
    wire_mods(m.shift, m.control, m.alt, m.platform)
}

fn key_message(op: u8, mods: u8, repeat: bool, code: &str) -> ToNet {
    let mut m = vec![op, mods, repeat as u8, code.len() as u8];
    m.extend_from_slice(code.as_bytes());
    ToNet::Input(m)
}

/// Keys pressed in this window, as messages for the host.
pub struct Keyboard {
    tx: mpsc::Sender<ToNet>,
    ui: UnboundedSender<Ui>,
    clip: mpsc::Sender<Clip>,
    /// Modifiers held down on the host. A keystroke's own modifiers leave Shift out for symbols.
    mods: u8,
    caps: Option<bool>,
}

impl Keyboard {
    pub fn new(tx: mpsc::Sender<ToNet>, ui: UnboundedSender<Ui>, clip: mpsc::Sender<Clip>) -> Self {
        Keyboard { tx, ui, clip, mods: 0, caps: None }
    }

    fn hold(&mut self, now: u8) {
        for (bit, code) in [(1, "ShiftLeft"), (2, "ControlLeft"), (4, "AltLeft"), (8, "MetaLeft")] {
            if (self.mods ^ now) & bit != 0 {
                let op = if now & bit != 0 { 0x05 } else { 0x06 };
                let _ = self.tx.send(key_message(op, now, false, code));
            }
        }
        self.mods = now;
    }

    /// Key-ups are lost when the window loses focus, so send them now.
    pub fn release(&mut self) {
        self.hold(0);
    }

    pub fn modifiers(&mut self, e: &ModifiersChangedEvent) {
        self.hold(bits(e.modifiers));
        if self.caps.replace(e.capslock.on).is_some_and(|was| was != e.capslock.on) {
            let _ = self.tx.send(key_message(0x0C, self.mods, false, "CapsLock"));
        }
    }

    /// Ctrl+Alt+F/M/Enter/Q belong to this program. Returns true for those.
    pub fn shortcut(&mut self, e: &KeyDownEvent) -> bool {
        let m = e.keystroke.modifiers;
        let hotkey = match e.keystroke.key.as_str() {
            "f" => 'f',
            "m" => 'm',
            "enter" => 's',
            "q" => 'q',
            _ => return false,
        };
        if !(m.control && m.alt) {
            return false;
        }
        self.release();
        if !e.is_held {
            let _ = self.ui.unbounded_send(Ui::Hotkey(hotkey));
        }
        true
    }

    pub fn down(&mut self, e: &KeyDownEvent) {
        if self.shortcut(e) {
            return;
        }
        let key = &e.keystroke;
        if let Some(code) = dom_code(&key.key) {
            // A whole stroke, so a slow network cannot make the host repeat it.
            let _ = self.tx.send(key_message(0x0C, self.mods, e.is_held, &code));
            if self.mods & 2 != 0 && (code == "KeyC" || code == "KeyX") {
                let _ = self.clip.send(Clip::Pull);
            }
        } else if let Some(text) = &key.key_char {
            let mut m = vec![0x07];
            m.extend_from_slice(&(text.len() as u16).to_le_bytes());
            m.extend_from_slice(text.as_bytes());
            let _ = self.tx.send(ToNet::Input(m));
        }
    }
}

/// Clipboard changes on this computer since the program started.
pub fn change_count() -> isize {
    static COUNT: AtomicIsize = AtomicIsize::new(0);
    static START: Once = Once::new();
    struct Counter;
    impl ClipboardHandler for Counter {
        fn on_clipboard_change(&mut self) {
            COUNT.fetch_add(1, Ordering::Relaxed);
        }
    }
    START.call_once(|| {
        std::thread::spawn(|| match ClipboardWatcherContext::new() {
            Ok(mut watcher) => {
                watcher.add_handler(Counter);
                watcher.start_watch();
            }
            Err(e) => eprintln!("clipboard: {e}"),
        });
    });
    COUNT.load(Ordering::Relaxed)
}

/// Windows wakes sleeping threads every 15.6 ms unless a program asks for more.
#[cfg(windows)]
pub fn precise_timers() {
    #[link(name = "winmm")]
    unsafe extern "system" {
        fn timeBeginPeriod(ms: u32) -> u32;
    }
    // SAFETY: a plain call; Windows undoes it when the program ends.
    unsafe { timeBeginPeriod(1) };
}

/// Only macOS turns Ctrl+left click into a right click.
pub fn left_button_event() -> bool {
    false
}

pub fn raw_keyboard(_: bool) {}

pub fn in_front() -> bool {
    true
}

/// Modifiers are tracked by `Keyboard`, and other keys go as whole strokes, so nothing stays held.
#[derive(Default)]
pub struct Held;

impl Held {
    pub fn release(&self, _: &mpsc::Sender<ToNet>) {}
}

/// Game mode needs a locked pointer, which GPUI does not offer here: it stays off.
#[derive(Default)]
pub struct Game;

impl Game {
    pub fn on(&self) -> bool {
        false
    }

    pub fn set(&self, _: bool) {}

    pub fn sync(&self, _: bool, _: &mpsc::Sender<ToNet>) {}
}

#[cfg(test)]
mod tests {
    use super::*;
    use gpui::{Capslock, Keystroke};

    #[test]
    fn codes() {
        for (key, code) in [("a", "KeyA"), ("7", "Digit7"), ("!", "Digit1"), (")", "Digit0"), ("f12", "F12"), ("f", "KeyF"), ("?", "Slash"), ("up", "ArrowUp")] {
            assert_eq!(dom_code(key).as_deref(), Some(code), "{key}");
        }
        assert_eq!(dom_code("f25"), None);
        assert_eq!(dom_code("é"), None);
    }

    #[test]
    fn shift_reaches_the_host_for_symbols() {
        let (tx, rx) = mpsc::channel();
        let (ui, _events) = futures::channel::mpsc::unbounded();
        let mut keys = Keyboard::new(tx, ui, mpsc::channel().0);
        keys.modifiers(&ModifiersChangedEvent { modifiers: Modifiers::shift(), capslock: Capslock::default() });
        let keystroke = Keystroke { modifiers: Modifiers::none(), key: "!".into(), key_char: Some("!".into()) };
        keys.down(&KeyDownEvent { keystroke, is_held: false, prefer_character_input: false });
        keys.release();
        let sent: Vec<Vec<u8>> = rx.try_iter().map(|m| if let ToNet::Input(d) = m { d } else { panic!() }).collect();
        assert_eq!(sent, [&b"\x05\x01\x00\x09ShiftLeft"[..], b"\x0c\x01\x00\x06Digit1", b"\x06\x00\x00\x09ShiftLeft"]);
    }
}
