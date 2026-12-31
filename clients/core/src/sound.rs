//! Opus, both ways.

use unsafe_libopus as opus;

const RATE: i32 = 48_000;

/// The host's sound as samples.
pub struct Listen(*mut opus::OpusDecoder, Vec<f32>);
// SAFETY: the decoder is only used through &mut.
unsafe impl Send for Listen {}

impl Listen {
    pub fn new() -> Option<Self> {
        let mut error = 0;
        // SAFETY: a plain constructor; the result is checked.
        let decoder = unsafe { opus::opus_decoder_create(RATE, 2, &mut error) };
        // 120 ms, the longest packet there is.
        (error == 0 && !decoder.is_null()).then(|| Listen(decoder, vec![0.0; 5760 * 2]))
    }

    pub fn decode(&mut self, packet: &[u8]) -> &[f32] {
        // SAFETY: the buffer holds the 5760 samples per channel that are allowed here.
        let n = unsafe { opus::opus_decode_float(&mut *self.0, packet.as_ptr(), packet.len() as i32, self.1.as_mut_ptr(), 5760, 0) };
        &self.1[..n.max(0) as usize * 2]
    }
}

impl Drop for Listen {
    fn drop(&mut self) {
        // SAFETY: created by opus_decoder_create and destroyed once.
        unsafe { opus::opus_decoder_destroy(self.0) };
    }
}

/// The microphone as messages of 10 ms.
pub struct Voice(*mut opus::OpusEncoder, Vec<f32>);
// SAFETY: the encoder is only used through &mut.
unsafe impl Send for Voice {}

impl Voice {
    pub fn new() -> Option<Self> {
        let mut error = 0;
        // SAFETY: a plain constructor; the result is checked.
        let encoder = unsafe { opus::opus_encoder_create(RATE, 1, opus::OPUS_APPLICATION_VOIP, &mut error) };
        (error == 0 && !encoder.is_null()).then(|| Voice(encoder, Vec::with_capacity(960)))
    }

    pub fn push(&mut self, samples: &[f32], mut send: impl FnMut(Vec<u8>)) {
        self.1.extend(samples.iter().map(|s| s.clamp(-1.0, 1.0)));
        let whole = self.1.len() / 480 * 480;
        for chunk in self.1[..whole].chunks_exact(480) {
            let mut message = vec![0x20; 1 + 1275];
            // SAFETY: the chunk holds 480 samples and the message 1275 bytes behind the first.
            let n = unsafe { opus::opus_encode_float(&mut *self.0, chunk.as_ptr(), 480, message[1..].as_mut_ptr(), 1275) };
            if n > 0 {
                message.truncate(1 + n as usize);
                send(message);
            }
        }
        self.1.drain(..whole);
    }
}

impl Drop for Voice {
    fn drop(&mut self) {
        // SAFETY: created by opus_encoder_create and destroyed once.
        unsafe { opus::opus_encoder_destroy(self.0) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn voice_and_back() {
        let tone: Vec<f32> = (0..4800).map(|i| (i as f32 * 0.06).sin() * 0.5).collect();
        let (mut voice, mut listen, mut messages) = (Voice::new().unwrap(), Listen::new().unwrap(), Vec::new());
        // Pieces of any size make the same 10 ms messages.
        for piece in tone.chunks(333) {
            voice.push(piece, |m| messages.push(m));
        }
        assert_eq!(messages.len(), 10);
        assert!(messages.iter().all(|m| m[0] == 0x20 && m.len() > 3 && m.len() < 300));
        let heard: Vec<f32> = messages.iter().flat_map(|m| listen.decode(&m[1..]).to_vec()).collect();
        assert_eq!(heard.len(), 9600);
        assert!(heard[4800..].iter().fold(0f32, |a, s| a.max(s.abs())) > 0.3);
        assert!(listen.decode(&[0xff; 3]).len() <= 11520);
    }
}
