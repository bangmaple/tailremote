//! H.265 decode through VideoToolbox, Opus playback and microphone capture.

use cpal::traits::{DeviceTrait, HostTrait, StreamTrait};
use objc2_core_foundation::CFRetained;
use objc2_core_video::CVPixelBuffer;
use std::collections::VecDeque;
use std::ffi::c_void;
use std::ptr::{self, NonNull};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, mpsc};

use crate::net::ToNet;

/// A decoded picture. CVPixelBuffer is reference counted and safe to hand between threads.
pub struct Frame(pub CFRetained<CVPixelBuffer>);
unsafe impl Send for Frame {}

pub(crate) type CFRef = *const c_void;

#[repr(C, packed(4))]
#[derive(Clone, Copy)]
pub(crate) struct CMTime {
    pub value: i64,
    pub timescale: i32,
    pub flags: u32,
    pub epoch: i64,
}

#[repr(C)]
struct CallbackRecord {
    callback: unsafe extern "C" fn(*mut c_void, *mut c_void, i32, u32, *mut c_void, CMTime, CMTime),
    context: *mut c_void,
}

#[link(name = "CoreFoundation", kind = "framework")]
unsafe extern "C" {
    static kCFTypeDictionaryKeyCallBacks: c_void;
    static kCFTypeDictionaryValueCallBacks: c_void;
    pub(crate) static kCFBooleanTrue: CFRef;
    pub(crate) static kCFBooleanFalse: CFRef;
    fn CFDictionaryCreate(a: CFRef, keys: *const CFRef, values: *const CFRef, n: isize, k: *const c_void, v: *const c_void) -> CFRef;
    pub(crate) fn CFNumberCreate(a: CFRef, kind: isize, value: *const c_void) -> CFRef;
    pub(crate) fn CFRelease(r: CFRef);
}

#[link(name = "CoreVideo", kind = "framework")]
unsafe extern "C" {
    static kCVPixelBufferPixelFormatTypeKey: CFRef;
    static kCVPixelBufferMetalCompatibilityKey: CFRef;
    static kCVPixelBufferIOSurfacePropertiesKey: CFRef;
}

#[link(name = "CoreMedia", kind = "framework")]
unsafe extern "C" {
    fn CMVideoFormatDescriptionCreateFromHEVCParameterSets(a: CFRef, count: usize, sets: *const *const u8, sizes: *const usize, header_len: i32, ext: CFRef, out: *mut CFRef) -> i32;
    fn CMBlockBufferCreateWithMemoryBlock(a: CFRef, block: *mut c_void, len: usize, block_alloc: CFRef, source: CFRef, offset: usize, data_len: usize, flags: u32, out: *mut CFRef) -> i32;
    fn CMBlockBufferReplaceDataBytes(source: *const c_void, dest: CFRef, offset: usize, len: usize) -> i32;
    fn CMSampleBufferCreateReady(a: CFRef, data: CFRef, format: CFRef, samples: isize, timings: isize, timing: *const c_void, sizes_n: isize, sizes: *const usize, out: *mut CFRef) -> i32;
}

#[link(name = "VideoToolbox", kind = "framework")]
unsafe extern "C" {
    fn VTDecompressionSessionCreate(a: CFRef, format: CFRef, spec: CFRef, attrs: CFRef, callback: *const CallbackRecord, out: *mut CFRef) -> i32;
    static kVTDecompressionPropertyKey_RealTime: CFRef;
    static kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder: CFRef;
    fn VTSessionCopyProperty(s: CFRef, key: CFRef, allocator: CFRef, value: *mut c_void) -> i32;
    fn VTSessionSetProperty(s: CFRef, key: CFRef, value: CFRef) -> i32;
    fn VTDecompressionSessionDecodeFrame(s: CFRef, sample: CFRef, flags: u32, frame: *mut c_void, info: *mut u32) -> i32;
    fn VTDecompressionSessionInvalidate(s: CFRef);
}

