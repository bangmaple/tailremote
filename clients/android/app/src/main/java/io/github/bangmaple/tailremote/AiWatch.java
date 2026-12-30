package io.github.bangmaple.tailremote;

import android.Manifest;
import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.webkit.CookieManager;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.json.JSONException;
import org.json.JSONObject;

/** Reads GET /api/ai of the saved computers while the app is open, and answers with POST. Main thread only, except `call`. */
final class AiWatch {
    static final int ASK_NOTIFY = 3;
    private static final String CHANNEL = "ai";

    interface Screen {
        boolean inSession();

        /** The Devices list, which shows the questions itself. */
        boolean showsPrompts();

        List<Computers.Computer> computers();

        /** A computer's question appeared, changed or went away. */
        void changed(String origin);

        void failed();

        /** Agent questions are followed from now on, so notifications must be allowed. */
        void asksStarted();
    }

    private final Activity activity;
    private final Screen screen;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ExecutorService pool = Executors.newFixedThreadPool(3);
    private final Ai.Refused refused = new Ai.Refused();
    private final Set<String> busy = new HashSet<>();
    private final Set<String> seen = new HashSet<>();
    private final Map<String, Ai.Prompt> prompts = new HashMap<>();
    /** Notifications that wait for the permission answer, by origin. */
    private final Map<String, Computers.Computer> unsaid = new HashMap<>();
    private boolean resumed;
    private final Runnable tick = this::tick;

    AiWatch(Activity activity, Screen screen) {
        this.activity = activity;
        this.screen = screen;
    }

    void resume() {
        resumed = true;
        now();
    }

    void pause() {
        resumed = false;
        main.removeCallbacks(tick);
    }

    void close() {
        pause();
        pool.shutdownNow();
        NotificationManager notifications = activity.getSystemService(NotificationManager.class);
        for (String origin : prompts.keySet()) notifications.cancel(origin, 0);
    }

    /** Reads at once, for a screen that has just appeared. */
    void now() {
        main.removeCallbacks(tick);
        if (resumed) main.post(tick);
    }

    Ai.Prompt prompt(String origin) {
        return prompts.get(origin);
    }

    private void tick() {
        main.postDelayed(tick, Ai.INTERVAL_MS);
        if (!Ai.polls(resumed, screen.inSession())) return;
        Set<String> saved = new HashSet<>();
        for (Computers.Computer computer : screen.computers()) {
            String origin = Address.origin(computer.address);
            saved.add(origin);
            if (!busy.add(origin)) continue;
            pool.execute(() -> {
                Reply reply = call(refused, origin, "/api/ai", null, 2000);
                main.post(() -> {
                    busy.remove(origin);
                    if (Ai.polls(resumed, screen.inSession())) show(computer, Ai.prompt(map(reply.json)));
                });
            });
        }
        for (Iterator<String> it = prompts.keySet().iterator(); it.hasNext(); ) {
            if (!saved.contains(it.next())) it.remove();
        }
    }

