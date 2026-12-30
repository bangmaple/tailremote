//! Signaling and the WebRTC session, on their own thread.

use futures::channel::mpsc::UnboundedSender;
use serde_json::json;
use std::net::{ToSocketAddrs, UdpSocket};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::mpsc;
use std::time::{Duration, Instant};
use str0m::change::SdpAnswer;
use str0m::channel::{ChannelConfig, ChannelId, Reliability};
use str0m::format::Codec;
use str0m::media::{Direction, MediaKind};
use str0m::net::{Protocol, Receive};
use str0m::{Candidate, Event, IceConnectionState, Input, Output, Rtc, RtcConfig};

use crate::api::{Api, Result};
use crate::decoder::{self, Decoder};
use crate::media::{Speaker, microphone};

/// Messages for the host.
pub enum ToNet {
    /// Reliable, ordered channel: keys, buttons, text, microphone.
    Input(Vec<u8>),
    /// Unreliable channel: hover moves.
    Mouse(Vec<u8>),
    /// Unreliable channel for sound, so a lost piece never delays keys.
    Media(Vec<u8>),
    /// A piece of a camera frame, on the same channel.
    Camera(Vec<u8>),
    Reconnect,
}

/// Messages for the window.
pub enum Ui {
    /// A picture and when it was decoded.
    /// The host's picture has this size now; the picture itself goes straight to the screen.
    Size(usize, usize),
    Cursor(String),
    Status(String),
    /// Local shortcut pressed: 'f' files, 'm' microphone, 's' fullscreen.
    Hotkey(char),
}

#[derive(Clone, Default)]
pub struct Switches {
    pub mic: Arc<AtomicBool>,
    pub muted: Arc<AtomicBool>,
    pub camera: Arc<AtomicBool>,
    /// The camera is actually recording.
    pub camera_live: Arc<AtomicBool>,
    pub camera_behind: Arc<AtomicBool>,
    pub screen: Arc<crate::video::Screen>,
    pub game: Arc<crate::os::Game>,
}

pub fn start(api: Api, tx: mpsc::Sender<ToNet>, rx: mpsc::Receiver<ToNet>, ui: UnboundedSender<Ui>, switches: Switches) {
    str0m::crypto::from_feature_flags().install_process_default();
    let input_tx = tx.clone();
    std::thread::spawn(move || {
        microphone(switches.mic.clone(), tx);
        #[cfg(target_os = "macos")]
        crate::camera::run(switches.camera.clone(), switches.camera_live.clone(), switches.camera_behind.clone(), api.clone(), input_tx.clone());
        loop {
            let status = |s: String| {
                eprintln!("{s}");
                let _ = ui.unbounded_send(Ui::Status(s));
            };
            status("Connecting…".into());
            match session(&api, &input_tx, &rx, &ui, &switches, None) {
                Ok(()) => {
                    // Another client took this slot. Reconnecting by itself would ping-pong.
                    status("Session taken over. Click Reconnect.".into());
                    while !matches!(rx.recv(), Ok(ToNet::Reconnect) | Err(_)) {}
                }
                Err(e) => {
                    status(format!("Disconnected: {e}. Retrying…"));
                    std::thread::sleep(Duration::from_secs(2));
                    while rx.try_recv().is_ok() {}
                }
            }
        }
    });
}

/// What makes a session an AI's: it sees the video and nothing else.
pub struct Ai {
    pub agent: String,
    pub client_id: String,
    /// Takes the video in place of the window's decoder.
    pub video: mpsc::SyncSender<(Vec<u8>, bool)>,
    /// Gets the host's id of the session.
    pub session: mpsc::Sender<String>,
    /// Set when the host takes input.
    pub open: Arc<AtomicBool>,
    pub backlog: Arc<Backlog>,
}

/// Video that arrived and is not decoded yet: until it is, the newest picture shows the past.
#[derive(Default)]
pub struct Backlog {
    /// Packets may wait in the socket.
    pub unread: AtomicBool,
    /// Frames handed to the decoder and not finished.
    pub frames: AtomicUsize,
}

impl Backlog {
    pub fn is_empty(&self) -> bool {
        !self.unread.load(Ordering::SeqCst) && self.frames.load(Ordering::SeqCst) == 0
    }
}

/// Keyframes arrive as a burst that overflows the default 768 KB buffer while a frame decodes.
fn enlarge_receive_buffer(socket: &UdpSocket) {
    if let Err(e) = socket2::SockRef::from(socket).set_recv_buffer_size(4 << 20) {
        eprintln!("receive buffer: {e}");
    }
}