unsafe extern "C" fn decoded(context: *mut c_void, _: *mut c_void, status: i32, _: u32, image: *mut c_void, _: CMTime, _: CMTime) {
    if status == 0 {
        if let Some(p) = NonNull::new(image.cast::<CVPixelBuffer>()) {
            // SAFETY: context is the Decoder's boxed slot; image is a live CVPixelBuffer.
            unsafe { *context.cast::<Option<CFRetained<CVPixelBuffer>>>() = Some(CFRetained::retain(p)) };
        }
    }
}

/// Splits an Annex-B stream into NAL units without their start codes.
pub fn nals(data: &[u8]) -> Vec<&[u8]> {
    let mut starts = Vec::new();
    let mut i = 0;
    while i + 3 <= data.len() {
        if data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 {
            starts.push(i + 3);
            i += 3;
        } else {
            i += 1;
        }
    }
    starts
        .iter()
        .enumerate()
        .map(|(n, &s)| {
            let mut end = starts.get(n + 1).map_or(data.len(), |&next| next - 3);
            while end > s && data[end - 1] == 0 {
                end -= 1; // the zero of a 4-byte start code
            }
            &data[s..end]
        })
        .filter(|n| !n.is_empty())
        .collect()
}

pub struct Decoder {
    params: [Vec<u8>; 3],
    format: CFRef,
    session: CFRef,
    slot: Box<Option<CFRetained<CVPixelBuffer>>>,
}

impl Decoder {
    pub fn new() -> Self {
        Decoder { params: Default::default(), format: ptr::null(), session: ptr::null(), slot: Box::new(None) }
    }

    /// Decodes one access unit. Err means a keyframe is needed.
    pub fn decode(&mut self, data: &[u8]) -> Result<Option<Frame>, i32> {
        let mut picture = Vec::with_capacity(data.len());
        let mut changed = false;
        for nal in nals(data) {
            match (nal[0] >> 1) & 0x3f {
                kind @ 32..=34 => {
                    let p = &mut self.params[kind as usize - 32];
                    if p != nal {
                        *p = nal.to_vec();
                        changed = true;
                    }
                }
                0..=31 => {
                    picture.extend_from_slice(&(nal.len() as u32).to_be_bytes());
                    picture.extend_from_slice(nal);
                }
                _ => {}
            }
        }
        if changed && self.params.iter().all(|p| !p.is_empty()) {
            self.open()?;
        }
        if picture.is_empty() {
            return Ok(None);
        }
        if self.session.is_null() {
            return Err(-1);
        }
        // SAFETY: each object is checked before use and released once; decode is synchronous (flags 0).
        unsafe {
            let mut block = ptr::null();
            check(CMBlockBufferCreateWithMemoryBlock(ptr::null(), ptr::null_mut(), picture.len(), ptr::null(), ptr::null(), 0, picture.len(), 1, &mut block))?;
            let mut sample = ptr::null();
            let size = picture.len();
            let made = check(CMBlockBufferReplaceDataBytes(picture.as_ptr().cast(), block, 0, size))
                .and_then(|_| check(CMSampleBufferCreateReady(ptr::null(), block, self.format, 1, 0, ptr::null(), 1, &size, &mut sample)));
            let done = made.and_then(|_| check(VTDecompressionSessionDecodeFrame(self.session, sample, 0, ptr::null_mut(), ptr::null_mut())));
            if !sample.is_null() {
                CFRelease(sample);
            }
            CFRelease(block);
            done?;
        }
        Ok(self.slot.take().map(Frame))
    }

