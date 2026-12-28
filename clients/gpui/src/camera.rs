//! Sends this Mac's camera to the host as H.264, which the host shows as a virtual camera.

use std::cell::{Cell, RefCell};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, mpsc};
use std::time::{Duration, Instant};

use block2::RcBlock;
use dispatch2::{DispatchQueue, DispatchRetained};
use objc2::rc::Retained;
use objc2::runtime::{AnyObject, Bool, ProtocolObject};
use objc2::{AnyThread, DefinedClass, define_class, msg_send};
use objc2_av_foundation::*;
use objc2_core_media::CMSampleBuffer;
use objc2_core_video::{CVPixelBufferGetHeight, CVPixelBufferGetWidth, kCVPixelBufferHeightKey, kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey};
use objc2_foundation::{NSDictionary, NSNumber, NSObject, NSObjectProtocol, NSString};

use crate::api::Api;
use crate::h264::{Encoder, HIGHEST, LOWEST, START};
use crate::net::ToNet;

/// Sent while nobody watches: the host draws black, which keeps its virtual camera listed without
/// using this camera. A single byte, so it cannot be mistaken for a picture.
const BLACK: &[u8] = &[0];

/// Bytes of a frame in one message; the host expects exactly this many in all parts but the last.
const PART: usize = 16_000;
const MAX_PARTS: usize = 64;

/// Splits a frame into `[0x22, seq, part, parts, width, height, bytes]` messages.
fn parts(seq: u16, width: u16, height: u16, picture: &[u8]) -> Vec<Vec<u8>> {
    let count = picture.len().div_ceil(PART);
    if count > MAX_PARTS {
        return Vec::new();
    }
    let message = |(part, bytes): (usize, &[u8])| {
        let mut m = vec![0x22];
        m.extend_from_slice(&seq.to_le_bytes());
        m.extend_from_slice(&[part as u8, count as u8]);
        m.extend_from_slice(&width.to_le_bytes());
        m.extend_from_slice(&height.to_le_bytes());
        m.extend_from_slice(bytes);
        m
    };
    picture.chunks(PART).enumerate().map(message).collect()
}

struct Ivars {
    tx: mpsc::Sender<ToNet>,
    seq: Cell<u16>,
    encoder: RefCell<Option<Encoder>>,
    /// Pictures are still queued for the host, so do not make another one.
    behind: Arc<AtomicBool>,
    /// Since the last report: when, pictures sent, pictures skipped, time spent encoding.
    report: Cell<(Instant, u32, u32, Duration)>,
    bitrate: Cell<i32>,
}

/// Less when the link could not keep up, a little more when nothing had to be dropped.
fn next_bitrate(now: i32, sent: u32, skipped: u32) -> i32 {
    let next = if skipped > sent / 4 { now / 3 * 2 } else if skipped == 0 { now / 4 * 5 } else { now };
    next.clamp(LOWEST, HIGHEST)
}

