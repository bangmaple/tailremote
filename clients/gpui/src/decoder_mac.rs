//! H.265 decode through VideoToolbox.

use objc2_core_foundation::CFRetained;
use objc2_core_video::{
    CVPixelBuffer, CVPixelBufferGetBaseAddressOfPlane, CVPixelBufferGetBytesPerRowOfPlane, CVPixelBufferGetHeight, CVPixelBufferGetWidth,
    CVPixelBufferLockBaseAddress, CVPixelBufferLockFlags, CVPixelBufferUnlockBaseAddress,
};
use std::ffi::c_void;
use std::ptr::{self, NonNull};
use str0m::RtcConfig;

pub const CODEC: &str = "H265";

pub fn offer(config: RtcConfig) -> RtcConfig {
    config.enable_h265(true)
}

/// A decoded picture. CVPixelBuffer is reference counted and safe to hand between threads.
pub struct Frame(pub CFRetained<CVPixelBuffer>);
unsafe impl Send for Frame {}

impl Frame {
    /// Width, height and the pixels as red, green, blue. The picture is full-range BT.709 in two planes.
    pub fn rgb(&self) -> Option<(u32, u32, Vec<u8>)> {
        let buffer: &CVPixelBuffer = &self.0;
        // SAFETY: the planes are read only while the buffer is locked, and only inside their rows and heights.
        unsafe {
            if CVPixelBufferLockBaseAddress(buffer, CVPixelBufferLockFlags::ReadOnly) != 0 {
                return None;
            }
            let (width, height) = (CVPixelBufferGetWidth(buffer), CVPixelBufferGetHeight(buffer));
            let luma = CVPixelBufferGetBaseAddressOfPlane(buffer, 0) as *const u8;
            let chroma = CVPixelBufferGetBaseAddressOfPlane(buffer, 1) as *const u8;
            let (luma_row, chroma_row) = (CVPixelBufferGetBytesPerRowOfPlane(buffer, 0), CVPixelBufferGetBytesPerRowOfPlane(buffer, 1));
            let mut out = Vec::with_capacity(width * height * 3);
            if !luma.is_null() && !chroma.is_null() {
                for row in 0..height {
                    for x in 0..width {
                        let y = (*luma.add(row * luma_row + x) as i32) * 256 + 128;
                        let pair = chroma.add(row / 2 * chroma_row + (x & !1));
                        let (u, v) = (*pair as i32 - 128, *pair.add(1) as i32 - 128);
                        out.extend([y + 403 * v, y - 48 * u - 120 * v, y + 475 * u].map(|c| (c >> 8).clamp(0, 255) as u8));
                    }
                }
            }
            CVPixelBufferUnlockBaseAddress(buffer, CVPixelBufferLockFlags::ReadOnly);
            (out.len() == width * height * 3).then_some((width as u32, height as u32, out))
        }
    }
}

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

#[cfg(test)]
mod tests {
    #[test]
    fn annexb() {
        let n = super::nals(&[0, 0, 0, 1, 0x40, 9, 0, 0, 1, 0x26, 7]);
        assert_eq!(n, vec![&[0x40, 9][..], &[0x26, 7][..]]);
    }
}
