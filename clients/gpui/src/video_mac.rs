//! The host's picture and pointer, shown by Core Animation under the window's own drawing, so a new
//! picture does not wait for the interface to redraw.

use objc2::rc::Retained;
use objc2::runtime::AnyObject;
use objc2::{MainThreadMarker, MainThreadOnly};
use objc2_app_kit::{NSCursor, NSView, NSWindowOrderingMode};
use objc2_core_foundation::{CFRetained, CGPoint, CGRect, CGSize};
use objc2_core_graphics::CGColor;
use objc2_core_video::{CVPixelBuffer, CVPixelBufferGetHeight, CVPixelBufferGetWidth};
use objc2_quartz_core::{CALayer, CATransaction, kCAGravityResizeAspect};
use std::sync::{Mutex, OnceLock};

#[link(name = "CoreVideo", kind = "framework")]
unsafe extern "C" {
    fn CVPixelBufferGetIOSurface(buffer: &CVPixelBuffer) -> *const AnyObject;
}

struct Layers {
    picture: Retained<CALayer>,
    pointer: Retained<CALayer>,
}
// SAFETY: Core Animation layers may be changed from any thread inside a transaction.
unsafe impl Send for Layers {}
unsafe impl Sync for Layers {}

#[derive(Default)]
struct State {
    /// Kept while on screen, so the decoder does not write into it.
    shown: Option<CFRetained<CVPixelBuffer>>,
    video: (usize, usize),
    pointer: Option<(u16, u16)>,
}
// SAFETY: CVPixelBuffer is reference counted and safe to hand between threads.
unsafe impl Send for State {}

#[derive(Default)]
pub struct Screen {
    layers: OnceLock<Layers>,
    state: Mutex<State>,
}

/// Where a point of the host picture, 0..65535 on both axes, lands in a view with its origin bottom left.
fn on_view(view: (f64, f64), video: (f64, f64), at: (u16, u16)) -> (f64, f64) {
    let scale = (view.0 / video.0).min(view.1 / video.1);
    let (w, h) = (video.0 * scale, video.1 * scale);
    let (x, y) = (at.0 as f64 / 65535.0, at.1 as f64 / 65535.0);
    ((view.0 - w) / 2.0 + x * w, (view.1 - h) / 2.0 + (1.0 - y) * h)
}

/// One change, shown at once and without the usual fade.
fn now(change: impl FnOnce()) {
    CATransaction::begin();
    CATransaction::setDisableActions(true);
    change();
    CATransaction::commit();
    CATransaction::flush();
}

impl Screen {
    /// Puts a view for the picture under `over`. The window must be transparent where the picture is.
    pub fn attach(&self, over: &NSView, mtm: MainThreadMarker) -> Option<Retained<NSView>> {
        let layers = self.layers.get_or_init(|| {
            let (picture, pointer) = (CALayer::new(), CALayer::new());
            // SAFETY: a constant string from Core Animation.
            picture.setContentsGravity(unsafe { kCAGravityResizeAspect });
            picture.setBackgroundColor(Some(&CGColor::new_generic_gray(0.0, 1.0)));
            picture.setMasksToBounds(true);
            let arrow = NSCursor::arrowCursor();
            let (image, hot) = (arrow.image(), arrow.hotSpot());
            let size = image.size();
            pointer.setBounds(CGRect::new(CGPoint::new(0.0, 0.0), CGSize::new(size.width, size.height)));
            pointer.setAnchorPoint(CGPoint::new(hot.x / size.width, 1.0 - hot.y / size.height));
            // SAFETY: an NSImage is a valid layer content.
            unsafe { pointer.setContents(Some((*image).as_ref())) };
            pointer.setHidden(true);
            picture.addSublayer(&pointer);
            Layers { picture, pointer }
        });
        let view = NSView::initWithFrame(NSView::alloc(mtm), over.frame());
        view.setLayer(Some(&layers.picture));
        view.setWantsLayer(true);
        // SAFETY: the window keeps its content view alive while this view is in it.
        let parent = unsafe { over.superview() }?;
        parent.addSubview_positioned_relativeTo(&view, NSWindowOrderingMode::Below, Some(over));
        Some(view)
    }

    /// Shows a decoded picture. Returns its size when that changed.
    pub fn show(&self, frame: CFRetained<CVPixelBuffer>) -> Option<(usize, usize)> {
        let layers = self.layers.get()?;
        let size = (CVPixelBufferGetWidth(&frame), CVPixelBufferGetHeight(&frame));
        // SAFETY: the buffer is alive; its surface lives as long as the buffer.
        let surface = unsafe { CVPixelBufferGetIOSurface(&frame) };
        let mut state = self.state.lock().unwrap();
        // SAFETY: an IOSurface is a valid layer content.
        now(|| unsafe { layers.picture.setContents(surface.as_ref()) });
        state.shown = Some(frame);
        (std::mem::replace(&mut state.video, size) != size).then_some(size)
    }

    /// Draws the host's pointer at a point of the picture, or hides it.
    pub fn pointer(&self, at: Option<(u16, u16)>) {
        let Some(layers) = self.layers.get() else { return };
        let mut state = self.state.lock().unwrap();
        state.pointer = at;
        let video = (state.video.0 as f64, state.video.1 as f64);
        now(|| {
            let bounds = layers.picture.bounds().size;
            match at.filter(|_| video.0 > 0.0) {
                Some(at) => {
                    let (x, y) = on_view((bounds.width, bounds.height), video, at);
                    layers.pointer.setPosition(CGPoint::new(x, y));
                    layers.pointer.setHidden(false);
                }
                None => layers.pointer.setHidden(true),
            }
        });
    }
}

#[cfg(test)]
mod tests {
    use super::on_view;

    #[test]
    fn pointer_place() {
        // 16:10 picture in a wider view: bars left and right, top of the picture is the top of the view.
        assert_eq!(on_view((2000.0, 1000.0), (1920.0, 1200.0), (0, 0)), (200.0, 1000.0));
        assert_eq!(on_view((2000.0, 1000.0), (1920.0, 1200.0), (65535, 65535)), (1800.0, 0.0));
    }
}
