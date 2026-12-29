#![cfg_attr(windows, windows_subsystem = "windows")]

mod ai;
mod api;
#[cfg(target_os = "macos")]
mod camera;
mod clipboard;
#[cfg_attr(target_os = "macos", path = "decoder_mac.rs")]
#[cfg_attr(not(target_os = "macos"), path = "decoder_pc.rs")]
mod decoder;
mod gamepad;
#[cfg(target_os = "macos")]
mod h264;
mod mcp;
mod media;
mod net;
/// Keyboard, pointer and clipboard details of this operating system.
#[cfg_attr(target_os = "macos", path = "mac.rs")]
#[cfg_attr(not(target_os = "macos"), path = "pc.rs")]
mod os;
#[cfg_attr(target_os = "macos", path = "video_mac.rs")]
#[cfg_attr(not(target_os = "macos"), path = "video_pc.rs")]
mod video;

use futures::StreamExt;
use futures::channel::mpsc::{UnboundedSender, unbounded};
use gpui::prelude::FluentBuilder;
use gpui::*;
use std::collections::BTreeSet;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, mpsc};
use std::time::{Duration, Instant};

use api::{Api, Entry};
use clipboard::Clip;
use net::{Switches, ToNet, Ui};
use os::Held;

const DEFAULT_HOST: &str = match option_env!("TAILREMOTE_HOST") {
    Some(host) => host,
    None => "https://host.example.ts.net:7443",
};
const BAR: f32 = 32.0;
/// A dialog ignores clicks this long, so one aimed at the remote computer cannot answer it.
const ARM: Duration = Duration::from_millis(500);

/// The video's place (left, top, width, height) in the window, letterboxed like object-fit: contain.
fn picture_rect(origin_y: f32, area: (f32, f32), video: (f32, f32)) -> (f32, f32, f32, f32) {
    let scale = (area.0 / video.0).min(area.1 / video.1);
    let (w, h) = (video.0 * scale, video.1 * scale);
    ((area.0 - w) / 2.0, origin_y + (area.1 - h) / 2.0, w, h)
}

/// Where a window point lands in the video (0..=65535 each way).
fn to_video(point: (f32, f32), origin_y: f32, area: (f32, f32), video: (f32, f32)) -> (u16, u16) {
    let (left, top, w, h) = picture_rect(origin_y, area, video);
    let x = (point.0 - left) / w;
    let y = (point.1 - top) / h;
    let u = |v: f32| (v.clamp(0.0, 1.0) * 65535.0) as u16;
    (u(x), u(y))
}

struct Pane {
    path: String,
    entries: Vec<Entry>,
    picked: BTreeSet<usize>,
}

fn local_list(path: &str) -> api::Result<(String, Vec<Entry>)> {
    let path = std::path::absolute(path)?;
    let mut entries: Vec<Entry> = std::fs::read_dir(&path)?
        .flatten()
        .filter_map(|e| {
            let m = std::fs::metadata(e.path()).ok()?;
            Some(Entry { name: e.file_name().into_string().ok()?, dir: m.is_dir(), size: m.len() })
        })
        .collect();
    entries.sort_by_key(|e| (!e.dir, e.name.to_lowercase()));
    Ok((path.to_string_lossy().into_owned(), entries))
}

/// The path of `name` inside `folder`: this computer's way on side 0, the host's on side 1.
fn child(side: usize, folder: &str, name: &str) -> String {
    if side == 0 {
        return PathBuf::from(folder).join(name).to_string_lossy().into_owned();
    }
    format!("{}/{name}", folder.trim_end_matches('/'))
}

/// What the file window shows; index 0 is this computer, 1 the host.
struct Files {
    panes: [Pane; 2],
}

