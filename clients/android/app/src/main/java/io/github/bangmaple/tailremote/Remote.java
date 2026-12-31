package io.github.bangmaple.tailremote;

import android.content.ContentResolver;
import android.database.Cursor;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.net.Uri;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.Process;
import android.provider.OpenableColumns;
import android.view.Surface;
import android.webkit.CookieManager;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.BiConsumer;
import java.util.function.Consumer;

/** A session with one computer: requests, picture and sound. The screen only hears of changes, on the main thread. */
final class Remote {
    enum State { CONNECTING, LIVE, CODE, LOCKED, REVERSED, STOPPED }

    interface Screen {
        void state(State state, String text);
        void size(int width, int height);
        void cursor(String shape);
        void pointer(float x, float y, boolean visible);
    }

    /** What the user chose. 0 or null leaves it to the computer. */
    static final class Options {
        int fps = 60;
        int bitrate;
        int maxHeight;
        boolean sound = true;
        String display;
    }

    final String origin;
    volatile JSONObject status;
    volatile Options options;
    private final String address;
    private final Screen screen;
    private final String clientId = UUID.randomUUID().toString();
    private final Handler main = new Handler(Looper.getMainLooper());
    private final HandlerThread thread = new HandlerThread("remote");
    private final Handler work;
    private final ExecutorService uploads = Executors.newSingleThreadExecutor();
    private final Object picture = new Object();
    private Surface surface;
    private Decoder decoder;
    private String mime;
    private int width, height;
    private boolean needKey = true;
    private volatile boolean shown;
    /** Out of sight: a new connection starts quiet too, and nobody waits for a picture. */
    volatile boolean resting;
    private long askedForKey;
    volatile boolean askedForSound;
    private volatile boolean stopped, muted;
    private volatile Core core;
    private String session;
    private AudioTrack track;
    private boolean visited;
    private int failures;

    Remote(String address, Options options, Screen screen) {
        this.address = address;
        this.origin = Address.origin(address);
        this.options = options;
        this.screen = screen;
        thread.start();
        work = new Handler(thread.getLooper());
        work.post(() -> connect(false));
    }

    // From the screen, on the main thread.

    void send(int channel, byte[] data) {
        Core now = core;
        if (now != null) now.send(channel, data);
    }

    void voice(float[] samples, int count) {
        Core now = core;
        if (now != null) now.voice(samples, count);
    }

    void mute(boolean on) {
        muted = on;
    }

    /** With null the decoder is gone when this returns, as Android wants it. */
    void surface(Surface next) {
        synchronized (picture) {
            surface = next;
            dropDecoder();
        }
        askForKey(true);
    }

    void again(boolean switchDirection) {
        work.removeCallbacksAndMessages(null);
        work.post(() -> {
            hangUp(true);
            connect(switchDirection);
        });
    }

    void signIn(String code) {
        work.post(() -> {
            Reply reply = request("POST", "/api/auth", json("token", code), 8000);
            if (reply.status == 200) connect(false);
            else say(State.CODE, reply.error());
        });
    }

    void unlock(String password) {
        work.post(() -> {
            Reply reply = request("POST", "/api/unlock", json("password", password), 20000);
            if (reply.status == 200) connect(false);
            else say(State.LOCKED, reply.error());
        });
    }

    /** Posts and hands the answer back on the main thread. */
    void post(String path, JSONObject body, Consumer<Reply> then) {
        work.post(() -> {
            Reply reply = request("POST", path, body, 15000);
            main.post(() -> { if (!stopped) then.accept(reply); });
        });
    }

