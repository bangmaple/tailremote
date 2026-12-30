package io.github.bangmaple.tailremote;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.DownloadManager;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.SystemClock;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.util.Base64;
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
import android.webkit.CookieManager;
import android.webkit.JavascriptInterface;
import android.webkit.PermissionRequest;
import android.webkit.URLUtil;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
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
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.function.Consumer;

public final class MainActivity extends Activity implements AiWatch.Screen {
    private static final int PICK_FILES = 1;
    private static final int ASK_MEDIA = 2;
    // The same neutrals as the page the viewer shows.
    private int PAGE = 0xFF09090B;
    private int CARD = 0xFF141417;
    private int LINE = 0xFF27272A;
    private int INK = 0xFFF4F4F5;
    private int FAINT = 0xFFA1A1AA;

    /** The largest picture that is read from the clipboard. */
    private static final int MAX_PICTURE = 20 << 20;

    // WebView refuses clipboard reads, and plain http pages have no navigator.clipboard at all.
    private static final String SHIM =
            "Object.defineProperty(navigator,'clipboard',{configurable:true,value:{"
                    + "read:async()=>{const p=TailRemoteApp.readPicture();const n=p.indexOf(',');"
                    + "const type=p?p.slice(0,n):'text/plain';"
                    + "const data=p?Uint8Array.from(atob(p.slice(n+1)),(c)=>c.charCodeAt(0)):TailRemoteApp.readText();"
                    + "return data.length?[{types:[type],getType:async()=>new Blob([data],{type})}]:[];},"
                    + "readText:async()=>TailRemoteApp.readText(),"
                    + "writeText:async(t)=>TailRemoteApp.writeText(String(t))}});" + Speech.SHIM;

    private FrameLayout root;
    /** The page on screen. The bridge reads it on its own thread. */
    private volatile WebView web;
    /** Computers that stay connected behind the list: origin to its page. */
    private final java.util.Map<String, WebView> minimized = new java.util.LinkedHashMap<>();
    private View fullscreen;
    private WebChromeClient.CustomViewCallback fullscreenDone;
    private ValueCallback<Uri[]> filesDone;
    private PermissionRequest mediaRequest;
    private volatile String address;
    private boolean favoritesOnly;
    private String defaults = "";
    /** The computer whose settings screen is open, so that Back returns to the list. */
    private boolean inDevice;
    private AiWatch ai;
    private final Speech speech = new Speech(this, script -> {
        if (web != null) web.evaluateJavascript(script, null);
    });
    /** The Devices list while it is on screen, for the AI questions. */
    private Grid devices;
    /** When a question last appeared, moved or went away. */
    private long shifted;
    /** The question whose notification was tapped, the one the dialog shows, and the dialog. */
    private String wanted;
    private String asked;
    private AlertDialog asking;
    private float scale;
    private float mouseX;
    private float mouseY;
    /** A real Back button on the mouse reached the page, so its Back key is not a right click. */
    private boolean mouseBackButton;