define_class!(
    // SAFETY: NSObject has no subclassing requirements and Sink does not implement Drop.
    #[unsafe(super(NSObject))]
    #[ivars = Ivars]
    struct Sink;

    unsafe impl NSObjectProtocol for Sink {}

    unsafe impl AVCaptureVideoDataOutputSampleBufferDelegate for Sink {
        #[unsafe(method(captureOutput:didOutputSampleBuffer:fromConnection:))]
        fn frame(&self, _output: &AVCaptureOutput, sample: &CMSampleBuffer, _connection: &AVCaptureConnection) {
            let ivars = self.ivars();
            // Skipped before encoding: every picture that is encoded builds on the one before it.
            let (since, mut sent, mut skipped, mut busy) = ivars.report.get();
            if since.elapsed() >= Duration::from_secs(2) {
                let average = busy.as_secs_f64() * 1000.0 / sent.max(1) as f64;
                let bitrate = next_bitrate(ivars.bitrate.get(), sent, skipped);
                ivars.bitrate.set(bitrate);
                if let Some(e) = ivars.encoder.borrow_mut().as_mut() {
                    e.set_bitrate(bitrate);
                }
                eprintln!("camera: {} fps, {skipped} skipped, encode avg {average:.1} ms, next {} kbps", sent / 2, bitrate / 1000);
                ivars.report.set((Instant::now(), 0, 0, Duration::ZERO));
                (sent, skipped, busy) = (0, 0, Duration::ZERO);
            }
            let since = ivars.report.get().0;
            if ivars.behind.load(Ordering::Relaxed) {
                ivars.report.set((since, sent, skipped + 1, busy));
                return;
            }
            // SAFETY: the sample is alive for the callback.
            let Some(image) = (unsafe { sample.image_buffer() }) else { return };
            let size = (CVPixelBufferGetWidth(&image), CVPixelBufferGetHeight(&image));
            let mut encoder = ivars.encoder.borrow_mut();
            if encoder.as_ref().is_none_or(|e| e.size() != size) {
                *encoder = Encoder::new(size.0, size.1);
                if let Some(e) = encoder.as_mut() {
                    e.set_bitrate(ivars.bitrate.get());
                }
            }
            let start = Instant::now();
            let Some(picture) = encoder.as_mut().and_then(|e| e.encode((&raw const *image).cast())) else { return };
            ivars.report.set((since, sent + 1, skipped, busy + start.elapsed()));
            let seq = ivars.seq.get().wrapping_add(1);
            ivars.seq.set(seq);
            if seq == 1 {
                eprintln!("camera: {}x{} H.264, first picture {} KB", size.0, size.1, picture.len() / 1024);
            }
            for part in parts(seq, size.0 as u16, size.1 as u16, &picture) {
                let _ = ivars.tx.send(ToNet::Camera(part));
            }
        }
    }
);

/// Asks macOS for the camera or microphone and waits for the user's answer.
pub fn allowed(kind: Option<&'static AVMediaType>) -> bool {
    let Some(kind) = kind else { return false };
    let (tx, rx) = mpsc::channel();
    let answer = RcBlock::new(move |granted: Bool| {
        let _ = tx.send(granted.as_bool());
    });
    // SAFETY: a system media type and a block that AVFoundation copies and keeps.
    unsafe { AVCaptureDevice::requestAccessForMediaType_completionHandler(kind, &answer) };
    rx.recv().unwrap_or(false)
}

struct Camera {
    session: Retained<AVCaptureSession>,
    _sink: Retained<Sink>,
    _queue: DispatchRetained<DispatchQueue>,
}

impl Camera {
    fn open(tx: mpsc::Sender<ToNet>, behind: Arc<AtomicBool>) -> Result<Camera, String> {
        // SAFETY: AVFoundation calls with objects and constants of the documented types.
        unsafe {
            let video = AVMediaTypeVideo.ok_or("no video support")?;
            if !allowed(Some(video)) {
                return Err("allow TailRemote under Privacy & Security > Camera".into());
            }
            let device = AVCaptureDevice::defaultDeviceWithMediaType(video).ok_or("no camera")?;
            eprintln!("camera: {}", device.localizedName());
            let input = AVCaptureDeviceInput::deviceInputWithDevice_error(&device).map_err(|e| e.localizedDescription().to_string())?;
            let session = AVCaptureSession::new();
            if !session.canAddInput(&input) {
                return Err("camera is not usable".into());
            }
            session.addInput(&input);
            // Meetings show 720p at most; only settable once the input is in.
            if session.canSetSessionPreset(AVCaptureSessionPreset1280x720) {
                session.setSessionPreset(AVCaptureSessionPreset1280x720);
            }
            let output = AVCaptureVideoDataOutput::new();
            if !session.canAddOutput(&output) {
                return Err("camera output is not usable".into());
            }
            session.addOutput(&output);
            output.setAlwaysDiscardsLateVideoFrames(true);
            // Plain 4:2:0 pictures for the encoder.
            let format = NSNumber::new_u32(u32::from_be_bytes(*b"420v"));
            let (width, height) = (NSNumber::new_u32(1280), NSNumber::new_u32(720));
            let key = |k: &'static objc2_core_foundation::CFString| &*(&raw const *k).cast::<NSString>();
            let settings = NSDictionary::from_slices(
                &[key(kCVPixelBufferPixelFormatTypeKey), key(kCVPixelBufferWidthKey), key(kCVPixelBufferHeightKey)],
                &[&*format as &AnyObject, &*width as &AnyObject, &*height as &AnyObject],
            );
            output.setVideoSettings(Some(&settings));
            let sink = Sink::alloc().set_ivars(Ivars { tx, seq: Cell::new(0), encoder: RefCell::new(None), behind, report: Cell::new((Instant::now(), 0, 0, Duration::ZERO)), bitrate: Cell::new(START) });
            let sink: Retained<Sink> = msg_send![super(sink), init];
            let queue = DispatchQueue::new("local.tailremote.camera", None);
            output.setSampleBufferDelegate_queue(Some(ProtocolObject::from_ref(&*sink)), Some(&queue));
            session.startRunning();
            Ok(Camera { session, _sink: sink, _queue: queue })
        }
    }
}

