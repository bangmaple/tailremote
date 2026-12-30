package io.github.bangmaple.tailremote;

import android.app.KeyguardManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.RemoteInput;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.function.IntConsumer;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * Follows GET /api/agents/asks of the saved computers, also while the app is closed, and shows what waits as
 * notifications with buttons. It runs in the foreground only when a computer has agents. Main thread only, except `follow`.
 */
public final class AskService extends Service {
    private static final String CHANNEL = "asks";
    private static final String QUIET = "asks-running";
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    private static final Map<String, List<Ask>> ASKS = new HashMap<>();
    private static final Map<String, Follower> FOLLOWERS = new HashMap<>();
    private static final Set<String> TOLD = new HashSet<>();
    /** Computers that have agents, so only they are worth staying awake for. */
    private static final Set<String> SERVED = new HashSet<>();
    private static final Ai.Refused REFUSED = new Ai.Refused();
    /** The app while it is on screen, else null. */
    private static AiWatch.Screen screen;

    static List<Ask> asks(String origin) {
        return ASKS.getOrDefault(origin, Collections.emptyList());
    }

    /** The app came on screen, or left it with null. */
    static void screen(Context context, AiWatch.Screen shows) {
        screen = shows;
        if (shows == null) tellAll(context);
        start(context);
    }

    private static SharedPreferences saved(Context context) {
        return context.getSharedPreferences("MainActivity", MODE_PRIVATE);
    }

    /** Without alerts the questions show only in the app. */
    private static boolean alerts(Context context) {
        return !saved(context).getString("alerts", "").equals("off");
    }

    /** Follows exactly the computers saved now. */
    static void start(Context context) {
        Context app = context.getApplicationContext();
        Map<String, Computers.Computer> wanted = new HashMap<>();
        if (alerts(app) || screen != null) {
            for (Computers.Computer computer : Computers.parse(saved(app).getString("computers", ""))) {
                wanted.put(Address.origin(computer.address), computer);
            }
        }
        for (String origin : new ArrayList<>(FOLLOWERS.keySet())) {
            if (wanted.containsKey(origin)) continue;
            FOLLOWERS.remove(origin).interrupt();
            none(app, origin);
        }
        wanted.forEach((origin, computer) -> {
            Follower known = FOLLOWERS.get(origin);
            if (known != null) {
                known.name = computer.name;
                known.hurry();
                return;
            }
            Follower follower = new Follower(app, origin, computer.name);
            FOLLOWERS.put(origin, follower);
            follower.start();
        });
        if (running && !alerts(app)) app.stopService(new Intent(app, AskService.class));
    }

    private static final class Follower extends Thread {
        private final Context app;
        private final String origin;
        private final Object nap = new Object();
        volatile String name;

        Follower(Context app, String origin, String name) {
            super("asks");
            this.app = app;
            this.origin = origin;
            this.name = name;
        }

        /** The app is on screen again: no need to wait out a pause. */
        void hurry() {
            synchronized (nap) {
                nap.notify();
            }
        }