    @Override
    protected void attachBaseContext(android.content.Context base) {
        super.attachBaseContext(localized(base));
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
            PAGE = 0xFFFAFAFA;
            CARD = 0xFFFFFFFF;
            LINE = 0xFFE4E4E7;
            INK = 0xFF18181B;
            FAINT = 0xFF52525B;
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
        }
        root = new FrameLayout(this);
        root.setBackgroundColor(PAGE);
        root.setOnApplyWindowInsetsListener((view, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars()
                        | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                view.setPadding(bars.left, bars.top, bars.right, bars.bottom);
                return WindowInsets.CONSUMED;
            }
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
    protected void onStop() {
        quiet();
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
        if (scale == textScale()) return;
        scale = textScale();
        if (web != null) return;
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
        if (fullscreen != null) leaveFullscreen();
        else if (web == null && inDevice) showSettings();
        else if (web == null) finish();
        else if (isHostPage(address)) showAddress();
        else askToLeave();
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
        if (web == null) return;
        leaveFullscreen();
        quiet();
        root.removeView(web);
        tellMinimized(web, true);
        minimized.put(Address.origin(address), web);
        web = null;
        showAddress();
    }

    private static void tellMinimized(WebView page, boolean on) {
        page.evaluateJavascript("window.dispatchEvent(new CustomEvent('tailremote-minimized', { detail: " + on + " }))", null);
    }

    private void showAddress() {
        closeWeb();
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
        menu.setBackground(pressable(rounded(Color.TRANSPARENT)));
        menu.setContentDescription(getString(R.string.menu));
        menu.setOnClickListener(v -> {
            PopupMenu popup = new PopupMenu(this, menu);
            for (Computers.Computer computer : loadComputers()) {
                popup.getMenu().add(getString(R.string.agents_on, computer.name)).setOnMenuItemClickListener(item -> {
                    openPage(computer, "/agents/");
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
        row.setBackground(outlined());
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
        closeWeb();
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

    private void line(LinearLayout list, String text, View.OnClickListener tapped) {
        TextView row = new TextView(this);
        row.setText(text);
        row.setTextSize(16);
        row.setTextColor(tapped == null ? FAINT : INK);
        row.setPadding(dp(16), dp(14), dp(16), dp(14));
        LinearLayout.LayoutParams layout = new LinearLayout.LayoutParams(-1, -2);
        layout.topMargin = dp(8);
        if (tapped != null) {
            row.setBackground(pressable(outlined()));
            row.setOnClickListener(tapped);
        }
        list.addView(row, layout);
    }

    private void showSettings() {
        inDevice = false;
        LinearLayout list = screen(getString(R.string.settings));
        for (Computers.Computer computer : loadComputers()) {
            line(list, computer.name + "\n" + computer.place(), v -> showDevice(computer.address));
        }
        if (list.getChildCount() == 0) line(list, getString(R.string.no_computers), null);
        line(list, getString(R.string.all_computers), null);
        Computers.Computer all = new Computers.Computer("http://all");
        all.prefs = global();
        choices(list, all, () -> {
            getPreferences(MODE_PRIVATE).edit().putString("global", all.prefs).apply();
            showSettings();
        });
        line(list, getString(R.string.app_section), null);
        appChoice(list, R.string.language, "lang", new String[] {getString(R.string.automatic), "English", "Tiếng Việt"}, "", "en", "vi");
        appChoice(list, R.string.theme, "theme", new String[] {getString(R.string.dark), getString(R.string.light)}, "", "light");
        appChoice(list, R.string.ask_channel, "alerts", new String[] {getString(R.string.on), getString(R.string.off)}, "", "off");
        line(list, getString(R.string.ask_about), null);
        line(list, getString(R.string.about), null);
        try {
            android.content.pm.PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            line(list, "TailRemote " + info.versionName + " (" + info.versionCode + ")\n" + getPackageName(), null);
        } catch (android.content.pm.PackageManager.NameNotFoundException e) {
            throw new IllegalStateException(e);
        }
    }

    private void showDevice(String target) {
        for (Computers.Computer computer : loadComputers()) {
            if (!computer.address.equals(target)) continue;
            LinearLayout list = screen(computer.name);
            inDevice = true;
            line(list, getString(R.string.on_phone), null);
            choices(list, computer, () -> {
                change(computer, found -> found.prefs = computer.prefs);
                showDevice(computer.address);
            });
            line(list, getString(R.string.on_computer, computer.name), null);
            line(list, getString(R.string.host_settings), v -> openPage(computer, "/settings/"));
            line(list, getString(R.string.agents), v -> openPage(computer, "/agents/"));
        }
    }

    private void openPage(Computers.Computer computer, String path) {
        defaults = defaultsFor(computer);
        openWeb(computer.page(path));
    }

    private void appChoice(LinearLayout list, int title, String key, String[] names, String... values) {
        int chosen = Math.max(0, java.util.Arrays.asList(values).indexOf(getPreferences(MODE_PRIVATE).getString(key, "")));
        line(list, getString(title) + ": " + names[chosen], v -> new AlertDialog.Builder(this)
                .setTitle(title)
                .setSingleChoiceItems(names, chosen, (dialog, which) -> {
                    getPreferences(MODE_PRIVATE).edit().putString(key, values[which]).commit();
                    dialog.dismiss();
                    // shortcut: comes back on the Devices tab; keep the tab if that annoys.
                    recreate();
                })
                .show());
    }

    /** Language and theme are app-wide, so they join every computer's choices. */
    private String defaultsFor(Computers.Computer computer) {
        String extra = global();
        for (String key : new String[] {"lang", "theme"}) {
            String value = getPreferences(MODE_PRIVATE).getString(key, "");
            if (!value.isEmpty()) extra += (extra.isEmpty() ? "" : ",") + key + "=" + value;
        }
        return computer.defaultsScript(extra);
    }

    private String global() {
        return getPreferences(MODE_PRIVATE).getString("global", "");
    }

    private void choices(LinearLayout list, Computers.Computer target, Runnable saved) {
        String on = getString(R.string.on);
        String off = getString(R.string.off);
        choice(list, target, saved, R.string.control, "touch", new String[] {getString(R.string.mouse), "mouse", getString(R.string.touch), "direct"});
        choice(list, target, saved, R.string.stream, "dataSaver", new String[] {getString(R.string.maxxing), "false", getString(R.string.data_saver), "true"});
        choice(list, target, saved, R.string.optimize, "preset", new String[] {getString(R.string.game), "game", getString(R.string.desktop), "desktop"});
        choice(list, target, saved, R.string.bitrate, "bitrate", new String[] {"5 Mbps", "5", "10 Mbps", "10", "20 Mbps", "20", "30 Mbps", "30", "50 Mbps", "50"});
        choice(list, target, saved, R.string.fps, "fpsCap", new String[] {"30", "30", "60", "60", "90", "90", "120", "120"});
        choice(list, target, saved, R.string.resolution, "maxHeight", new String[] {"720p", "720", "1080p", "1080", "1440p", "1440"});
        choice(list, target, saved, R.string.sound, "audio", new String[] {on, "true", off, "false"});
        choice(list, target, saved, R.string.stats, "hud", new String[] {on, "true", off, "false"});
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
        line(list, getString(title) + ": " + names[chosen], v -> new AlertDialog.Builder(this)
                .setTitle(title)
                .setSingleChoiceItems(names, chosen, (dialog, which) -> {
                    target.setPref(key, values[which]);
                    dialog.dismiss();
                    saved.run();
                })
                .show());
    }

    private static boolean isHostPage(String url) {
        String path = Uri.parse(url).getPath();
        return path != null && (path.startsWith("/agents") || path.startsWith("/settings"));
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
        more.setBackground(pressable(rounded(Color.TRANSPARENT)));
        more.setContentDescription(getString(R.string.more));

        LinearLayout card = new LinearLayout(this);
        card.setGravity(Gravity.CENTER_VERTICAL);
        card.setPadding(dp(16), dp(12), dp(4), dp(12));
        card.setBackground(pressable(outlined()));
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
        box.setBackground(outlined());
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
        button.setBackground(pressable(outlined()));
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
        return web != null && !isHostPage(address);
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
        View page = fullscreen != null ? fullscreen : web;
        switch (Controls.route(event.getKeyCode(), event.getSource())) {
            case PAGE:
                page.dispatchKeyEvent(event);
                return true;
            case SELECT:
                page.dispatchKeyEvent(new KeyEvent(event.getDownTime(), event.getEventTime(), event.getAction(),
                        KeyEvent.KEYCODE_BUTTON_SELECT, event.getRepeatCount(), event.getMetaState(),
                        event.getDeviceId(), 0, event.getFlags(), event.getSource()));
                return true;
            case MOUSE_BACK:
                // Decided on release: by then a real Back button has also arrived as a mouse button.
                if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) mouseBackButton = false;
                if (event.getAction() == KeyEvent.ACTION_UP) {
                    if (!mouseBackButton && !event.isCanceled()) rightClick();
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
        if (!event.isFromSource(InputDevice.SOURCE_CLASS_JOYSTICK)) return super.dispatchGenericMotionEvent(event);
        // Taken here, so that Android makes no D-pad keys out of the sticks and moves no focus.
        (fullscreen != null ? fullscreen : web).dispatchGenericMotionEvent(event);
        return true;
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (inSession()) watchMouse(event);
        return super.dispatchTouchEvent(event);
    }

    private void watchMouse(MotionEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_MOUSE)) return;
        mouseX = event.getX();
        mouseY = event.getY();
        if ((event.getButtonState() & MotionEvent.BUTTON_BACK) != 0) mouseBackButton = true;
    }

    /** A secondary button click where the pointer last was. In script: Android ignores a made-up one. */
    private void rightClick() {
        int[] at = new int[2];
        web.getLocationInWindow(at);
        float density = getResources().getDisplayMetrics().density;
        web.evaluateJavascript("((x,y)=>{const e=document.elementFromPoint(x,y);if(!e)return;"
                + "for(const [t,b] of [['pointerdown',2],['mousedown',2],['pointerup',0],['mouseup',0],['contextmenu',0]])"
                + "e.dispatchEvent(new (t.startsWith('pointer')?PointerEvent:MouseEvent)(t,{bubbles:true,cancelable:true,"
                + "pointerType:'mouse',button:2,buttons:b,clientX:x,clientY:y}))})("
                + (mouseX - at[0]) / density + "," + (mouseY - at[1]) / density + ")", null);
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
            minimized.remove(origin).destroy();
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
            if (minimized.containsKey(origin)) minimized.remove(origin).destroy();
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
        defaults = defaultsFor(all.get(0));
        getSystemService(InputMethodManager.class).hideSoftInputFromWindow(root.getWindowToken(), 0);
        openWeb(target);
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private GradientDrawable rounded(int color) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(color);
        shape.setCornerRadius(dp(10));
        return shape;
    }

    private GradientDrawable outlined() {
        GradientDrawable shape = rounded(CARD);
        shape.setStroke(dp(1), LINE);
        return shape;
    }

    private Drawable pressable(GradientDrawable shape) {
        return new RippleDrawable(ColorStateList.valueOf(0x33A1A1AA), shape, rounded(Color.WHITE));
    }

    private void openWeb(String target) {
        devices = null;
        root.removeAllViews();
        address = target;
        WebView kept = isHostPage(target) ? null : minimized.remove(Address.origin(target));
        if (kept != null) {
            web = kept;
            defaults = "";
            root.addView(web, new FrameLayout.LayoutParams(-1, -1));
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            tellMinimized(web, false);
            web.requestFocus();
            return;
        }
        web = new WebView(this);
        web.setTag(target);
        WebSettings settings = web.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setMediaPlaybackRequiresUserGesture(false);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        web.addJavascriptInterface(new Bridge(web), "TailRemoteApp");
        web.setWebViewClient(new Pages());
        web.setWebChromeClient(new Chrome());
        web.setDownloadListener((url, agent, disposition, type, size) -> download(url, disposition, type));
        root.addView(web, new FrameLayout.LayoutParams(-1, -1));
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        web.loadUrl(target);
        web.requestFocus();
    }

    private void quiet() {
        speech.mute();
        speech.hush();
    }

    private void closeWeb() {
        leaveFullscreen();
        quiet();
        devices = null;
        root.removeAllViews();
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (web != null) web.destroy();
        web = null;
        address = null;
        mediaRequest = null;
    }

    @Override
    protected void onDestroy() {
        if (asking != null) asking.dismiss();
        closeWeb();
        minimized.values().forEach(WebView::destroy);
        speech.close();
        ai.close();
        super.onDestroy();
    }

    private void leaveFullscreen() {
        if (fullscreen == null) return;
        root.removeView(fullscreen);
        fullscreen = null;
        if (web != null) web.setVisibility(View.VISIBLE);
        if (Build.VERSION.SDK_INT >= 30) getWindow().getInsetsController().show(WindowInsets.Type.systemBars());
        fullscreenDone.onCustomViewHidden();
    }

    private void download(String url, String disposition, String type) {
        // The host's cookie goes with the request, so never send it anywhere else.
        if (!Address.sameOrigin(address, url)) return;
        String name = URLUtil.guessFileName(url, disposition, type);
        DownloadManager.Request request = new DownloadManager.Request(Uri.parse(url))
                .setTitle(name)
                .setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED)
                .setDestinationInExternalPublicDir(Environment.DIRECTORY_DOWNLOADS, name);
        String cookies = CookieManager.getInstance().getCookie(url);
        if (cookies != null) request.addRequestHeader("Cookie", cookies);
        getSystemService(DownloadManager.class).enqueue(request);
        toast(getString(R.string.downloading, name));
    }

    private void toast(String text) {
        Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    }

    @Override
    protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        if (code != PICK_FILES || filesDone == null) return;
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
        filesDone.onReceiveValue(picked);
        filesDone = null;
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] names, int[] results) {
        super.onRequestPermissionsResult(code, names, results);
        if (code == ASK_MEDIA) answerMedia();
        if (code == Speech.ASK_SPEECH) speech.permitted(results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED);
        if (code == AiWatch.ASK_NOTIFY) ai.say();
    }

    private static String androidPermission(String resource) {
        if (resource.equals(PermissionRequest.RESOURCE_AUDIO_CAPTURE)) return Manifest.permission.RECORD_AUDIO;
        if (resource.equals(PermissionRequest.RESOURCE_VIDEO_CAPTURE)) return Manifest.permission.CAMERA;
        return null;
    }

    private void answerMedia() {
        if (mediaRequest == null) return;
        List<String> granted = new ArrayList<>();
        for (String resource : mediaRequest.getResources()) {
            String permission = androidPermission(resource);
            if (permission != null && checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED)
                granted.add(resource);
        }
        if (granted.isEmpty()) mediaRequest.deny();
        else mediaRequest.grant(granted.toArray(new String[0]));
        mediaRequest = null;
    }

    /** A minimized page gets nothing. */
    private final class Bridge {
        private final WebView page;

        Bridge(WebView page) {
            this.page = page;
        }

        /** The close button of the page's bottom bar. */
        @JavascriptInterface
        public void disconnect() {
            runOnUiThread(() -> {
                if (web == page) askToLeave();
            });
        }

        @JavascriptInterface
        public String readText() {
            if (web != page) return "";
            ClipData clip = getSystemService(ClipboardManager.class).getPrimaryClip();
            if (clip == null || clip.getItemCount() == 0) return "";
            CharSequence text = clip.getItemAt(0).coerceToText(MainActivity.this);
            return text == null ? "" : text.toString();
        }

        @JavascriptInterface
        public void writeText(String text) {
            if (web != page) return;
            getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("TailRemote", text));
        }

        /** "image/png,<base64>", or nothing when the clipboard holds no picture. */
        @JavascriptInterface
        public String readPicture() {
            if (web != page) return "";
            ClipData clip = getSystemService(ClipboardManager.class).getPrimaryClip();
            Uri uri = clip == null || clip.getItemCount() == 0 ? null : clip.getItemAt(0).getUri();
            if (uri == null || !"content".equals(uri.getScheme())) return "";
            String type = getContentResolver().getType(uri);
            if (type == null || !type.matches("image/[a-zA-Z0-9.+-]+")) return "";
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                if (in == null) return "";
                ByteArrayOutputStream all = new ByteArrayOutputStream();
                byte[] part = new byte[65536];
                for (int n; (n = in.read(part)) > 0; ) {
                    all.write(part, 0, n);
                    if (all.size() > MAX_PICTURE) {
                        runOnUiThread(() -> toast(getString(R.string.picture_too_big)));
                        return "";
                    }
                }
                return type + "," + Base64.encodeToString(all.toByteArray(), Base64.NO_WRAP);
            } catch (IOException | SecurityException e) {
                return "";
            }
        }

        @JavascriptInterface
        public void listen(int id, String lang) {
            onPage(() -> speech.listen(id, lang));
        }

        @JavascriptInterface
        public void mute() {
            onPage(speech::mute);
        }

        @JavascriptInterface
        public void speak(int id, String text, String lang) {
            onPage(() -> speech.speak(id, text, lang));
        }

        @JavascriptInterface
        public void hush() {
            onPage(speech::hush);
        }

        private void onPage(Runnable act) {
            runOnUiThread(() -> {
                if (web == page) act.run();
            });
        }
    }

    private final class Pages extends WebViewClient {
        @Override
        public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
            Uri url = request.getUrl();
            // Only the host may run in here, because the page can use the clipboard bridge.
            if (Address.sameOrigin((String) view.getTag(), url.toString())) return false;
            String scheme = url.getScheme();
            if (request.isForMainFrame() && request.hasGesture() && ("http".equals(scheme) || "https".equals(scheme))) {
                try {
                    startActivity(new Intent(Intent.ACTION_VIEW, url));
                } catch (ActivityNotFoundException e) {
                    toast(url.toString());
                }
            }
            return true;
        }

        // The clipboard bridge is visible to every frame, so nothing from another origin may load,
        // including form posts and frames, which shouldOverrideUrlLoading does not see.
        @Override
        public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
            if (Address.sameOrigin((String) view.getTag(), request.getUrl().toString())) return null;
            return new WebResourceResponse("text/plain", "utf-8", new ByteArrayInputStream(new byte[0]));
        }