impl Drop for Camera {
    fn drop(&mut self) {
        // SAFETY: stopping a session this value started.
        unsafe { self.session.stopRunning() };
    }
}

/// While `on` is set the host offers a virtual camera; this Mac's camera runs only while a program
/// there is reading it (`live`).
pub fn run(on: Arc<AtomicBool>, live: Arc<AtomicBool>, behind: Arc<AtomicBool>, api: Api, tx: mpsc::Sender<ToNet>) {
    std::thread::spawn(move || {
        let mut camera = None;
        let (mut offered, mut idle, mut black_seq) = (false, 0u32, 0u16);
        loop {
            let enabled = on.load(Ordering::Relaxed);
            let wanted = enabled && api.get_json("/api/camera").is_ok_and(|v| v["wanted"].as_bool() == Some(true));
            if wanted && camera.is_none() {
                match Camera::open(tx.clone(), behind.clone()) {
                    Ok(c) => {
                        eprintln!("camera: on, the host is using it");
                        camera = Some(c);
                    }
                    Err(e) => {
                        eprintln!("camera: {e}");
                        on.store(false, Ordering::Relaxed);
                    }
                }
            } else if !wanted && camera.take().is_some() {
                eprintln!("camera: off, the host stopped using it");
                std::thread::sleep(Duration::from_millis(100)); // let the last frame arrive first
                idle = 0;
            }
            live.store(camera.is_some(), Ordering::Relaxed);
            if enabled && camera.is_none() {
                // Now and then, because a new connection starts without the virtual camera.
                if idle % 4 == 0 {
                    black_seq = black_seq.wrapping_add(1);
                    for part in parts(black_seq, 1280, 720, BLACK) {
                        let _ = tx.send(ToNet::Input(part));
                    }
                }
                idle = idle.wrapping_add(1);
            } else if !enabled && offered {
                let _ = tx.send(ToNet::Input(vec![0x22, 0, 0, 0, 0]));
                idle = 0;
            }
            offered = enabled;
            std::thread::sleep(Duration::from_millis(500));
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bitrate_follows_the_link() {
        assert_eq!(next_bitrate(900_000, 10, 50), 600_000);
        assert_eq!(next_bitrate(1_000_000, 60, 0), 1_250_000);
        assert_eq!(next_bitrate(LOWEST, 1, 50), LOWEST);
        assert_eq!(next_bitrate(HIGHEST, 60, 0), HIGHEST);
    }

    #[test]
    fn frame_parts() {
        let p = parts(7, 1280, 720, &vec![1; PART + 3]);
        assert_eq!(p.len(), 2);
        assert_eq!(p[0][..9], [0x22, 7, 0, 0, 2, 0, 5, 0xd0, 2]);
        assert_eq!((p[0].len(), p[1].len(), p[1][3]), (9 + PART, 9 + 3, 1));
        assert!(parts(1, 1, 1, &vec![0; PART * MAX_PARTS + 1]).is_empty());
    }
}