fn decode_video(frames_in: mpsc::Receiver<(Vec<u8>, bool)>, screen: Arc<crate::video::Screen>, ui: UnboundedSender<Ui>, ask: mpsc::Sender<ToNet>) {
    let mut decoder = Decoder::new();
    let mut asked = Instant::now();
    let mut showing = false;
    // Every 5 s: frames, bytes, lost-packet gaps, total and slowest decode.
    let (mut since, mut frames, mut bytes, mut gaps) = (Instant::now(), 0u32, 0usize, 0u32);
    let (mut total, mut slowest) = (Duration::ZERO, Duration::ZERO);
    while let Ok((data, contiguous)) = frames_in.recv() {
        let started = Instant::now();
        let result = decoder.decode(&data);
        let took = started.elapsed();
        total += took;
        slowest = slowest.max(took);
        frames += 1;
        bytes += data.len();
        gaps += !contiguous as u32;
        let secs = since.elapsed().as_secs_f32();
        if secs >= 5.0 {
            eprintln!(
                "video: {:.0} fps, {:.1} Mbps, {gaps} gaps, decode avg {:.1} ms, max {} ms",
                frames as f32 / secs,
                bytes as f32 * 8e-6 / secs,
                total.as_secs_f32() * 1000.0 / frames as f32,
                slowest.as_millis()
            );
            (since, frames, bytes, gaps, total, slowest) = (Instant::now(), 0, 0, 0, Duration::ZERO, Duration::ZERO);
        }
        if (!contiguous || result.is_err()) && asked.elapsed() > Duration::from_millis(500) {
            asked = Instant::now();
            let _ = ask.send(ToNet::Input(b"request-keyframe".to_vec()));
        }
        if let Ok(Some(frame)) = result {
            if !showing {
                showing = true;
                let _ = ask.send(ToNet::Input(b"video-ready".to_vec()));
                let _ = ui.unbounded_send(Ui::Status(String::new()));
            }
            if let Some((width, height)) = screen.show(frame.0) {
                if ui.unbounded_send(Ui::Size(width, height)).is_err() {
                    break;
                }
            }
        }
    }
}

/// Only our Linux host knows a whole key stroke (0x0C); other hosts get key down, then key up.
fn for_host(message: Vec<u8>, linux: bool) -> Vec<Vec<u8>> {
    if linux || message.first() != Some(&0x0C) {
        return vec![message];
    }
    [0x05, 0x06].map(|op| [&[op], &message[1..]].concat()).into()
}

fn send(rtc: &mut Rtc, id: ChannelId, binary: bool, data: &[u8]) {
    if let Some(mut c) = rtc.channel(id) {
        match c.write(binary, data) {
            Ok(true) => {}
            Ok(false) => eprintln!("send: buffer full, message {:#x} lost", data.first().copied().unwrap_or(0)),
            Err(e) => eprintln!("send: {e}"),
        }
    }
}

/// The same for every run on one computer, so a new session replaces that computer's old one.
fn client_id() -> String {
    let name = if cfg!(target_os = "macos") {
        return "gpui-mac".into();
    } else if cfg!(windows) {
        std::env::var("COMPUTERNAME").unwrap_or_default()
    } else {
        std::fs::read_to_string("/proc/sys/kernel/hostname").unwrap_or_default()
    };
    format!("gpui-{}-{:.24}", std::env::consts::OS, name.trim())
}

