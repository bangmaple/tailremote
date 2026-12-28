//! Opus playback and microphone capture.

use cpal::traits::{DeviceTrait, HostTrait, StreamTrait};
use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, mpsc};

use crate::net::ToNet;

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
        #[cfg(target_os = "macos")]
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
                        eprintln!("microphone is silent: check that it is not muted and that TailRemote may use it");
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
}