struct View {
    api: Api,
    tx: mpsc::Sender<ToNet>,
    ui: UnboundedSender<Ui>,
    clip: mpsc::Sender<Clip>,
    switches: Switches,
    held: Arc<Held>,
    game: Arc<os::Game>,
    /// Game mode as the last notification announced it, and that notification until it expires.
    seen: [bool; 3],
    banner: Option<(&'static str, &'static str, Task<()>)>,
    /// Set while the keyboard belongs to this window's own widgets.
    local_keys: Arc<AtomicBool>,
    active: Arc<AtomicBool>,
    /// Size of the host's picture, and the view under this window that shows it.
    picture: Option<(usize, usize)>,
    #[cfg(target_os = "macos")]
    backdrop: Option<objc2::rc::Retained<objc2_app_kit::NSView>>,
    #[cfg(not(target_os = "macos"))]
    keys: os::Keyboard,
    #[cfg(not(target_os = "macos"))]
    focus: FocusHandle,
    /// The picture on screen; its texture is freed when the next one replaces it.
    #[cfg(not(target_os = "macos"))]
    shown: Option<Arc<RenderImage>>,
    status: String,
    cursor: CursorStyle,
    files: Option<Files>,
    bar_shown: bool,
    seq: u32,
    /// Mouse buttons the host was told are down, one bit each.
    pressed: u8,
    ai: ai::State,
    /// The open dialog's id and when it appeared.
    asked: Option<(String, Instant)>,
    ai_wake: mpsc::Sender<()>,
}

impl View {
    fn new(window: &mut Window, cx: &mut Context<Self>) -> Self {
        let host = std::env::args().skip(1).find(|a| !a.starts_with("--")).unwrap_or_else(|| DEFAULT_HOST.into());
        let api = Api::new(&host);
        let (tx, rx) = mpsc::channel();
        let (ui, mut events) = unbounded();
        let (clip, clip_rx) = mpsc::channel();
        let switches = Switches::default();
        switches.mic.store(true, Ordering::Relaxed);
        switches.camera.store(std::env::args().any(|a| a == "--camera"), Ordering::Relaxed);
        let held: Arc<Held> = Default::default();
        let game = switches.game.clone();
        let local_keys: Arc<AtomicBool> = Default::default();
        let active = Arc::new(AtomicBool::new(true));

        net::start(api.clone(), tx.clone(), rx, ui.clone(), switches.clone());
        #[cfg(target_os = "macos")]
        let backdrop = objc2::MainThreadMarker::new().and_then(|mtm| {
            let handle = raw_window_handle::HasWindowHandle::window_handle(window).ok()?;
            let raw_window_handle::RawWindowHandle::AppKit(appkit) = handle.as_raw() else { return None };
            // SAFETY: GPUI's view, alive as long as its window.
            let view: &objc2_app_kit::NSView = unsafe { appkit.ns_view.cast().as_ref() };
            switches.screen.attach(view, mtm)
        });
        #[cfg(not(target_os = "macos"))]
        let (keys, focus) = (os::Keyboard::new(tx.clone(), ui.clone(), clip.clone()), cx.focus_handle());
        #[cfg(not(target_os = "macos"))]
        window.focus(&focus, cx);
        #[cfg(target_os = "macos")]
        os::capture_keyboard(tx.clone(), ui.clone(), clip.clone(), local_keys.clone(), held.clone(), game.clone());
        clipboard::clipboard_sync(api.clone(), ui.clone(), clip_rx, active.clone());
        let pads: Arc<AtomicBool> = Default::default();
        gamepad::start(tx.clone(), active.clone(), pads.clone());
        let (mut states, ai_wake) = ai::watch(api.clone(), pads);
        cx.spawn(async move |this, cx| {
            while let Some(state) = states.next().await {
                let ok = this.update(cx, |view, cx| {
                    view.set_ai(state);
                    cx.notify();
                });
                if ok.is_err() {
                    break;
                }
            }
        })
        .detach();

        cx.spawn(async move |this, cx| {
            loop {
                cx.background_executor().timer(std::time::Duration::from_millis(100)).await;
                if this.update(cx, |view, _| view.sync_game()).is_err() {
                    break;
                }
            }
        })
        .detach();

        cx.observe_window_activation(window, |this, window, cx| {
            let on = window.is_window_active();
            this.active.store(on, Ordering::Relaxed);
            os::raw_keyboard(on);
            if !on {
                this.held.release(&this.tx);
                #[cfg(not(target_os = "macos"))]
                this.keys.release();
                this.game.sync(false, &this.tx);
                cx.notify();
            }
            let _ = this.clip.send(if on { Clip::Push } else { Clip::Pull });
        })
        .detach();

        cx.spawn_in(window, async move |this, cx| {
            while let Some(event) = events.next().await {
                let ok = this.update_in(cx, |view, window, cx| {
                    view.apply(event, window);
                    while let Ok(more) = events.try_recv() {
                        view.apply(more, window);
                    }
                    cx.notify();
                });
                if ok.is_err() {
                    break;
                }
            }
        })
        .detach();

        View {
            api, tx, ui, clip, switches, held, game, local_keys, active,
            seen: [false, true, false],
            banner: None,
            picture: None,
            #[cfg(target_os = "macos")]
            backdrop,
            #[cfg(not(target_os = "macos"))]
            keys,
            #[cfg(not(target_os = "macos"))]
            focus,
            #[cfg(not(target_os = "macos"))]
            shown: None,
            status: "Connecting…".into(),
            cursor: CursorStyle::Arrow,
            files: None,
            bar_shown: false,
            seq: 0,
            pressed: 0,
            ai: Default::default(),
            asked: None,
            ai_wake,
        }
    }

