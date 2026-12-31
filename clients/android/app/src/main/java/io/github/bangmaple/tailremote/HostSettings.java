package io.github.bangmaple.tailremote;

import android.app.Activity;
import android.graphics.Typeface;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.PopupMenu;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.IOException;
import java.text.DateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.TreeSet;
import java.util.function.IntConsumer;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** The settings of a computer: what connected devices and an AI may do there. */
final class HostSettings extends FrameLayout {
    private static final Object[][] SWITCHES = {
            {"input", R.string.host_input, R.string.host_input_note}, {"sound", R.string.host_sound, R.string.host_sound_note},
            {"clipboard", R.string.host_clipboard, R.string.host_clipboard_note}, {"files", R.string.host_files, R.string.host_files_note},
            {"microphone", R.string.host_microphone, R.string.host_microphone_note}, {"camera", R.string.host_camera, R.string.host_camera_note},
            {"agents", R.string.agents, R.string.host_agents_note}};

    final String address;
    private final Pieces pieces;
    private final AgentsHost host;
    private final LinearLayout page;
    private final Runnable read = this::read;
    /** Null while unknown, or when this computer does not have them. */
    private JSONObject settings, ai, devices;
    private String trouble, drawn;
    private boolean shown, saving, loaded;
    /** A read that started before a change must not bring the old state back. */
    private int version;
    private Pieces.Sheet sheet;
    /** Draws the open sheet again after a change. */
    private Runnable inSheet;