pub fn session(
    api: &Api,
    input_tx: &mpsc::Sender<ToNet>,
    rx: &mpsc::Receiver<ToNet>,
    ui: &UnboundedSender<Ui>,
    switches: &Switches,
    ai: Option<&Ai>,
) -> Result<()> {
    let info = api.get_json("/api/status")?;
    let linux = info["platform"] == "linux";
    let display = info["displays"]
        .as_array()
        .and_then(|d| d.iter().find(|d| d["primary"].as_bool() == Some(true)).or(d.first()))
        .and_then(|d| d["id"].as_str())
        .ok_or("host has no display")?
        .to_string();

    // The local address that routes to the host is our ICE candidate.
    let authority = api.base.split("://").nth(1).ok_or("bad host URL")?;
    let host = authority.rsplit_once(':').map_or((authority, 443), |(h, p)| (h, p.parse().unwrap_or(443)));
    let remote = (host.to_socket_addrs().ok())
        .and_then(|mut found| found.find(|a| a.is_ipv4()))
        .or_else(|| Some((crate::api::tailnet_ip(host.0)?, host.1).into()))
        .ok_or("host has no IPv4 address")?;
    let probe = UdpSocket::bind("0.0.0.0:0")?;
    probe.connect(remote)?;
    let socket = UdpSocket::bind((probe.local_addr()?.ip(), 0))?;
    let local = socket.local_addr()?;
    enlarge_receive_buffer(&socket);

    let mut rtc = decoder::offer(RtcConfig::new().clear_codecs().enable_opus(true, false)).build(Instant::now());
    rtc.add_local_candidate(Candidate::host(local, "udp")?);
    let mut changes = rtc.sdp_api();
    changes.add_media(MediaKind::Video, Direction::RecvOnly, None, None, None);
    if ai.is_none() {
        changes.add_media(MediaKind::Audio, Direction::RecvOnly, None, None, None);
    }
    let input = changes.add_channel_with_config(ChannelConfig { label: "input".into(), ..Default::default() });
    let mouse = changes.add_channel_with_config(ChannelConfig {
        label: "mouse".into(),
        ordered: false,
        reliability: Reliability::MaxRetransmits { retransmits: 0 },
        ..Default::default()
    });
    let media = changes.add_channel_with_config(ChannelConfig {
        label: "media".into(),
        ordered: false,
        reliability: Reliability::MaxRetransmits { retransmits: 0 },
        ..Default::default()
    });
    // Reliable: each camera picture builds on the one before it.
    let camera = changes.add_channel_with_config(ChannelConfig { label: "camera".into(), ..Default::default() });
    let (offer, pending) = changes.apply().ok_or("no offer")?;

    let mut body = json!({
        "sdp": offer.to_sdp_string(), "displayID": display, "fps": 60, "maxBitrateMbps": 50, "minBitrateMbps": 20,
        "audio": true, "redirectAudio": true, "showCursor": false, "switchDirection": false,
        "clientId": client_id(), "codec": decoder::CODEC,
    });
    if let Some(ai) = ai {
        // A few pictures a second are enough to look at, and the AI has no pointer of its own to draw.
        for (key, value) in [("agent", json!(ai.agent)), ("clientId", json!(ai.client_id)), ("fps", json!(10)),
            ("minBitrateMbps", json!(4)), ("audio", json!(false)), ("redirectAudio", json!(false)), ("showCursor", json!(true))]
        {
            body[key] = value;
        }
    }
    let answer = api.post_json("/api/offer", &body)?;
    let sdp = answer["sdp"].as_str().ok_or_else(|| answer["error"].to_string())?;
    rtc.sdp_api().accept_answer(pending, SdpAnswer::from_sdp_string(sdp)?)?;
    if let Some(ai) = ai {
        let _ = ai.session.send(answer["sessionID"].as_str().ok_or("the host named no session")?.into());
    }

    // Decoding has its own thread: a frame must never hold up keys, mouse or packets.
    let video = match ai {
        Some(ai) => ai.video.clone(),
        None => {
            let (video, frames_in) = mpsc::sync_channel(4);
            let (decoded_ui, ask) = (ui.clone(), input_tx.clone());
            let screen = switches.screen.clone();
            std::thread::spawn(move || decode_video(frames_in, screen, decoded_ui, ask));
            video
        }
    };
    let mut speaker = if ai.is_some() { None } else { Speaker::new(switches.muted.clone()) };
    let mut buf = vec![0u8; 2000];
    let mut heard = Instant::now();
    // Every 5 s: the latest the 1 ms wait for packets came back.
    let (mut since, mut late) = (Instant::now(), Duration::ZERO);

    // In game mode the pointer of this Mac is locked away, so the host says where its own is.
    let (mut open, mut told) = (false, false);
    loop {
        if open && switches.game.on() != told {
            told = !told;
            send(&mut rtc, input, true, &[0x0B, told as u8]);
            if !told {
                switches.screen.pointer(None);
            }
        }
        if switches.camera_live.load(Ordering::Relaxed) {
            let queued = rtc.channel(camera).map_or(0, |mut c| c.buffered_amount());
            switches.camera_behind.store(queued > 40_000, Ordering::Relaxed);
        }
        while let Ok(msg) = rx.try_recv() {
            match msg {
                ToNet::Input(d) => {
                    for part in for_host(d, linux) {
                        send(&mut rtc, input, true, &part);
                    }
                }
                ToNet::Mouse(d) => send(&mut rtc, mouse, true, &d),
                ToNet::Media(d) => send(&mut rtc, media, true, &d),
                ToNet::Camera(d) => send(&mut rtc, camera, true, &d),
                ToNet::Reconnect => return Err("reconnect".into()),
            }
        }
        let timeout = match rtc.poll_output()? {
            Output::Timeout(t) => t,
            Output::Transmit(t) => {
                socket.send_to(&t.contents, t.destination)?;
                continue;
            }
            Output::Event(event) => {
                match event {
                    Event::IceConnectionStateChange(IceConnectionState::Disconnected) => return Err("connection lost".into()),
                    Event::ChannelOpen(id, _) if id == input => {
                        open = true;
                        if let Some(ai) = ai {
                            ai.open.store(true, Ordering::Relaxed);
                        }
                    }
                    Event::MediaData(m) => {
                        if m.params.spec().codec == Codec::Opus {
                            if let Some(s) = speaker.as_mut() {
                                s.push(&m.data);
                            }
                        } else {
                            if let Some(ai) = ai {
                                ai.backlog.frames.fetch_add(1, Ordering::SeqCst);
                            }
                            if video.send((m.data.to_vec(), m.contiguous)).is_err() {
                                return Err("video decoder stopped".into());
                            }
                        }
                    }
                    Event::ChannelData(d) if d.binary => {
                        if let [0x23, x0, x1, y0, y1, visible] = d.data[..] {
                            if told {
                                let at = (u16::from_le_bytes([x0, x1]), u16::from_le_bytes([y0, y1]));
                                switches.screen.pointer((visible != 0).then_some(at));
                            }
                        }
                        if let [0x11, len, name @ ..] = &d.data[..] {
                            let name = &name[..name.len().min(*len as usize)];
                            let _ = ui.unbounded_send(Ui::Cursor(String::from_utf8_lossy(name).into()));
                        }
                    }
                    Event::ChannelData(d) if d.data == b"session-replaced" => return Ok(()),
                    Event::ChannelData(d) if d.data == b"display-configuration-changed" => {
                        return Err("display changed".into());
                    }
                    _ => {}
                }
                continue;
            }
        };

        if !rtc.is_alive() || heard.elapsed() > Duration::from_secs(10) {
            return Err("host stopped answering".into());
        }
        // shortcut: 1 ms poll so queued input leaves at once; use a waker if idle CPU matters.
        let wait = timeout.saturating_duration_since(Instant::now()).min(Duration::from_millis(1));
        if wait.is_zero() {
            rtc.handle_input(Input::Timeout(Instant::now()))?;
            continue;
        }
        socket.set_read_timeout(Some(wait))?;
        let waited = Instant::now();
        let received = socket.recv_from(&mut buf);
        late = late.max(waited.elapsed().saturating_sub(wait));
        if let Some(ai) = ai {
            ai.backlog.unread.store(received.is_ok(), Ordering::SeqCst);
        }
        if since.elapsed() > Duration::from_secs(5) {
            if late > Duration::from_millis(3) {
                eprintln!("input: waited up to {} ms too long", late.as_millis());
            }
            (since, late) = (Instant::now(), Duration::ZERO);
        }
        match received {
            Ok((n, source)) => {
                heard = Instant::now();
                if let Ok(contents) = buf[..n].try_into() {
                    let receive = Receive { proto: Protocol::Udp, source, destination: local, contents };
                    rtc.handle_input(Input::Receive(Instant::now(), receive))?;
                }
            }
            // Windows reports a refused earlier packet as a reset of this socket.
            Err(e) if matches!(e.kind(), std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut | std::io::ErrorKind::ConnectionReset) => {
                rtc.handle_input(Input::Timeout(Instant::now()))?;
            }
            Err(e) => return Err(e.into()),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::for_host;

    #[test]
    fn strokes() {
        let stroke = b"\x0c\x02\x00\x04KeyC".to_vec();
        assert_eq!(for_host(stroke.clone(), true), [stroke.clone()]);
        assert_eq!(for_host(stroke, false), [b"\x05\x02\x00\x04KeyC".to_vec(), b"\x06\x02\x00\x04KeyC".to_vec()]);
        assert_eq!(for_host(vec![0x07, 0, 0], false), [vec![0x07, 0, 0]]);
    }
}