    fn open(&mut self) -> Result<(), i32> {
        self.close();
        // SAFETY: pointers outlive the calls; CoreFoundation objects are released after use.
        unsafe {
            let sets: Vec<*const u8> = self.params.iter().map(|p| p.as_ptr()).collect();
            let sizes: Vec<usize> = self.params.iter().map(|p| p.len()).collect();
            check(CMVideoFormatDescriptionCreateFromHEVCParameterSets(ptr::null(), 3, sets.as_ptr(), sizes.as_ptr(), 4, ptr::null(), &mut self.format))?;
            let dict = |k: &[CFRef], v: &[CFRef]| {
                CFDictionaryCreate(ptr::null(), k.as_ptr(), v.as_ptr(), k.len() as isize, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)
            };
            let fourcc: i32 = i32::from_be_bytes(*b"420f"); // what GPUI's renderer expects
            let number = CFNumberCreate(ptr::null(), 3, (&fourcc as *const i32).cast());
            let surface = dict(&[], &[]);
            let attrs = dict(
                &[kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferMetalCompatibilityKey, kCVPixelBufferIOSurfacePropertiesKey],
                &[number, kCFBooleanTrue, surface],
            );
            let record = CallbackRecord { callback: decoded, context: (&mut *self.slot as *mut Option<_>).cast() };
            let status = VTDecompressionSessionCreate(ptr::null(), self.format, ptr::null(), attrs, &record, &mut self.session);
            CFRelease(attrs);
            CFRelease(surface);
            CFRelease(number);
            check(status)?;
            // Favour a quick picture over saving power.
            VTSessionSetProperty(self.session, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);
            let mut hardware: CFRef = ptr::null();
            let key = kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder;
            if VTSessionCopyProperty(self.session, key, ptr::null(), (&mut hardware as *mut CFRef).cast()) == 0 && !hardware.is_null() {
                eprintln!("decoder: {}", if hardware == kCFBooleanTrue { "hardware" } else { "software" });
                CFRelease(hardware);
            }
            Ok(())
        }
    }

    fn close(&mut self) {
        // SAFETY: non-null handles came from the Create calls and are released once.
        unsafe {
            if !self.session.is_null() {
                VTDecompressionSessionInvalidate(self.session);
                CFRelease(self.session);
                self.session = ptr::null();
            }
            if !self.format.is_null() {
                CFRelease(self.format);
                self.format = ptr::null();
            }
        }
    }
}

impl Drop for Decoder {
    fn drop(&mut self) {
        self.close();
    }
}

fn check(status: i32) -> Result<(), i32> {
    if status == 0 { Ok(()) } else { Err(status) }
}

/// Plays the host's sound on this computer.
pub struct Speaker {
    decoder: *mut unsafe_libopus::OpusDecoder,
    queue: Arc<Mutex<VecDeque<f32>>>,
    /// 48 000 over the output device rate, then the resampler position and last sample per channel.
    step: f32,
    resampling: [(f32, f32); 2],
    _stream: cpal::Stream,
}

impl Speaker {
    pub fn new(muted: Arc<AtomicBool>) -> Option<Self> {
        let device = cpal::default_host().default_output_device()?;
        // Forcing 48 kHz fails while a Bluetooth headset is in call mode, so take the device rate.
        let rate = device.default_output_config().ok()?.sample_rate();
        let config = cpal::StreamConfig { channels: 2, sample_rate: rate, buffer_size: cpal::BufferSize::Default };
        let queue: Arc<Mutex<VecDeque<f32>>> = Default::default();
        let source = queue.clone();
        let stream = device
            .build_output_stream(
                config,
                move |out: &mut [f32], _: &cpal::OutputCallbackInfo| {
                    let mut q = source.lock().unwrap();
                    let silent = muted.load(Ordering::Relaxed);
                    for s in out {
                        let v = q.pop_front().unwrap_or(0.0);
                        *s = if silent { 0.0 } else { v };
                    }
                },
                |e| eprintln!("speaker: {e}"),
                None,
            )
            .map_err(|e| eprintln!("speaker: {e}"))
            .ok()?;
        stream.play().ok()?;
        let mut err = 0;
        // SAFETY: valid rate and channel count; err is written by the call.
        let decoder = unsafe { unsafe_libopus::opus_decoder_create(48_000, 2, &mut err) };
        (err == 0).then_some(Speaker { decoder, queue, step: 48_000.0 / rate as f32, resampling: Default::default(), _stream: stream })
    }