    fn apply(&mut self, event: Ui, window: &mut Window) {
        match event {
            Ui::Size(width, height) => self.picture = Some((width, height)),
            Ui::Status(s) => self.status = s,
            Ui::Cursor(name) => {
                self.cursor = match name.as_str() {
                    "pointer" => CursorStyle::PointingHand,
                    "text" => CursorStyle::IBeam,
                    "crosshair" => CursorStyle::Crosshair,
                    "grab" => CursorStyle::OpenHand,
                    "grabbing" | "move" => CursorStyle::ClosedHand,
                    "not-allowed" => CursorStyle::OperationNotAllowed,
                    "ns-resize" | "n-resize" | "s-resize" => CursorStyle::ResizeUpDown,
                    "ew-resize" | "e-resize" | "w-resize" => CursorStyle::ResizeLeftRight,
                    "col-resize" => CursorStyle::ResizeColumn,
                    "row-resize" => CursorStyle::ResizeRow,
                    "nwse-resize" | "nw-resize" | "se-resize" => CursorStyle::ResizeUpLeftDownRight,
                    "nesw-resize" | "ne-resize" | "sw-resize" => CursorStyle::ResizeUpRightDownLeft,
                    _ => CursorStyle::Arrow,
                }
            }
            Ui::Hotkey('f') => self.toggle_files(),
            Ui::Hotkey('m') => {
                self.switches.mic.fetch_xor(true, Ordering::Relaxed);
            }
            Ui::Hotkey('s') => window.toggle_fullscreen(),
            Ui::Hotkey('g') => self.toggle_game(),
            Ui::Hotkey('c') => {
                self.switches.camera.fetch_xor(true, Ordering::Relaxed);
            }
            Ui::Hotkey('q') => {
                std::thread::sleep(std::time::Duration::from_millis(50)); // let the key-ups leave
                self.game.set(false);
                self.game.sync(false, &self.tx);
                window.remove_window();
            }
            Ui::Hotkey(_) => {}
        }
    }

    fn toggle_game(&mut self) {
        if self.files.is_none() {
            self.game.set(!self.game.on());
            self.sync_game();
        }
    }

    /// The Files panel and a dialog need the pointer, so game mode waits while one is open.
    fn sync_game(&self) {
        self.game.sync(self.files.is_none() && self.asked.is_none() && os::in_front(), &self.tx);
    }

    fn sync_local_keys(&self) {
        self.local_keys.store(self.files.is_some() || self.asked.is_some(), Ordering::Relaxed);
    }

    /// A dialog takes the keyboard, so the host is first told to let go of every key.
    fn set_ai(&mut self, state: ai::State) {
        let id = state.dialog().map(|d| d.id);
        self.ai = state;
        if id.as_ref() == self.asked.as_ref().map(|a| &a.0) {
            return;
        }
        if id.is_some() {
            self.held.release(&self.tx);
            #[cfg(not(target_os = "macos"))]
            self.keys.release();
        }
        self.asked = id.map(|id| (id, Instant::now()));
        self.sync_local_keys();
        self.sync_game();
    }

    /// `POST /api/ai`, off the window's thread.
    fn tell_ai(&self, body: serde_json::Value) {
        let (api, ui, wake) = (self.api.clone(), self.ui.clone(), self.ai_wake.clone());
        std::thread::spawn(move || {
            if let Err(e) = api.post_json("/api/ai", &body) {
                let _ = ui.unbounded_send(Ui::Status(format!("AI control: {e}")));
            }
            let _ = wake.send(());
        });
    }

    fn answer(&self, what: &str) {
        if let Some((id, since)) = &self.asked {
            if since.elapsed() >= ARM {
                self.tell_ai(serde_json::json!({ "do": what, "id": id }));
            }
        }
    }

