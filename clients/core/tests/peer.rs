//! Talks to a made-up host over real UDP, through the C interface.

use std::ffi::{CStr, CString, c_void};
use std::net::UdpSocket;
use std::sync::Mutex;
use std::sync::mpsc;
use std::time::{Duration, Instant};
use str0m::change::SdpOffer;
use str0m::media::{MediaKind, MediaTime};
use str0m::net::{Protocol, Receive};
use str0m::{Candidate, Event, Input, Output, Rtc, RtcConfig};
use tailremote_core::*;

const FRAME: usize = 60_000;

type Heard = (i32, Vec<u8>, i32);

unsafe extern "C" fn hear(user: *mut c_void, event: i32, data: *const u8, length: usize, flag: i32) {
    // SAFETY: the test passes this Mutex and keeps it until the connection is closed.
    unsafe {
        let to = &*(user as *const Mutex<mpsc::Sender<Heard>>);
        let _ = to.lock().unwrap().send((event, std::slice::from_raw_parts(data, length).to_vec(), flag));
    }
}

/// Answers, sends a picture every 16 ms once connected, returns every channel message as it came, and ends on "bye".
fn host(offer: String, answer: mpsc::Sender<String>, codec: fn(RtcConfig) -> RtcConfig) {
    str0m::crypto::from_feature_flags().install_process_default();
    let socket = UdpSocket::bind("127.0.0.1:0").unwrap();
    let local = socket.local_addr().unwrap();
    let mut rtc: Rtc = codec(RtcConfig::new().clear_codecs().enable_opus(true, false)).set_ice_lite(true).build(Instant::now());
    rtc.add_local_candidate(Candidate::host(local, "udp").unwrap());
    let sdp = rtc.sdp_api().accept_offer(SdpOffer::from_sdp_string(&offer).unwrap()).unwrap();
    answer.send(sdp.to_sdp_string()).unwrap();

    let (mut video, mut buffer) = (None, vec![0; 2000]);
    let (mut connected, mut next_frame, mut count) = (false, Instant::now(), 0u64);
    // One access unit: a start code, an IDR header for either codec, and data without start codes.
    let mut frame = vec![0x55; FRAME];
    let header: &[u8] = if offer.contains("H265") { &[0, 0, 0, 1, 0x26, 0x01] } else { &[0, 0, 0, 1, 0x65] };
    frame[..header.len()].copy_from_slice(header);
    let started = Instant::now();
    while started.elapsed() < Duration::from_secs(20) {
        let next = match rtc.poll_output().unwrap() {
            Output::Timeout(t) => t,
            Output::Transmit(t) => {
                let _ = socket.send_to(&t.contents, t.destination);
                continue;
            }
            Output::Event(Event::Connected) => {
                connected = true;
                continue;
            }
            Output::Event(Event::MediaAdded(m)) => {
                if m.kind == MediaKind::Video {
                    video = Some(m.mid);
                }
                continue;
            }
            Output::Event(Event::ChannelData(d)) => {
                let bye = d.data == b"bye";
                let mut channel = rtc.channel(d.id).unwrap();
                if bye {
                    channel.write(false, b"session-replaced").unwrap();
                } else {
                    channel.write(true, &d.data).unwrap();
                    channel.write(false, b"display-configuration-changed").unwrap();
                }
                continue;
            }
            Output::Event(_) => continue,
        };
        if let Some(mid) = video.filter(|_| connected && next_frame <= Instant::now()) {
            next_frame = Instant::now() + Duration::from_millis(16);
            count += 1;
            let writer = rtc.writer(mid).unwrap();
            let kind = writer.payload_params().next().unwrap().pt();
            writer.write(kind, Instant::now(), MediaTime::from_90khz(count * 1440), frame.clone()).unwrap();
            continue;
        }
        let wait = next.min(next_frame.max(Instant::now())).saturating_duration_since(Instant::now());
        socket.set_read_timeout(Some(wait.clamp(Duration::from_micros(100), Duration::from_millis(5)))).unwrap();
        let input = match socket.recv_from(&mut buffer) {
            Ok((n, source)) => {
                let receive = Receive { proto: Protocol::Udp, source, destination: local, contents: buffer[..n].try_into().unwrap() };
                Input::Receive(Instant::now(), receive)
            }
            Err(_) => Input::Timeout(Instant::now()),
        };
        rtc.handle_input(input).unwrap();
    }
}