    pub fn push(&mut self, packet: &[u8]) {
        let mut pcm = [0f32; 5760 * 2];
        // SAFETY: pcm holds the largest Opus frame (120 ms) for two channels.
        let n = unsafe { unsafe_libopus::opus_decode_float(&mut *self.decoder, packet.as_ptr(), packet.len() as i32, pcm.as_mut_ptr(), 5760, 0) };
        if n > 0 {
            let mut q = self.queue.lock().unwrap();
            let mut sides = [Vec::new(), Vec::new()];
            for (channel, side) in sides.iter_mut().enumerate() {
                let (pos, last) = &mut self.resampling[channel];
                for frame in pcm[..n as usize * 2].chunks(2) {
                    resample(self.step, pos, last, frame[channel], &mut |v| side.push(v));
                }
            }
            q.extend(sides[0].iter().zip(&sides[1]).flat_map(|(&l, &r)| [l, r]));
            // Keep latency under 100 ms: drop the oldest sound after a stall.
            while q.len() > (48_000.0 / self.step) as usize * 2 / 10 {
                q.drain(..2);
            }
        }
    }
}

impl Drop for Speaker {
    fn drop(&mut self) {
        // SAFETY: created by opus_decoder_create, destroyed once.
        unsafe { unsafe_libopus::opus_decoder_destroy(self.decoder) };
    }
}

/// Sends this computer's microphone to the host as 20 ms chunks of 48 kHz mono s16le.
/// Linear resampling of one channel; `step` is the input rate over the output rate.
fn resample(step: f32, pos: &mut f32, last: &mut f32, sample: f32, out: &mut impl FnMut(f32)) {
    while *pos < 1.0 {
        out(*last + (sample - *last) * *pos);
        *pos += step;
    }
    *pos -= 1.0;
    *last = sample;
}

/// Sends this computer's microphone to the host while `on` is set.
pub fn microphone(on: Arc<AtomicBool>, tx: mpsc::Sender<ToNet>) {
    std::thread::spawn(move || {
        // Open only while on, so a headset leaves call mode; reopen when the default microphone changes.
        let mut current: Option<(String, cpal::Stream)> = None;
        // A stream opened before the user answers stays silent, so ask first.
        // SAFETY: reading a system constant.
        if !crate::camera::allowed(unsafe { objc2_av_foundation::AVMediaTypeAudio }) {
            eprintln!("microphone: allow TailRemote under Privacy & Security > Microphone");
        }
        loop {
            if on.load(Ordering::Relaxed) {
                let device = cpal::default_host().default_input_device();
                let name = device.as_ref().map(|d| format!("{:?}", d.id()));
                if current.as_ref().map(|c| &c.0) != name.as_ref() {
                    drop(current.take()); // close the old device first
                    current = name.zip(device.and_then(|d| record(d, tx.clone())));
                }
            } else {
                current = None;
            }
            std::thread::sleep(std::time::Duration::from_millis(200));
        }
    });
}

struct Voice(*mut unsafe_libopus::OpusEncoder);
// SAFETY: the encoder has no thread affinity and only the audio callback that owns it uses it.
unsafe impl Send for Voice {}

impl Voice {
    fn new() -> Option<Self> {
        let mut err = 0;
        // SAFETY: valid rate, channel count and application (2048 is voice); err is written by the call.
        let encoder = unsafe { unsafe_libopus::opus_encoder_create(48_000, 1, 2048, &mut err) };
        (err == 0).then_some(Voice(encoder))
    }

