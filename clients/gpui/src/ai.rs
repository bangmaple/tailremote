//! The watching person's side of AI control (contract section 5): what the host says, and what to show for it.

use futures::channel::mpsc::{UnboundedReceiver, unbounded};
use serde_json::Value;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, mpsc};
use std::time::{Duration, Instant};

use crate::api::Api;

const STATUS_EVERY: Duration = Duration::from_secs(5);

#[derive(Clone, Default, PartialEq, Debug)]
pub struct State {
    pub session: Option<Session>,
    pub ask: Option<Ask>,
}

#[derive(Clone, PartialEq, Debug)]
pub struct Session {
    pub id: String,
    pub name: String,
    pub address: String,
    pub state: String,
    pub text: String,
    /// Where the current step points, 0..=1 each way.
    pub at: Option<(f32, f32)>,
}

#[derive(Clone, PartialEq, Debug)]
pub struct Ask {
    pub id: String,
    pub text: String,
}

/// One line of plain text, at most `max` characters: nothing that breaks lines or reorders them.
fn plain(value: &Value, max: usize) -> String {
    let hidden = |c: char| matches!(c, '\u{200b}'..='\u{200f}' | '\u{2028}'..='\u{202e}' | '\u{2060}'..='\u{2069}' | '\u{feff}');
    let mut chars = value.as_str().unwrap_or_default().chars().filter(|&c| !hidden(c)).map(|c| if c.is_control() { ' ' } else { c });
    let mut out: String = chars.by_ref().take(max).collect();
    if chars.next().is_some() {
        out.push('…');
    }
    out
}

/// An id is sent back to the host, so it is taken whole or not at all.
fn id(value: &Value) -> Option<String> {
    value.as_str().filter(|s| !s.is_empty() && s.len() <= 128).map(String::from)
}

impl State {
    /// The answer of `GET /api/ai`.
    pub fn parse(v: &Value) -> State {
        let s = &v["session"];
        let coordinate = |v: &Value| v.as_f64().filter(|v| (0.0..=1.0).contains(v)).map(|v| v as f32);
        State {
            session: id(&s["id"]).map(|id| Session {
                id,
                name: plain(&s["name"], 64),
                address: plain(&s["address"], 64),
                state: plain(&s["state"], 16),
                text: plain(&s["text"], 200),
                at: coordinate(&s["x"]).zip(coordinate(&s["y"])),
            }),
            ask: id(&v["ask"]["id"]).map(|id| Ask { id, text: plain(&v["ask"]["text"], 300) }),
        }
    }

    /// What the person has to answer now: a new AI first, then its question.
    pub fn dialog(&self) -> Option<Dialog> {
        if let Some(s) = self.session.as_ref().filter(|s| s.state == "waiting") {
            let text = format!("“{}” at {} wants to see and control this computer.", s.name, s.address);
            return Some(Dialog { id: s.id.clone(), title: "Allow AI control?".into(), text });
        }
        let ask = self.ask.as_ref()?;
        let name = self.session.as_ref().map_or("The AI", |s| &s.name);
        Some(Dialog { id: ask.id.clone(), title: format!("{name} asks"), text: ask.text.clone() })
    }
}

#[derive(PartialEq, Debug)]
pub struct Dialog {
    pub id: String,
    pub title: String,
    pub text: String,
}

impl Session {
    /// What the bar says after the name.
    pub fn line(&self) -> String {
        match self.state.as_str() {
            "waiting" => "waiting for your answer".into(),
            "paused" => "paused".into(),
            "yielding" => format!("waiting for you · {}", self.text),
            _ => self.text.clone(),
        }
    }

    /// The label and the `do` of the Pause/Resume button.
    pub fn pause(&self) -> (&'static str, &'static str) {
        if self.state == "paused" { ("Resume", "resume") } else { ("Pause", "pause") }
    }
}