    /// Height of the rows above the picture: the toolbar, then the AI bar.
    fn top(&self, window: &Window) -> f32 {
        let toolbar = if window.is_fullscreen() { 0.0 } else { BAR };
        toolbar + if self.ai.session.is_some() { BAR } else { 0.0 }
    }

    fn toggle_files(&mut self) {
        if self.files.take().is_none() {
            let home = std::env::home_dir().map_or("/".into(), |h| h.to_string_lossy().into_owned());
            let empty = || Pane { path: String::new(), entries: Vec::new(), picked: BTreeSet::new() };
            self.files = Some(Files { panes: [empty(), empty()] });
            self.open(0, home);
            self.open(1, String::new());
        }
        self.sync_local_keys();
        self.sync_game();
        self.held.release(&self.tx);
    }

    // shortcut: folder listing blocks the window for one round trip; move to a task if the host is far.
    fn open(&mut self, side: usize, path: String) {
        let listed = if side == 0 { local_list(&path) } else { self.api.list(&path) };
        match (listed, self.files.as_mut()) {
            (Ok((path, entries)), Some(f)) => f.panes[side] = Pane { path, entries, picked: BTreeSet::new() },
            (Err(e), _) => self.status = format!("Files: {e}"),
            _ => {}
        }
    }

    /// Copies the picked entries of `from` into the folder shown on the other side.
    fn transfer(&mut self, from: usize) {
        let Some(files) = &self.files else { return };
        let source = &files.panes[from];
        let target = files.panes[1 - from].path.clone();
        let picked: Vec<(String, bool)> = source
            .picked
            .iter()
            .filter_map(|&i| source.entries.get(i))
            .map(|e| (child(from, &source.path, &e.name), e.dir))
            .collect();
        if picked.is_empty() {
            return;
        }
        self.run_transfer(move |api, progress| {
            for (path, dir) in &picked {
                if from == 0 {
                    api.upload(path.as_ref(), "folder", &target, progress)?;
                } else {
                    api.download(path, *dir, target.as_ref(), progress)?;
                }
            }
            Ok(())
        });
    }

    fn run_transfer(&self, work: impl FnOnce(&Api, &dyn Fn(&str)) -> api::Result<()> + Send + 'static) {
        let api = self.api.clone();
        let ui = self.ui.clone();
        std::thread::spawn(move || {
            let note = |s: String| {
                let _ = ui.unbounded_send(Ui::Status(s));
            };
            let progress = |name: &str| note(format!("Transferring {name}"));
            match work(&api, &progress) {
                Ok(()) => note("Transfer finished. Press ⟳ to refresh.".into()),
                Err(e) => note(format!("Transfer failed: {e}")),
            }
        });
    }

    fn pointer(&mut self, op: u8, button: Option<u8>, position: Point<Pixels>, m: Modifiers, window: &Window) -> Option<Vec<u8>> {
        let (width, height) = self.picture?;
        let video = (width as f32, height as f32);
        let size = window.viewport_size();
        let top = self.top(window);
        let area = (f32::from(size.width), f32::from(size.height) - top);
        let (x, y) = to_video((f32::from(position.x), f32::from(position.y)), top, area, video);
        self.seq = self.seq.wrapping_add(1).max(1);
        let mut msg = vec![op, os::wire_mods(m.shift, m.control, m.alt, m.platform)];
        msg.extend(button);
        msg.extend_from_slice(&x.to_le_bytes());
        msg.extend_from_slice(&y.to_le_bytes());
        msg.extend_from_slice(&self.seq.to_le_bytes());
        Some(msg)
    }

    fn button(&mut self, op: u8, mut b: MouseButton, position: Point<Pixels>, mut m: Modifiers, window: &Window) {
        // GPUI turns Ctrl+left click into a right click; the Linux host needs the Ctrl+click itself.
        if b == MouseButton::Right && os::left_button_event() {
            (b, m.control) = (MouseButton::Left, true);
        }
        let number = match b {
            MouseButton::Left => 0,
            MouseButton::Middle => 1,
            MouseButton::Right => 2,
            _ => return,
        };
        // A release that was never pressed on the picture ends a click on a bar or dialog.
        let bit = 1 << number;
        if op == 0x02 {
            self.pressed |= bit;
        } else if self.pressed & bit == 0 {
            return;
        } else {
            self.pressed &= !bit;
        }
        if let Some(msg) = self.pointer(op, Some(number), position, m, window) {
            let _ = self.tx.send(ToNet::Input(msg));
        }
    }

