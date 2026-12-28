//! Low-delay H.264 encoding of camera pictures through VideoToolbox.

use std::ffi::c_void;
use std::ptr;

use crate::decoder::{CFRef, CFRelease, CFNumberCreate, CMTime, kCFBooleanFalse, kCFBooleanTrue};

type Output = unsafe extern "C" fn(*mut c_void, *mut c_void, i32, u32, CFRef);

#[link(name = "CoreMedia", kind = "framework")]
unsafe extern "C" {
    fn CMSampleBufferGetDataBuffer(sample: CFRef) -> CFRef;
    fn CMSampleBufferGetFormatDescription(sample: CFRef) -> CFRef;
    fn CMBlockBufferGetDataLength(block: CFRef) -> usize;
    fn CMBlockBufferCopyDataBytes(block: CFRef, offset: usize, len: usize, dest: *mut c_void) -> i32;
    fn CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format: CFRef, index: usize, set: *mut *const u8, size: *mut usize, count: *mut usize, header_len: *mut i32) -> i32;
}

#[link(name = "VideoToolbox", kind = "framework")]
unsafe extern "C" {
    fn VTCompressionSessionCreate(a: CFRef, width: i32, height: i32, codec: u32, spec: CFRef, source: CFRef, data: CFRef, callback: Output, context: *mut c_void, out: *mut CFRef) -> i32;
    fn VTCompressionSessionEncodeFrame(s: CFRef, image: *const c_void, at: CMTime, duration: CMTime, properties: CFRef, frame: *mut c_void, info: *mut u32) -> i32;
    fn VTCompressionSessionCompleteFrames(s: CFRef, until: CMTime) -> i32;
    fn VTCompressionSessionInvalidate(s: CFRef);
    fn VTSessionSetProperty(s: CFRef, key: CFRef, value: CFRef) -> i32;
    static kVTCompressionPropertyKey_RealTime: CFRef;
    static kVTCompressionPropertyKey_AllowFrameReordering: CFRef;
    static kVTCompressionPropertyKey_ProfileLevel: CFRef;
    static kVTCompressionPropertyKey_AverageBitRate: CFRef;
    static kVTCompressionPropertyKey_MaxKeyFrameInterval: CFRef;
    static kVTCompressionPropertyKey_ExpectedFrameRate: CFRef;
    static kVTProfileLevel_H264_Main_AutoLevel: CFRef;
}

/// Bits per second: where a camera starts, and how far the link may push it. JPEG took five times the most.
pub const START: i32 = 1_000_000;
pub const LOWEST: i32 = 300_000;
pub const HIGHEST: i32 = 2_500_000;

/// Turns length-prefixed NAL units into Annex B, with the parameter sets before a keyframe.
fn annexb(params: &[Vec<u8>], mut units: &[u8]) -> Vec<u8> {
    let mut nals = Vec::new();
    while let Some((len, rest)) = units.split_first_chunk::<4>() {
        let Some((nal, rest)) = rest.split_at_checked(u32::from_be_bytes(*len) as usize) else { break };
        nals.push(nal);
        units = rest;
    }
    let keyframe = nals.iter().any(|n| n.first().is_some_and(|b| b & 0x1f == 5));
    let mut out = Vec::new();
    for nal in params.iter().filter(|_| keyframe).map(Vec::as_slice).chain(nals) {
        out.extend_from_slice(&[0, 0, 0, 1]);
        out.extend_from_slice(nal);
    }
    out
}