        @Override
        public void onPageStarted(WebView view, String url, Bitmap icon) {
            view.evaluateJavascript(SHIM + defaults, null);
            defaults = "";
        }

        @Override
        public void onPageFinished(WebView view, String url) {
            view.evaluateJavascript(SHIM, null);
            if (view != web) tellMinimized(view, true);
        }

        @Override
        public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {
            if (!request.isForMainFrame() || view != web) return;
            toast(getString(R.string.load_failed, error.getDescription()));
            view.post(MainActivity.this::showAddress);
        }
    }

    private final class Chrome extends WebChromeClient {
        // Replaces the grey play icon WebView shows before the first video frame.
        @Override
        public Bitmap getDefaultVideoPoster() {
            return Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888);
        }

        @Override
        public void onPermissionRequest(PermissionRequest request) {
            if (web == null || !Address.sameOrigin(address, request.getOrigin().toString())) {
                request.deny();
                return;
            }
            if (mediaRequest != null) mediaRequest.deny();
            mediaRequest = request;
            List<String> missing = new ArrayList<>();
            for (String resource : request.getResources()) {
                String permission = androidPermission(resource);
                if (permission != null && checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED)
                    missing.add(permission);
            }
            if (missing.isEmpty()) answerMedia();
            else requestPermissions(missing.toArray(new String[0]), ASK_MEDIA);
        }

        @Override
        public void onPermissionRequestCanceled(PermissionRequest request) {
            if (mediaRequest == request) mediaRequest = null;
        }

        @Override
        public boolean onShowFileChooser(WebView view, ValueCallback<Uri[]> done, FileChooserParams params) {
            if (view != web) return false;
            if (filesDone != null) filesDone.onReceiveValue(null);
            filesDone = done;
            Intent pick = params.createIntent();
            pick.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, params.getMode() == FileChooserParams.MODE_OPEN_MULTIPLE);
            try {
                startActivityForResult(pick, PICK_FILES);
            } catch (ActivityNotFoundException e) {
                filesDone = null;
                return false;
            }
            return true;
        }

        @Override
        public void onShowCustomView(View view, CustomViewCallback done) {
            if (fullscreen != null || web == null) {
                done.onCustomViewHidden();
                return;
            }
            fullscreen = view;
            fullscreenDone = done;
            web.setVisibility(View.INVISIBLE);
            root.addView(view, new FrameLayout.LayoutParams(-1, -1));
            if (Build.VERSION.SDK_INT >= 30) {
                WindowInsetsController bars = getWindow().getInsetsController();
                bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                bars.hide(WindowInsets.Type.systemBars());
            }
        }

        @Override
        public void onHideCustomView() {
            leaveFullscreen();
        }
    }
}
