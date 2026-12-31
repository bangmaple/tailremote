package io.github.bangmaple.tailremote;

import android.content.Context;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.webkit.CookieManager;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;
import org.json.JSONException;
import org.json.JSONObject;

/** Calls the agent routes of one computer, with the cookies the app has for it. The calls block; `run` keeps them off the main thread. */
final class AgentsHost {
    static final class Problem extends IOException {
        final int status;

        Problem(int status, String text) {
            super(text);
            this.status = status;
        }
    }

    interface Work<T> { T run() throws IOException, JSONException, InterruptedException; }
    private interface Body { void write(OutputStream out) throws IOException; }

    static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final ExecutorService POOL = Executors.newCachedThreadPool();
    /** The largest answer with messages or pictures that makes sense. */
    private static final long MOST = 32 << 20;

    final Context context;
    final String origin;
    /** The cookie this computer refused: a Direct Network host locks the address out after a few bad ones. */
    private volatile String refused;
    private volatile String home;

    AgentsHost(Context context, Computers.Computer computer) {
        this.context = context;
        origin = Address.origin(computer.address);
    }

    /** The person opened the screen again, maybe after signing in. */
    void again() { refused = null; }

    /** Works in the background and answers on the main thread. */
    <T> void run(Work<T> work, Consumer<T> done, Consumer<Problem> failed) {
        POOL.execute(() -> {
            try {
                T made = work.run();
                MAIN.post(() -> done.accept(made));
            } catch (IOException | JSONException e) {
                Problem problem = problem(e);
                MAIN.post(() -> failed.accept(problem));
            } catch (InterruptedException e) {
                // Nobody waits for it any more.
            }
        });
    }

    Problem problem(Exception e) {
        if (e instanceof Problem) return (Problem) e;
        return new Problem(0, context.getString(e instanceof JSONException ? R.string.agents_unknown_answer : R.string.agents_unreachable));
    }

    JSONObject get(String path, Map<String, String> query, int wait) throws IOException, JSONException {
        return json(call(path, query, wait, null, null, -1, null, MOST));
    }

    JSONObject get(String path) throws IOException, JSONException { return get(path, Map.of(), 15000); }

    JSONObject post(String path, JSONObject body, int wait) throws IOException, JSONException {
        byte[] data = body.toString().getBytes(StandardCharsets.UTF_8);
        return json(call(path, Map.of(), wait, "application/json", null, data.length, out -> out.write(data), MOST));
    }

    private static JSONObject json(byte[] data) throws JSONException {
        return data.length == 0 ? new JSONObject() : new JSONObject(new String(data, StandardCharsets.UTF_8));
    }

    byte[] bytes(String path, Map<String, String> query, int wait) throws IOException {
        return call(path, query, wait, null, null, -1, null, MOST);
    }

    /** Saves a file on the computer and returns its path there. */
    String upload(String path, String name, File file) throws IOException, JSONException {
        return json(call(path, Map.of(), 60000, "application/octet-stream", name, file.length(), out -> {
            try (InputStream in = new FileInputStream(file)) {
                byte[] buffer = new byte[1 << 16];
                for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
            }
        }, MOST)).getString("path");
    }

    /** A file of the computer; null when it is larger than the limit. */
    byte[] file(String path, long limit) throws IOException, JSONException {
        if (path.startsWith("~/")) {
            if (home == null) home = get("/api/files/list").getString("path");
            path = home + path.substring(1);
        }
        return call("/api/files/get", Map.of("path", path), 60000, null, null, -1, null, limit);
    }

    private byte[] call(String path, Map<String, String> query, int wait, String type, String name, long length, Body body, long limit) throws IOException {
        StringBuilder url = new StringBuilder(origin).append(path);
        char mark = '?';
        for (Map.Entry<String, String> one : query.entrySet()) {
            url.append(mark).append(one.getKey()).append('=').append(Uri.encode(one.getValue()));
            mark = '&';
        }
        String cookie = CookieManager.getInstance().getCookie(origin + path);
        if (refused != null && refused.equals(String.valueOf(cookie))) throw signIn();
        HttpURLConnection connection = (HttpURLConnection) new URL(url.toString()).openConnection();
        try {
            connection.setConnectTimeout(5000);
            connection.setReadTimeout(wait);
            connection.setInstanceFollowRedirects(false);
            connection.setUseCaches(false);
            connection.setRequestProperty("X-TailRemote", "1");
            connection.setRequestProperty("Origin", Ai.originHeader(origin));
            if (cookie != null) connection.setRequestProperty("Cookie", cookie);
            if (body != null) {
                connection.setRequestMethod("POST");
                connection.setRequestProperty("Content-Type", type);
                if (name != null) connection.setRequestProperty("X-Filename", Uri.encode(name));
                connection.setDoOutput(true);
                connection.setFixedLengthStreamingMode(length);
                try (OutputStream out = connection.getOutputStream()) {
                    body.write(out);
                }
            }
            int status = connection.getResponseCode();
            if (status == 401) {
                refused = String.valueOf(cookie);
                throw signIn();
            }
            if (status != 200) {
                String error = "";
                try (InputStream in = connection.getErrorStream()) {
                    byte[] text = in == null ? null : read(in, 1 << 16);
                    if (text != null) error = json(text).optString("error");
                } catch (JSONException e) {
                    // Not one of the computer's own answers.
                }
                throw new Problem(status, error.isEmpty() ? context.getString(R.string.agents_answered, status) : error);
            }
            if (connection.getContentLengthLong() > limit) return tooLarge(limit);
            try (InputStream in = connection.getInputStream()) {
                byte[] data = read(in, limit);
                return data == null ? tooLarge(limit) : data;
            }
        } finally {
            connection.disconnect();
        }
    }

    /** Only a file may be larger than what its caller wants to see. */
    private byte[] tooLarge(long limit) throws IOException {
        if (limit == MOST) throw new Problem(200, context.getString(R.string.agents_unknown_answer));
        return null;
    }

    private static byte[] read(InputStream in, long limit) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[1 << 16];
        for (int n; (n = in.read(buffer)) > 0; ) {
            out.write(buffer, 0, n);
            if (out.size() > limit) return null;
        }
        return out.toByteArray();
    }

    private Problem signIn() { return new Problem(401, context.getString(R.string.agents_sign_in)); }
}