unsafe extern "C" fn encoded(context: *mut c_void, _: *mut c_void, status: i32, _: u32, sample: CFRef) {
    if status != 0 || sample.is_null() {
        return;
    }
    // SAFETY: context is the Encoder's boxed slot; the sample is alive for this call.
    unsafe {
        let format = CMSampleBufferGetFormatDescription(sample);
        let mut params = Vec::new();
        for index in 0..2 {
            let (mut set, mut size, mut count, mut header) = (ptr::null(), 0, 0, 0);
            if CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, index, &mut set, &mut size, &mut count, &mut header) == 0 {
                params.push(std::slice::from_raw_parts(set, size).to_vec());
            }
        }
        let block = CMSampleBufferGetDataBuffer(sample);
        let mut units = vec![0u8; CMBlockBufferGetDataLength(block)];
        if CMBlockBufferCopyDataBytes(block, 0, units.len(), units.as_mut_ptr().cast()) == 0 {
            *context.cast::<Vec<u8>>() = annexb(&params, &units);
        }
    }
}

pub struct Encoder {
    session: CFRef,
    size: (usize, usize),
    frames: i64,
    out: Box<Vec<u8>>,
}

impl Encoder {
    pub fn new(width: usize, height: usize) -> Option<Self> {
        let mut e = Encoder { session: ptr::null(), size: (width, height), frames: 0, out: Box::default() };
        // SAFETY: the context outlives the session, and every created number is released once.
        unsafe {
            let context = (&mut *e.out as *mut Vec<u8>).cast();
            let codec = u32::from_be_bytes(*b"avc1");
            if VTCompressionSessionCreate(ptr::null(), width as i32, height as i32, codec, ptr::null(), ptr::null(), ptr::null(), encoded, context, &mut e.session) != 0 {
                return None;
            }
            VTSessionSetProperty(e.session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
            VTSessionSetProperty(e.session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
            VTSessionSetProperty(e.session, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_Main_AutoLevel);
            for (key, value) in [
                (kVTCompressionPropertyKey_MaxKeyFrameInterval, 60),
                (kVTCompressionPropertyKey_ExpectedFrameRate, 30),
            ] {
                let number = CFNumberCreate(ptr::null(), 3, (&value as *const i32).cast());
                VTSessionSetProperty(e.session, key, number);
                CFRelease(number);
            }
        }
        e.set_bitrate(START);
        Some(e)
    }

    pub fn set_bitrate(&mut self, bits: i32) {
        // SAFETY: the session is open and the number is released once.
        unsafe {
            let number = CFNumberCreate(ptr::null(), 3, (&bits as *const i32).cast());
            VTSessionSetProperty(self.session, kVTCompressionPropertyKey_AverageBitRate, number);
            CFRelease(number);
        }
    }

    pub fn size(&self) -> (usize, usize) {
        self.size
    }

    /// Encodes one picture and waits for it. `image` is a live CVPixelBuffer.
    pub fn encode(&mut self, image: *const c_void) -> Option<Vec<u8>> {
        let at = CMTime { value: self.frames, timescale: 30, flags: 1, epoch: 0 };
        let never = CMTime { value: 0, timescale: 0, flags: 0, epoch: 0 };
        self.frames += 1;
        // SAFETY: the session is open and the caller keeps the picture alive for this call.
        unsafe {
            if VTCompressionSessionEncodeFrame(self.session, image, at, never, ptr::null(), ptr::null_mut(), ptr::null_mut()) != 0 {
                return None;
            }
            VTCompressionSessionCompleteFrames(self.session, never);
        }
        Some(std::mem::take(&mut *self.out)).filter(|o| !o.is_empty())
    }
}

impl Drop for Encoder {
    fn drop(&mut self) {
        // SAFETY: the session came from Create and is released once.
        unsafe {
            VTCompressionSessionInvalidate(self.session);
            CFRelease(self.session);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::annexb;

    #[test]
    fn keyframes_carry_their_parameters() {
        let params = [vec![0x67, 1], vec![0x68, 2]];
        let key = annexb(&params, &[0, 0, 0, 2, 0x65, 9]);
        assert_eq!(crate::decoder::nals(&key), [&[0x67, 1][..], &[0x68, 2], &[0x65, 9]]);
        let delta = annexb(&params, &[0, 0, 0, 2, 0x41, 9, 0, 0, 0, 9, 1]); // the second length lies
        assert_eq!(delta, [0, 0, 0, 1, 0x41, 9]);
    }
}