fn session(codec: &str, enable: fn(RtcConfig) -> RtcConfig) {
    as_in_an_app();
    let (tell, heard) = mpsc::channel::<Heard>();
    let tell = Mutex::new(tell);
    let name = CString::new("127.0.0.1:9").unwrap();
    let codec = CString::new(codec).unwrap();
    // SAFETY: every pointer lives until tr_core_close.
    unsafe {
        let core = tr_core_open(name.as_ptr(), codec.as_ptr(), hear, &tell as *const _ as *mut c_void);
        assert!(!core.is_null());
        // Sent before there is a connection: it waits.
        tr_core_send(core, 0, b"early".as_ptr(), 5);
        let offer = CStr::from_ptr(tr_core_offer(core)).to_str().unwrap().to_string();
        let (answer_in, answer) = mpsc::channel();
        std::thread::spawn(move || host(offer, answer_in, enable));
        let answer = CString::new(answer.recv_timeout(Duration::from_secs(5)).unwrap()).unwrap();
        assert!(tr_core_answer(core, answer.as_ptr()));
        assert!(!tr_core_answer(core, answer.as_ptr()), "a second answer is refused");

        let (mut open, mut echoes, mut texts, mut frames) = (false, Vec::new(), 0, 0);
        let mut trips = Vec::new();
        let mut sent = Instant::now();
        let started = Instant::now();
        while (frames < 60 || trips.len() < 50) && started.elapsed() < Duration::from_secs(15) {
            let (event, data, flag) = heard.recv_timeout(Duration::from_secs(5)).expect("silence");
            match event {
                0 => open = true,
                2 => {
                    assert_eq!((data.len(), flag), (FRAME, 1));
                    frames += 1;
                }
                4 => {
                    assert_eq!(data, b"display-configuration-changed");
                    texts += 1;
                }
                5 => {
                    if !echoes.is_empty() {
                        trips.push(sent.elapsed());
                    }
                    echoes.push(data);
                    sent = Instant::now();
                    tr_core_send(core, 0, [0x05, echoes.len() as u8].as_ptr(), 2);
                }
                other => panic!("event {other}: {}", String::from_utf8_lossy(&data)),
            }
        }
        assert!(open && frames >= 60 && texts > 0, "open {open}, {frames} frames, {texts} texts");
        assert_eq!(echoes[0], b"early");
        assert_eq!(echoes[1], [0x05, 1]);
        trips.sort();
        println!("{}: key round trip {:?} median, {:?} worst of {}", codec.to_str().unwrap(), trips[trips.len() / 2], trips.last().unwrap(), trips.len());
        assert!(trips[trips.len() / 2] < Duration::from_millis(12), "keys wait");

        tr_core_send(core, 0, b"bye".as_ptr(), 3);
        let last = std::iter::from_fn(|| heard.recv_timeout(Duration::from_secs(5)).ok()).find(|h| h.0 == 1).expect("no end");
        assert_eq!(last.1, b"session-replaced");
        tr_core_close(core);
        assert!(heard.try_recv().is_err(), "an event after the end");
    }
}

#[test]
fn h265() {
    session("H265", |c| c.enable_h265(true));
}

#[test]
fn h264() {
    session("H264", |mut c| {
        c.codec_config().add_h264(102.into(), Some(103.into()), true, 0x640033);
        c
    });
}

/// An app in Swift does not ignore SIGPIPE as a Rust program does, and would end there.
fn as_in_an_app() {
    // SAFETY: no handler is involved.
    unsafe { libc::signal(libc::SIGPIPE, libc::SIG_DFL) };
}

#[test]
fn closing_early() {
    as_in_an_app();
    let (tell, heard) = mpsc::channel::<Heard>();
    let tell = Mutex::new(tell);
    let codec = CString::new("H265").unwrap();
    // SAFETY: every pointer lives until tr_core_close.
    unsafe {
        let nowhere = CString::new("no such host.invalid:1").unwrap();
        assert!(tr_core_open(nowhere.as_ptr(), codec.as_ptr(), hear, std::ptr::null_mut()).is_null());
        let name = CString::new("127.0.0.1:9").unwrap();
        let core = tr_core_open(name.as_ptr(), codec.as_ptr(), hear, &tell as *const _ as *mut c_void);
        let wrong = CString::new("not an answer").unwrap();
        assert!(!tr_core_answer(core, wrong.as_ptr()));
        tr_core_close(core);
        tr_core_close(std::ptr::null_mut());
    }
    assert!(heard.try_recv().is_err());
}
