package io.github.bangmaple.tailremote;

import android.graphics.SurfaceTexture;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.Surface;
import android.view.TextureView;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.function.Consumer;
import org.json.JSONArray;

import org.json.JSONObject;

/** The video of one emulator on the computer, and what the person does to it. */
final class DeviceStream implements TextureView.SurfaceTextureListener {
    private final AgentsHost host;
    private final String path;
    final TextureView view;
    /** Told on the main thread: the size of the screen, and a problem or null. */
    Runnable sized = () -> {};
    Consumer<String> problem = text -> {};
    int width, height;
    private boolean wanted;
    private Thread loop;

    DeviceStream(Pieces pieces, AgentsHost host, String id) {
        this.host = host;
        path = "/api/agents/devices/" + id;
        view = new TextureView(pieces.activity);
        view.setSurfaceTextureListener(this);
    }

    void show(boolean on) {
        wanted = on;
        begin();
    }

    private void begin() {
        boolean on = wanted && view.isAvailable();
        if (!on && loop != null) {
            loop.interrupt();
            loop = null;
        } else if (on && loop == null) {
            SurfaceTexture texture = view.getSurfaceTexture();
            loop = new Thread(() -> run(texture), "emulator");
            loop.start();
        }
    }

    @Override public void onSurfaceTextureAvailable(SurfaceTexture texture, int width, int height) { begin(); }
    @Override public void onSurfaceTextureSizeChanged(SurfaceTexture texture, int width, int height) {}
    @Override public void onSurfaceTextureUpdated(SurfaceTexture texture) {}

    @Override
    public boolean onSurfaceTextureDestroyed(SurfaceTexture texture) {
        // The decoder lets go of it on its own thread, a moment later.
        if (loop != null) loop.interrupt();
        loop = null;
        return true;
    }

    /** Asks for the next pictures as soon as the last ones are here, so a slow connection gets fewer answers and no queue. */
    private void run(SurfaceTexture texture) {
        long place = 0;
        Surface surface = new Surface(texture);
        Decoder decoder = null;
        int failed = 0;
        try {
            while (!Thread.interrupted()) {
                try {
                    byte[] data = host.bytes(path + "/video", Map.of("from", Long.toUnsignedString(place)), 20000);
                    if (Thread.interrupted()) return;
                    if (data.length < 16) throw new IOException();
                    failed = 0;
                    place = 0;
                    for (int i = 7; i >= 0; i--) place = place << 8 | data[i] & 0xFF;
                    int w = data[8] & 0xFF | (data[9] & 0xFF) << 8, h = data[10] & 0xFF | (data[11] & 0xFF) << 8;
                    view.post(() -> {
                        problem.accept(null);
                        if (w == 0 || h == 0 || (w == width && h == height)) return;
                        width = w;
                        height = h;
                        sized.run();
                    });
                    if (data.length == 16) continue;
                    if (data[12] != 0 || decoder == null || decoder.broken) {
                        // Only an answer that starts over has what a new decoder needs.
                        if (data[12] == 0) { place = 0; continue; }
                        if (decoder != null) decoder.close();
                        decoder = null;
                        decoder = new Decoder(surface, w, h);
                    }
                    for (byte[] picture : pictures(data, 16)) decoder.add(picture);
                } catch (IOException | IllegalStateException e) {
                    if (Thread.interrupted()) return;
                    if (decoder != null) decoder.close();
                    decoder = null;
                    place = 0;
                    String says = host.problem(e).getMessage();
                    // One failure is common when the app comes back, and the next try mends it.
                    if (++failed > 1) view.post(() -> problem.accept(says));
                    Thread.sleep(failed > 1 ? 1500 : 200);
                }
            }
        } catch (InterruptedException e) {
            // Not looked at any more.
        } finally {
            if (decoder != null) decoder.close();
            surface.release();
        }
    }