    fn scroll(&mut self, e: &ScrollEvent, window: &Window) {
        let Some(at) = self.pointer(0x04, None, e.position, e.modifiers, window) else { return };
        let (dx, dy, pixels) = match e.delta {
            ScrollDelta::Pixels(p) => (f32::from(p.x), f32::from(p.y), true),
            ScrollDelta::Lines(l) => (l.x, l.y, false),
        };
        // [op, mods, flags, x, y, dx, dy]; the host follows the DOM sign, GPUI is the opposite.
        // A locked pointer stays where the game put it, so do not send a position.
        let position = if self.game.on() { 0 } else { 2 };
        let mut msg = vec![0x04, at[1], position | pixels as u8];
        msg.extend_from_slice(&at[2..6]);
        msg.extend_from_slice(&(-dx).to_le_bytes());
        msg.extend_from_slice(&(-dy).to_le_bytes());
        let _ = self.tx.send(ToNet::Input(msg));
    }
}

fn button(id: &'static str, label: impl Into<SharedString>) -> Stateful<Div> {
    div()
        .id(id)
        .px_2()
        .rounded_md()
        .bg(rgb(0x3a3d44))
        .hover(|s| s.bg(rgb(0x50545d)))
        .cursor_pointer()
        .child(label.into())
}

impl View {
    fn bar(&self, cx: &mut Context<Self>) -> Div {
        let mic = self.switches.mic.load(Ordering::Relaxed);
        let muted = self.switches.muted.load(Ordering::Relaxed);
        div()
            .h(px(BAR))
            .w_full()
            .flex()
            .items_center()
            .gap_2()
            .px_2()
            .bg(rgb(0x202226))
            .child(div().flex_1().overflow_hidden().child(self.status.clone()))
            .child(button("files", format!("Files {}F", os::CHORD)).on_click(cx.listener(|this, _, _, cx| {
                this.toggle_files();
                cx.notify();
            })))
            // Locking the pointer and reading the camera are written for macOS only.
            .when(cfg!(target_os = "macos"), |bar| {
                bar.child(button("game", if self.game.on() { "Game on ⌃⌥G" } else { "Game ⌃⌥G" }).on_click(cx.listener(|this, _, _, cx| {
                    this.toggle_game();
                    cx.notify();
                })))
                .child(button("camera", if self.switches.camera_live.load(Ordering::Relaxed) { "Camera live ⌃⌥C" } else if self.switches.camera.load(Ordering::Relaxed) { "Camera ready ⌃⌥C" } else { "Camera off ⌃⌥C" }).on_click(cx.listener(|this, _, _, cx| {
                    this.switches.camera.fetch_xor(true, Ordering::Relaxed);
                    cx.notify();
                })))
            })
            .child(button("mic", if mic { "Mic on" } else { "Mic off" }).on_click(cx.listener(|this, _, _, cx| {
                this.switches.mic.fetch_xor(true, Ordering::Relaxed);
                cx.notify();
            })))
            .child(button("sound", if muted { "Sound off" } else { "Sound on" }).on_click(cx.listener(|this, _, _, cx| {
                this.switches.muted.fetch_xor(true, Ordering::Relaxed);
                cx.notify();
            })))
            .child(button("again", "Reconnect").on_click(cx.listener(|this, _, _, _| {
                let _ = this.tx.send(ToNet::Reconnect);
            })))
            .child(button("full", format!("Full screen {}↩", os::CHORD)).on_click(|_, window, _| window.toggle_fullscreen()))
    }

