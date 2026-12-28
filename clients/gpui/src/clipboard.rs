//! Two-way clipboard sync: text, pictures and files.

use clipboard_rs::common::RustImage;
use clipboard_rs::{Clipboard, ClipboardContext, RustImageData};
use futures::channel::mpsc::UnboundedSender;
use serde_json::json;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, mpsc};
use std::time::Duration;

use crate::api::{Api, Result};
use crate::net::Ui;
use crate::os;

pub enum Clip {
    /// The window got focus: send what was copied here.
    Push,
    /// The window lost focus or the user copied: fetch what was copied there.
    Pull,
}

/// The host takes a clipboard picture up to 4 MB.
const MAX_PICTURE: usize = 4 << 20;

fn picture(files: &[PathBuf]) -> Option<Vec<u8>> {
    let [file] = files else { return None };
    let ext = file.extension()?.to_str()?.to_ascii_lowercase();
    if !["png", "jpg", "jpeg", "gif", "webp", "bmp", "tif", "tiff"].contains(&ext.as_str()) {
        return None;
    }
    let png = RustImageData::from_path(file.to_str()?).ok()?.to_png().ok()?;
    Some(png.get_bytes().to_vec()).filter(|p| p.len() <= MAX_PICTURE)
}

/// Where files copied on the host are kept until the next copy. Only this program may use it: it is emptied.
fn cache_dir() -> Option<PathBuf> {
    let home = std::env::home_dir()?;
    Some(home.join(if cfg!(target_os = "macos") {
        "Library/Caches/TailRemote"
    } else if cfg!(windows) {
        "AppData/Local/TailRemoteClientClipboard"
    } else {
        ".cache/tailremote-client-clipboard"
    }))
}

/// A path from a clipboard file entry. Linux programs put percent-encoded URIs there.
fn local_path(entry: &str) -> PathBuf {
    let path = entry.strip_prefix("file://").unwrap_or(entry);
    if !cfg!(target_os = "linux") {
        return path.into();
    }
    let mut out = Vec::new();
    let mut rest = path.as_bytes();
    while let [first, tail @ ..] = rest {
        let hex = tail.get(..2).and_then(|h| std::str::from_utf8(h).ok()).and_then(|h| u8::from_str_radix(h, 16).ok());
        match hex.filter(|_| *first == b'%') {
            Some(byte) => (out.push(byte), rest = &tail[2..]),
            None => (out.push(*first), rest = tail),
        };
    }
    String::from_utf8_lossy(&out).into_owned().into()
}

fn clipboard_name(path: &Path) -> String {
    let path = path.to_string_lossy();
    if cfg!(target_os = "linux") {
        return format!("file://{}", path.split('/').map(crate::api::encode).collect::<Vec<_>>().join("/"));
    }
    path.into_owned()
}

struct Sync {
    /// Kept open: on X11 the copied data is served from it.
    board: ClipboardContext,
    api: Api,
    ui: UnboundedSender<Ui>,
    local_count: isize,
    remote_seen: String,
}

impl Sync {
    fn note(&self, s: String) {
        let _ = self.ui.unbounded_send(Ui::Status(s));
    }

    fn remote_state(&self) -> Result<(serde_json::Value, Vec<u8>, String)> {
        let v = self.api.get_json("/api/clipboard")?;
        let image = if v["image"].as_bool() == Some(true) {
            self.api.get_bytes("/api/clipboard/image")?
        } else {
            Vec::new()
        };
        let signature = if image.is_empty() {
            v.to_string()
        } else {
            let sum = image.iter().fold(0u64, |h, &b| h.wrapping_mul(1099511628211) ^ b as u64);
            format!("image {} {sum}", image.len())
        };
        Ok((v, image, signature))
    }