fn interval(state: &State) -> Duration {
    Duration::from_secs(if state.session.is_some() { 1 } else { 5 })
}

/// Reads the host on its own thread. Sends each change; anything on the sender reads again at once.
/// `gamepad` follows whether the host can make a pad now.
pub fn watch(api: Api, gamepad: Arc<AtomicBool>) -> (UnboundedReceiver<State>, mpsc::Sender<()>) {
    let (tx, rx) = unbounded();
    let (wake, woken) = mpsc::channel();
    std::thread::spawn(move || {
        let (mut shown, mut supported, mut read) = (State::default(), false, None::<Instant>);
        loop {
            if read.is_none_or(|t| t.elapsed() >= STATUS_EVERY) {
                let status = api.get_json("/api/status").unwrap_or_default();
                supported = status["aiControl"].is_string();
                gamepad.store(status["gamepad"] == true, Ordering::Relaxed);
                read = Some(Instant::now());
            }
            // A host that does not answer shows nothing: a stale dialog would keep the keyboard.
            let state = if supported { api.get_json("/api/ai").map(|v| State::parse(&v)).unwrap_or_default() } else { State::default() };
            if state != shown {
                shown = state.clone();
                if tx.unbounded_send(state).is_err() {
                    break;
                }
            }
            if woken.recv_timeout(interval(&shown)) == Err(mpsc::RecvTimeoutError::Disconnected) {
                break;
            }
        }
    });
    (rx, wake)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn session(state: &str) -> Value {
        json!({"mode": "ask", "session": {"id": "s1", "name": "Claude", "address": "100.64.0.1", "seconds": 4, "state": state, "text": "Open the menu", "x": 0.5, "y": 1, "stepSeconds": 1}, "ask": null})
    }

    #[test]
    fn nothing_to_show() {
        for v in [json!({"mode": "on", "session": null, "ask": null}), json!({}), json!([1]), json!({"session": {"id": 7}, "ask": {"id": ""}})] {
            let state = State::parse(&v);
            assert_eq!((state.dialog(), state), (None, State::default()), "{v}");
        }
        assert_eq!(interval(&State::default()), Duration::from_secs(5));
    }

    #[test]
    fn bar_and_marker() {
        let state = State::parse(&session("active"));
        assert_eq!(interval(&state), Duration::from_secs(1));
        assert_eq!(state.dialog(), None);
        let s = state.session.unwrap();
        assert_eq!((s.line().as_str(), s.at, s.pause()), ("Open the menu", Some((0.5, 1.0)), ("Pause", "pause")));
        assert_eq!(State::parse(&session("paused")).session.unwrap().pause(), ("Resume", "resume"));
        for bad in [json!(null), json!(1.5), json!(-0.1), json!("0.5")] {
            let mut v = session("active");
            v["session"]["x"] = bad;
            assert_eq!(State::parse(&v).session.unwrap().at, None);
        }
    }

    #[test]
    fn dialogs() {
        let waiting = State::parse(&session("waiting")).dialog().unwrap();
        assert_eq!(waiting.id, "s1");
        assert!(waiting.text.contains("Claude") && waiting.text.contains("100.64.0.1"));
        let mut v = session("active");
        v["ask"] = json!({"id": "a1", "text": "Delete the folder?", "seconds": 3});
        let ask = State::parse(&v).dialog().unwrap();
        assert_eq!((ask.id.as_str(), ask.title.as_str(), ask.text.as_str()), ("a1", "Claude asks", "Delete the folder?"));
    }

    #[test]
    fn host_text_is_cut_and_plain() {
        assert_eq!(plain(&json!("a\nb\u{202e}c\u{7}"), 10), "a bc ");
        assert_eq!(plain(&json!("é".repeat(500)), 300), format!("{}…", "é".repeat(300)));
        assert_eq!(plain(&json!("abc"), 3), "abc");
        assert_eq!(plain(&json!({}), 3), "");
    }
}
