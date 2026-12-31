//! One WebRTC session on one UDP socket.

use std::collections::VecDeque;
use std::io::{ErrorKind, Read, Write};
use std::net::{SocketAddr, ToSocketAddrs, UdpSocket};
use std::os::fd::AsRawFd;
use std::os::unix::net::UnixStream;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::mpsc;
use std::time::{Duration, Instant};
use str0m::change::{SdpAnswer, SdpPendingOffer};
use str0m::channel::{ChannelConfig, ChannelId, Reliability};
use str0m::format::Codec;
use str0m::media::{Direction, MediaKind};
use str0m::net::{Protocol, Receive};
use str0m::{Candidate, Event as RtcEvent, IceConnectionState, Input, Output, Rtc, RtcConfig};

use crate::sound::Listen;

pub type Result<T> = std::result::Result<T, Box<dyn std::error::Error + Send + Sync>>;

pub enum Event<'a> {
    Open,
    Closed(&'a str),
    /// A frame, and whether nothing before it was lost.
    Video(&'a [u8], bool),
    Sound(&'a [f32]),
    Text(&'a [u8]),
    Binary(&'a [u8]),
}

#[derive(Clone, Copy, PartialEq)]
pub enum Channel {
    Input,
    Mouse,
    Media,
    Camera,
}

/// Hands messages to the connection's thread and wakes it, so that it can sleep until there is something to do.
pub struct Sender {
    queue: mpsc::Sender<(Channel, Vec<u8>)>,
    wake: UnixStream,
    /// The other end stays open as long as this one: writing to a closed pipe would end the whole app (SIGPIPE).
    _woken: Arc<UnixStream>,
    stopped: Arc<AtomicBool>,
    pub camera_waiting: Arc<AtomicUsize>,
}

impl Sender {
    pub fn send(&self, channel: Channel, data: Vec<u8>) {
        if channel == Channel::Camera {
            self.camera_waiting.fetch_add(data.len(), Ordering::Relaxed);
        }
        if self.queue.send((channel, data)).is_ok() {
            self.wake();
        }
    }

    pub fn stop(&self) {
        self.stopped.store(true, Ordering::Relaxed);
        self.wake();
    }

    fn wake(&self) {
        // A full pipe wakes the thread just as well.
        let _ = (&self.wake).write(&[0]);
    }
}

pub struct Connection {
    rtc: Rtc,
    socket: UdpSocket,
    local: SocketAddr,
    pending: Option<SdpPendingOffer>,
    /// In the order of `Channel`.
    channels: [ChannelId; 4],
    /// Messages that must arrive and wait for room or for the channel to open: input and camera.
    waiting: [VecDeque<Vec<u8>>; 2],
    queue: mpsc::Receiver<(Channel, Vec<u8>)>,
    woken: Arc<UnixStream>,
    stopped: Arc<AtomicBool>,
    camera_waiting: Arc<AtomicUsize>,
    listen: Option<Listen>,
}

impl Connection {
    pub fn new(host: &str, h265: bool) -> Result<(Self, String, Sender)> {
        str0m::crypto::from_feature_flags().install_process_default();
        let remote = host.to_socket_addrs()?.find(SocketAddr::is_ipv4).ok_or("host has no IPv4 address")?;
        // The local address that routes to the host is our ICE candidate.
        let probe = UdpSocket::bind("0.0.0.0:0")?;
        probe.connect(remote)?;
        let socket = UdpSocket::bind((probe.local_addr()?.ip(), 0))?;
        socket.set_nonblocking(true)?;
        // Keyframes arrive as a burst.
        if let Err(e) = socket2::SockRef::from(&socket).set_recv_buffer_size(4 << 20) {
            eprintln!("tailremote: receive buffer: {e}");
        }
        let local = socket.local_addr()?;

        let mut config = RtcConfig::new().clear_codecs().enable_opus(true, false);
        if h265 {
            config = config.enable_h265(true);
        } else {
            // High profile, level 5.1: the default offer is level 3.1, for which the host sends 720p.
            config.codec_config().add_h264(102.into(), Some(103.into()), true, 0x640033);
        }
        let mut rtc = config.build(Instant::now());
        rtc.add_local_candidate(Candidate::host(local, "udp")?);
        let mut changes = rtc.sdp_api();
        changes.add_media(MediaKind::Video, Direction::RecvOnly, None, None, None);
        changes.add_media(MediaKind::Audio, Direction::RecvOnly, None, None, None);
        let channels = [("input", true), ("mouse", false), ("media", false), ("camera", true)].map(|(label, reliable)| {
            let mut channel = ChannelConfig { label: label.into(), ..Default::default() };
            if !reliable {
                channel.ordered = false;
                channel.reliability = Reliability::MaxRetransmits { retransmits: 0 };
            }
            changes.add_channel_with_config(channel)
        });
        let (offer, pending) = changes.apply().ok_or("no offer")?;

        let (send, queue) = mpsc::channel();
        let (wake, woken) = UnixStream::pair()?;
        wake.set_nonblocking(true)?;
        woken.set_nonblocking(true)?;
        let (stopped, camera_waiting) = (Arc::new(AtomicBool::new(false)), Arc::new(AtomicUsize::new(0)));
        let woken = Arc::new(woken);
        let sender = Sender { queue: send, wake, _woken: woken.clone(), stopped: stopped.clone(), camera_waiting: camera_waiting.clone() };
        let connection = Connection {
            rtc, socket, local, channels, queue, woken, stopped, camera_waiting,
            pending: Some(pending),
            waiting: Default::default(),
            listen: Listen::new(),
        };
        Ok((connection, offer.to_sdp_string(), sender))
    }

    pub fn answer(&mut self, sdp: &str) -> Result<()> {
        let pending = self.pending.take().ok_or("already answered")?;
        Ok(self.rtc.sdp_api().accept_answer(pending, SdpAnswer::from_sdp_string(sdp)?)?)
    }

    /// Runs until the connection ends. Ok holds the reason when nothing went wrong.
    pub fn run(&mut self, tell: &mut dyn FnMut(Event)) -> Result<&'static str> {
        let mut packet = vec![0u8; 2000];
        let mut heard = Instant::now();
        loop {
            if self.stopped.load(Ordering::Relaxed) {
                self.rtc.disconnect();
                return Ok("closed");
            }
            self.send_queued();
            let (next, replaced) = self.pump(tell)?;
            if replaced {
                return Ok("session-replaced");
            }
            if !self.rtc.is_alive() || heard.elapsed() > Duration::from_secs(10) {
                return Err("host stopped answering".into());
            }
            self.sleep_until(next);
            while (&*self.woken).read(&mut packet).is_ok_and(|n| n > 0) {}
            self.rtc.handle_input(Input::Timeout(Instant::now()))?;
            // A burst is read at once, but keys must not wait for the end of a long one.
            for _ in 0..64 {
                let (n, source) = match self.socket.recv_from(&mut packet) {
                    Ok(received) => received,
                    Err(e) if e.kind() == ErrorKind::WouldBlock => break,
                    // The phone changes networks: the ten seconds above decide.
                    Err(_) => break,
                };
                heard = Instant::now();
                if let Ok(contents) = packet[..n].try_into() {
                    if self.pump(tell)?.1 {
                        return Ok("session-replaced");
                    }
                    let receive = Receive { proto: Protocol::Udp, source, destination: self.local, contents };
                    self.rtc.handle_input(Input::Receive(Instant::now(), receive))?;
                }
            }
        }
    }

    fn sleep_until(&self, next: Instant) {
        // Rounded up, or the last part of a millisecond would be spent spinning.
        let left = next.saturating_duration_since(Instant::now()).min(Duration::from_secs(1));
        let wait = left.as_micros().div_ceil(1000) as i32;
        let mut fds = [self.socket.as_raw_fd(), self.woken.as_raw_fd()].map(|fd| libc::pollfd { fd, events: libc::POLLIN, revents: 0 });
        // SAFETY: two valid descriptors, both owned by self.
        unsafe { libc::poll(fds.as_mut_ptr(), 2, wait) };
    }

    /// Hands out everything the library has ready. Returns when it wants to run again, and whether another client took over.
    fn pump(&mut self, tell: &mut dyn FnMut(Event)) -> Result<(Instant, bool)> {
        loop {
            match self.rtc.poll_output()? {
                Output::Timeout(next) => return Ok((next, false)),
                Output::Transmit(t) => {
                    // A packet that cannot leave now counts as lost on the way.
                    let _ = self.socket.send_to(&t.contents, t.destination);
                }
                Output::Event(event) => match event {
                    RtcEvent::IceConnectionStateChange(IceConnectionState::Disconnected) => return Err("connection lost".into()),
                    RtcEvent::ChannelOpen(id, _) => {
                        if id == self.channels[0] {
                            tell(Event::Open);
                        }
                        self.send_waiting();
                    }
                    RtcEvent::MediaData(m) if m.params.spec().codec == Codec::Opus => {
                        if let Some(listen) = &mut self.listen {
                            tell(Event::Sound(listen.decode(&m.data)));
                        }
                    }
                    RtcEvent::MediaData(m) => tell(Event::Video(&m.data, m.contiguous)),
                    RtcEvent::ChannelData(d) if d.binary => tell(Event::Binary(&d.data)),
                    RtcEvent::ChannelData(d) if d.data == b"session-replaced" => return Ok((Instant::now(), true)),
                    RtcEvent::ChannelData(d) => tell(Event::Text(&d.data)),
                    _ => {}
                },
            }
        }
    }

    fn send_queued(&mut self) {
        while let Ok((channel, data)) = self.queue.try_recv() {
            match channel {
                Channel::Input => self.waiting[0].push_back(data),
                Channel::Camera => self.waiting[1].push_back(data),
                _ => {
                    if let Some(mut c) = self.rtc.channel(self.channels[channel as usize]) {
                        let _ = c.write(true, &data);
                    }
                }
            }
        }
        self.send_waiting();
    }

    fn send_waiting(&mut self) {
        for (queue, channel) in self.waiting.iter_mut().zip([Channel::Input, Channel::Camera]) {
            let Some(mut c) = self.rtc.channel(self.channels[channel as usize]) else { continue };
            while let Some(data) = queue.front() {
                match c.write(true, data) {
                    Ok(false) => break,
                    Ok(true) => {}
                    Err(e) => eprintln!("tailremote: send: {e}"),
                }
                queue.pop_front();
            }
            if channel == Channel::Camera {
                let left = c.buffered_amount() + queue.iter().map(Vec::len).sum::<usize>();
                self.camera_waiting.store(left, Ordering::Relaxed);
            }
        }
    }
}
