package io.github.bangmaple.tailremote;

import android.app.Activity;
import android.content.SharedPreferences;
import android.graphics.Typeface;
import android.net.Uri;
import android.text.Editable;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.text.format.DateUtils;
import android.view.Gravity;
import android.view.Menu;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.PopupMenu;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.Calendar;
import java.util.List;

/** The agents of one computer: its conversations, and the open one. Wide screens show both. */
final class AgentsScreen extends FrameLayout {
    interface Actions {
        void close();
        /** "image/*" or anything, or null for a new photo. The files come back through `picked`. */
        void pick(String type);
    }

    private static final int[] GROUPS = {R.string.agents_running, R.string.agents_today, R.string.agents_yesterday, R.string.agents_week, R.string.agents_older};
    final Pieces pieces;
    final AgentsList list;
    final Actions actions;
    private final LinearLayout panes, side;
    private final FrameLayout main;
    private final TextView trouble, empty;
    private final LinearLayout off;
    private final View wheel, add;
    private final Rows rows = new Rows();
    private ChatView chat;
    private Pieces.Sheet sheet;
    private final Overlay over;
    final Speech speech;
    private boolean wide, shown;

    AgentsScreen(Activity activity, AgentsList list, boolean light, Speech speech, Actions actions) {
        super(activity);
        this.list = list;
        this.actions = actions;
        this.speech = speech;
        pieces = new Pieces(activity, light);
        setBackgroundColor(pieces.page);
        panes = pieces.box(LinearLayout.HORIZONTAL);
        panes.setGravity(Gravity.TOP);
        addView(panes, new LayoutParams(-1, -1));
        side = pieces.box(LinearLayout.VERTICAL);
        main = new FrameLayout(activity);

        LinearLayout head = pieces.box(LinearLayout.HORIZONTAL);
        head.addView(pieces.icon(R.drawable.ic_chevron_down, R.string.close, v -> actions.close()));
        TextView name = pieces.oneLine(pieces.text(list.computer.name, 17, pieces.ink), TextUtils.TruncateAt.END);
        name.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        name.setGravity(Gravity.CENTER);
        name.setAccessibilityHeading(true);
        head.addView(name, Pieces.rest());
        head.addView(pieces.icon(R.drawable.ic_list_filter, R.string.agents_show, this::chooseFilter));
        side.addView(head);

        EditText search = pieces.field(R.string.agents_search, list.search);
        search.setBackground(pieces.shape(pieces.surface, 14));
        search.setCompoundDrawablePadding(pieces.dp(8));
        search.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
            @Override public void afterTextChanged(Editable text) {
                list.search = text.toString();
                draw();
            }
        });
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-1, pieces.dp(44));
        place.setMargins(pieces.dp(16), pieces.dp(4), pieces.dp(16), pieces.dp(4));
        side.addView(search, place);
        trouble = pieces.text("", 13, pieces.red);
        trouble.setPadding(pieces.dp(20), pieces.dp(4), pieces.dp(20), pieces.dp(4));
        side.addView(trouble);

        FrameLayout body = new FrameLayout(activity);
        ListView view = new ListView(activity);
        view.setAdapter(rows);
        view.setDivider(null);
        view.setSelector(new android.graphics.drawable.ColorDrawable(0));
        view.setClipToPadding(false);
        view.setPadding(0, 0, 0, pieces.dp(88));
        view.setOnItemClickListener((parent, row, at, id) -> open(((AgentRules.Session) rows.getItem(at)).id));
        view.setOnItemLongClickListener((parent, row, at, id) -> {
            PopupMenu menu = new PopupMenu(activity, row, Gravity.END);
            changes(menu.getMenu(), ((AgentRules.Session) rows.getItem(at)).id);
            menu.show();
            return true;
        });
        body.addView(view, new LayoutParams(-1, -1));
        empty = pieces.text("", 15, pieces.faint);
        body.addView(empty, new LayoutParams(-2, -2, Gravity.CENTER));
        wheel = pieces.wheel(32);
        body.addView(wheel, new LayoutParams(pieces.dp(32), pieces.dp(32), Gravity.CENTER));
        off = pieces.box(LinearLayout.VERTICAL);
        off.setGravity(Gravity.CENTER);
        off.setPadding(pieces.dp(32), 0, pieces.dp(32), 0);
        for (int text : new int[] {R.string.agents_off, R.string.agents_off_note}) {
            TextView words = pieces.text(pieces.words(text), text == R.string.agents_off ? 16 : 13, text == R.string.agents_off ? pieces.ink : pieces.faint);
            words.setGravity(Gravity.CENTER);
            words.setPadding(0, 0, 0, pieces.dp(12));
            off.addView(words);
        }
        off.addView(pieces.button(R.string.agents_turn_on, true, () -> list.turnOn(pieces::failed)));
        body.addView(off, new LayoutParams(-1, -1));
        add = pieces.icon(R.drawable.ic_square_pen, R.string.agents_new, v -> create());
        add.setBackground(pieces.touch(pieces.shape(pieces.raised, 28), 28));
        LayoutParams corner = new LayoutParams(pieces.dp(56), pieces.dp(56), Gravity.BOTTOM | Gravity.END);
        corner.setMargins(0, 0, pieces.dp(20), pieces.dp(20));
        body.addView(add, corner);
        side.addView(body, new LinearLayout.LayoutParams(-1, 0, 1));
        over = new Overlay(activity);
        addView(over, new LayoutParams(-1, -1));
        arrange();
        draw();
    }

    boolean wide() { return wide; }

    /** One sheet at a time. */
    Pieces.Sheet openSheet() {
        if (sheet != null) sheet.close();
        sheet = pieces.new Sheet(this);
        return sheet;
    }

    /** Also above an open sheet. */
    Overlay over() {
        over.bringToFront();
        return over;
    }

    // Life.

    /** On the screen and in front: follows the list and the open conversation. */
    void show(boolean on) {
        if (shown == on) return;
        shown = on;
        list.changed = on ? this::draw : () -> {};
        list.follow(on);
        if (chat != null) chat.show(on);
        over.show(on);
        if (on) draw();
    }

    /** False when there is nothing to go back from. */
    boolean back() {
        if (over.goBack()) return true;
        if (sheet != null && sheet.open()) {
            sheet.goBack();
            return true;
        }
        if (wide || list.selection == null) return false;
        open(null);
        return true;
    }

    void picked(List<Uri> files) { if (chat != null) chat.attach(files); }

    @Override
    protected void onSizeChanged(int width, int height, int oldWidth, int oldHeight) {
        super.onSizeChanged(width, height, oldWidth, oldHeight);
        boolean now = width >= pieces.dp(720);
        if (now != wide) post(() -> {
            wide = now;
            arrange();
            draw();
        });
    }

    private void open(String id) {
        list.selection = id;
        if (sheet != null) sheet.close();
        android.view.inputmethod.InputMethodManager keyboard = getContext().getSystemService(android.view.inputmethod.InputMethodManager.class);
        keyboard.hideSoftInputFromWindow(getWindowToken(), 0);
        draw();
    }

    private void arrange() {
        panes.removeAllViews();
        boolean chatOnly = !wide && list.selection != null;
        if (!chatOnly) panes.addView(side, wide ? new LinearLayout.LayoutParams(pieces.dp(320), -1) : new LinearLayout.LayoutParams(-1, -1));
        if (wide) {
            View line = new View(getContext());
            line.setBackgroundColor(pieces.line);
            panes.addView(line, new LinearLayout.LayoutParams(Math.max(1, pieces.dp(0.5f)), -1));
        }
        if (wide || chatOnly) panes.addView(main, new LinearLayout.LayoutParams(0, -1, 1));
    }

    private void draw() {
        String id = list.selection;
        if (chat != null && !chat.id().equals(id)) {
            chat.show(false);
            chat = null;
            main.removeAllViews();
        }
        if (id != null && chat == null) {
            chat = new ChatView(this, list.chat(id));
            main.removeAllViews();
            main.addView(chat);
            if (shown) chat.show(true);
        } else if (chat != null) {
            chat.draw();
        } else if (main.getChildCount() == 0) {
            main.addView(pieces.text(pieces.words(R.string.agents_choose), 15, pieces.faint), new LayoutParams(-2, -2, Gravity.CENTER));
        }
        if ((side.getParent() == null) != (!wide && id != null)) arrange();

        trouble.setText(list.problem);
        trouble.setVisibility(list.problem == null || list.off ? GONE : VISIBLE);
        off.setVisibility(list.off ? VISIBLE : GONE);
        wheel.setVisibility(list.loaded ? GONE : VISIBLE);
        add.setVisibility(list.installed.isEmpty() ? GONE : VISIBLE);
        rows.fill();
        boolean nothing = list.loaded && !list.off && list.problem == null && rows.getCount() == 0;
        empty.setText(list.search.isEmpty() && list.filter.isEmpty() ? R.string.agents_none : R.string.agents_not_found);
        empty.setVisibility(nothing ? VISIBLE : GONE);
    }

    // The list.

    private final class Rows extends BaseAdapter {
        private List<Object> items = new ArrayList<>();

        void fill() {
            List<Object> all = new ArrayList<>();
            List<List<AgentRules.Session>> groups = AgentRules.groups(list.sessions, list.filter, list.search, Calendar.getInstance());
            for (int i = 0; i < groups.size(); i++) {
                if (groups.get(i).isEmpty()) continue;
                all.add(pieces.words(GROUPS[i]));
                all.addAll(groups.get(i));
            }
            items = all;
            notifyDataSetChanged();
        }

        @Override public int getCount() { return items.size(); }
        @Override public Object getItem(int at) { return items.get(at); }
        @Override public long getItemId(int at) { return at; }
        @Override public int getViewTypeCount() { return 2; }
        @Override public int getItemViewType(int at) { return items.get(at) instanceof String ? 0 : 1; }
        @Override public boolean areAllItemsEnabled() { return false; }
        @Override public boolean isEnabled(int at) { return getItemViewType(at) == 1; }

        @Override
        public View getView(int at, View old, ViewGroup parent) {
            if (items.get(at) instanceof String) {
                TextView head = old != null ? (TextView) old : pieces.text("", 13, pieces.faint);
                head.setText((String) items.get(at));
                head.setPadding(pieces.dp(20), pieces.dp(at == 0 ? 8 : 20), pieces.dp(20), pieces.dp(4));
                head.setAccessibilityHeading(true);
                return head;
            }
            LinearLayout row = old != null ? (LinearLayout) old : row();
            AgentRules.Session session = (AgentRules.Session) items.get(at);
            LinearLayout top = (LinearLayout) row.getChildAt(0);
            ((TextView) top.getChildAt(0)).setText(session.name());
            TextView state = (TextView) top.getChildAt(1);
            state.setText(state(session));
            state.setTextColor(pieces.status(session.status));
            List<String> note = new ArrayList<>();
            if (!session.agent.equals("claude")) note.add(AgentRules.NAMES.get(session.agent));
            note.add(session.folder());
            if (!session.model.isEmpty()) note.add(session.model);
            ((TextView) row.getChildAt(1)).setText(String.join(", ", note));
            row.setBackground(pieces.touch(wide && session.id.equals(list.selection) ? pieces.shape(pieces.raised, 12) : null, 12));
            return row;
        }

        private LinearLayout row() {
            LinearLayout row = pieces.box(LinearLayout.VERTICAL), top = pieces.box(LinearLayout.HORIZONTAL);
            row.setPadding(pieces.dp(20), pieces.dp(9), pieces.dp(20), pieces.dp(9));
            top.addView(pieces.oneLine(pieces.text("", 16, pieces.ink), TextUtils.TruncateAt.END), Pieces.rest());
            TextView state = pieces.text("", 13, pieces.faint);
            state.setPadding(pieces.dp(8), 0, 0, 0);
            top.addView(state);
            row.addView(top);
            row.addView(pieces.oneLine(pieces.text("", 13, pieces.faint), TextUtils.TruncateAt.MIDDLE));
            return row;
        }
    }

    String state(AgentRules.Session session) {
        switch (session.status) {
            case "busy": return pieces.words(R.string.agents_working);
            case "waiting": return pieces.words(R.string.agents_asking);
            case "closed":
                long now = System.currentTimeMillis(), then = Math.min(now, (long) (session.updated * 1000));
                if (now - then < 60_000) return pieces.words(R.string.agents_now);
                return DateUtils.getRelativeTimeSpanString(then, now, DateUtils.MINUTE_IN_MILLIS, DateUtils.FORMAT_ABBREV_RELATIVE).toString();
            default: return pieces.words(R.string.agents_idle);
        }
    }

    private void chooseFilter(View from) {
        PopupMenu menu = new PopupMenu(getContext(), from, Gravity.END);
        String[] values = {"", "live", "closed"};
        int[] names = {R.string.agents_all, R.string.agents_running, R.string.agents_closed};
        for (int i = 0; i < 3; i++) {
            String value = values[i];
            menu.getMenu().add(1, i, i, names[i]).setCheckable(true).setChecked(value.equals(list.filter)).setOnMenuItemClickListener(item -> {
                list.filter = value;
                draw();
                return true;
            });
        }
        menu.getMenu().setGroupCheckable(1, true, true);
        menu.show();
    }

    /** What can be done with a conversation, for its row and for its own menu. */
    void changes(Menu menu, String id) {
        AgentRules.Session session = list.session(id);
        if (session == null) return;
        if (session.agent.equals("claude")) item(menu, R.string.agents_rename, () -> pieces.ask(pieces.words(R.string.agents_rename), R.string.agents_name, session.title,
                title -> { if (!title.isEmpty()) list.change(session, "rename", title, pieces::failed); }));
        if (session.running() && session.terminal) {
            item(menu, R.string.agents_show_there, () -> list.change(session, "show", null, pieces::failed));
            item(menu, R.string.agents_stop, () -> pieces.ask(R.string.agents_stop_ask, R.string.agents_stop_note, R.string.agents_stop, () -> list.change(session, "stop", null, pieces::failed)));
        }
        if (!session.running()) item(menu, R.string.agents_delete, () -> pieces.ask(R.string.agents_delete_ask, R.string.agents_delete_note, R.string.agents_delete,
                () -> list.change(session, "delete", null, pieces::failed)));
    }

    static void item(Menu menu, int name, Runnable tapped) {
        menu.add(name).setOnMenuItemClickListener(item -> {
            tapped.run();
            return true;
        });
    }

    // A new conversation.

    private void create() {
        SharedPreferences kept = getContext().getSharedPreferences("agents", Activity.MODE_PRIVATE);
        List<String> folders = list.folders();
        String agent = kept.getString("agent", "claude"), profile = kept.getString("profile", "");
        if (!list.installed.contains(agent)) agent = list.installed.get(0);
        String known = "";
        for (String[] one : list.profiles) if (known.isEmpty() || one[1].equals(profile)) known = one[1];
        openSheet();
        drawNew(agent, known, folders.isEmpty() ? "" : folders.get(0), folders);
    }

    private void drawNew(String agent, String profile, String folder, List<String> folders) {
        LinearLayout page = sheet.page(pieces.words(R.string.agents_new), null);
        EditText field = pieces.field(R.string.agents_folder, folder);
        if (list.installed.size() > 1) {
            LinearLayout group = pieces.group(page);
            for (String one : list.installed) pieces.option(group, AgentRules.NAMES.get(one), null, one.equals(agent), () -> drawNew(one, profile, field.getText().toString(), folders));
        }
        if (agent.equals("claude") && list.profiles.size() > 1) {
            pieces.note(page, pieces.words(R.string.agents_profile), pieces.faint);
            LinearLayout group = pieces.group(page);
            for (String[] one : list.profiles) pieces.option(group, one[0], null, one[1].equals(profile), () -> drawNew(agent, one[1], field.getText().toString(), folders));
        }
        pieces.note(page, pieces.words(R.string.agents_folder), pieces.faint);
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-1, -2);
        place.bottomMargin = pieces.dp(12);
        page.addView(field, place);
        LinearLayout group = pieces.group(page);
        for (String one : folders.subList(0, Math.min(8, folders.size()))) pieces.row(group, 0, one, null, null, () -> field.setText(one));
        TextView start = pieces.button(R.string.agents_start, true, () -> {});
        start.setOnClickListener(v -> {
            String wanted = field.getText().toString().trim();
            if (wanted.isEmpty()) return;
            start.setEnabled(false);
            getContext().getSharedPreferences("agents", Activity.MODE_PRIVATE).edit().putString("agent", agent).putString("profile", profile).apply();
            list.start(agent, agent.equals("claude") ? profile : "", wanted, () -> sheet.close(), e -> {
                start.setEnabled(true);
                pieces.failed(e);
            });
        });
        page.addView(start);
    }
}