    /** One file at a time, next to the other requests. Answers on the main thread. */
    void upload(ContentResolver from, Uri file, Consumer<String> started, BiConsumer<String, Boolean> done) {
        uploads.execute(() -> {
            String name = "file";
            boolean sent = false;
            HttpURLConnection connection = null;
            try {
                long size = -1;
                try (Cursor about = from.query(file, new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE}, null, null, null)) {
                    if (about != null && about.moveToFirst()) {
                        if (!about.isNull(0)) name = about.getString(0);
                        if (!about.isNull(1)) size = about.getLong(1);
                    }
                }
                String shown = name;
                main.post(() -> started.accept(shown));
                String url = origin + "/api/files/upload";
                connection = (HttpURLConnection) new URL(url).openConnection();
                connection.setConnectTimeout(5000);
                connection.setReadTimeout(30000);
                connection.setInstanceFollowRedirects(false);
                connection.setRequestMethod("POST");
                connection.setDoOutput(true);
                connection.setRequestProperty("X-TailRemote", "1");
                connection.setRequestProperty("Origin", Ai.originHeader(origin));
                connection.setRequestProperty("Content-Type", "application/octet-stream");
                connection.setRequestProperty("X-Filename", Uri.encode(name));
                connection.setRequestProperty("X-Destination", "downloads");
                String cookie = CookieManager.getInstance().getCookie(url);
                if (cookie != null) connection.setRequestProperty("Cookie", cookie);
                if (size < 0) throw new IOException("size unknown");
                connection.setFixedLengthStreamingMode(size);
                try (InputStream in = from.openInputStream(file); OutputStream out = connection.getOutputStream()) {
                    byte[] buffer = new byte[1 << 16];
                    for (int n; !stopped && (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
                }
                sent = connection.getResponseCode() / 100 == 2;
            } catch (IOException | RuntimeException e) {
                // Told below.
            } finally {
                if (connection != null) connection.disconnect();
            }
            String shown = name;
            boolean ok = sent;
            main.post(() -> { if (!stopped) done.accept(shown, ok); });
        });
    }

    /** Frame rate and data use change without a new connection. */
    void stream(JSONObject change) {
        work.post(() -> { if (session != null) request("POST", "/api/sessions/" + session + "/stream", change, 5000); });
    }

    void stop() {
        stopped = true;
        main.removeCallbacksAndMessages(null);
        surface(null);
        work.removeCallbacksAndMessages(null);
        work.post(() -> hangUp(true));
        thread.quitSafely();
        uploads.shutdownNow();
    }

    // On the work thread.

    private void connect(boolean switchDirection) {
        if (stopped) return;
        hangUp(true);
        say(State.CONNECTING, null);
        // A link with a token signs in by itself.
        String link = Address.rest(address);
        if (!visited && !link.isEmpty()) request("GET", link, null, 8000);
        visited = true;
        Reply reply = request("GET", "/api/status", null, 8000);
        if (reply.asksForCode()) { say(State.CODE, null); return; }
        if (reply.status != 200) { later(reply); return; }
        status = reply.json;
        JSONObject display = display(reply.json.optJSONArray("displays"), options.display);
        if (display == null) { say(State.STOPPED, reply.json.optString("lastSessionError")); return; }

        String codec = has(reply.json.optJSONArray("codecs"), "H265") && decodes(MediaFormat.MIMETYPE_VIDEO_HEVC) ? "H265" : "H264";
        synchronized (picture) {
            dropDecoder();
            mime = codec.equals("H265") ? MediaFormat.MIMETYPE_VIDEO_HEVC : MediaFormat.MIMETYPE_VIDEO_AVC;
            width = display.optInt("pixelWidth", 1920);
            height = display.optInt("pixelHeight", 1080);
        }
        Core[] self = new Core[1];
        URL url;
        try {
            url = new URL(origin);
        } catch (IOException e) {
            say(State.STOPPED, e.getMessage());
            return;
        }
        int port = url.getPort() < 0 ? url.getDefaultPort() : url.getPort();
        Core next = new Core(url.getHost() + ":" + port, codec, (kind, data, flag) -> event(self[0], kind, data, flag));
        self[0] = next;
        core = next;
        String offer = next.offer();
        if (offer == null) { hangUp(false); later(new Reply()); return; }
        try {
            Options chosen = options;
            int most = resting ? 1 : chosen.bitrate;
            askedForSound = chosen.sound;
            JSONObject body = new JSONObject().put("sdp", offer).put("displayID", display.getString("id"))
                    .put("fps", resting ? 30 : chosen.fps).put("audio", chosen.sound).put("showCursor", false)
                    .put("clientId", clientId).put("codec", codec);
            if (most > 0) body.put("maxBitrateMbps", most);
            if (chosen.maxHeight > 0) body.put("maxWidth", 16384).put("maxHeight", chosen.maxHeight);
            if (switchDirection) body.put("switchDirection", true);
            reply = request("POST", "/api/offer", body, 15000);
        } catch (JSONException e) {
            reply = new Reply();
        }
        if (reply.status == 200) {
            session = reply.json.optString("sessionID", null);
            if (stopped) hangUp(true);
            else if (!next.answer(reply.json.optString("sdp"))) { hangUp(true); later(new Reply()); }
            else { shown = false; work.postDelayed(() -> untilShown(next), 500); }
            return;
        }
        hangUp(false);
        if (reply.asksForCode()) say(State.CODE, null);
        else if (reply.code().equals("session-locked")) say(status.optBoolean("canUnlock") ? State.LOCKED : State.STOPPED, reply.error());
        else if (reply.code().equals("reverse-control")) say(State.REVERSED, reply.error());
        else if (reply.status >= 400 && reply.status < 500 && reply.status != 429) say(State.STOPPED, reply.error());
        else later(reply);
    }

    /** Tries again by itself, with longer pauses the longer it does not work. */
    private void later(Reply reply) {
        if (stopped) return;
        say(State.CONNECTING, reply.error());
        work.postDelayed(() -> connect(false), Math.min(8000, 500L << Math.min(failures++, 4)));
    }

    private void hangUp(boolean tell) {
        Core old = core;
        core = null;
        if (old != null) old.close();
        synchronized (picture) {
            dropDecoder();
        }
        if (track != null) track.release();
        track = null;
        if (tell && session != null) request("DELETE", "/api/sessions/" + session, null, 3000);
        session = null;
    }

    private void lost(Core which, String why) {
        if (which != core || stopped) return;
        boolean replaced = why.equals("session-replaced"), locked = why.equals("session-locked");
        hangUp(false);
        if (replaced) say(State.STOPPED, why);
        else if (locked && status.optBoolean("canUnlock")) say(State.LOCKED, null);
        else later(new Reply());
    }

    private void say(State state, String text) {
        main.post(() -> { if (!stopped) screen.state(state, text); });
    }

    // On the thread of the connection.

    private void event(Core from, int kind, ByteBuffer data, int flag) {
        if (stopped) return;
        switch (kind) {
            case Core.OPEN:
                from.send(Core.INPUT, new byte[] {0x0B, 1});
                break;
            case Core.CLOSED: {
                String why = text(data);
                work.post(() -> lost(from, why));
                break;
            }
            case Core.VIDEO:
                video(from, data, flag != 0);
                break;
            case Core.SOUND:
                sound(from, data);
                break;
            case Core.TEXT: {
                String message = text(data);
                if (message.equals("session-replaced") || message.equals("session-locked")) work.post(() -> lost(from, message));
                break;
            }
            case Core.BINARY:
                binary(data.order(ByteOrder.LITTLE_ENDIAN));
                break;
            default:
        }
    }

    private void binary(ByteBuffer data) {
        int length = data.remaining();
        if (length >= 6 && data.get(0) == 0x23) {
            float x = (data.getShort(1) & 0xFFFF) / 65535f, y = (data.getShort(3) & 0xFFFF) / 65535f;
            boolean visible = data.get(5) != 0;
            main.post(() -> screen.pointer(x, y, visible));
        } else if (length >= 2 && data.get(0) == 0x11 && length >= 2 + (data.get(1) & 0xFF)) {
            byte[] name = new byte[data.get(1) & 0xFF];
            data.position(2);
            data.get(name);
            main.post(() -> screen.cursor(new String(name, StandardCharsets.UTF_8)));
        }
    }

    private void sound(Core from, ByteBuffer data) {
        if (muted || from != core) return;
        if (track == null) {
            AudioFormat format = new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_FLOAT).setSampleRate(48000)
                    .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).build();
            int least = AudioTrack.getMinBufferSize(48000, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_FLOAT);
            // 60 ms take up the uneven arrival; what does not fit is dropped, so sound never falls behind the picture.
            AudioTrack made = new AudioTrack.Builder().setAudioFormat(format).setBufferSizeInBytes(Math.max(least, 48000 * 8 * 60 / 1000))
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build())
                    .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY).build();
            made.play();
            track = made;
        }
        track.write(data, data.remaining(), AudioTrack.WRITE_NON_BLOCKING);
    }

    private void video(Core from, ByteBuffer data, boolean whole) {
        synchronized (picture) {
            if (surface == null || from != core) return;
            boolean key = isKey(data, mime.equals(MediaFormat.MIMETYPE_VIDEO_HEVC));
            if (!whole && !key) needKey = true;
            if (needKey && !key) {
                askForKey(false);
                return;
            }
            try {
                if (decoder == null) decoder = new Decoder(from);
                needKey = !decoder.feed(data);
            } catch (IOException | RuntimeException e) {
                dropDecoder();
            }
            if (needKey) askForKey(false);
        }
    }

    /** A screen that stands still sends few pictures, and a decoder may hold back the first ones. */
    private void untilShown(Core which) {
        if (which != core || shown || stopped) return;
        if (!resting) askForKey(true);
        work.postDelayed(() -> untilShown(which), 500);
    }

    private void askForKey(boolean now) {
        long time = android.os.SystemClock.elapsedRealtime();
        if (!now && time - askedForKey < 500) return;
        askedForKey = time;
        send(Core.INPUT, "request-keyframe".getBytes(StandardCharsets.UTF_8));
    }

    /** Call with `picture` locked. */
    private void dropDecoder() {
        if (decoder != null) decoder.stop();
        decoder = null;
        needKey = true;
    }

    private final class Decoder implements Runnable {
        private final Core from;
        private final MediaCodec codec;
        private final Thread output = new Thread(this, "picture");
        private volatile boolean running = true;

        Decoder(Core from) throws IOException {
            this.from = from;
            codec = MediaCodec.createDecoderByType(mime);
            try {
                MediaFormat format = MediaFormat.createVideoFormat(mime, width, height);
                format.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, Math.max(1 << 20, width * height));
                format.setInteger(MediaFormat.KEY_PRIORITY, 0);
                format.setInteger("low-latency", 1);
                codec.configure(format, surface, null, 0);
                codec.start();
            } catch (RuntimeException e) {
                codec.release();
                throw e;
            }
            output.start();
        }

        boolean feed(ByteBuffer data) {
            int index = codec.dequeueInputBuffer(8000);
            if (index < 0) return false;
            ByteBuffer room = codec.getInputBuffer(index);
            int length = data.remaining();
            boolean fits = room.capacity() >= length;
            if (fits) room.put(data);
            codec.queueInputBuffer(index, 0, fits ? length : 0, System.nanoTime() / 1000, 0);
            return fits;
        }

        @Override
        public void run() {
            Process.setThreadPriority(Process.THREAD_PRIORITY_DISPLAY);
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            boolean first = true;
            try {
                while (running) {
                    int index = codec.dequeueOutputBuffer(info, 10_000);
                    // Only the newest picture is worth showing.
                    for (int newer; index >= 0 && (newer = codec.dequeueOutputBuffer(info, 0)) != MediaCodec.INFO_TRY_AGAIN_LATER; ) {
                        if (newer == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) size();
                        if (newer < 0) continue;
                        codec.releaseOutputBuffer(index, false);
                        index = newer;
                    }
                    if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) size();
                    if (index < 0) continue;
                    codec.releaseOutputBuffer(index, true);
                    if (!first) continue;
                    first = false;
                    shown = true;
                    from.send(Core.INPUT, "video-ready".getBytes(StandardCharsets.UTF_8));
                    work.post(() -> failures = 0);
                    say(State.LIVE, null);
                }
            } catch (IllegalStateException e) {
                // The decoder failed or was taken away: the next picture starts a new one.
                work.post(() -> {
                    synchronized (picture) {
                        if (decoder == this) dropDecoder();
                    }
                });
            }
        }

        private void size() {
            MediaFormat format = codec.getOutputFormat();
            boolean cut = format.containsKey("crop-right") && format.containsKey("crop-bottom");
            int w = cut ? format.getInteger("crop-right") - format.getInteger("crop-left") + 1 : format.getInteger(MediaFormat.KEY_WIDTH);
            int h = cut ? format.getInteger("crop-bottom") - format.getInteger("crop-top") + 1 : format.getInteger(MediaFormat.KEY_HEIGHT);
            main.post(() -> { if (!stopped) screen.size(w, h); });
        }

        void stop() {
            running = false;
            try {
                output.join();
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
            codec.release();
        }
    }

    /** Whether a picture can be decoded on its own. Reads up to the first slice. */
    static boolean isKey(ByteBuffer data, boolean h265) {
        for (int i = data.position(); i + 3 < data.limit(); i++) {
            if (data.get(i) != 0 || data.get(i + 1) != 0 || data.get(i + 2) != 1) continue;
            int type = h265 ? data.get(i + 3) >> 1 & 0x3F : data.get(i + 3) & 0x1F;
            if (h265 ? type < 32 : type >= 1 && type <= 5) return h265 ? type >= 16 && type <= 21 : type == 5;
            i += 3;
        }
        return false;
    }

    private static boolean decodes(String mime) {
        for (MediaCodecInfo info : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (!info.isEncoder() && info.isHardwareAccelerated() && List.of(info.getSupportedTypes()).contains(mime)) return true;
        }
        return false;
    }

    static JSONObject display(JSONArray displays, String wanted) {
        JSONObject best = null;
        for (int i = 0; displays != null && i < displays.length(); i++) {
            JSONObject display = displays.optJSONObject(i);
            if (display == null) continue;
            if (display.optString("id").equals(wanted)) return display;
            if (best == null || display.optBoolean("primary")) best = display;
        }
        return best;
    }

    private static boolean has(JSONArray list, String value) {
        for (int i = 0; list != null && i < list.length(); i++) if (value.equals(list.optString(i))) return true;
        return false;
    }

    private static String text(ByteBuffer data) {
        return StandardCharsets.UTF_8.decode(data).toString();
    }

    static JSONObject json(Object... pairs) {
        JSONObject json = new JSONObject();
        try {
            for (int i = 0; i < pairs.length; i += 2) json.put((String) pairs[i], pairs[i + 1]);
        } catch (JSONException e) {
            throw new IllegalArgumentException(e);
        }
        return json;
    }

    static final class Reply {
        /** 0 without an answer. */
        int status;
        JSONObject json = new JSONObject();

        String error() { return json.optString("error"); }
        String code() { return json.optString("code"); }
        boolean asksForCode() { return status == 401 || json.optBoolean("authRequired"); }
    }

    /** No redirects, so the cookie stays with its host. */
    private Reply request(String method, String path, JSONObject body, int patience) {
        Reply reply = new Reply();
        String url = origin + path;
        HttpURLConnection connection = null;
        try {
            connection = (HttpURLConnection) new URL(url).openConnection();
            connection.setConnectTimeout(5000);
            connection.setReadTimeout(patience);
            connection.setInstanceFollowRedirects(false);
            connection.setUseCaches(false);
            connection.setRequestMethod(method);
            connection.setRequestProperty("X-TailRemote", "1");
            String cookie = CookieManager.getInstance().getCookie(url);
            if (cookie != null) connection.setRequestProperty("Cookie", cookie);
            if (!method.equals("GET")) connection.setRequestProperty("Origin", Ai.originHeader(origin));
            if (body != null) {
                connection.setRequestProperty("Content-Type", "application/json");
                connection.setDoOutput(true);
                try (OutputStream out = connection.getOutputStream()) {
                    out.write(body.toString().getBytes(StandardCharsets.UTF_8));
                }
            }
            reply.status = connection.getResponseCode();
            List<String> cookies = connection.getHeaderFields().get("Set-Cookie");
            if (cookies != null) {
                for (String one : cookies) CookieManager.getInstance().setCookie(url, one);
                CookieManager.getInstance().flush();
            }
            try (InputStream in = reply.status < 400 ? connection.getInputStream() : connection.getErrorStream()) {
                if (in != null) reply.json = new JSONObject(read(in));
            }
        } catch (IOException e) {
            // Unreachable: the status stays 0, or says what the computer answered.
        } catch (JSONException | RuntimeException e) {
            if (reply.status == 200 && !method.equals("GET")) return reply;
            if (reply.status == 200) reply.status = 0;
        } finally {
            if (connection != null) connection.disconnect();
        }
        return reply;
    }

    private static String read(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[8192];
        for (int n; (n = in.read(buffer)) > 0; ) {
            out.write(buffer, 0, n);
            if (out.size() > 4 << 20) throw new IOException("too much");
        }
        return new String(out.toByteArray(), StandardCharsets.UTF_8);
    }
}
