//! The same interface for Java: class Core of the Android app.

use std::ffi::{CStr, CString, c_void};

use jni::objects::{GlobalRef, JByteArray, JFloatArray, JObject, JString, JValue};
use jni::sys::{jboolean, jint, jlong, jstring};
use jni::{JNIEnv, JavaVM};

use crate::{Core, tr_core_answer, tr_core_close, tr_core_offer, tr_core_open, tr_core_send, tr_core_voice};

struct Peer {
    core: *mut Core,
    /// Outlives the connection's thread, which tr_core_close waits for.
    listener: *mut Listener,
}

struct Listener {
    vm: JavaVM,
    object: GlobalRef,
}

/// Hands the bytes over without a copy: the buffer is valid during the call only.
unsafe extern "C" fn tell(user: *mut c_void, event: i32, data: *const u8, length: usize, flag: i32) {
    // SAFETY: `user` is the listener of `open`.
    let listener = unsafe { &*user.cast::<Listener>() };
    let Ok(mut env) = listener.vm.attach_current_thread_as_daemon() else { return };
    // This thread never returns to Java, so its references need a frame to go away.
    let told = env.with_local_frame(4, |env| -> jni::errors::Result<()> {
        let mut nothing = 0u8;
        let start = if length == 0 { &raw mut nothing } else { data.cast_mut() };
        // SAFETY: the data lives until this function returns, and Java only reads it.
        let buffer = unsafe { env.new_direct_byte_buffer(start, length)? };
        env.call_method(&listener.object, "event", "(ILjava/nio/ByteBuffer;I)V", &[JValue::Int(event), JValue::Object(&buffer), JValue::Int(flag)])?;
        Ok(())
    });
    if told.is_err() {
        let _ = env.exception_describe();
        let _ = env.exception_clear();
    }
}

fn text(env: &mut JNIEnv, value: &JString) -> Option<CString> {
    let value: String = env.get_string(value).ok()?.into();
    CString::new(value).ok()
}

/// SAFETY: `peer` comes from `open` and is not closed; Core.java keeps both promises with a lock.
unsafe fn core(peer: jlong) -> *mut Core {
    unsafe { (*(peer as *const Peer)).core }
}

#[unsafe(no_mangle)]
extern "system" fn Java_io_github_bangmaple_tailremote_Core_open(mut env: JNIEnv, object: JObject, host: JString, codec: JString) -> jlong {
    let (Some(host), Some(codec)) = (text(&mut env, &host), text(&mut env, &codec)) else { return 0 };
    let (Ok(vm), Ok(object)) = (env.get_java_vm(), env.new_global_ref(object)) else { return 0 };
    let listener = Box::into_raw(Box::new(Listener { vm, object }));
    // SAFETY: both are C strings, and the listener lives until `close`.
    let core = unsafe { tr_core_open(host.as_ptr(), codec.as_ptr(), tell, listener.cast()) };
    if core.is_null() {
        // SAFETY: nobody else has it.
        drop(unsafe { Box::from_raw(listener) });
        return 0;
    }
    Box::into_raw(Box::new(Peer { core, listener })) as jlong
}

#[unsafe(no_mangle)]
extern "system" fn Java_io_github_bangmaple_tailremote_Core_offer(env: JNIEnv, _: JObject, peer: jlong) -> jstring {
    // SAFETY: see `core`.
    let offer = unsafe { CStr::from_ptr(tr_core_offer(core(peer))) };
    env.new_string(offer.to_string_lossy()).map_or(std::ptr::null_mut(), |text| text.into_raw())
}

#[unsafe(no_mangle)]
extern "system" fn Java_io_github_bangmaple_tailremote_Core_answer(mut env: JNIEnv, _: JObject, peer: jlong, sdp: JString) -> jboolean {
    let Some(sdp) = text(&mut env, &sdp) else { return 0 };
    // SAFETY: see `core`.
    unsafe { tr_core_answer(core(peer), sdp.as_ptr()) as jboolean }
}

#[unsafe(no_mangle)]
extern "system" fn Java_io_github_bangmaple_tailremote_Core_send(env: JNIEnv, _: JObject, peer: jlong, channel: jint, data: JByteArray) {
    let Ok(data) = env.convert_byte_array(&data) else { return };
    // SAFETY: see `core`.
    unsafe { tr_core_send(core(peer), channel, data.as_ptr(), data.len()) }
}

#[unsafe(no_mangle)]
extern "system" fn Java_io_github_bangmaple_tailremote_Core_voice(env: JNIEnv, _: JObject, peer: jlong, samples: JFloatArray, count: jint) {
    let mut sound = vec![0f32; count.max(0) as usize];
    if env.get_float_array_region(&samples, 0, &mut sound).is_err() {
        return;
    }
    // SAFETY: see `core`.
    unsafe { tr_core_voice(core(peer), sound.as_ptr(), sound.len()) }
}

#[unsafe(no_mangle)]
extern "system" fn Java_io_github_bangmaple_tailremote_Core_close(_: JNIEnv, _: JObject, peer: jlong) {
    // SAFETY: see `core`; the connection's thread is gone before its listener.
    unsafe {
        let peer = Box::from_raw(peer as *mut Peer);
        tr_core_close(peer.core);
        drop(Box::from_raw(peer.listener));
    }
}
