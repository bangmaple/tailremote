package io.github.bangmaple.tailremote;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.PopupMenu;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.io.IOException;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.function.Consumer;

public final class MainActivity extends Activity implements AiWatch.Screen {
    private static final int PICK_FILES = 1;
    private static final int TAKE_PHOTO = 5;
    // The same neutrals as the page the viewer shows.
    private int PAGE, CARD, LINE, INK, FAINT;
    private Pieces pieces;

    /** The largest picture that is read from the clipboard. */

    private FrameLayout root;
    /** What is open besides a computer's screen: its agents or its settings. */
    private AgentsScreen agents;
    private HostSettings hostSettings;
    /** Where the agents were opened from, when that was a computer's screen. */
    private Computers.Computer cameFrom;
    private Uri photo;
    /** Computers that stay connected behind the list: origin to its page. */
    private static final int SEND_FILES = 42;
    private final java.util.Map<String, RemoteScreen> minimized = new java.util.LinkedHashMap<>();
    /** The computer on screen. */
    private RemoteScreen remote;
    private boolean favoritesOnly;
    /** The computer whose settings screen is open, so that Back returns to the list. */
    private boolean inDevice;
    private AiWatch ai;
    private final Speech speech = new Speech(this);
    /** The Devices list while it is on screen, for the AI questions. */
    private Grid devices;
    /** When a question last appeared, moved or went away. */
    private long shifted;
    /** The question whose notification was tapped, the one the dialog shows, and the dialog. */
    private String wanted;
    private String asked;
    private AlertDialog asking;
    private float scale;
    /** A real Back button on the mouse reached the page, so its Back key is not a right click. */
    private boolean mouseBackButton;

    @Override
    protected void attachBaseContext(android.content.Context base) {
        android.content.Context local = localized(base);
        // Android writes "5 minutes ago" in the language of the process.
        java.util.Locale.setDefault(local.getResources().getConfiguration().getLocales().get(0));
        super.attachBaseContext(local);
    }