    /// One message `[0x20, Opus packet]` for 10 ms of sound.
    fn message(&mut self, pcm: &[f32; 480]) -> Option<Vec<u8>> {
        let mut m = vec![0x20u8; 1 + 1275];
        // SAFETY: 480 mono samples in, at most the 1275 bytes given out.
        let n = unsafe { unsafe_libopus::opus_encode_float(&mut *self.0, pcm.as_ptr(), 480, m[1..].as_mut_ptr(), 1275) };
        (n > 0).then(|| {
            m.truncate(1 + n as usize);
            m
        })
    }
}

impl Drop for Voice {
    fn drop(&mut self) {
        // SAFETY: created by opus_encoder_create and destroyed once.
        unsafe { unsafe_libopus::opus_encoder_destroy(self.0) };
    }
}

/// Sends the microphone as 10 ms Opus packets, asking the device for 10 ms buffers (AirPods overrun at 5).
fn record(device: cpal::Device, tx: mpsc::Sender<ToNet>) -> Option<cpal::Stream> {
    let default = device.default_input_config().ok()?;
    // Bluetooth headsets record at 16 or 24 kHz only, and the host wants 48 kHz.
    let (channels, rate) = (default.channels(), default.sample_rate());
    let open = |buffer_size| {
        let tx = tx.clone();
        let config = cpal::StreamConfig { channels, sample_rate: rate, buffer_size };
        let (step, mut pos, mut last) = (rate as f32 / 48_000.0, 0.0, 0.0);
        let mut voice = Voice::new().expect("an Opus encoder for 48 kHz mono");
        let (mut chunk, mut filled) = ([0f32; 480], 0);
        let (mut heard, mut samples) = (false, 0usize);
        device.build_input_stream(
            config,
            move |data: &[f32], _: &cpal::InputCallbackInfo| {
                // A working microphone is never exactly zero; macOS gives zeros when it blocks the app.
                if !heard {
                    heard = data.iter().any(|&s| s != 0.0);
                    let before = samples;
                    samples += data.len();
                    let limit = 3 * rate as usize * channels as usize;
                    if !heard && before < limit && samples >= limit {
                        eprintln!("microphone is silent: allow TailRemote under Privacy & Security > Microphone");
                    } else if heard {
                        eprintln!("microphone: sound at {rate} Hz");
                    }
                }
                for frame in data.chunks(channels as usize) {
                    resample(step, &mut pos, &mut last, frame[0], &mut |s| {
                        chunk[filled] = s.clamp(-1.0, 1.0);
                        filled += 1;
                        if filled == chunk.len() {
                            filled = 0;
                            if let Some(m) = voice.message(&chunk) {
                                let _ = tx.send(ToNet::Media(m));
                            }
                        }
                    });
                }
            },
            |e| eprintln!("microphone: {e}"),
            None,
        )
    };
    let stream = open(cpal::BufferSize::Fixed(rate / 100))
        .or_else(|_| open(cpal::BufferSize::Default))
        .map_err(|e| eprintln!("microphone: {e}"))
        .ok()?;
    stream.play().ok()?;
    Some(stream)
}

#[cfg(test)]
mod tests {
    #[test]
    fn voice_is_small() {
        let tone: [f32; 480] = std::array::from_fn(|i| (i as f32 * 0.06).sin() * 0.5);
        let m = super::Voice::new().unwrap().message(&tone).unwrap();
        assert!(m[0] == 0x20 && m.len() > 3 && m.len() < 300, "{}", m.len());
    }

    #[test]
    fn upsample() {
        let (mut pos, mut last, mut out) = (0.0, 0.0, Vec::new());
        for s in [1.0, 2.0] {
            super::resample(0.5, &mut pos, &mut last, s, &mut |v| out.push(v));
        }
        assert_eq!(out, [0.0, 0.5, 1.0, 1.5]);
    }

    #[test]
    fn annexb() {
        let n = super::nals(&[0, 0, 0, 1, 0x40, 9, 0, 0, 1, 0x26, 7]);
        assert_eq!(n, vec![&[0x40, 9][..], &[0x26, 7][..]]);
    }
}
