package io.github.bangmaple.tailremote;

import java.nio.ByteBuffer;

/** One connection to a computer: the shared Rust library in clients/core. */
final class Core {
    static final int OPEN = 0, CLOSED = 1, VIDEO = 2, SOUND = 3, TEXT = 4, BINARY = 5;
    static final int INPUT = 0, MOUSE = 1, MEDIA = 2, CAMERA = 3;

    interface Listener {
        /** Runs on the thread of the connection. The data is valid only during the call. */
        void event(int kind, ByteBuffer data, int flag);
    }

    static {
        System.loadLibrary("tailremote_core");
    }

    private final Listener listener;
    private long peer;

    /** Looks up the name of the computer, so not on the main thread. */
    Core(String host, String codec, Listener listener) {
        this.listener = listener;
        synchronized (this) {
            peer = open(host, codec);
        }
    }

    synchronized String offer() {
        return peer == 0 ? null : offer(peer);
    }

    synchronized boolean answer(String sdp) {
        return peer != 0 && answer(peer, sdp);
    }

    synchronized void send(int channel, byte[] data) {
        if (peer != 0) send(peer, channel, data);
    }

    synchronized void voice(float[] samples, int count) {
        if (peer != 0) voice(peer, samples, count);
    }

    /** Never from the listener. Waits outside the lock, because the connection's thread may be in send(). */
    void close() {
        long old;
        synchronized (this) {
            old = peer;
            peer = 0;
        }
        if (old != 0) close(old);
    }

    /** Called by the library. */
    private void event(int kind, ByteBuffer data, int flag) {
        listener.event(kind, data, flag);
    }

    private native long open(String host, String codec);
    private native String offer(long peer);
    private native boolean answer(long peer, String sdp);
    private native void send(long peer, int channel, byte[] data);
    private native void voice(long peer, float[] samples, int count);
    private native void close(long peer);
}
