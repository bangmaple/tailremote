//! H.264 decode through OpenH264, which is built into the program, so no codec has to be installed.

use gpui::RenderImage;
use openh264::formats::YUVSource;
use std::sync::Arc;
use str0m::RtcConfig;

pub const CODEC: &str = "H264";

/// Offers High profile, level 5.1: the default offer is level 3.1, for which the host sends 720p.
pub fn offer(mut config: RtcConfig) -> RtcConfig {
    config.codec_config().add_h264(102.into(), Some(103.into()), true, 0x640033);
    config
}

pub struct Frame(pub Arc<RenderImage>);

impl Frame {
    /// Width, height and the pixels as red, green, blue.
    pub fn rgb(&self) -> Option<(u32, u32, Vec<u8>)> {
        let size = self.0.size(0);
        let pixels = self.0.as_bytes(0)?.chunks_exact(4).flat_map(|p| [p[2], p[1], p[0]]).collect();
        Some((size.width.0 as u32, size.height.0 as u32, pixels))
    }
}

pub struct Decoder(Option<openh264::decoder::Decoder>);

impl Decoder {
    pub fn new() -> Self {
        Decoder(openh264::decoder::Decoder::new().map_err(|e| eprintln!("decoder: {e}")).ok())
    }

    /// Decodes one access unit. Err means a keyframe is needed.
    pub fn decode(&mut self, data: &[u8]) -> Result<Option<Frame>, ()> {
        let decoder = self.0.as_mut().ok_or(())?;
        let Some(yuv) = decoder.decode(data).map_err(|e| eprintln!("decoder: {e}"))? else { return Ok(None) };
        let (width, height) = yuv.dimensions();
        let (y, u, v) = yuv.strides();
        let mut bgra = vec![255u8; width * height * 4];
        for (row, out) in bgra.chunks_exact_mut(width * 4).enumerate() {
            let half = row / 2;
            to_bgra(&yuv.y()[row * y..], &yuv.u()[half * u..], &yuv.v()[half * v..], out);
        }
        // GPUI reads the four bytes of a pixel as blue, green, red, alpha.
        let image = image::RgbaImage::from_raw(width as u32, height as u32, bgra).ok_or(())?;
        Ok(Some(Frame(Arc::new(RenderImage::new([image::Frame::new(image)])))))
    }
}

/// One row of limited-range BT.709, which the host encodes.
fn to_bgra(y: &[u8], u: &[u8], v: &[u8], out: &mut [u8]) {
    let pairs = y.chunks(2).zip(u.iter().zip(v));
    for (four, (y, (&u, &v))) in out.chunks_mut(8).zip(pairs) {
        let (u, v) = (u as i32 - 128, v as i32 - 128);
        for (pixel, &y) in four.chunks_exact_mut(4).zip(y) {
            let y = 298 * (y as i32 - 16) + 128;
            pixel[0] = ((y + 541 * u) >> 8).clamp(0, 255) as u8;
            pixel[1] = ((y - 55 * u - 136 * v) >> 8).clamp(0, 255) as u8;
            pixel[2] = ((y + 459 * v) >> 8).clamp(0, 255) as u8;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::{Decoder, to_bgra};

    #[test]
    fn screenshot_pixels() {
        use openh264::formats::{RgbSliceU8, YUVBuffer};
        let red = [200u8, 0, 0].repeat(64 * 48);
        let yuv = YUVBuffer::from_rgb8_source(RgbSliceU8::new(&red, (64, 48)));
        let data = openh264::encoder::Encoder::new().unwrap().encode(&yuv).unwrap().to_vec();
        let (width, height, rgb) = Decoder::new().decode(&data).unwrap().unwrap().rgb().unwrap();
        assert_eq!((width, height, rgb.len()), (64, 48, 64 * 48 * 3));
        assert!(rgb[0] > 150 && rgb[1] < 60 && rgb[2] < 60, "{:?}", &rgb[..3]);
    }

    #[test]
    fn colours() {
        // Black, white, then two red pixels, as BT.709 writes them.
        let mut out = [255u8; 16];
        to_bgra(&[16, 235, 63, 63], &[128, 102], &[128, 240], &mut out);
        assert_eq!(out[..8], [0, 0, 0, 255, 255, 255, 255, 255]);
        let [b, g, r, a] = out[8..12] else { panic!() };
        assert!(r >= 253 && g <= 2 && b <= 2 && a == 255, "{r} {g} {b}");
    }
}
