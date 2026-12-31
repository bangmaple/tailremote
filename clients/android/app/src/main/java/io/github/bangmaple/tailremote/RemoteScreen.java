package io.github.bangmaple.tailremote;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.net.Uri;
import android.text.InputType;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.List;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

/** One computer on screen: its picture, one small bar, and one menu for everything else. */
@SuppressLint("ViewConstructor")
final class RemoteScreen extends FrameLayout implements Remote.Screen {
    static final int ASK_MIC = 41;
    private static final int PAGE = 0xFF1A1A1A, RAISED = 0xFF2B2B2B, LINE = 0xFF3A3A3A, INK = 0xFFF4F4F5, FAINT = 0xFFA1A1AA, RED = 0xFFF87171, BLUE = 0xFF2563EB;

    interface Actions {
        void minimize();
        void disconnect();
        void agents();
        void pickFiles();
        void touchMode(boolean direct);
    }

    final String address;
    private final Activity activity;
    private final Actions actions;
    private final Remote remote;
    private final RemoteView view;
    private final LinearLayout bar, keys, cover;
    private final ImageButton touch;
    private FrameLayout sheet;
    private Remote.State state = Remote.State.CONNECTING;
    private boolean typing, dataSaver, minimized;
    private boolean keyboardOpen;
    private volatile AudioRecord recorder;

    RemoteScreen(Activity activity, String address, Remote.Options options, boolean dataSaver, boolean direct, Actions actions) {
        super(activity);
        this.activity = activity;
        this.address = address;
        this.actions = actions;
        this.dataSaver = dataSaver;
        setBackgroundColor(0xFF000000);
        remote = new Remote(address, options, this);
        view = new RemoteView(activity, remote);
        view.direct = direct;
        addView(view, new LayoutParams(-1, -1));

        bar = new LinearLayout(activity);
        bar.setBackground(shape(0xE62B2B2B, 24));
        bar.setPadding(dp(4), 0, dp(4), 0);
        bar.setElevation(dp(4));
        bar.addView(icon(R.drawable.ic_chevron_down, R.string.minimize, v -> actions.minimize()));
        bar.addView(icon(R.drawable.ic_keyboard, R.string.keyboard, v -> view.keyboard(!typing)));
        touch = icon(0, 0, v -> {
            view.direct = !view.direct;
            actions.touchMode(view.direct);
            drawTouch();
        });
        bar.addView(touch);
        drawTouch();
        bar.addView(icon(R.drawable.ic_ellipsis, R.string.more, v -> menu()));
        LayoutParams place = new LayoutParams(-2, dp(48), Gravity.TOP | Gravity.END);
        place.setMargins(dp(8), dp(8), dp(8), dp(8));
        addView(bar, place);

        keys = new LinearLayout(activity);
        keys.setPadding(dp(4), dp(4), dp(4), dp(4));
        HorizontalScrollView row = new HorizontalScrollView(activity);
        row.setHorizontalScrollBarEnabled(false);
        row.setBackgroundColor(PAGE);
        row.addView(keys);
        row.setVisibility(GONE);
        addView(row, new LayoutParams(-1, -2, Gravity.BOTTOM));
        for (String key : new String[] {"Esc:Escape", "Tab:Tab", "Ctrl:2", "Alt:4", "Shift:1", "Super:8", "←:ArrowLeft", "↑:ArrowUp", "↓:ArrowDown", "→:ArrowRight",
                "Del:Delete", "Home:Home", "End:End", "PgUp:PageUp", "PgDn:PageDown", "F1:F1", "F2:F2", "F5:F5", "F11:F11", "F12:F12"}) addKey(key);
        view.heldChanged = this::drawKeys;

        cover = new LinearLayout(activity);
        cover.setOrientation(LinearLayout.VERTICAL);
        cover.setGravity(Gravity.CENTER);
        cover.setPadding(dp(24), dp(24), dp(24), dp(24));
        cover.setClickable(true);
        cover.setBackgroundColor(PAGE);
        addView(cover, 1, new LayoutParams(-1, -1));
        state(Remote.State.CONNECTING, null);
    }

    // What the session reports.

