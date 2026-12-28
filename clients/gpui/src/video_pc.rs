//! The host's picture, drawn by GPUI as an image.

use gpui::RenderImage;
use std::sync::{Arc, Mutex};

#[derive(Default)]
pub struct Screen(Mutex<Option<Arc<RenderImage>>>);

impl Screen {
    /// Keeps a decoded picture for the window's next drawing. Always returns its size, which wakes the window.
    pub fn show(&self, frame: Arc<RenderImage>) -> Option<(usize, usize)> {
        let size = frame.size(0);
        *self.0.lock().unwrap() = Some(frame);
        Some((size.width.0 as usize, size.height.0 as usize))
    }

    /// The newest picture that was not taken yet.
    pub fn latest(&self) -> Option<Arc<RenderImage>> {
        self.0.lock().unwrap().take()
    }

    /// The host's pointer is drawn only in game mode, which is macOS only.
    pub fn pointer(&self, _: Option<(u16, u16)>) {}
}