    /** Cuts the video into pictures, each with the parameters before it. */
    static List<byte[]> pictures(byte[] data, int from) {
        List<byte[]> all = new ArrayList<>();
        int start = from;
        boolean full = false;
        for (int i = from; i + 4 < data.length; i++) {
            if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1) continue;
            int type = data[i + 3] & 31;
            boolean part = type == 1 || type == 5;
            // The first part of a picture starts at its first block, which is a 1 bit.
            if (full && (!part || (data[i + 4] & 0x80) != 0)) {
                int end = i > start && data[i - 1] == 0 ? i - 1 : i;
                all.add(Arrays.copyOfRange(data, start, end));
                start = end;
                full = false;
            }
            full |= part;
            i += 3;
        }
        if (full) all.add(Arrays.copyOfRange(data, start, data.length));
        return all;
    }

    private static final class Decoder extends MediaCodec.Callback {
        private final HandlerThread thread = new HandlerThread("emulator pictures");
        private final BlockingQueue<Integer> free = new LinkedBlockingQueue<>();
        private final MediaCodec codec;
        volatile boolean broken;

        Decoder(Surface surface, int width, int height) throws IOException {
            thread.start();
            MediaCodec made = null;
            try {
                made = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
                made.setCallback(this, new Handler(thread.getLooper()));
                MediaFormat format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, width, height);
                format.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 2 << 20);
                if (Build.VERSION.SDK_INT >= 30) format.setInteger(MediaFormat.KEY_LOW_LATENCY, 1);
                made.configure(format, surface, null, 0);
                made.start();
            } catch (IOException | RuntimeException e) {
                if (made != null) made.release();
                thread.quitSafely();
                throw new IOException(e);
            }
            codec = made;
        }

        void add(byte[] picture) throws InterruptedException {
            Integer at = free.poll(1, TimeUnit.SECONDS);
            if (at == null || picture.length > 2 << 20) { broken = true; return; }
            codec.getInputBuffer(at).put(picture);
            codec.queueInputBuffer(at, 0, picture.length, System.nanoTime() / 1000, 0);
        }

        @Override public void onInputBufferAvailable(MediaCodec codec, int at) { free.add(at); }
        @Override public void onOutputFormatChanged(MediaCodec codec, MediaFormat format) {}
        @Override public void onError(MediaCodec codec, MediaCodec.CodecException e) { broken = true; }

        @Override
        public void onOutputBufferAvailable(MediaCodec codec, int at, MediaCodec.BufferInfo info) {
            try {
                codec.releaseOutputBuffer(at, true);
            } catch (IllegalStateException e) {
                broken = true;
            }
        }

        void close() {
            codec.release();
            thread.quitSafely();
        }
    }

    // What the person does. All of it on the main thread.

    private final List<JSONObject> waiting = new ArrayList<>();
    private List<int[]> points = new ArrayList<>();
    private boolean sending, again;
    /** Where the finger is while it is down. */
    private int[] held;

    /** kind: 0 down, 1 move, 2 up. The place goes from 0 to 1 across the picture. */
    void touch(int kind, float x, float y) {
        int[] point = {kind, Math.round(Math.max(0, Math.min(1, x)) * 10000), Math.round(Math.max(0, Math.min(1, y)) * 10000)};
        held = kind == 2 ? null : point;
        points.add(point);
        for (int i = 0; points.size() > 60 && i < points.size(); i++) if (points.get(i)[0] == 1) points.remove(i--);
        send();
    }

    void press(String key) { queue("key", key); }

    void type(String text) {
        // Android's input command takes only these.
        String plain = text.replaceAll("[^ -~]", "");
        if (!plain.isEmpty()) queue("text", plain.substring(0, Math.min(500, plain.length())));
        if (text.indexOf('\n') >= 0) press("enter");
    }

    /** What was not sent yet is of no use any more, but a finger must not stay down over there. */
    void leave() {
        waiting.clear();
        points = new ArrayList<>();
        if (held != null) points.add(new int[] {2, held[1], held[2]});
        held = null;
        send();
    }

    private void queue(String name, String value) {
        flush();
        waiting.add(new JSONObject(Map.of(name, value)));
        send();
    }

    private void flush() {
        if (points.isEmpty()) return;
        waiting.add(touches(points));
        points = new ArrayList<>();
    }

    private static JSONObject touches(List<int[]> points) {
        JSONArray all = new JSONArray();
        for (int[] point : points) all.put(new JSONArray(Arrays.asList(point[0], point[1], point[2])));
        return new JSONObject(Map.of("touch", all));
    }

    /** One request at a time keeps the order; what comes meanwhile goes out together. */
    private void send() {
        if (sending) return;
        if (waiting.isEmpty()) flush();
        if (waiting.isEmpty()) return;
        sending = true;
        JSONObject item = waiting.remove(0);
        host.run(() -> host.post(path + "/input", item, 15000), ok -> {
            sending = again = false;
            send();
        }, e -> {
            problem.accept(e.getMessage());
            JSONArray touched = item.optJSONArray("touch");
            JSONArray last = touched == null ? null : touched.optJSONArray(touched.length() - 1);
            again = !again && last != null && last.optInt(0) == 2;
            if (again) waiting.add(0, touches(List.of(new int[] {2, last.optInt(1), last.optInt(2)})));
            AgentsHost.MAIN.postDelayed(() -> {
                sending = false;
                send();
            }, 500);
        });
    }
}