    fn pane(&self, side: usize, cx: &mut Context<Self>) -> Div {
        let pane = &self.files.as_ref().unwrap().panes[side];
        let (up, refresh, send, title) = if side == 0 {
            ("up0", "re0", "send0", os::HERE)
        } else {
            ("up1", "re1", "send1", "Host")
        };
        let parent = if side == 0 {
            PathBuf::from(&pane.path).parent().map(|p| p.to_string_lossy().into_owned())
        } else {
            pane.path.rsplit_once('/').map(|(up, _)| if up.is_empty() { "/".into() } else { up.to_string() })
        };
        let path = pane.path.clone();
        div()
            .flex_1()
            .min_w_0()
            .h_full()
            .flex()
            .flex_col()
            .gap_1()
            .p_2()
            .child(div().child(format!("{title}: {}", pane.path)))
            .child(
                div()
                    .flex()
                    .gap_2()
                    .child(button(up, "↑ Up").on_click(cx.listener(move |this, _, _, cx| {
                        if let Some(p) = &parent {
                            this.open(side, p.clone());
                            cx.notify();
                        }
                    })))
                    .child(button(refresh, "⟳").on_click(cx.listener(move |this, _, _, cx| {
                        this.open(side, path.clone());
                        cx.notify();
                    })))
                    .child(button(send, if side == 0 { "Send →" } else { "← Receive" }).on_click(cx.listener(
                        move |this, _, _, _| this.transfer(side),
                    ))),
            )
            .child(
                uniform_list(
                    if side == 0 { "local" } else { "host" },
                    pane.entries.len(),
                    cx.processor(move |this: &mut View, range: std::ops::Range<usize>, _, cx| {
                        let Some(files) = &this.files else { return Vec::new() };
                        let pane = &files.panes[side];
                        range
                            .filter_map(|i| pane.entries.get(i).map(|e| (i, e)))
                            .map(|(i, e)| {
                                let label = if e.dir { format!("📁 {}", e.name) } else { format!("{}  ({} KB)", e.name, e.size.div_ceil(1024)) };
                                div()
                                    .id(i)
                                    .px_2()
                                    .w_full()
                                    .whitespace_nowrap()
                                    .when(pane.picked.contains(&i), |d| d.bg(rgb(0x2b5ea8)))
                                    .child(label)
                                    .on_click(cx.listener(move |this, ev: &ClickEvent, _, cx| {
                                        let Some(pane) = this.files.as_mut().map(|f| &mut f.panes[side]) else { return };
                                        let Some(e) = pane.entries.get(i) else { return };
                                        if ev.click_count() > 1 && e.dir {
                                            let next = child(side, &pane.path, &e.name);
                                            this.open(side, next);
                                        } else if !pane.picked.remove(&i) {
                                            pane.picked.insert(i);
                                        }
                                        cx.notify();
                                    }))
                            })
                            .collect()
                    }),
                )
                .flex_1(),
            )
    }
}

impl View {
    fn ai_bar(&self, session: &ai::Session, cx: &mut Context<Self>) -> Div {
        let (label, what) = session.pause();
        div()
            .h(px(BAR))
            .w_full()
            .flex_none()
            .flex()
            .items_center()
            .gap_2()
            .px_2()
            .bg(rgb(0x3b2f14))
            .child(div().flex_none().max_w(px(240.)).truncate().font_weight(FontWeight::SEMIBOLD).child(format!("AI: {}", session.name)))
            .child(div().flex_1().min_w_0().truncate().child(session.line()))
            .when(session.state != "waiting", |bar| {
                bar.child(button("ai-pause", label).on_click(cx.listener(move |this, _, _, _| this.tell_ai(serde_json::json!({ "do": what })))))
            })
            .child(button("ai-stop", "Stop").on_click(cx.listener(|this, _, _, _| this.tell_ai(serde_json::json!({ "do": "stop" })))))
    }

    /// The marker of the AI's current step, then the dialog over everything below the bars.
    fn ai_overlay(&self, mut root: Div, window: &Window, cx: &mut Context<Self>) -> Div {
        let top = self.top(window);
        let at = self.ai.session.as_ref().and_then(|s| s.at);
        if let (Some(at), Some((width, height)), None) = (at, self.picture, &self.files) {
            let size = window.viewport_size();
            let area = (f32::from(size.width), f32::from(size.height) - top);
            let (left, above, w, h) = picture_rect(top, area, (width as f32, height as f32));
            let marker = div().size(px(20.)).rounded_full().border_2().border_color(rgb(0xffb020)).bg(rgba(0xffb02040));
            root = root.child(div().absolute().left(px(left + at.0 * w - 10.)).top(px(above + at.1 * h - 10.)).child(marker));
        }
        let Some(dialog) = self.ai.dialog() else { return root };
        // The buttons take no keyboard focus, so no key answers this.
        let card = div()
            .w(px(420.))
            .max_w_full()
            .flex()
            .flex_col()
            .gap_3()
            .p_4()
            .rounded_lg()
            .border_1()
            .border_color(rgba(0xffffff26))
            .bg(rgb(0x2a2a2e))
            .shadow_lg()
            .child(div().truncate().font_weight(FontWeight::SEMIBOLD).child(dialog.title))
            .child(div().w_full().line_clamp(10).child(dialog.text))
            .child(
                div()
                    .flex()
                    .justify_end()
                    .gap_2()
                    .child(button("ai-deny", "Deny").on_click(cx.listener(|this, _, _, _| this.answer("deny"))))
                    .child(button("ai-allow", "Allow").on_click(cx.listener(|this, _, _, _| this.answer("allow")))),
            );
        let scrim = div().absolute().top(px(top)).bottom_0().left_0().right_0().flex().items_center().justify_center().bg(rgba(0x00000080));
        root.child(scrim.occlude().child(card))
    }
}