    @Override
    public void state(Remote.State next, String text) {
        boolean was = state == Remote.State.LIVE;
        state = next;
        cover.setVisibility(next == Remote.State.LIVE ? GONE : VISIBLE);
        if (next == Remote.State.LIVE) {
            view.linux("linux".equals(platform()));
            keyboardShown(keyboardOpen);
            return;
        }
        if (next != Remote.State.CONNECTING || !was) cover.setBackgroundColor(PAGE);
        else cover.setBackgroundColor(0x99000000);
        cover.removeAllViews();
        switch (next) {
            case CONNECTING:
                cover.addView(new ProgressBar(activity), new LinearLayout.LayoutParams(dp(32), dp(32)));
                say(was ? R.string.reconnecting : R.string.connecting, text);
                break;
            case CODE:
                say(R.string.enter_code, text == null ? null : activity.getString(R.string.code_wrong));
                field(R.string.code, InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS | InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS, R.string.connect, remote::signIn);
                break;
            case LOCKED:
                say(R.string.locked, text == null || text.isEmpty() ? null : activity.getString(R.string.unlock_failed));
                field(R.string.password, InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD, R.string.unlock, remote::unlock);
                break;
            case REVERSED:
                say(R.string.reversed, null);
                cover.addView(button(R.string.take_over, () -> remote.again(true)));
                break;
            default:
                boolean replaced = "session-replaced".equals(text);
                say(replaced ? R.string.replaced : R.string.ended, replaced ? null : text);
                cover.addView(button(R.string.reconnect, () -> remote.again(false)));
        }
    }

    private void say(int title, String more) {
        TextView line = text(activity.getString(title), 17, INK);
        line.setGravity(Gravity.CENTER);
        line.setPadding(0, dp(16), 0, dp(8));
        cover.addView(line);
        if (more == null || more.isEmpty()) return;
        TextView detail = text(more, 14, FAINT);
        detail.setGravity(Gravity.CENTER);
        cover.addView(detail);
    }

    private void field(int hint, int type, int action, Consumer<String> done) {
        EditText field = new EditText(activity);
        field.setInputType(type);
        field.setHint(hint);
        field.setTextColor(INK);
        field.setHintTextColor(FAINT);
        field.setSingleLine();
        field.setBackground(shape(RAISED, 14));
        field.setPadding(dp(16), dp(12), dp(16), dp(12));
        LinearLayout.LayoutParams wide = new LinearLayout.LayoutParams(dp(280), -2);
        wide.topMargin = dp(12);
        cover.addView(field, wide);
        Runnable go = () -> {
            if (field.length() == 0) return;
            view.keyboard(false);
            done.accept(field.getText().toString());
        };
        field.setOnEditorActionListener((v, id, event) -> {
            if (event == null ? id == EditorInfo.IME_ACTION_DONE : event.getAction() == KeyEvent.ACTION_DOWN) go.run();
            return true;
        });
        cover.addView(button(action, go));
        field.requestFocus();
    }

    @Override
    public void size(int width, int height) {
        view.size(width, height);
    }

    @Override
    public void cursor(String shape) {
        view.cursor(shape);
    }

    @Override
    public void pointer(float x, float y, boolean visible) {
        view.pointer(x, y, visible);
    }

    private String platform() {
        JSONObject status = remote.status;
        return status == null ? "" : status.optString("platform");
    }

    // From the activity.

    /** True when Back was used up here. */
    boolean back() {
        if (sheet == null) return false;
        closeSheet();
        return true;
    }

    /** Out of sight the connection stays, but quiet and small. */
    void minimize(boolean on) {
        minimized = remote.resting = on;
        if (on) {
            closeSheet();
            view.keyboard(false);
            view.letGo();
            microphone(false);
        }
        remote.mute(on || !remote.options.sound);
        tellStream();
        if (!on) view.requestFocus();
    }

    void close() {
        microphone(false);
        remote.stop();
    }

    void micAnswered(boolean allowed) {
        if (allowed) microphone(true);
        else toast(R.string.no_mic);
    }

    void rightClick() {
        view.rightClick();
    }

    /** The key row stands above the screen keyboard and goes with it. */
    void keyboardShown(boolean shown) {
        keyboardOpen = shown;
        typing = shown && state == Remote.State.LIVE;
        ((View) keys.getParent()).setVisibility(typing ? VISIBLE : GONE);
    }

    void send(List<Uri> files) {
        int[] sent = {0};
        for (Uri file : files) {
            remote.upload(activity.getContentResolver(), file, name -> toast(activity.getString(R.string.sending, name)), (name, ok) -> {
                if (ok) sent[0]++;
                else toast(activity.getString(R.string.send_failed, name));
                if (sent[0] == files.size()) toast(activity.getString(R.string.files_sent, sent[0]));
            });
        }
    }

    // The menu.