        @Override
        public void run() {
            String key = "";
            long pause = 5000;
            PowerManager.WakeLock awake = app.getSystemService(PowerManager.class)
                    .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "tailremote:asks");
            while (!isInterrupted()) {
                AiWatch.Reply reply = AiWatch.call(REFUSED, origin, "/api/agents/asks?wait=55&seen=" + key, null, 70_000);
                if (isInterrupted()) return;
                if (reply.status == 200 && reply.json != null && reply.json.optString("key").matches("[0-9a-f]{1,32}")) {
                    // The phone may fall asleep again before the notification is out.
                    awake.acquire(5000);
                    key = reply.json.optString("key");
                    pause = 5000;
                    List<Ask> asks = Ask.parse(reply.json);
                    MAIN.post(() -> {
                        if (FOLLOWERS.get(origin) != this) return;
                        SERVED.add(origin);
                        stay(app);
                        show(app, origin, name, asks);
                    });
                    continue;
                }
                key = "";
                // An answer without agents: turned off, another system or an older host.
                // 502 comes from Tailscale while the host starts again.
                if (reply.status > 0 && reply.status < 500) {
                    pause = 60_000;
                    MAIN.post(() -> {
                        if (FOLLOWERS.get(origin) == this) none(app, origin);
                    });
                }
                try {
                    synchronized (nap) {
                        nap.wait(pause);
                    }
                } catch (InterruptedException e) {
                    return;
                }
                // No reply: the computer may be asleep for hours.
                pause = Math.min(pause * 2, 120_000);
            }
        }
    }

    private static void none(Context app, String origin) {
        SERVED.remove(origin);
        if (running && SERVED.isEmpty()) app.stopService(new Intent(app, AskService.class));
        show(app, origin, "", Collections.emptyList());
    }

    /** Keeps the app running after it is closed. Android allows this only while it is on screen. */
    private static void stay(Context app) {
        if (running || !alerts(app)) return;
        try {
            app.startForegroundService(new Intent(app, AskService.class));
            if (screen != null) screen.asksStarted();
        } catch (IllegalStateException e) {
            // In the background: the next time the app opens.
        }
    }

    private static boolean running;

    private static void show(Context app, String origin, String computer, List<Ask> asks) {
        NotificationManager notifications = app.getSystemService(NotificationManager.class);
        Set<String> open = new HashSet<>();
        for (Ask ask : asks) open.add(ask.id);
        boolean same = asks(origin).size() == asks.size();
        for (Ask old : asks(origin)) {
            if (open.contains(old.id)) continue;
            same = false;
            notifications.cancel(old.id, 1);
        }
        if (asks.isEmpty()) ASKS.remove(origin);
        else ASKS.put(origin, asks);
        for (Ask ask : asks) {
            if ((screen == null || !screen.showsPrompts()) && alerts(app) && TOLD.add(ask.id)) tell(app, origin, computer, ask);
        }
        if (!same && screen != null) screen.changed(origin);
    }

    /** What the Devices list showed before the app left the screen. */
    private static void tellAll(Context context) {
        Context app = context.getApplicationContext();
        if (!alerts(app)) return;
        ASKS.forEach((origin, asks) -> {
            Follower follower = FOLLOWERS.get(origin);
            for (Ask ask : asks) if (follower != null && TOLD.add(ask.id)) tell(app, origin, follower.name, ask);
        });
    }

    private static void tell(Context raw, String origin, String computer, Ask ask) {
        Context app = MainActivity.localized(raw);
        String text = ask.summary();
        Notification.Builder note = builder(app, CHANNEL, R.string.ask_channel, NotificationManager.IMPORTANCE_HIGH)
                .setContentTitle(ask.name)
                .setSubText(computer)
                .setContentText(text)
                .setStyle(new Notification.BigTextStyle().bigText(text))
                .setContentIntent(open(app, ask.id))
                .setAutoCancel(true);
        if (ask.allowsQuickly()) {
            note.addAction(action(app, origin, ask, app.getString(R.string.yes), Ask.verdict(true)));
            note.addAction(action(app, origin, ask, app.getString(R.string.no), Ask.verdict(false)));
        } else if (ask.answersQuickly()) {
            // Android shows three buttons. What does not fit is behind a tap on the notification.
            int count = ask.questions.get(0).labels.size();
            for (int i = 0; count <= 3 && i < count; i++) {
                note.addAction(action(app, origin, ask, ask.questions.get(0).numbered(i), ask.answers(List.of(List.of(i)), List.of(""))));
            }
            if (count != 3) note.addAction(action(app, origin, ask, app.getString(R.string.ask_other), null));
        }
        app.getSystemService(NotificationManager.class).notify(ask.id, 1, note.build());
    }

    /** Without a body the person types the answer to the only question. */
    private static Notification.Action action(Context app, String origin, Ask ask, String title, String body) {
        Intent intent = new Intent(app, AskService.class).setAction(ask.id + " " + body)
                .putExtra("origin", origin).putExtra("ask", ask.id).putExtra("name", ask.name).putExtra("body", body);
        int flags = PendingIntent.FLAG_IMMUTABLE;
        if (body == null) {
            intent.putExtra("question", ask.questions.get(0).text);
            // Android adds the typed text to the intent.
            flags = Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0;
        }
        Notification.Action.Builder action = new Notification.Action.Builder(null, title,
                PendingIntent.getForegroundService(app, 0, intent, flags));
        if (body == null) action.addRemoteInput(new RemoteInput.Builder("typed").setLabel(title).build());
        // Older versions: onStartCommand looks at the lock.
        if (Build.VERSION.SDK_INT >= 31) action.setAuthenticationRequired(true);
        return action.build();
    }

    private static Notification.Builder builder(Context app, String channel, int name, int importance) {
        app.getSystemService(NotificationManager.class)
                .createNotificationChannel(new NotificationChannel(channel, app.getString(name), importance));
        return new Notification.Builder(app, channel)
                .setSmallIcon(R.drawable.ic_bot)
                .setContentIntent(open(app, null));
    }

    /** Opens the app, with this question on top. */
    private static PendingIntent open(Context app, String ask) {
        return PendingIntent.getActivity(app, 0, new Intent(app, MainActivity.class).setAction(Intent.ACTION_VIEW)
                .setIdentifier(ask).putExtra("ask", ask), PendingIntent.FLAG_IMMUTABLE);
    }

    /** What the button sends, or null without a typed answer. */
    private static String body(Intent intent) {
        String body = intent.getStringExtra("body");
        if (body != null) return body;
        Bundle typed = RemoteInput.getResultsFromIntent(intent);
        String text = typed == null ? "" : String.valueOf(typed.getCharSequence("typed", "")).trim();
        if (text.isEmpty()) return null;
        try {
            return new JSONObject().put("allow", true)
                    .put("answers", new JSONObject().put(intent.getStringExtra("question"), text)).toString();
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }

    /** `done` gets the text of what went wrong, or 0. */
    static void answer(Context context, String origin, String ask, String body, IntConsumer done) {
        Context app = context.getApplicationContext();
        new Thread(() -> {
            int status = AiWatch.call(REFUSED, origin, "/api/agents/asks/" + ask, body, 5000).status;
            boolean arrived = status == 200 || status == 404 || status == 409;
            MAIN.post(() -> {
                if (arrived) {
                    List<Ask> left = new ArrayList<>(asks(origin));
                    left.removeIf(open -> open.id.equals(ask));
                    app.getSystemService(NotificationManager.class).cancel(ask, 1);
                    show(app, origin, "", left);
                }
                done.accept(status == 200 ? 0 : arrived ? R.string.ask_gone : R.string.ask_failed);
            });
        }).start();
    }

    @Override
    protected void attachBaseContext(Context base) {
        super.attachBaseContext(MainActivity.localized(base));
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int id) {
        running = true;
        Notification note = builder(this, QUIET, R.string.ask_running, NotificationManager.IMPORTANCE_LOW)
                .setContentTitle(getString(R.string.ask_running))
                .setOngoing(true)
                .build();
        try {
            if (Build.VERSION.SDK_INT >= 34) startForeground(2, note, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
            else startForeground(2, note);
        } catch (IllegalStateException e) {
            // Android restarted it in the background and does not allow that: the next time the app opens.
            stopSelf();
            return START_NOT_STICKY;
        }
        // After Android ended the process nobody else starts them.
        if (FOLLOWERS.isEmpty()) start(this);
        String ask = intent == null ? null : intent.getStringExtra("ask");
        if (ask != null) {
            IntConsumer done = problem -> {
                if (problem != 0) say(ask, intent, getString(problem), 0);
                // Android keeps a notification with a typed reply, even after cancel(), until the app posts it again.
                else if (intent.getStringExtra("body") == null) say(ask, intent, getString(R.string.ask_sent), 2000);
            };
            String body = body(intent);
            if (body == null || getSystemService(KeyguardManager.class).isDeviceLocked()) done.accept(R.string.ask_failed);
            else answer(this, intent.getStringExtra("origin"), ask, body, done);
        }
        return START_STICKY;
    }

    private void say(String ask, Intent intent, String text, long timeout) {
        getSystemService(NotificationManager.class).notify(ask, 1,
                builder(this, CHANNEL, R.string.ask_channel, NotificationManager.IMPORTANCE_HIGH)
                        .setContentTitle(intent.getStringExtra("name"))
                        .setContentText(text)
                        .setOnlyAlertOnce(true)
                        .setAutoCancel(true)
                        .setTimeoutAfter(timeout)
                        .build());
    }

    @Override
    public void onDestroy() {
        running = false;
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