    void answer(Computers.Computer computer, Ai.Prompt prompt, boolean allow) {
        String origin = Address.origin(computer.address);
        String body;
        try {
            body = new JSONObject().put("do", allow ? "allow" : "deny").put("id", prompt.id).toString();
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
        show(computer, null);
        pool.execute(() -> {
            Reply reply = call(refused, origin, "/api/ai", body, 2000);
            main.post(() -> {
                // 404: it was answered elsewhere or ran out, so there is nothing to retry.
                if (reply.status == 200) show(computer, Ai.prompt(map(reply.json)));
                else if (reply.status != 404) screen.failed();
                now();
            });
        });
    }

    static final class Reply {
        /** 0 without an answer. */
        int status;
        JSONObject json;
    }

    /** `body` null reads; else it is posted. No redirects, so the cookie stays with its host. */
    static Reply call(Ai.Refused refused, String origin, String path, String body, int patience) {
        Reply reply = new Reply();
        String url = origin + path;
        String cookie = CookieManager.getInstance().getCookie(url);
        if (body == null && !refused.may(origin, cookie, SystemClock.elapsedRealtime())) return reply;
        HttpURLConnection connection = null;
        try {
            connection = (HttpURLConnection) new URL(url).openConnection();
            connection.setConnectTimeout(2000);
            connection.setReadTimeout(patience);
            connection.setInstanceFollowRedirects(false);
            connection.setUseCaches(false);
            connection.setRequestProperty("X-TailRemote", "1");
            if (cookie != null) connection.setRequestProperty("Cookie", cookie);
            if (body != null) {
                connection.setRequestMethod("POST");
                connection.setRequestProperty("Origin", Ai.originHeader(origin));
                connection.setRequestProperty("Content-Type", "application/json");
                connection.setDoOutput(true);
                try (OutputStream out = connection.getOutputStream()) {
                    out.write(body.getBytes(StandardCharsets.UTF_8));
                }
            }
            reply.status = connection.getResponseCode();
            // An answered question gives 404 too, which says nothing about the computer.
            if (body == null) refused.answered(origin, cookie, reply.status, SystemClock.elapsedRealtime());
            if (reply.status == 200) {
                try (InputStream in = connection.getInputStream()) {
                    reply.json = new JSONObject(read(in));
                }
            }
        } catch (IOException | JSONException | RuntimeException e) {
            // Unreachable or nonsense: nothing to show.
        } finally {
            if (connection != null) connection.disconnect();
        }
        return reply;
    }

    private static String read(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[4096];
        long end = SystemClock.elapsedRealtime() + 4000;
        for (int n; (n = in.read(buffer)) > 0; ) {
            out.write(buffer, 0, n);
            if (out.size() > 1 << 20 || SystemClock.elapsedRealtime() > end) throw new IOException("too much");
        }
        return new String(out.toByteArray(), StandardCharsets.UTF_8);
    }

    /** The two levels that Ai reads. */
    private static Map<String, Object> map(JSONObject object) {
        if (object == null) return null;
        Map<String, Object> map = new HashMap<>();
        for (Iterator<String> it = object.keys(); it.hasNext(); ) {
            String key = it.next();
            Object value = object.opt(key);
            map.put(key, value instanceof JSONObject ? map((JSONObject) value) : value);
        }
        return map;
    }

    private void show(Computers.Computer computer, Ai.Prompt prompt) {
        String origin = Address.origin(computer.address);
        Ai.Prompt old = prompt == null ? prompts.remove(origin) : prompts.put(origin, prompt);
        if (old == null ? prompt == null : prompt != null && old.id.equals(prompt.id)) return;
        NotificationManager notifications = activity.getSystemService(NotificationManager.class);
        if (prompt == null) {
            notifications.cancel(origin, 0);
            unsaid.remove(origin);
        } else if (seen.add(origin + " " + prompt.id) && !screen.showsPrompts()) {
            unsaid.put(origin, computer);
            if (Build.VERSION.SDK_INT >= 33
                    && activity.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
                activity.requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, ASK_NOTIFY);
            } else {
                say();
            }
        }
        screen.changed(origin);
    }

    /** Posts what waits; without the permission Android drops it. */
    void say() {
        NotificationManager notifications = activity.getSystemService(NotificationManager.class);
        notifications.createNotificationChannel(new NotificationChannel(
                CHANNEL, activity.getString(R.string.ai_channel), NotificationManager.IMPORTANCE_HIGH));
        unsaid.forEach((origin, computer) -> {
            Ai.Prompt prompt = prompts.get(origin);
            if (prompt == null) return;
            String text = text(activity, prompt);
            PendingIntent open = PendingIntent.getActivity(activity, 0,
                    new Intent(activity, activity.getClass()).setAction(Intent.ACTION_VIEW), PendingIntent.FLAG_IMMUTABLE);
            notifications.notify(origin, 0, new Notification.Builder(activity, CHANNEL)
                    .setSmallIcon(R.drawable.ic_bot)
                    .setContentTitle(computer.name)
                    .setContentText(text)
                    .setStyle(new Notification.BigTextStyle().bigText(text))
                    .setContentIntent(open)
                    .setAutoCancel(true)
                    .build());
        });
        unsaid.clear();
    }

    static String text(android.content.Context context, Ai.Prompt prompt) {
        return prompt.question == null
                ? context.getString(R.string.ai_wants, prompt.name)
                : context.getString(R.string.ai_asks, prompt.name, prompt.question);
    }
}