    HostSettings(Activity activity, AgentsHost host, Computers.Computer computer, boolean light, Runnable close) {
        super(activity);
        this.host = host;
        address = computer.address;
        pieces = new Pieces(activity, light);
        setBackgroundColor(pieces.page);
        LinearLayout whole = pieces.box(LinearLayout.VERTICAL), head = pieces.box(LinearLayout.HORIZONTAL);
        head.addView(pieces.icon(R.drawable.ic_chevron_left, R.string.back, v -> close.run()));
        TextView title = pieces.oneLine(pieces.text(computer.name, 17, pieces.ink), TextUtils.TruncateAt.END);
        title.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        title.setGravity(Gravity.CENTER);
        title.setPadding(0, 0, pieces.dp(48), 0);
        title.setAccessibilityHeading(true);
        head.addView(title, Pieces.rest());
        whole.addView(head);
        page = pieces.box(LinearLayout.VERTICAL);
        ScrollView scroll = new ScrollView(activity);
        FrameLayout middle = new FrameLayout(activity);
        middle.addView(page, new LayoutParams(-1, -2, Gravity.CENTER_HORIZONTAL));
        scroll.addView(middle);
        scroll.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            int side = Math.max(pieces.dp(16), (r - l - pieces.dp(640)) / 2);
            if (page.getPaddingLeft() != side) page.post(() -> page.setPadding(side, pieces.dp(8), side, pieces.dp(24)));
        });
        whole.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        addView(whole, new LayoutParams(-1, -1));
        draw();
    }

    void show(boolean on) {
        if (shown == on) return;
        shown = on;
        removeCallbacks(read);
        AgentsHost.MAIN.removeCallbacks(read);
        if (on) read();
    }

    /** False when there is nothing to go back from. */
    boolean back() {
        if (sheet == null || !sheet.open()) return false;
        sheet.goBack();
        return true;
    }

    // Reading and changing.

    private JSONObject part(String path, String needs) throws IOException, JSONException {
        try {
            JSONObject body = host.get(path);
            return body.has(needs) ? body : null;
        } catch (AgentsHost.Problem e) {
            // This computer does not have it.
            if (e.status == 404 || e.status == 405) return null;
            throw e;
        }
    }

    private void read() {
        int now = version;
        host.run(() -> new JSONObject[] {part("/api/settings", "maxViewers"), part("/api/ai?log=1", "mode"), part("/api/devices", "devices")}, all -> {
            if (now == version) {
                settings = all[0];
                ai = all[1];
                devices = all[2];
                trouble = null;
                loaded = true;
                draw();
            }
            again();
        }, e -> {
            if (now == version && !loaded) trouble = e.getMessage();
            draw();
            again();
        });
    }

    private void again() {
        AgentsHost.MAIN.removeCallbacks(read);
        if (shown) AgentsHost.MAIN.postDelayed(read, 5000);
    }

    private void save(String path, String key, Object value) { save(path, new Object[] {key, value}); }

    private void save(String path, Object... pairs) {
        if (saving) return;
        JSONObject body = new JSONObject();
        try {
            for (int i = 0; i < pairs.length; i += 2) body.put((String) pairs[i], pairs[i + 1]);
        } catch (JSONException e) {
            throw new IllegalArgumentException(e);
        }
        saving = true;
        version++;
        Pieces.enable(page, false);
        // The answer to a change does not hold everything, so read the whole state again.
        Runnable end = () -> {
            saving = false;
            version++; // Also for a read that began while the change was on its way.
            drawn = null;
            draw();
            read();
        };
        host.run(() -> host.post(path, body, 15000), done -> end.run(), e -> {
            end.run();
            pieces.failed(e);
        });
    }

    // Drawing.

    private void draw() {
        String now = settings + "\n" + ai + "\n" + devices + "\n" + trouble + loaded;
        if (saving || now.equals(drawn)) return;
        drawn = now;
        page.removeAllViews();
        if (trouble != null) pieces.note(page, trouble, pieces.red);
        else if (!loaded) {
            LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(pieces.dp(32), pieces.dp(32));
            place.gravity = Gravity.CENTER_HORIZONTAL;
            place.topMargin = pieces.dp(48);
            page.addView(pieces.wheel(32), place);
        } else if (settings == null && ai == null && devices == null) pieces.note(page, pieces.words(R.string.host_none), pieces.faint);
        if (settings != null) drawConnected();
        if (settings != null) {
            head(R.string.host_may_use);
            LinearLayout group = pieces.group(page);
            for (Object[] one : SWITCHES) {
                String key = (String) one[0];
                boolean on = settings.optBoolean(key);
                pieces.toggle(group, pieces.words((int) one[1]), pieces.words((int) one[2]), on, () -> save("/api/settings", key, !on));
            }
        }
        if (devices != null) drawDevices();
        if (ai != null) drawAi();
        if (settings != null) {
            head(R.string.host_picture);
            LinearLayout group = pieces.group(page);
            limit(group, "maxFps", R.string.fps, "fps", 30, 60, 90, 120);
            limit(group, "maxBitrateMbps", R.string.host_bandwidth, "Mbps", 5, 10, 20, 30, 40, 50);
            pieces.note(page, pieces.words(R.string.host_picture_note), pieces.faint);
            head(R.string.host_origins);
            String origins = settings.optString("agentsOrigins");
            pieces.leads(pieces.group(page), 0, pieces.words(R.string.host_origins_name), origins.isEmpty() ? pieces.words(R.string.host_nobody) : origins,
                    () -> pieces.ask(pieces.words(R.string.host_origins_name), R.string.host_origins_hint, origins,
                            text -> save("/api/settings", "agentsOrigins", origins(text))));
            pieces.note(page, pieces.words(R.string.host_origins_note), pieces.faint);
        }
        if (sheet != null && sheet.open() && inSheet != null) inSheet.run();
    }

    /** Addresses as the computer compares them. */
    static String origins(String text) { return String.join(" ", text.trim().toLowerCase(java.util.Locale.ROOT).replaceAll("/(?=\\s|$)", "").split("\\s+")); }

    private void head(int title) {
        TextView view = pieces.text(pieces.words(title), 13, pieces.faint);
        view.setPadding(pieces.dp(16), pieces.dp(12), pieces.dp(16), pieces.dp(6));
        view.setAccessibilityHeading(true);
        page.addView(view);
    }

    private String lasting(long seconds) { return pieces.words(R.string.host_lasting, seconds / 60, seconds % 60); }

    private void drawConnected() {
        head(R.string.host_connected);
        LinearLayout group = pieces.group(page);
        JSONArray sessions = settings.optJSONArray("sessions");
        for (int i = 0; sessions != null && i < sessions.length(); i++) {
            JSONObject one = sessions.optJSONObject(i);
            if (one == null) continue;
            LinearLayout row = pieces.row(group, 0, one.optString("address"), lasting(one.optLong("seconds")), null, null);
            row.addView(pieces.link(pieces.words(R.string.disconnect), 14, pieces.red, () -> save("/api/settings", "kick", one.optString("id"))));
        }
        if (group.getChildCount() == 0) pieces.row(group, 0, pieces.words(R.string.host_nobody_connected), null, null, null);
        choice(group, R.string.host_viewers, "maxViewers", "", 1, 2, 3, 4, 5, 6, 7, 8);
        choice(group, R.string.host_silent, "kickAfter", " s", 10, 20, 30);
        pieces.note(page, pieces.words(R.string.host_viewers_note), pieces.faint);
    }

    private void choice(LinearLayout group, int name, String key, String unit, int... values) {
        String[] names = new String[values.length];
        int chosen = -1;
        for (int i = 0; i < values.length; i++) {
            names[i] = values[i] + unit;
            if (values[i] == settings.optInt(key)) chosen = i;
        }
        pick(group, name, settings.optInt(key) + unit, names, chosen, i -> save("/api/settings", key, values[i]));
    }

    private void limit(LinearLayout group, String key, int name, String unit, int... values) {
        TreeSet<Integer> all = new TreeSet<>();
        for (int value : values) all.add(value);
        all.add(0);
        all.add(settings.optInt(key));
        List<Integer> sorted = new ArrayList<>(all);
        String[] names = new String[sorted.size()];
        for (int i = 0; i < names.length; i++) names[i] = sorted.get(i) == 0 ? pieces.words(R.string.host_no_limit) : sorted.get(i) + " " + unit;
        int chosen = sorted.indexOf(settings.optInt(key));
        pick(group, name, names[chosen], names, chosen, i -> save("/api/settings", key, sorted.get(i)));
    }

    /** A row that opens its values in a small menu. */
    private void pick(LinearLayout group, int name, String now, String[] names, int chosen, IntConsumer done) {
        View[] row = new View[1];
        row[0] = pieces.row(group, 0, pieces.words(name), null, now, () -> {
            PopupMenu menu = new PopupMenu(getContext(), row[0], Gravity.END);
            for (int i = 0; i < names.length; i++) {
                int at = i;
                menu.getMenu().add(1, i, i, names[i]).setCheckable(true).setChecked(i == chosen).setOnMenuItemClickListener(item -> {
                    if (at != chosen) done.accept(at);
                    return true;
                });
            }
            menu.getMenu().setGroupCheckable(1, true, true);
            menu.show();
        });
    }

    private static String nameOf(String permission, Pieces pieces) {
        for (Object[] one : SWITCHES) if (one[0].equals(permission) && !permission.equals("agents")) return pieces.words((int) one[1]);
        return null;
    }

    private void drawDevices() {
        head(R.string.host_devices);
        JSONArray all = devices.optJSONArray("devices");
        LinearLayout group = pieces.group(page);
        for (int i = 0; all != null && i < all.length(); i++) {
            JSONObject one = all.optJSONObject(i);
            if (one == null) continue;
            int off = AgentRules.strings(one.optJSONArray("off")).size();
            pieces.leads(group, 0, deviceName(one), off == 0 ? "" : pieces.words(R.string.host_off_n, off), () -> openDevice(one.optString("address")));
        }
        if (group.getChildCount() == 0) pieces.row(group, 0, pieces.words(R.string.host_no_devices), null, null, null);
        pieces.note(page, pieces.words(R.string.host_devices_note), pieces.faint);
    }

    private String deviceName(JSONObject device) {
        String address = device.optString("address"), name = device.optString("name");
        return address.equals("direct") ? pieces.words(R.string.host_direct) : name.isEmpty() ? address : name;
    }

    private void openDevice(String address) {
        sheet = pieces.new Sheet(this);
        inSheet = () -> {
            JSONObject device = null;
            JSONArray all = devices == null ? null : devices.optJSONArray("devices");
            for (int i = 0; all != null && i < all.length(); i++) if (all.optJSONObject(i) != null && all.optJSONObject(i).optString("address").equals(address)) device = all.optJSONObject(i);
            if (device == null) {
                sheet.close();
                return;
            }
            LinearLayout list = sheet.page(deviceName(device), null);
            pieces.note(list, address + "\n" + pieces.words(R.string.host_seen, time(device.optLong("seen"))), pieces.faint);
            LinearLayout group = pieces.group(list);
            List<String> off = AgentRules.strings(device.optJSONArray("off"));
            for (String permission : AgentRules.strings(devices.optJSONArray("can"))) {
                String name = nameOf(permission, pieces);
                if (name == null) continue;
                pieces.toggle(group, name, null, !off.contains(permission), () -> {
                    List<String> next = new ArrayList<>(off);
                    if (!next.remove(permission)) next.add(permission);
                    Pieces.enable(list, false);
                    save("/api/devices", "address", address, "off", new JSONArray(next));
                });
            }
        };
        inSheet.run();
    }

    private static String time(long seconds) { return DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(new Date(seconds * 1000)); }

    private void drawAi() {
        head(R.string.host_ai);
        LinearLayout group = pieces.group(page);
        String[] modes = {"off", "ask", "on"}, names = {pieces.words(R.string.off), pieces.words(R.string.host_ask), pieces.words(R.string.on)};
        int now = Math.max(0, java.util.Arrays.asList(modes).indexOf(ai.optString("mode")));
        pick(group, R.string.host_ai, names[now], names, now, i -> save("/api/ai", "mode", modes[i]));
        JSONObject session = ai.optJSONObject("session");
        if (session == null) pieces.row(group, 0, pieces.words(R.string.host_no_ai), null, null, null);
        else {
            String text = state(session.optString("state")) + ", " + lasting(session.optLong("seconds"));
            if (!session.optString("text").isEmpty()) text += "\n" + session.optString("text");
            pieces.row(group, 0, session.optString("name") + " (" + session.optString("address") + ")", text, null, null)
                    .addView(pieces.link(pieces.words(R.string.agents_stop), 14, pieces.red, () -> save("/api/ai", "do", "stop")));
        }
        pieces.leads(group, 0, pieces.words(R.string.host_log), null, this::openLog);
        pieces.note(page, pieces.words(R.string.host_ai_note), pieces.faint);
    }

    private String state(String state) {
        switch (state) {
            case "waiting": return pieces.words(R.string.host_ai_waiting);
            case "yielding": return pieces.words(R.string.host_ai_yielding);
            case "paused": return pieces.words(R.string.host_ai_paused);
            default: return pieces.words(R.string.host_ai_active);
        }
    }

    private void openLog() {
        sheet = pieces.new Sheet(this);
        inSheet = null;
        LinearLayout list = sheet.page(pieces.words(R.string.host_log), null);
        JSONArray log = ai.optJSONArray("log");
        if (log == null || log.length() == 0) {
            pieces.note(list, pieces.words(R.string.host_log_empty), pieces.faint);
            return;
        }
        LinearLayout group = pieces.group(list);
        for (int i = log.length() - 1; i >= 0; i--) {
            JSONObject one = log.optJSONObject(i);
            if (one == null) continue;
            String text = one.optString("text");
            pieces.row(group, 0, text.isEmpty() ? one.optString("event") : text,
                    time(one.optLong("time")) + ", " + one.optString("name") + " (" + one.optString("address") + "), " + one.optString("event"), null, null);
        }
    }
}