    private void menu() {
        LinearLayout list = openSheet(remote.status == null ? "" : remote.status.optString("name"), null);
        LinearLayout group = group(list);
        JSONArray displays = remote.status == null ? null : remote.status.optJSONArray("displays");
        if (displays != null && displays.length() > 1) {
            JSONObject now = Remote.display(displays, remote.options.display);
            row(group, R.drawable.ic_monitor, R.string.display, now == null ? "" : displayName(now), () -> chooseDisplay(displays));
        }
        row(group, R.drawable.ic_settings, R.string.resolution, height(remote.options.maxHeight), () -> choose(R.string.resolution, new int[] {0, 2160, 1440, 1080, 720},
                this::height, remote.options.maxHeight, value -> { remote.options.maxHeight = value; remote.again(false); }));
        row(group, R.drawable.ic_activity, R.string.fps, String.valueOf(remote.options.fps), () -> choose(R.string.fps, new int[] {30, 60, 90, 120},
                String::valueOf, remote.options.fps, value -> { remote.options.fps = value; tellStream(); }));
        toggle(group, R.drawable.ic_activity, R.string.data_saver, dataSaver, on -> { dataSaver = on; tellStream(); });
        row(group, R.drawable.ic_maximize, R.string.whole_picture, null, () -> { closeSheet(); view.wholePicture(); });

        group = group(list);
        toggle(group, R.drawable.ic_volume, R.string.sound, remote.options.sound, on -> {
            remote.options.sound = on;
            remote.mute(!on);
            // Without sound at the start the computer sends none.
            if (on && !remote.askedForSound) remote.again(false);
        });
        toggle(group, R.drawable.ic_mic, R.string.microphone, recorder != null, on -> {
            if (!on) microphone(false);
            else if (activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) microphone(true);
            else activity.requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, ASK_MIC);
        });

        group = group(list);
        row(group, R.drawable.ic_clipboard, R.string.paste, null, () -> { closeSheet(); paste(); });
        row(group, R.drawable.ic_upload, R.string.send_files, null, () -> { closeSheet(); actions.pickFiles(); });
        row(group, R.drawable.ic_keyboard, 0, "Ctrl+Alt+Del", () -> { closeSheet(); secureKeys(); });

