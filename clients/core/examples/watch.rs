//! Watches a host for some seconds and prints what arrives: watch HOST:PORT DISPLAY CODEC SECONDS FILE CURL-ARGUMENTS...
//! The arguments go to curl for POST /api/offer (URL, cookies). FILE gets the video.

use std::ffi::{CStr, CString, c_void};
use std::io::Write;
use std::process::{Command, Stdio};
use std::sync::Mutex;
use std::time::{Duration, Instant};
use tailremote_core::*;

struct Seen {
    file: std::fs::File,
    frames: Vec<(Instant, usize)>,
    gaps: usize,
    samples: usize,
    messages: Vec<String>,
}

unsafe extern "C" fn hear(user: *mut c_void, event: i32, data: *const u8, length: usize, flag: i32) {
    // SAFETY: main keeps the Mutex until the connection is closed.
    let (seen, data) = unsafe { (&*(user as *const Mutex<Seen>), std::slice::from_raw_parts(data, length)) };
    let mut seen = seen.lock().unwrap();
    match event {
        2 => {
            seen.frames.push((Instant::now(), length));
            seen.gaps += (flag == 0) as usize;
            seen.file.write_all(data).unwrap();
        }
        3 => seen.samples += length / 8,
        5 => seen.messages.push(format!("{:02x?}", &data[..length.min(8)])),
        _ => seen.messages.push(format!("{event} {}", String::from_utf8_lossy(data))),
    }
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let [host, display, codec, seconds, file, curl @ ..] = &args[..] else { panic!("watch HOST:PORT DISPLAY CODEC SECONDS FILE CURL-ARGUMENTS...") };
    let seen = Mutex::new(Seen { file: std::fs::File::create(file).unwrap(), frames: vec![], gaps: 0, samples: 0, messages: vec![] });
    let (name, kind) = (CString::new(host.as_str()).unwrap(), CString::new(codec.as_str()).unwrap());
    // SAFETY: every pointer lives until tr_core_close.
    unsafe {
        let core = tr_core_open(name.as_ptr(), kind.as_ptr(), hear, &seen as *const _ as *mut c_void);
        assert!(!core.is_null());
        let offer = CStr::from_ptr(tr_core_offer(core)).to_str().unwrap().replace("\r\n", "\\r\\n");
        let body = format!(
            r#"{{"sdp":"{offer}","displayID":"{display}","fps":60,"maxBitrateMbps":50,"minBitrateMbps":20,"audio":true,"redirectAudio":true,"showCursor":true,"switchDirection":false,"clientId":"core-watch","codec":"{codec}"}}"#
        );
        let mut post = Command::new("curl").args(["-s", "-H", "Content-Type: application/json", "-H", "X-TailRemote: 1", "--data-binary", "@-"])
            .args(curl).stdin(Stdio::piped()).stdout(Stdio::piped()).spawn().unwrap();
        post.stdin.take().unwrap().write_all(body.as_bytes()).unwrap();
        let reply = String::from_utf8(post.wait_with_output().unwrap().stdout).unwrap();
        let sdp = reply.split_once("\"sdp\":\"").map(|r| r.1.split('"').next().unwrap().replace("\\r\\n", "\r\n").replace("\\/", "/"));
        let sdp = CString::new(sdp.unwrap_or_else(|| panic!("the host said {reply:.200}"))).unwrap();
        let asked = Instant::now();
        assert!(tr_core_answer(core, sdp.as_ptr()));
        let end = asked + Duration::from_secs_f32(seconds.parse().unwrap());
        let mut place = 0u32;
        while Instant::now() < end {
            // The pointer moves in a small circle, so there is something to send and to see.
            place += 1;
            let at = |turn: f32| ((0.5 + 0.1 * turn) * 65535.0) as u16;
            let turn = place as f32 / 20.0;
            let mut m = vec![0x01, 0];
            m.extend(at(turn.cos()).to_le_bytes());
            m.extend(at(turn.sin()).to_le_bytes());
            m.extend(place.to_le_bytes());
            tr_core_send(core, 1, m.as_ptr(), m.len());
            std::thread::sleep(Duration::from_millis(16));
        }
        tr_core_close(core);
        let seen = seen.lock().unwrap();
        let bytes: usize = seen.frames.iter().map(|f| f.1).sum();
        println!("first picture after {:?}", seen.frames.first().map(|f| f.0 - asked));
        println!("{} frames, {bytes} bytes, {} with loss before them, {:.1} s of sound", seen.frames.len(), seen.gaps, seen.samples as f32 / 48_000.0);
        println!("messages: {:?}", &seen.messages[..seen.messages.len().min(6)]);
    }
}