    static android.content.Context localized(android.content.Context base) {
        // getPreferences() is not ready yet; this is the file it reads.
        String lang = base.getSharedPreferences("MainActivity", MODE_PRIVATE).getString("lang", "");
        if (!lang.isEmpty()) {
            android.content.res.Configuration config = new android.content.res.Configuration();
            config.setLocale(java.util.Locale.forLanguageTag(lang));
            base = base.createConfigurationContext(config);
        }
        return base;
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (getPreferences(MODE_PRIVATE).getString("theme", "").equals("light")) {
            setTheme(android.R.style.Theme_Material_Light_NoActionBar);
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
        }
        pieces = new Pieces(this, isLight());
        PAGE = pieces.page;
        CARD = pieces.surface;
        LINE = pieces.raised;
        INK = pieces.ink;
        FAINT = pieces.faint;
        root = new FrameLayout(this);
        root.setBackgroundColor(PAGE);
        root.setOnApplyWindowInsetsListener((view, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars()
                        | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                view.setPadding(bars.left, bars.top, bars.right, bars.bottom);
                if (remote != null) remote.keyboardShown(insets.isVisible(WindowInsets.Type.ime()));
                return WindowInsets.CONSUMED;
            }
            if (remote != null) remote.keyboardShown(insets.getSystemWindowInsetBottom() > dp(150));
            return view.onApplyWindowInsets(insets);
        });
        setContentView(root);
        ai = new AiWatch(this, this);
        scale = textScale();
        showAddress();
        if (state == null) wanted = getIntent().getStringExtra("ask");
        openAsk();
    }

    @Override
    protected void onResume() {
        super.onResume();
        ai.resume();
        AskService.screen(this, this);
    }

    @Override
    protected void onPause() {
        ai.pause();
        AskService.screen(this, null);
        super.onPause();
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (remote != null) remote.minimize(false);
        if (agents != null) agents.show(true);
        if (hostSettings != null) hostSettings.show(true);
    }

    @Override
    protected void onStop() {
        if (agents != null) agents.show(false);
        if (hostSettings != null) hostSettings.show(false);
        speech.mute();
        if (remote != null) remote.minimize(true);
        super.onStop();
    }

    /** A tapped notification leads to the questions; a session on screen stays. */
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (Intent.ACTION_VIEW.equals(intent.getAction()) && !inSession()) showAddress();
        wanted = intent.getStringExtra("ask");
        openAsk();
    }

    /** Shows the question whose notification was tapped, once it is here, and closes it when it is answered. */
    private void openAsk() {
        for (Computers.Computer computer : loadComputers()) {
            String origin = Address.origin(computer.address);
            for (Ask ask : AskService.asks(origin)) {
                if (!ask.id.equals(wanted)) continue;
                if (asking != null && asking.isShowing() && ask.id.equals(asked)) return;
                if (asking != null) asking.dismiss();
                asked = ask.id;
                shifted = SystemClock.uptimeMillis();
                LinearLayout whole = new LinearLayout(this);
                whole.setOrientation(LinearLayout.VERTICAL);
                showAsk(questionBox(whole, ask.id), origin, ask);
                ScrollView scroll = new ScrollView(this);
                scroll.setBackgroundColor(PAGE);
                scroll.addView(whole);
                asking = new AlertDialog.Builder(this).setView(scroll).setOnCancelListener(dialog -> wanted = null).show();
                return;
            }
        }
        if (asking != null) asking.dismiss();
        asking = null;
    }

    private float textScale() {
        return getResources().getDisplayMetrics().density * getResources().getConfiguration().fontScale;
    }

    /** Size and rotation changes lay out by themselves; only a new density or text size needs new views. */
    @Override
    public void onConfigurationChanged(android.content.res.Configuration config) {
        super.onConfigurationChanged(config);
        systemBars();
        if (scale == textScale()) return;
        scale = textScale();
        if (remote != null || agents != null || hostSettings != null) return;
        if (devices != null) showAddress();
        else showSettings();
    }

    // The manifest turns the newer back callback off, so that a Back key still says which device sent it.
    @SuppressLint("GestureBackNavigation")
    @Override
    public void onBackPressed() {
        goBack();
    }

    private void goBack() {
        if (remote != null) {
            if (!remote.back()) askToLeave();
        } else if (agents != null) {
            if (!agents.back()) leaveAgents();
        } else if (hostSettings != null) {
            if (!hostSettings.back()) showDevice(hostSettings.address);
        } else if (inDevice) showSettings();
        else if (devices == null) showAddress();
        else finish();
    }

    private void askToLeave() {
        new AlertDialog.Builder(this)
                .setMessage(R.string.leave)
                .setNeutralButton(android.R.string.cancel, null)
                .setNegativeButton(R.string.disconnect, (d, w) -> showAddress())
                .setPositiveButton(R.string.minimize, (d, w) -> minimize())
                .show();
    }

    /** Keeps the page and its connection, but out of sight. */
    private void minimize() {
        if (remote == null) return;
        remote.minimize(true);
        minimized.put(Address.origin(remote.address), remote);
        remote = null;
        showAddress();
    }

    private void showAddress() {
        closeScreen();
        favoritesOnly = false;
        LinearLayout home = column(960);
        home.setOrientation(LinearLayout.VERTICAL);
        home.setBackgroundColor(PAGE);
        home.setPadding(dp(16), dp(16), dp(16), dp(16));

        TextView title = new TextView(this);
        title.setText(R.string.app_name);
        title.setTextColor(INK);
        title.setTextSize(24);
        ImageButton menu = new ImageButton(this);
        menu.setImageResource(R.drawable.ic_menu);
        menu.setColorFilter(INK);
        menu.setBackground(pressable(rounded(Color.TRANSPARENT)));
        menu.setContentDescription(getString(R.string.menu));
        menu.setOnClickListener(v -> {
            PopupMenu popup = new PopupMenu(this, menu);
            for (Computers.Computer computer : loadComputers()) {
                popup.getMenu().add(getString(R.string.agents_on, computer.name)).setOnMenuItemClickListener(item -> {
                    openAgents(computer, false);
                    return true;
                });
            }
            if (popup.getMenu().size() == 0) popup.getMenu().add(R.string.no_computers).setEnabled(false);
            popup.show();
        });
        LinearLayout header = new LinearLayout(this);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(0, 0, 0, dp(12));
        header.addView(menu, new LinearLayout.LayoutParams(dp(48), dp(48)));
        header.addView(title);
        home.addView(header);

        EditText field = new EditText(this);
        field.setTextColor(INK);
        field.setHintTextColor(FAINT);
        field.setHint(R.string.address_label);
        field.setSingleLine();
        field.setBackground(null);
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        field.setImeOptions(EditorInfo.IME_ACTION_GO);
        ImageButton connect = new ImageButton(this);
        connect.setImageResource(R.drawable.ic_arrow_right);
        connect.setColorFilter(PAGE);
        connect.setBackground(pressable(rounded(INK)));
        connect.setContentDescription(getString(R.string.connect));
        connect.setOnClickListener(v -> {
            String parsed = Address.parse(field.getText().toString());
            if (parsed == null) field.setError(getString(R.string.address_bad));
            else connect(parsed);
        });
        field.setOnEditorActionListener((v, action, event) -> connect.performClick());
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(12), dp(4), dp(4), dp(4));
        row.setBackground(rounded(CARD));
        row.addView(field, new LinearLayout.LayoutParams(0, -2, 1));
        row.addView(connect, new LinearLayout.LayoutParams(dp(48), dp(48)));
        home.addView(row, new LinearLayout.LayoutParams(-1, -2));

        LinearLayout tabs = new LinearLayout(this);
        Grid list = new Grid(this);
        for (boolean favorites : new boolean[] {false, true}) {
            Button tab = new Button(this, null, android.R.attr.borderlessButtonStyle);
            tab.setAllCaps(false);
            tab.setText(favorites ? R.string.favorites : R.string.recent);
            tab.setOnClickListener(v -> {
                favoritesOnly = favorites;
                fillList(tabs, list);
            });
            tabs.addView(tab);
        }
        tabs.setPadding(0, dp(12), 0, 0);
        home.addView(tabs);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(list);
        home.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        home.addView(bottomBar(false));
        inDevice = false;
        root.addView(home, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER_HORIZONTAL));
        devices = list;
        fillList(tabs, list);
        ai.now();
    }

    /** A vertical screen that stops growing wider than `max` dp on a large window. */
    private LinearLayout column(int max) {
        return new LinearLayout(this) {
            @Override
            protected void onMeasure(int widthSpec, int heightSpec) {
                int width = Layouts.width(MeasureSpec.getSize(widthSpec),
                        getResources().getConfiguration().screenHeightDp, dp(max));
                super.onMeasure(MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY), heightSpec);
            }
        };
    }

    private View bottomBar(boolean settings) {
        LinearLayout bar = new LinearLayout(this);
        for (boolean isSettings : new boolean[] {false, true}) {
            Button tab = new Button(this, null, android.R.attr.borderlessButtonStyle);
            tab.setAllCaps(false);
            tab.setText(isSettings ? R.string.settings : R.string.devices);
            tab.setTextColor(isSettings == settings ? INK : FAINT);
            tab.setSelected(isSettings == settings);
            Drawable icon = getDrawable(isSettings ? R.drawable.ic_settings : R.drawable.ic_monitor);
            icon.setTint(isSettings == settings ? INK : FAINT);
            tab.setCompoundDrawablesWithIntrinsicBounds(null, icon, null, null);
            tab.setOnClickListener(v -> {
                if (isSettings) showSettings();
                else showAddress();
            });
            bar.addView(tab, new LinearLayout.LayoutParams(0, -2, 1));
        }
        return bar;
    }

    private LinearLayout screen(String title) {
        closeScreen();
        TextView heading = new TextView(this);
        heading.setText(title);
        heading.setTextColor(INK);
        heading.setTextSize(24);
        heading.setPadding(0, 0, 0, dp(16));
        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(list);
        LinearLayout page = column(640);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setBackgroundColor(PAGE);
        page.setPadding(dp(16), dp(16), dp(16), dp(16));
        page.addView(heading);
        page.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        page.addView(bottomBar(true));
        root.addView(page, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER_HORIZONTAL));
        return list;
    }

    /** A heading, and the rows below it. */
    private LinearLayout group(LinearLayout list, String heading) {
        if (heading != null) pieces.note(list, heading, FAINT);
        return pieces.group(list);
    }

    private void showSettings() {
        inDevice = false;
        LinearLayout list = screen(getString(R.string.settings));
        LinearLayout computers = group(list, null);
        for (Computers.Computer computer : loadComputers()) {
            pieces.row(computers, R.drawable.ic_monitor, computer.name, computer.place(), null, () -> showDevice(computer.address));
        }
        if (computers.getChildCount() == 0) pieces.row(computers, 0, getString(R.string.no_computers), null, null, null);
        Computers.Computer all = new Computers.Computer("http://all");
        all.prefs = global();
        choices(group(list, getString(R.string.all_computers)), all, () -> {
            getPreferences(MODE_PRIVATE).edit().putString("global", all.prefs).apply();
            showSettings();
        });
        LinearLayout app = group(list, getString(R.string.app_section));
        appChoice(app, R.string.language, "lang", new String[] {getString(R.string.automatic), "English", "Tiếng Việt"}, "", "en", "vi");
        appChoice(app, R.string.theme, "theme", new String[] {getString(R.string.dark), getString(R.string.light)}, "", "light");
        appChoice(app, R.string.ask_channel, "alerts", new String[] {getString(R.string.on), getString(R.string.off)}, "", "off");
        pieces.note(list, getString(R.string.ask_about), FAINT);
        try {
            android.content.pm.PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            pieces.row(group(list, getString(R.string.about)), 0, "TailRemote " + info.versionName + " (" + info.versionCode + ")", getPackageName(), null, null);
        } catch (android.content.pm.PackageManager.NameNotFoundException e) {
            throw new IllegalStateException(e);
        }
    }

    private void showDevice(String target) {
        for (Computers.Computer computer : loadComputers()) {
            if (!computer.address.equals(target)) continue;
            LinearLayout list = screen(computer.name);
            inDevice = true;
            choices(group(list, getString(R.string.on_phone)), computer, () -> {
                change(computer, found -> found.prefs = computer.prefs);
                showDevice(computer.address);
            });
            LinearLayout there = group(list, getString(R.string.on_computer, computer.name));
            pieces.leads(there, R.drawable.ic_settings, getString(R.string.host_settings), null, () -> openHostSettings(computer));
            pieces.leads(there, R.drawable.ic_bot, getString(R.string.agents), null, () -> openAgents(computer, false));
        }
    }

    private void appChoice(LinearLayout list, int title, String key, String[] names, String... values) {
        int chosen = Math.max(0, java.util.Arrays.asList(values).indexOf(getPreferences(MODE_PRIVATE).getString(key, "")));
        pieces.row(list, 0, getString(title), null, names[chosen], () -> new AlertDialog.Builder(this)
                .setTitle(title)
                .setSingleChoiceItems(names, chosen, (dialog, which) -> {
                    getPreferences(MODE_PRIVATE).edit().putString(key, values[which]).commit();
                    dialog.dismiss();
                    // shortcut: comes back on the Devices tab; keep the tab if that annoys.
                    recreate();
                })
                .show());
    }

    private String global() {
        return getPreferences(MODE_PRIVATE).getString("global", "");
    }

    private void choices(LinearLayout list, Computers.Computer target, Runnable saved) {
        String on = getString(R.string.on);
        String off = getString(R.string.off);
        choice(list, target, saved, R.string.control, "touch", new String[] {getString(R.string.mouse), "mouse", getString(R.string.touch), "direct"});
        choice(list, target, saved, R.string.stream, "dataSaver", new String[] {getString(R.string.maxxing), "false", getString(R.string.data_saver), "true"});
        choice(list, target, saved, R.string.bitrate, "bitrate", new String[] {"5 Mbps", "5", "10 Mbps", "10", "20 Mbps", "20", "30 Mbps", "30", "50 Mbps", "50"});
        choice(list, target, saved, R.string.fps, "fpsCap", new String[] {"30", "30", "60", "60", "90", "90", "120", "120"});
        choice(list, target, saved, R.string.resolution, "maxHeight", new String[] {"720p", "720", "1080p", "1080", "1440p", "1440"});
        choice(list, target, saved, R.string.sound, "audio", new String[] {on, "true", off, "false"});
    }

    /** `options` holds label, value pairs; the first choice leaves the key unset. */
    private void choice(LinearLayout list, Computers.Computer target, Runnable saved, int title, String key, String[] options) {
        String[] names = new String[options.length / 2 + 1];
        String[] values = new String[names.length];
        names[0] = getString(R.string.automatic);
        values[0] = "";
        for (int i = 1; i < names.length; i++) {
            names[i] = options[2 * i - 2];
            values[i] = options[2 * i - 1];
        }
        int chosen = Math.max(0, java.util.Arrays.asList(values).indexOf(target.pref(key)));
        pieces.row(list, 0, getString(title), null, names[chosen], () -> new AlertDialog.Builder(this)
                .setTitle(title)
                .setSingleChoiceItems(names, chosen, (dialog, which) -> {
                    target.setPref(key, values[which]);
                    dialog.dismiss();
                    saved.run();
                })
                .show());
    }

    private void fillList(LinearLayout tabs, Grid list) {
        for (int i = 0; i < 2; i++) {
            boolean chosen = favoritesOnly == (i == 1);
            ((Button) tabs.getChildAt(i)).setTextColor(chosen ? INK : FAINT);
            tabs.getChildAt(i).setBackground(pressable(rounded(chosen ? LINE : Color.TRANSPARENT)));
            tabs.getChildAt(i).setSelected(chosen);
        }
        list.removeAllViews();
        for (Computers.Computer computer : loadComputers()) {
            if (!favoritesOnly || computer.favorite) list.addView(card(computer, () -> fillList(tabs, list)));
        }
        if (list.getChildCount() > 0) return;
        TextView empty = new TextView(this);
        empty.setText(favoritesOnly ? R.string.no_favorites : R.string.no_computers);
        empty.setTextColor(FAINT);
        empty.setPadding(dp(12), dp(12), dp(12), dp(12));
        list.addView(empty);
    }

    private View card(Computers.Computer computer, Runnable changed) {
        TextView name = new TextView(this);
        name.setTextColor(INK);
        name.setTextSize(16);
        name.setSingleLine();
        name.setText(computer.name);
        if (computer.favorite) {
            Drawable star = getDrawable(R.drawable.ic_star);
            star.setBounds(0, 0, dp(14), dp(14));
            star.setTint(FAINT);
            name.setCompoundDrawablesRelative(null, null, star, null);
            name.setCompoundDrawablePadding(dp(8));
            name.setContentDescription(computer.name + ", " + getString(R.string.favorite));
        }
        TextView state = new TextView(this);
        boolean connected = minimized.containsKey(Address.origin(computer.address));
        showState(state, false);
        if (connected) {
            state.setText(R.string.connected);
            state.setTextColor(INK);
        }
        TextView place = new TextView(this);
        place.setText(computer.place());
        place.setTextColor(FAINT);
        place.setSingleLine();
        LinearLayout texts = new LinearLayout(this);
        texts.setOrientation(LinearLayout.VERTICAL);
        texts.addView(name, new LinearLayout.LayoutParams(-2, -2));
        texts.addView(place);
        ImageView screen = new ImageView(this);
        screen.setImageResource(R.drawable.ic_monitor);
        screen.setColorFilter(FAINT);
        ImageButton more = new ImageButton(this);
        more.setImageResource(R.drawable.ic_ellipsis_vertical);
        more.setColorFilter(INK);
        more.setBackground(pressable(rounded(Color.TRANSPARENT)));
        more.setContentDescription(getString(R.string.more));

        LinearLayout card = new LinearLayout(this);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(dp(16), dp(12), dp(4), dp(12));
        card.setBackground(pressable(rounded(CARD)));
        card.addView(screen, new LinearLayout.LayoutParams(dp(20), dp(20)));
        LinearLayout.LayoutParams middle = new LinearLayout.LayoutParams(0, -2, 1);
        middle.setMargins(dp(12), 0, dp(12), 0);
        card.addView(texts, middle);
        card.addView(state);
        card.addView(more, new LinearLayout.LayoutParams(dp(48), dp(48)));
        card.setOnClickListener(v -> connect(computer.address));
        View.OnClickListener menu = v -> showMenu(more, computer, changed);
        more.setOnClickListener(menu);
        card.setOnLongClickListener(v -> {
            menu.onClick(v);
            return true;
        });
        String origin = Address.origin(computer.address);
        new Thread(() -> {
            boolean online = answers(origin);
            if (!connected) runOnUiThread(() -> showState(state, online));
        }).start();
        LinearLayout whole = new LinearLayout(this);
        whole.setOrientation(LinearLayout.VERTICAL);
        ViewGroup.MarginLayoutParams layout = new ViewGroup.MarginLayoutParams(-1, -2);
        layout.topMargin = dp(8);
        whole.setLayoutParams(layout);
        whole.setTag(origin);
        whole.addView(card, new LinearLayout.LayoutParams(-1, -2));
        showPrompt(whole, computer);
        return whole;
    }

    /** The waiting AI session or question under its computer, with Deny and Allow. */
    private void showPrompt(LinearLayout whole, Computers.Computer computer) {
        shifted = SystemClock.uptimeMillis();
        Map<Object, View> old = new HashMap<>();
        for (int i = 1; i < whole.getChildCount(); i++) old.put(whole.getChildAt(i).getTag(), whole.getChildAt(i));
        while (whole.getChildCount() > 1) whole.removeViewAt(1);
        String origin = (String) whole.getTag();
        Ai.Prompt prompt = ai.prompt(origin);
        if (prompt != null) {
            LinearLayout box = questionBox(whole, null);
            box.addView(words(AiWatch.text(this, prompt), INK));
            LinearLayout buttons = new LinearLayout(this);
            for (boolean allow : new boolean[] {false, true}) {
                buttons.addView(answerButton(getString(allow ? R.string.allow : R.string.deny), () -> ai.answer(computer, prompt, allow)));
            }
            box.addView(buttons);
        }
        for (Ask ask : AskService.asks(origin)) {
            // One that stays keeps what is already chosen.
            if (old.containsKey(ask.id)) whole.addView(old.get(ask.id));
            else showAsk(questionBox(whole, ask.id), origin, ask);
        }
    }

    /** What an agent session waits for, with its choices. */
    private void showAsk(LinearLayout box, String origin, Ask ask) {
        Consumer<String> send = body -> AskService.answer(this, origin, ask.id, body, problem -> {
            if (problem != 0) toast(getString(problem));
        });
        box.addView(words(ask.name, FAINT));
        LinearLayout buttons = new LinearLayout(this);
        buttons.addView(answerButton(getString(ask.questions.isEmpty() ? R.string.no : R.string.deny), () -> send.accept(Ask.verdict(false))));
        if (ask.questions.isEmpty()) {
            box.addView(words(ask.tool + "\n" + ask.text, INK));
            if (ask.cut) box.addView(words(getString(R.string.ask_cut), FAINT));
            else buttons.addView(answerButton(getString(R.string.yes), () -> send.accept(Ask.verdict(true))));
        } else if (ask.single()) {
            Ask.Question question = ask.questions.get(0);
            box.addView(words(Ask.lines(question.text), INK));
            for (int i = 0; i < question.labels.size(); i++) {
                String body = ask.answers(List.of(List.of(i)), List.of(""));
                box.addView(answerButton(option(question, i), () -> send.accept(body)));
            }
            EditText other = otherAnswer(box);
            buttons.addView(answerButton(getString(R.string.send), () -> {
                String typed = other.getText().toString().trim();
                if (typed.isEmpty()) toast(getString(R.string.ask_all));
                else send.accept(ask.answers(List.of(List.of()), List.of(typed)));
            }));
        } else {
            List<List<CompoundButton>> choices = new ArrayList<>();
            List<EditText> others = new ArrayList<>();
            for (Ask.Question question : ask.questions) {
                box.addView(words(Ask.lines(question.text), INK));
                LinearLayout group = question.many ? new LinearLayout(this) : new RadioGroup(this);
                group.setOrientation(LinearLayout.VERTICAL);
                List<CompoundButton> options = new ArrayList<>();
                for (int i = 0; i < question.labels.size(); i++) {
                    CompoundButton choice = question.many ? new CheckBox(this) : new RadioButton(this);
                    choice.setId(View.generateViewId());
                    choice.setText(option(question, i));
                    choice.setTextColor(INK);
                    choice.setMinHeight(dp(48));
                    choice.setFilterTouchesWhenObscured(true);
                    group.addView(choice);
                    options.add(choice);
                }
                box.addView(group);
                choices.add(options);
                EditText other = otherAnswer(box);
                others.add(other);
                if (group instanceof RadioGroup) {
                    RadioGroup one = (RadioGroup) group;
                    one.setOnCheckedChangeListener((g, id) -> {
                        if (id != View.NO_ID) other.setText("");
                    });
                    other.addTextChangedListener(new TextWatcher() {
                        @Override
                        public void beforeTextChanged(CharSequence text, int start, int count, int after) {}

                        @Override
                        public void onTextChanged(CharSequence text, int start, int before, int count) {
                            if (text.length() > 0) one.clearCheck();
                        }

                        @Override
                        public void afterTextChanged(Editable text) {}
                    });
                }
            }
            buttons.addView(answerButton(getString(R.string.send), () -> {
                List<List<Integer>> picked = new ArrayList<>();
                List<String> typed = new ArrayList<>();
                for (List<CompoundButton> options : choices) {
                    typed.add(others.get(typed.size()).getText().toString().trim());
                    List<Integer> chosen = new ArrayList<>();
                    for (int i = 0; i < options.size(); i++) if (options.get(i).isChecked()) chosen.add(i);
                    if (chosen.isEmpty() && typed.get(picked.size()).isEmpty()) {
                        toast(getString(R.string.ask_all));
                        return;
                    }
                    picked.add(chosen);
                }
                send.accept(ask.answers(picked, typed));
            }));
        }
        box.addView(buttons);
    }

    private static String option(Ask.Question question, int index) {
        String detail = Ai.clean(question.details.get(index), 300);
        return question.numbered(index) + (detail.isEmpty() ? "" : "\n" + detail);
    }

    private EditText otherAnswer(LinearLayout box) {
        EditText field = new EditText(this);
        field.setHint(R.string.ask_other);
        field.setTextColor(INK);
        field.setHintTextColor(FAINT);
        field.setTextSize(14);
        field.setMinHeight(dp(48));
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        box.addView(field, new LinearLayout.LayoutParams(-1, -2));
        return field;
    }

    private LinearLayout questionBox(LinearLayout whole, String id) {
        LinearLayout box = new LinearLayout(this);
        box.setTag(id);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(16), dp(12), dp(12), dp(12));
        box.setBackground(rounded(CARD));
        LinearLayout.LayoutParams layout = new LinearLayout.LayoutParams(-1, -2);
        layout.topMargin = dp(4);
        whole.addView(box, layout);
        return box;
    }

    private TextView words(String text, int color) {
        TextView view = new TextView(this);
        view.setText(text);
        view.setTextColor(color);
        view.setTextSize(14);
        return view;
    }

    private Button answerButton(String title, Runnable answer) {
        Button button = new Button(this, null, android.R.attr.borderlessButtonStyle);
        button.setAllCaps(false);
        button.setText(title);
        button.setTextColor(INK);
        button.setBackground(pressable(rounded(CARD)));
        button.setFilterTouchesWhenObscured(true);
        // Enter alone never answers.
        button.setOnKeyListener((v, code, event) ->
                code == KeyEvent.KEYCODE_ENTER || code == KeyEvent.KEYCODE_NUMPAD_ENTER);
        button.setOnClickListener(v -> {
            // The question may have appeared or moved under a finger that meant something else.
            if (SystemClock.uptimeMillis() - shifted > 700) answer.run();
        });
        button.setMinHeight(dp(48));
        LinearLayout.LayoutParams layout = new LinearLayout.LayoutParams(-2, -2);
        layout.setMargins(0, dp(4), dp(8), dp(4));
        button.setLayoutParams(layout);
        return button;
    }

    @Override
    public boolean inSession() {
        return remote != null;
    }

    @Override
    public boolean showsPrompts() {
        return devices != null;
    }

    @Override
    public List<Computers.Computer> computers() {
        return loadComputers();
    }

    @Override
    public void changed(String origin) {
        openAsk();
        if (devices == null) return;
        for (int i = 0; i < devices.getChildCount(); i++) {
            View whole = devices.getChildAt(i);
            if (!origin.equals(whole.getTag())) continue;
            for (Computers.Computer computer : loadComputers()) {
                if (origin.equals(Address.origin(computer.address))) showPrompt((LinearLayout) whole, computer);
            }
        }
    }

    @Override
    public void failed() {
        toast(getString(R.string.answer_failed));
    }

    @Override
    public void asksStarted() {
        if (Build.VERSION.SDK_INT >= 33) requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, AiWatch.ASK_NOTIFY);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (!inSession()) return super.dispatchKeyEvent(event);
        switch (Controls.route(event.getKeyCode(), event.getSource())) {
            case PAGE:
                super.dispatchKeyEvent(event);
                return true;
            case SELECT:
                return true;
            case MOUSE_BACK:
                // Decided on release: by then a real Back button has also arrived as a mouse button.
                if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) mouseBackButton = false;
                if (event.getAction() == KeyEvent.ACTION_UP) {
                    if (!mouseBackButton && !event.isCanceled()) remote.rightClick();
                    mouseBackButton = false;
                }
                return true;
            default:
                return super.dispatchKeyEvent(event);
        }
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (!inSession()) return super.dispatchGenericMotionEvent(event);
        watchMouse(event);
        // Taken here, so that Android makes no D-pad keys out of the sticks and moves no focus.
        return event.isFromSource(InputDevice.SOURCE_CLASS_JOYSTICK) || super.dispatchGenericMotionEvent(event);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (inSession()) watchMouse(event);
        return super.dispatchTouchEvent(event);
    }

    private void watchMouse(MotionEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_MOUSE)) return;
        if ((event.getButtonState() & MotionEvent.BUTTON_BACK) != 0) mouseBackButton = true;
    }

    private void showState(TextView view, boolean online) {
        view.setText(online ? R.string.online : R.string.offline);
        view.setTextColor(online ? INK : FAINT);
    }

    /** Any answer counts as online, also "login needed". The token stays out of the request. */
    private static boolean answers(String origin) {
        HttpURLConnection connection = null;
        try {
            connection = (HttpURLConnection) new URL(origin + "/").openConnection();
            connection.setConnectTimeout(5000);
            connection.setReadTimeout(5000);
            connection.setInstanceFollowRedirects(false);
            return connection.getResponseCode() > 0;
        } catch (IOException e) {
            return false;
        } finally {
            if (connection != null) connection.disconnect();
        }
    }

    private void showMenu(View anchor, Computers.Computer computer, Runnable changed) {
        PopupMenu menu = new PopupMenu(this, anchor);
        String origin = Address.origin(computer.address);
        menu.getMenu().add(minimized.containsKey(origin) ? R.string.open : R.string.connect).setOnMenuItemClickListener(item -> {
            connect(computer.address);
            return true;
        });
        if (minimized.containsKey(origin)) menu.getMenu().add(R.string.disconnect).setOnMenuItemClickListener(item -> {
            minimized.remove(origin).close();
            changed.run();
            return true;
        });
        menu.getMenu().add(R.string.rename).setOnMenuItemClickListener(item -> {
            EditText name = new EditText(this);
            name.setText(computer.name);
            name.setSingleLine();
            new AlertDialog.Builder(this)
                    .setTitle(R.string.rename)
                    .setView(name)
                    .setNegativeButton(android.R.string.cancel, null)
                    .setPositiveButton(android.R.string.ok, (d, w) -> {
                        String text = name.getText().toString().trim();
                        if (text.isEmpty()) return;
                        change(computer, found -> found.name = text);
                        changed.run();
                    })
                    .show();
            return true;
        });
        int star = computer.favorite ? R.string.remove_favorite : R.string.add_favorite;
        menu.getMenu().add(star).setOnMenuItemClickListener(item -> {
            change(computer, found -> found.favorite = !computer.favorite);
            changed.run();
            return true;
        });
        menu.getMenu().add(R.string.delete).setOnMenuItemClickListener(item -> {
            if (minimized.containsKey(origin)) minimized.remove(origin).close();
            List<Computers.Computer> all = loadComputers();
            all.removeIf(other -> other.address.equals(computer.address));
            saveComputers(all);
            changed.run();
            return true;
        });
        menu.show();
    }

    private void change(Computers.Computer computer, Consumer<Computers.Computer> edit) {
        List<Computers.Computer> all = loadComputers();
        for (Computers.Computer other : all) if (other.address.equals(computer.address)) edit.accept(other);
        saveComputers(all);
    }

    private List<Computers.Computer> loadComputers() {
        SharedPreferences saved = getPreferences(MODE_PRIVATE);
        // The first version saved a single address.
        return Computers.parse(saved.getString("computers", saved.getString("address", "")));
    }

    private void saveComputers(List<Computers.Computer> all) {
        getPreferences(MODE_PRIVATE).edit().putString("computers", Computers.format(all)).remove("address").apply();
        AskService.start(this);
    }

    private void connect(String target) {
        List<Computers.Computer> all = loadComputers();
        Computers.use(all, target);
        saveComputers(all);
        getSystemService(InputMethodManager.class).hideSoftInputFromWindow(root.getWindowToken(), 0);
        openRemote(all.get(0));
    }

    private void openRemote(Computers.Computer computer) {
        closeScreen();
        String origin = Address.origin(computer.address);
        remote = minimized.remove(origin);
        if (remote == null) {
            Remote.Options options = new Remote.Options();
            String global = global();
            options.sound = !computer.choice("audio", global).equals("false");
            options.fps = number(computer.choice("fpsCap", global), options.fps);
            options.bitrate = number(computer.choice("bitrate", global), 0);
            options.maxHeight = number(computer.choice("maxHeight", global), 0);
            boolean dataSaver = computer.choice("dataSaver", global).equals("true");
            remote = new RemoteScreen(this, computer.address, options, dataSaver, computer.choice("touch", global).equals("direct"), new RemoteScreen.Actions() {
                @Override
                public void minimize() { MainActivity.this.minimize(); }

                @Override
                public void disconnect() { showAddress(); }

                @Override
                public void agents() {
                    MainActivity.this.minimize();
                    openAgents(computer, true);
                }

                @Override
                public void pickFiles() {
                    startActivityForResult(new Intent(Intent.ACTION_GET_CONTENT).setType("*/*").addCategory(Intent.CATEGORY_OPENABLE)
                            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true), SEND_FILES);
                }

                @Override
                public void touchMode(boolean direct) { change(computer, found -> found.setPref("touch", direct ? "direct" : "mouse")); }
            });
        }
        root.addView(remote, new FrameLayout.LayoutParams(-1, -1));
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        systemBars();
        remote.minimize(false);
    }

    private static int number(String text, int otherwise) {
        return text.matches("[0-9]{1,4}") ? Integer.parseInt(text) : otherwise;
    }

    /** A phone on its side has no height to spare. */
    private void systemBars() {
        if (Build.VERSION.SDK_INT < 30) return;
        WindowInsetsController bars = getWindow().getInsetsController();
        if (bars == null) return;
        if (remote != null && getResources().getConfiguration().orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE) {
            bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            bars.hide(WindowInsets.Type.systemBars());
        } else {
            bars.show(WindowInsets.Type.systemBars());
        }
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private GradientDrawable rounded(int color) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(color);
        shape.setCornerRadius(dp(14));
        return shape;
    }

    private Drawable pressable(GradientDrawable shape) {
        return new RippleDrawable(ColorStateList.valueOf(0x33A1A1AA), shape, rounded(Color.WHITE));
    }

    private void open(View screen) {
        root.setBackgroundColor(((android.graphics.drawable.ColorDrawable) screen.getBackground()).getColor());
        root.addView(screen, new FrameLayout.LayoutParams(-1, -1));
        screen.requestFocus();
    }

    private void openAgents(Computers.Computer computer, boolean back) {
        closeScreen();
        cameFrom = back ? computer : null;
        AgentsList list = AgentsList.of(this, computer);
        list.host.again();
        agents = new AgentsScreen(this, list, isLight(), speech, new AgentsScreen.Actions() {
            @Override
            public void close() { leaveAgents(); }

            @Override
            public void pick(String type) { pickFor(type); }
        });
        open(agents);
        agents.show(true);
    }

    private void leaveAgents() {
        if (cameFrom != null) openRemote(cameFrom);
        else showAddress();
    }

    private void openHostSettings(Computers.Computer computer) {
        closeScreen();
        AgentsHost host = AgentsList.of(this, computer).host;
        host.again();
        hostSettings = new HostSettings(this, host, computer, isLight(), this::goBack);
        open(hostSettings);
        hostSettings.show(true);
    }

    private boolean isLight() { return getPreferences(MODE_PRIVATE).getString("theme", "").equals("light"); }

    /** Files of a kind, or a new photo, which also stays in the gallery. */
    private void pickFor(String type) {
        Intent pick;
        if (type != null) pick = new Intent(Intent.ACTION_GET_CONTENT).setType(type).addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        else {
            android.content.ContentValues values = new android.content.ContentValues();
            values.put(android.provider.MediaStore.Images.Media.DISPLAY_NAME, "photo-" + System.currentTimeMillis() + ".jpg");
            values.put(android.provider.MediaStore.Images.Media.MIME_TYPE, "image/jpeg");
            photo = getContentResolver().insert(android.provider.MediaStore.Images.Media.EXTERNAL_CONTENT_URI, values);
            pick = new Intent(android.provider.MediaStore.ACTION_IMAGE_CAPTURE).putExtra(android.provider.MediaStore.EXTRA_OUTPUT, photo);
        }
        try {
            startActivityForResult(pick, type == null ? TAKE_PHOTO : PICK_FILES);
        } catch (ActivityNotFoundException e) {
            dropPhoto();
            toast(getString(R.string.agents_no_app));
        }
    }

    private void dropPhoto() {
        if (photo != null) getContentResolver().delete(photo, null, null);
        photo = null;
    }

    private void closeScreen() {
        if (agents != null) agents.show(false);
        agents = null;
        if (hostSettings != null) hostSettings.show(false);
        hostSettings = null;
        speech.mute();
        devices = null;
        root.removeAllViews();
        root.setBackgroundColor(PAGE);
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (remote != null) remote.close();
        remote = null;
        systemBars();
    }

    @Override
    protected void onDestroy() {
        if (asking != null) asking.dismiss();
        closeScreen();
        minimized.values().forEach(RemoteScreen::close);
        speech.close();
        ai.close();
        super.onDestroy();
    }

    private void toast(String text) {
        Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    }

    @Override
    protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        if (code == TAKE_PHOTO) {
            if (result == RESULT_OK && photo != null && agents != null) agents.picked(List.of(photo));
            else dropPhoto();
            photo = null;
        }
        if (code != SEND_FILES && code != PICK_FILES) return;
        Uri[] picked = null;
        if (result == RESULT_OK && data != null) {
            ClipData many = data.getClipData();
            if (many != null) {
                picked = new Uri[many.getItemCount()];
                for (int i = 0; i < picked.length; i++) picked[i] = many.getItemAt(i).getUri();
            } else if (data.getData() != null) {
                picked = new Uri[] {data.getData()};
            }
        }
        if (picked == null) return;
        if (code == SEND_FILES && remote != null) remote.send(List.of(picked));
        if (code == PICK_FILES && agents != null) agents.picked(List.of(picked));
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] names, int[] results) {
        super.onRequestPermissionsResult(code, names, results);
        if (code == RemoteScreen.ASK_MIC && remote != null) remote.micAnswered(results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED);
        if (code == Speech.ASK_SPEECH) speech.permitted(results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED);
        if (code == AiWatch.ASK_NOTIFY) ai.say();
    }
}