    fn push(&mut self) -> Result<()> {
        let count = os::change_count();
        if count == self.local_count {
            return Ok(());
        }
        self.local_count = count;
        let files: Vec<PathBuf> = self.board
            .get_files()
            .unwrap_or_default()
            .iter()
            .map(|f| local_path(f))
            .filter(|p| p.exists())
            .collect();
        // A copied picture file is sent as a picture, so it pastes as one instead of a file:// path.
        if let Some(png) = picture(&files) {
            self.api.post_bytes("/api/clipboard/image", &png)?;
        } else if !files.is_empty() {
            let progress = |name: &str| self.note(format!("Copying to host: {name}"));
            let names = files.iter().map(|f| self.api.upload(f, "clipboard", "", &progress)).collect::<Result<Vec<_>>>()?;
            self.api.set_clipboard_files(&names)?;
            self.note(String::new());
        } else if let Ok(image) = self.board.get_image() {
            let png = image.to_png()?;
            if png.get_bytes().len() > MAX_PICTURE {
                return Err("picture is over 4 MB".into());
            }
            self.api.post_bytes("/api/clipboard/image", png.get_bytes())?;
        } else if let Ok(text) = self.board.get_text() {
            if text.is_empty() {
                return Ok(());
            }
            self.api.post_json("/api/clipboard", &json!({ "text": text }))?;
        }
        self.remote_seen = self.remote_state()?.2;
        Ok(())
    }

    fn pull(&mut self) -> Result<()> {
        let (v, image, signature) = self.remote_state()?;
        if signature == self.remote_seen {
            return Ok(());
        }
        let files: Vec<&str> = v["files"].as_array().into_iter().flatten().filter_map(|f| f.as_str()).collect();
        if !files.is_empty() {
            // shortcut: files are fetched when copied, not when pasted; big copies cost that time up front.
            let cache = cache_dir().ok_or("no home folder")?;
            let dir = cache.join(format!("clip-{}", std::time::UNIX_EPOCH.elapsed()?.as_millis()));
            let _ = std::fs::remove_dir_all(&cache);
            std::fs::create_dir_all(&dir)?;
            let progress = |name: &str| self.note(format!("Copying from host: {name}"));
            let mut got = Vec::new();
            for f in files {
                let is_dir = self.api.list(f).is_ok();
                got.push(clipboard_name(&self.api.download(f, is_dir, &dir, &progress)?));
            }
            self.board.set_files(got)?;
            self.note(String::new());
        } else if !image.is_empty() {
            self.board.set_image(RustImageData::from_bytes(&image)?)?;
        } else if let Some(text) = v["text"].as_str().filter(|t| !t.is_empty()) {
            self.board.set_text(text.to_string())?;
        }
        self.remote_seen = signature;
        if cfg!(not(target_os = "macos")) {
            std::thread::sleep(Duration::from_millis(200)); // the change is counted by another thread
        }
        self.local_count = os::change_count();
        Ok(())
    }
}

pub fn clipboard_sync(api: Api, ui: UnboundedSender<Ui>, rx: mpsc::Receiver<Clip>, active: Arc<AtomicBool>) {
    std::thread::spawn(move || {
        let board = match ClipboardContext::new() {
            Ok(board) => board,
            Err(e) => return eprintln!("clipboard: {e}"),
        };
        let mut sync = Sync { board, api, ui, local_count: -1, remote_seen: String::new() };
        // The host clipboard at startup counts as seen: never overwrite what is copied here.
        sync.remote_seen = sync.remote_state().map(|s| s.2).unwrap_or_default();
        loop {
            let result = match rx.recv_timeout(Duration::from_millis(400)) {
                Ok(Clip::Push) => sync.push(),
                Ok(Clip::Pull) => {
                    std::thread::sleep(Duration::from_millis(250)); // let the host app copy first
                    sync.pull()
                }
                Err(mpsc::RecvTimeoutError::Timeout) if active.load(Ordering::Relaxed) => sync.push(),
                Err(mpsc::RecvTimeoutError::Timeout) => continue,
                Err(mpsc::RecvTimeoutError::Disconnected) => break,
            };
            if let Err(e) = result {
                sync.note(format!("Clipboard: {e}"));
            }
        }
    });
}

#[cfg(all(test, target_os = "linux"))]
mod tests {
    use super::*;

    #[test]
    fn file_names() {
        let path = Path::new("/tmp/a b/50% é#.txt");
        assert_eq!(clipboard_name(path), "file:///tmp/a%20b/50%25%20%C3%A9%23.txt");
        assert_eq!(local_path(&clipboard_name(path)), path);
        assert_eq!(local_path("/tmp/100%"), Path::new("/tmp/100%"));
    }
}