        group = group(list);
        row(group, R.drawable.ic_bot, R.string.agents, null, () -> { closeSheet(); actions.agents(); });
        row(group, R.drawable.ic_log_out, R.string.disconnect, null, actions::disconnect).setTextColor(RED);
    }

    private String height(int value) {
        return value == 0 ? activity.getString(R.string.automatic) : value + "p";
    }

    private static String displayName(JSONObject display) {
        String name = display.optString("name");
        return (name.isEmpty() ? display.optString("id") : name) + ", " + display.optInt("width") + " × " + display.optInt("height");
    }

    private void chooseDisplay(JSONArray displays) {
        LinearLayout group = group(openSheet(activity.getString(R.string.display), this::menu));
        JSONObject now = Remote.display(displays, remote.options.display);
        for (int i = 0; i < displays.length(); i++) {
            JSONObject display = displays.optJSONObject(i);
            if (display != null) option(group, displayName(display), display == now, () -> {
                closeSheet();
                remote.options.display = display.optString("id");
                remote.again(false);
            });
        }
    }

    private void choose(int title, int[] values, java.util.function.IntFunction<String> name, int now, IntConsumer done) {
        LinearLayout group = group(openSheet(activity.getString(title), this::menu));
        for (int value : values) option(group, name.apply(value), value == now, () -> { closeSheet(); done.accept(value); });
    }

    private void tellStream() {
        int most = minimized ? 1 : dataSaver ? 3 : remote.options.bitrate;
        JSONObject change = Remote.json("fps", minimized ? 30 : remote.options.fps, "updateBitrate", true);
        if (most > 0) try { change.put("maxBitrateMbps", most); } catch (org.json.JSONException e) { throw new IllegalStateException(e); }
        remote.stream(change);
    }

    private void paste() {
        ClipData clip = activity.getSystemService(ClipboardManager.class).getPrimaryClip();
        CharSequence text = clip == null || clip.getItemCount() == 0 ? null : clip.getItemAt(0).coerceToText(activity);
        if (text == null || text.length() == 0) { toast(R.string.nothing_to_paste); return; }
        remote.post("/api/clipboard", Remote.json("text", text.toString()), reply -> {
            if (reply.status != 200) { toast(reply.error().isEmpty() ? activity.getString(R.string.not_done) : reply.error()); return; }
            view.held = platform().equals("macos") ? Wire.META : Wire.CONTROL;
            view.stroke("KeyV");
            view.forgetText();
        });
    }

    private void secureKeys() {
        if (platform().equals("windows")) {
            remote.send(Core.INPUT, "sas".getBytes(java.nio.charset.StandardCharsets.UTF_8));
            return;
        }
        view.held = Wire.CONTROL | Wire.ALT;
        view.stroke("Delete");
    }

    @SuppressLint("MissingPermission")
    private void microphone(boolean on) {
        AudioRecord old = recorder;
        recorder = null;
        if (old != null) old.stop();
        if (!on) return;
        int least = AudioRecord.getMinBufferSize(48000, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_FLOAT);
        AudioRecord made = new AudioRecord(MediaRecorder.AudioSource.VOICE_COMMUNICATION, 48000, AudioFormat.CHANNEL_IN_MONO,
                AudioFormat.ENCODING_PCM_FLOAT, Math.max(least, 48000 * 4 / 25));
        if (made.getState() != AudioRecord.STATE_INITIALIZED) {
            made.release();
            toast(R.string.not_done);
            return;
        }
        recorder = made;
        made.startRecording();
        new Thread(() -> {
            float[] samples = new float[480];
            while (recorder == made) {
                int count = made.read(samples, 0, samples.length, AudioRecord.READ_BLOCKING);
                if (count < 0) break;
                if (count > 0) remote.voice(samples, count);
            }
            activity.runOnUiThread(() -> {
                if (recorder == made) recorder = null;
                made.release();
            });
        }, "microphone").start();
    }

    // Pieces.

    private LinearLayout openSheet(String title, Runnable back) {
        closeSheet();
        sheet = new FrameLayout(activity);
        sheet.setBackgroundColor(0x80000000);
        sheet.setOnClickListener(v -> closeSheet());
        LinearLayout page = new LinearLayout(activity);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setBackground(shape(PAGE, 24));
        page.setClickable(true);
        page.setPadding(dp(16), dp(8), dp(16), dp(16));
        FrameLayout head = new FrameLayout(activity);
        TextView name = text(title, 16, INK);
        name.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        name.setGravity(Gravity.CENTER);
        name.setSingleLine();
        name.setPadding(dp(56), 0, dp(56), 0);
        head.addView(name, new LayoutParams(-1, dp(48)));
        head.addView(icon(back == null ? R.drawable.ic_x : R.drawable.ic_chevron_left, back == null ? R.string.close : R.string.back,
                v -> { if (back == null) closeSheet(); else back.run(); }), new LayoutParams(dp(48), dp(48), Gravity.START));
        page.addView(head);
        LinearLayout list = new LinearLayout(activity);
        list.setOrientation(LinearLayout.VERTICAL);
        ScrollView scroll = new ScrollView(activity);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(list);
        page.addView(scroll);
        LayoutParams place = new LayoutParams(Math.min(dp(480), Math.max(getWidth(), dp(280)) - dp(16)), -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        place.setMargins(0, dp(8), 0, dp(8));
        sheet.addView(page, place);
        addView(sheet, new LayoutParams(-1, -1));
        return list;
    }

    private void closeSheet() {
        if (sheet != null) removeView(sheet);
        sheet = null;
    }

    private LinearLayout group(LinearLayout list) {
        LinearLayout group = new LinearLayout(activity);
        group.setOrientation(LinearLayout.VERTICAL);
        group.setBackground(shape(RAISED, 16));
        group.setClipToOutline(true);
        GradientDrawable line = new GradientDrawable();
        line.setColor(LINE);
        line.setSize(0, Math.max(1, dp(1) / 2));
        group.setDividerDrawable(line);
        group.setShowDividers(LinearLayout.SHOW_DIVIDER_MIDDLE);
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-1, -2);
        place.bottomMargin = dp(12);
        list.addView(group, place);
        return group;
    }

    /** A row with an icon, a name, and what is chosen now. */
    private TextView row(LinearLayout group, int icon, int name, String value, Runnable tapped) {
        LinearLayout row = plainRow(group, icon);
        TextView label = text(name == 0 ? value : activity.getString(name), 16, INK);
        row.addView(label, new LinearLayout.LayoutParams(0, -2, 1));
        if (name != 0 && value != null) {
            TextView now = text(value, 14, FAINT);
            now.setSingleLine();
            now.setEllipsize(android.text.TextUtils.TruncateAt.END);
            now.setMaxWidth(dp(170));
            row.addView(now);
            ImageView more = new ImageView(activity);
            more.setImageResource(R.drawable.ic_chevron_right);
            more.setImageTintList(ColorStateList.valueOf(FAINT));
            row.addView(more, new LinearLayout.LayoutParams(dp(18), dp(18)));
        }
        row.setOnClickListener(v -> tapped.run());
        return label;
    }

    private void toggle(LinearLayout group, int icon, int name, boolean on, Consumer<Boolean> changed) {
        LinearLayout row = plainRow(group, icon);
        Switch toggle = new Switch(activity);
        toggle.setText(name);
        toggle.setTextSize(16);
        toggle.setTextColor(INK);
        toggle.setChecked(on);
        toggle.setOnCheckedChangeListener((v, now) -> changed.accept(now));
        row.addView(toggle, new LinearLayout.LayoutParams(0, -2, 1));
        row.setOnClickListener(v -> toggle.toggle());
    }

    private void option(LinearLayout group, String name, boolean chosen, Runnable tapped) {
        LinearLayout row = plainRow(group, 0);
        row.addView(text(name, 16, INK), new LinearLayout.LayoutParams(0, -2, 1));
        if (chosen) row.addView(text("✓", 16, INK));
        row.setSelected(chosen);
        row.setOnClickListener(v -> tapped.run());
    }

    private LinearLayout plainRow(LinearLayout group, int icon) {
        LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(48));
        row.setPadding(dp(16), 0, dp(12), 0);
        row.setBackground(new RippleDrawable(ColorStateList.valueOf(0x33A1A1AA), null, shape(0xFFFFFFFF, 0)));
        if (icon != 0) {
            ImageView picture = new ImageView(activity);
            picture.setImageResource(icon);
            picture.setImageTintList(ColorStateList.valueOf(INK));
            LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(dp(20), dp(20));
            place.setMarginEnd(dp(14));
            row.addView(picture, place);
        }
        group.addView(row);
        return row;
    }

    private void addKey(String key) {
        String name = key.substring(0, key.indexOf(':')), code = key.substring(key.indexOf(':') + 1);
        Button button = new Button(activity);
        button.setText(name);
        button.setAllCaps(false);
        button.setTextColor(INK);
        button.setTextSize(14);
        button.setMinWidth(dp(44));
        button.setMinimumWidth(dp(44));
        button.setPadding(dp(10), 0, dp(10), 0);
        button.setBackground(shape(RAISED, 10));
        button.setFocusable(false);
        boolean holds = Character.isDigit(code.charAt(0));
        button.setTag(holds ? Integer.valueOf(code) : null);
        button.setOnClickListener(v -> {
            if (holds) {
                view.held ^= Integer.parseInt(code);
                drawKeys();
            } else {
                view.stroke(code);
                view.forgetText();
            }
        });
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-2, dp(40));
        place.setMargins(dp(3), 0, dp(3), 0);
        keys.addView(button, place);
    }

    private void drawKeys() {
        for (int i = 0; i < keys.getChildCount(); i++) {
            View key = keys.getChildAt(i);
            boolean on = key.getTag() instanceof Integer && (view.held & (Integer) key.getTag()) != 0;
            key.setBackground(shape(on ? BLUE : RAISED, 10));
            key.setSelected(on);
        }
    }

    private void drawTouch() {
        touch.setImageResource(view.direct ? R.drawable.ic_pointer : R.drawable.ic_mouse);
        touch.setContentDescription(activity.getString(view.direct ? R.string.use_mouse : R.string.use_touch));
    }

    private ImageButton icon(int picture, int name, OnClickListener tapped) {
        ImageButton button = new ImageButton(activity);
        if (picture != 0) button.setImageResource(picture);
        if (name != 0) button.setContentDescription(activity.getString(name));
        button.setImageTintList(ColorStateList.valueOf(INK));
        button.setBackground(new RippleDrawable(ColorStateList.valueOf(0x33A1A1AA), null, shape(0xFFFFFFFF, 24)));
        button.setLayoutParams(new LinearLayout.LayoutParams(dp(48), dp(48)));
        button.setFocusable(false);
        button.setOnClickListener(tapped);
        return button;
    }

    private Button button(int name, Runnable tapped) {
        Button button = new Button(activity);
        button.setText(name);
        button.setAllCaps(false);
        button.setTextColor(0xFFFFFFFF);
        button.setBackground(shape(BLUE, 14));
        button.setOnClickListener(v -> tapped.run());
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(dp(280), dp(48));
        place.topMargin = dp(16);
        button.setLayoutParams(place);
        return button;
    }

    private TextView text(String text, int size, int color) {
        TextView view = new TextView(activity);
        view.setText(text);
        view.setTextSize(size);
        view.setTextColor(color);
        return view;
    }

    private GradientDrawable shape(int color, int round) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(color);
        shape.setCornerRadius(dp(round));
        return shape;
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private void toast(int text) {
        toast(activity.getString(text));
    }

    private void toast(String text) {
        Toast.makeText(activity, text, Toast.LENGTH_SHORT).show();
    }
}