impl Render for View {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        // The activation observer does not run for the window's first focus.
        os::raw_keyboard(window.is_window_active());
        let full = window.is_fullscreen();
        let mut video = div()
            .id("video")
            .flex_1()
            .w_full()
            .min_h_0()
            .cursor(self.cursor)
            .on_any_mouse_down(cx.listener(|this, e: &MouseDownEvent, window, _| {
                this.button(0x02, e.button, e.position, e.modifiers, window)
            }))
            .on_mouse_move(cx.listener(|this, e: &MouseMoveEvent, window, cx| {
                // In full screen the toolbar appears below the AI bar.
                let y = f32::from(e.position.y) - if window.is_fullscreen() { this.top(window) } else { 0.0 };
                let show = window.is_fullscreen() && (y < 3.0 || (this.bar_shown && y < BAR));
                if show != this.bar_shown {
                    this.bar_shown = show;
                    cx.notify();
                }
                if let Some(msg) = this.pointer(0x01, None, e.position, e.modifiers, window) {
                    let dragging = e.pressed_button.is_some();
                    let _ = this.tx.send(if dragging { ToNet::Input(msg) } else { ToNet::Mouse(msg) });
                }
            }))
            .on_scroll(cx.listener(|this, e: &ScrollEvent, window, _| this.scroll(e, window)))
            .on_drop(cx.listener(|this, paths: &ExternalPaths, _, _| {
                let paths = paths.paths().to_vec();
                this.run_transfer(move |api, progress| {
                    for p in &paths {
                        api.upload(p, "desktop", "", progress)?;
                    }
                    Ok(())
                });
            }));
        for b in [MouseButton::Left, MouseButton::Middle, MouseButton::Right] {
            video = video
                .on_mouse_up(b, cx.listener(|this, e: &MouseUpEvent, window, _| {
                    this.button(0x03, e.button, e.position, e.modifiers, window)
                }))
                .on_mouse_up_out(b, cx.listener(|this, e: &MouseUpEvent, window, _| {
                    this.button(0x03, e.button, e.position, e.modifiers, window)
                }));
        }
        #[cfg(not(target_os = "macos"))]
        {
            if let Some(next) = self.switches.screen.latest() {
                if let Some(old) = self.shown.replace(next) {
                    let _ = window.drop_image(old);
                }
            }
            video = video
                .bg(rgb(0x000000))
                .children(self.shown.clone().map(|picture| img(picture).size_full().object_fit(ObjectFit::Contain)));
        }
        #[cfg(target_os = "macos")]
        if let (Some(view), Some(mtm)) = (&self.backdrop, objc2::MainThreadMarker::new()) {
            // The picture's view fills the window below the toolbar.
            let parent = unsafe { view.superview() };
            if let Some(bounds) = parent.map(|p| p.bounds()) {
                let top = self.top(window) as f64;
                let mut frame = bounds;
                frame.size.height -= top;
                view.setFrame(frame);
                let _ = mtm;
            }
        }

