//! This computer's game pads, sent to the host as message 0x24 (contract section 4).

use gilrs::{Axis, Button, Gamepad, GamepadId, Gilrs};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, mpsc};
use std::time::{Duration, Instant};

use crate::net::ToNet;

const FASTEST: Duration = Duration::from_millis(4);
const REPEAT: Duration = Duration::from_secs(1);

/// XInput button bits.
const BUTTONS: [(Button, u16); 15] = [
    (Button::DPadUp, 0x0001),
    (Button::DPadDown, 0x0002),
    (Button::DPadLeft, 0x0004),
    (Button::DPadRight, 0x0008),
    (Button::Start, 0x0010),
    (Button::Select, 0x0020),
    (Button::LeftThumb, 0x0040),
    (Button::RightThumb, 0x0080),
    (Button::LeftTrigger, 0x0100),
    (Button::RightTrigger, 0x0200),
    (Button::Mode, 0x0400),
    (Button::South, 0x1000),
    (Button::East, 0x2000),
    (Button::West, 0x4000),
    (Button::North, 0x8000),
];

#[derive(Clone, Copy, Default)]
struct Pad {
    buttons: u16,
    /// Left and right trigger, 0..=1.
    triggers: [f32; 2],
    /// Left x, y and right x, y, -1..=1, up positive.
    sticks: [f32; 4],
}

/// The 15 bytes of one pad; `None` says the pad is gone.
fn message(pad: u8, state: Option<Pad>) -> [u8; 15] {
    let mut m = [0; 15];
    m[0] = 0x24;
    m[1] = pad;
    let Some(state) = state else { return m };
    m[2] = 1;
    m[3..5].copy_from_slice(&state.buttons.to_le_bytes());
    for (i, v) in state.triggers.into_iter().enumerate() {
        m[5 + i] = (v.clamp(0.0, 1.0) * 255.0).round() as u8;
    }
    for (i, v) in state.sticks.into_iter().enumerate() {
        m[7 + 2 * i..9 + 2 * i].copy_from_slice(&((v.clamp(-1.0, 1.0) * 32767.0).round() as i16).to_le_bytes());
    }
    m
}

/// One of the host's four pads, as it was last told.
#[derive(Default)]
struct Slot(Option<([u8; 15], Instant)>);

impl Slot {
    /// The message to send now, if any. `state` is `None` for a pad that is unplugged or must be let go.
    fn update(&mut self, pad: u8, state: Option<Pad>, now: Instant) -> Option<[u8; 15]> {
        let next = message(pad, state);
        if state.is_none() {
            return self.0.take().map(|_| next);
        }
        let due = self.0.is_none_or(|(last, at)| {
            let age = now.duration_since(at);
            age >= REPEAT || (last != next && age >= FASTEST)
        });
        due.then(|| {
            self.0 = Some((next, now));
            next
        })
    }
}

fn read(g: Gamepad) -> Pad {
    let trigger = |b| g.button_data(b).map_or(0.0, |d| d.value());
    Pad {
        buttons: BUTTONS.iter().filter(|(b, _)| g.is_pressed(*b)).fold(0, |all, (_, bit)| all | bit),
        triggers: [trigger(Button::LeftTrigger2), trigger(Button::RightTrigger2)],
        sticks: [Axis::LeftStickX, Axis::LeftStickY, Axis::RightStickX, Axis::RightStickY].map(|a| g.value(a)),
    }
}

/// Sends pads while the window is `active` and the host says it can make one.
pub fn start(tx: mpsc::Sender<ToNet>, active: Arc<AtomicBool>, host: Arc<AtomicBool>) {
    std::thread::spawn(move || {
        let mut pads = match Gilrs::new() {
            Ok(pads) => pads,
            Err(e) => return eprintln!("gamepad: {e}"),
        };
        let mut ids: [Option<GamepadId>; 4] = [None; 4];
        let mut slots: [Slot; 4] = Default::default();
        loop {
            while pads.next_event().is_some() {}
            let send = active.load(Ordering::Relaxed) && host.load(Ordering::Relaxed);
            for id in &mut ids {
                *id = id.filter(|&id| pads.connected_gamepad(id).is_some());
            }
            for (id, _) in pads.gamepads() {
                if !ids.contains(&Some(id)) {
                    if let Some(free) = ids.iter_mut().find(|i| i.is_none()) {
                        *free = Some(id);
                    }
                }
            }
            for (i, slot) in slots.iter_mut().enumerate() {
                let state = ids[i].filter(|_| send).and_then(|id| pads.connected_gamepad(id)).map(read);
                if let Some(m) = slot.update(i as u8, state, Instant::now()) {
                    if tx.send(ToNet::Input(m.to_vec())).is_err() {
                        return;
                    }
                }
            }
            let busy = send && ids.iter().any(Option::is_some);
            std::thread::sleep(if busy { FASTEST } else { Duration::from_millis(100) });
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fifteen_bytes() {
        let pad = Pad { buttons: 0x1001, triggers: [1.0, 0.5], sticks: [-1.0, 1.0, 0.0, 2.0] };
        assert_eq!(message(2, Some(pad)), [0x24, 2, 1, 0x01, 0x10, 255, 128, 0x01, 0x80, 0xff, 0x7f, 0, 0, 0xff, 0x7f]);
        assert_eq!(message(3, None), [0x24, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
        assert_eq!(BUTTONS.iter().fold(0, |all, (_, bit)| all | bit), 0xf7ff);
    }

    #[test]
    fn when_to_send() {
        let mut slot = Slot::default();
        let start = Instant::now();
        let at = |ms| start + Duration::from_millis(ms);
        let rest = Some(Pad::default());
        let pressed = Some(Pad { buttons: 0x1000, ..Default::default() });
        assert_eq!(slot.update(0, None, at(0)), None, "nothing to let go");
        assert!(slot.update(0, rest, at(0)).is_some(), "plugged in");
        assert_eq!(slot.update(0, rest, at(999)), None);
        assert!(slot.update(0, rest, at(1000)).is_some(), "once per second");
        assert_eq!(slot.update(0, pressed, at(1003)), None, "too soon");
        assert!(slot.update(0, pressed, at(1004)).is_some(), "changed");
        assert_eq!(slot.update(0, None, at(1005)), Some(message(0, None)), "unplugged or focus lost, at once");
        assert_eq!(slot.update(0, None, at(3000)), None, "only once");
    }
}