        let mut root = div().size_full().flex().flex_col().relative().text_color(rgb(0xe8e8e8)).text_size(px(13.));
        #[cfg(not(target_os = "macos"))]
        if self.files.is_none() {
            root = root
                .track_focus(&self.focus)
                .on_key_down(cx.listener(|this, e: &KeyDownEvent, _, cx| {
                    // Under a dialog only this program's own shortcuts work.
                    if this.asked.is_none() {
                        this.keys.down(e);
                    } else {
                        this.keys.shortcut(e);
                    }
                    cx.stop_propagation();
                }))
                .on_modifiers_changed(cx.listener(|this, e: &ModifiersChangedEvent, _, _| {
                    if this.asked.is_none() {
                        this.keys.modifiers(e);
                    }
                }));
        } else {
            root = root.track_focus(&self.focus).on_key_down(cx.listener(|this, e: &KeyDownEvent, _, _| {
                this.keys.shortcut(e);
            }));
        }
        let ai_bar = self.ai.session.as_ref().map(|s| self.ai_bar(s, cx));
        if self.files.is_some() {
            let root = root
                .bg(rgb(0x17181b))
                .child(self.bar(cx))
                .children(ai_bar)
                .child(div().flex_1().min_h_0().w_full().flex().child(self.pane(0, cx)).child(self.pane(1, cx)));
            return self.ai_overlay(root, window, cx);
        }
        if !full {
            root = root.child(self.bar(cx));
        }
        root = root.children(ai_bar).child(video);
        let now = [
            self.game.on(),
            self.switches.mic.load(Ordering::Relaxed),
            self.switches.camera.load(Ordering::Relaxed),
        ];
        let texts = [
            ("🎮", "Game mode on · Ctrl+Win+G to exit", "Game mode off"),
            ("🎙", "Microphone on", "Microphone off"),
            ("📷", "Camera ready · records only while an app uses it", "Camera off"),
        ];
        if let Some(i) = (0..3).find(|&i| now[i] != self.seen[i]) {
            self.seen = now;
            let (icon, on, off) = texts[i];
            let text = if now[i] { on } else { off };
            let expire = cx.spawn(async move |this, cx| {
                cx.background_executor().timer(std::time::Duration::from_secs(3)).await;
                let _ = this.update(cx, |view, cx| {
                    view.banner = None;
                    cx.notify();
                });
            });
            self.banner = Some((icon, text, expire));
        }
        if let Some((icon, text, _)) = &self.banner {
            // Looks like a macOS notification: a card in the top right corner that goes away by itself.
            let card = div()
                .w(px(300.))
                .flex()
                .items_center()
                .gap_3()
                .px_3()
                .py_2()
                .rounded_lg()
                .border_1()
                .border_color(rgba(0xffffff26))
                .bg(rgba(0x2a2a2ef2))
                .shadow_lg()
                .child(div().text_size(px(24.)).child(*icon))
                .child(
                    div()
                        .flex()
                        .flex_col()
                        .child(div().font_weight(FontWeight::SEMIBOLD).child("TailRemote"))
                        .child(div().text_color(rgb(0xb8b8bd)).child(*text)),
                );
            let top = self.top(window) + 12.;
            root = root.child(div().absolute().top(px(top)).right(px(12.)).child(card));
        }
        if full && self.bar_shown {
            let below = self.top(window);
            root = root.child(div().absolute().top(px(below)).left_0().w_full().occlude().child(self.bar(cx)));
        }
        self.ai_overlay(root, window, cx)
    }
}

fn main() {
    // An MCP server over stdio, with no window.
    if std::env::args().any(|a| a == "--mcp") {
        return mcp::run();
    }
    #[cfg(windows)]
    os::precise_timers();
    gpui_platform::application().run(|cx: &mut App| {
        cx.on_window_closed(|cx, _| cx.quit()).detach();
        let options = WindowOptions {
            // On the Mac the picture shows through from the view underneath.
            #[cfg(target_os = "macos")]
            window_background: WindowBackgroundAppearance::Transparent,
            titlebar: Some(TitlebarOptions { title: Some("TailRemote".into()), ..Default::default() }),
            window_bounds: Some(WindowBounds::Fullscreen(Bounds::centered(None, size(px(1280.), px(800.)), cx))),
            ..Default::default()
        };
        cx.open_window(options, |window, cx| cx.new(|cx| View::new(window, cx))).detach_and_log_err(cx);
        cx.activate(true);
    });
}

#[cfg(test)]
mod tests {
    use super::{picture_rect, to_video};

    #[test]
    fn letterbox() {
        // 16:10 video in a wider area: bars left and right.
        assert_eq!(to_video((200.0, 32.0), 32.0, (2000.0, 1000.0), (1920.0, 1200.0)), (0, 0));
        assert_eq!(to_video((1800.0, 1032.0), 32.0, (2000.0, 1000.0), (1920.0, 1200.0)), (65535, 65535));
        assert_eq!(to_video((0.0, 0.0), 32.0, (2000.0, 1000.0), (1920.0, 1200.0)), (0, 0));
        // The AI's marker goes where the pointer mapping reads that point.
        assert_eq!(picture_rect(32.0, (2000.0, 1000.0), (1920.0, 1200.0)), (200.0, 32.0, 1600.0, 1000.0));
    }
}
