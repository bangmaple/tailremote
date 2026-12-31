package io.github.bangmaple.tailremote;

import android.animation.ObjectAnimator;
import android.animation.ValueAnimator;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.format.DateFormat;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.PopupMenu;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/** The messages of a conversation, which stay at the newest one unless the person looks at older ones. */
final class Transcript extends FrameLayout {
    interface Actions {
        void rewind(AgentRules.Row row);
        void subagents();
        void terminal();
        /** Room above everything, for a file or an emulator. */
        Overlay over();
    }

    /** Stays at the end, or where the person looks, whatever changes its height. */
    private final class Scroller extends ScrollView {
        boolean atEnd = true;
        /** How far from the end to stay while older messages come in above; -1 when not. */
        private int fromEnd = -1;

        Scroller() { super(Transcript.this.getContext()); }

        private int most() { return Math.max(0, column.getHeight() + getPaddingTop() + getPaddingBottom() - getHeight()); }

        @Override
        protected void onLayout(boolean changed, int l, int t, int r, int b) {
            super.onLayout(changed, l, t, r, b);
            if (fromEnd >= 0) scrollTo(0, most() - fromEnd);
            else if (atEnd) scrollTo(0, most());
            fromEnd = -1;
            near();
        }

        @Override
        protected void onScrollChanged(int l, int t, int oldL, int oldT) {
            super.onScrollChanged(l, t, oldL, oldT);
            if (isLayoutRequested()) return;
            atEnd = t >= most() - pieces.dp(40);
            down.setVisibility(atEnd ? GONE : VISIBLE);
            near();
        }
    }

    /** A view that works only while it is near the visible part. */
    interface Near { void near(boolean near); }

    private final Pieces pieces;
    private final AgentChat chat;
    private final Actions actions;
    private final Scroller scroll;
    private final LinearLayout column, messages, devices, work;
    private final TextView older;
    private final FrameLayout nothing;
    private final ImageButton down;
    private List<AgentRules.Row> drawn;
    private String workDrawn = "", devicesDrawn = "", nothingDrawn = "";
    private TextView clock;

    Transcript(Pieces pieces, AgentChat chat, Actions actions) {
        super(pieces.activity);
        this.pieces = pieces;
        this.chat = chat;
        this.actions = actions;
        column = pieces.box(LinearLayout.VERTICAL);
        down = pieces.icon(R.drawable.ic_arrow_down, R.string.agents_newest, v -> toEnd());
        scroll = new Scroller();
        scroll.setClipToPadding(false);
        scroll.setPadding(0, pieces.dp(12), 0, pieces.dp(8));
        FrameLayout middle = new FrameLayout(getContext());
        middle.addView(column, new LayoutParams(-1, -2, Gravity.CENTER_HORIZONTAL));
        scroll.addView(middle);
        addView(scroll, new LayoutParams(-1, -1));

        older = pieces.link(pieces.words(R.string.agents_load_older), 13, pieces.busy, () -> {
            scroll.fromEnd = scroll.most() - scroll.getScrollY();
            chat.loadOlder();
        });
        older.setGravity(Gravity.CENTER);
        column.addView(older, new LinearLayout.LayoutParams(-1, -2));
        nothing = new FrameLayout(getContext());
        nothing.setPadding(0, pieces.dp(48), 0, 0);
        column.addView(nothing, new LinearLayout.LayoutParams(-1, -2));
        messages = pieces.box(LinearLayout.VERTICAL);
        devices = pieces.box(LinearLayout.VERTICAL);
        work = pieces.box(LinearLayout.VERTICAL);
        for (View part : new View[] {messages, devices, work}) column.addView(part, new LinearLayout.LayoutParams(-1, -2));

        down.setBackground(pieces.touch(pieces.shape(pieces.raised, 22), 22));
        down.setVisibility(GONE);
        LayoutParams place = new LayoutParams(pieces.dp(44), pieces.dp(44), Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        place.bottomMargin = pieces.dp(8);
        addView(down, place);
        draw();
    }

    @Override
    protected void onSizeChanged(int width, int height, int oldWidth, int oldHeight) {
        super.onSizeChanged(width, height, oldWidth, oldHeight);
        // Long lines are hard to read on a wide screen.
        int side = Math.max(pieces.dp(16), (width - pieces.dp(760)) / 2);
        column.setPadding(side, 0, side, 0);
    }

    void toEnd() {
        scroll.atEnd = true;
        down.setVisibility(GONE);
        scroll.smoothScrollTo(0, scroll.most());
    }

    private void near() {
        for (LinearLayout part : new LinearLayout[] {messages, devices}) {
            for (int i = 0; i < part.getChildCount(); i++) {
                View view = part.getChildAt(i);
                int top = part.getTop() + view.getTop() - scroll.getScrollY();
                boolean near = isShown() && top + view.getHeight() > -scroll.getHeight() && top < 2 * scroll.getHeight();
                tell(view, near);
            }
        }
    }

    private static void tell(View view, boolean near) {
        if (view instanceof Near) ((Near) view).near(near);
        else if (view instanceof LinearLayout) for (int i = 0; i < ((LinearLayout) view).getChildCount(); i++) tell(((LinearLayout) view).getChildAt(i), near);
    }

    /** Stops what runs in here, such as the picture of an emulator. */
    void leave() {
        for (LinearLayout part : new LinearLayout[] {messages, devices}) tell(part, false);
    }

    void draw() {
        older.setVisibility(chat.older ? VISIBLE : GONE);
        older.setEnabled(!chat.loading);
        older.setText(chat.loading ? R.string.agents_loading : R.string.agents_load_older);
        String now = !chat.rows.isEmpty() ? null : chat.state == null ? "" : chat.state;
        if (!java.util.Objects.equals(now, nothingDrawn) || nothing.getChildCount() == 0) {
            nothingDrawn = now;
            nothing.removeAllViews();
            nothing.setVisibility(now == null ? GONE : VISIBLE);
            if (now != null) nothing.addView(now.isEmpty() ? pieces.wheel(28) : pieces.text(now, 15, pieces.faint), new LayoutParams(now.isEmpty() ? pieces.dp(28) : -2, -2, Gravity.CENTER_HORIZONTAL));
        }
        if (chat.rows != drawn) drawMessages();
        drawDevices();
        drawWork();
    }

    /** Only what changed gets a new view, so that opened tools and selected text stay. */
    private void drawMessages() {
        drawn = chat.rows;
        Map<String, View> known = new HashMap<>();
        for (int i = 0; i < messages.getChildCount(); i++) known.put((String) messages.getChildAt(i).getTag(), messages.getChildAt(i));
        List<View> wanted = new ArrayList<>();
        for (AgentRules.Row row : drawn) {
            String tag = row.id + '\0' + row.look();
            View view = known.remove(tag);
            if (view == null) {
                view = view(row);
                view.setTag(tag);
            }
            wanted.add(view);
        }
        for (View gone : known.values()) {
            tell(gone, false);
            messages.removeView(gone);
        }
        for (int i = 0; i < wanted.size(); i++) {
            View view = wanted.get(i);
            if (i < messages.getChildCount() && messages.getChildAt(i) == view) continue;
            if (view.getParent() != null) messages.removeView(view);
            messages.addView(view, i, spaced());
        }
    }

    private LinearLayout.LayoutParams spaced() {
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-1, -2);
        place.bottomMargin = pieces.dp(14);
        return place;
    }

    private LinearLayout right() {
        LinearLayout box = pieces.box(LinearLayout.VERTICAL);
        box.setGravity(Gravity.END);
        box.setPadding(pieces.dp(40), 0, 0, 0);
        return box;
    }

    private View view(AgentRules.Row row) {
        AgentRules.Message message = row.message;
        LinearLayout box;
        switch (message.role) {
            case "user":
                box = right();
                String[] text = new String[1];
                List<String> sent = AgentRules.filesOf(message.text, text);
                if (!text[0].isEmpty()) {
                    TextView bubble = pieces.text(text[0], 16, pieces.ink);
                    bubble.setPadding(pieces.dp(14), pieces.dp(9), pieces.dp(14), pieces.dp(9));
                    bubble.setBackground(pieces.touch(pieces.shape(pieces.raised, 18), 18));
                    bubble.setOnLongClickListener(v -> {
                        own(bubble, row);
                        return true;
                    });
                    box.addView(bubble, new LinearLayout.LayoutParams(-2, -2));
                }
                Previews.add(pieces, box, chat, row, sent, actions);
                return box;
            case "done":
                String time = AgentRules.duration(message.ms);
                return pieces.text("\u273B " + (message.time == 0 ? pieces.words(R.string.agents_worked, time)
                        : pieces.words(R.string.agents_worked_done, time, DateFormat.getTimeFormat(getContext()).format(message.time))), 13, pieces.faint);
            case "output":
                TextView output = pieces.text(message.text, 13, pieces.faint);
                RichText.selectable(output);
                return RichText.barred(pieces, output);
            default:
                box = pieces.box(LinearLayout.VERTICAL);
                if (message.error) {
                    TextView error = pieces.text(message.text, 16, pieces.red);
                    RichText.selectable(error);
                    box.addView(error);
                } else if (!message.text.isEmpty()) {
                    RichText.add(pieces, box, message.text);
                }
                Previews.add(pieces, box, chat, row, null, actions);
                if (!row.tools.isEmpty()) box.addView(new Tools(row));
                return box;
        }
    }

    private void own(View from, AgentRules.Row row) {
        PopupMenu menu = new PopupMenu(getContext(), from, Gravity.END);
        AgentsScreen.item(menu.getMenu(), R.string.agents_copy, () -> getContext().getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("", row.message.text)));
        if (chat.subagent == null && chat.session() != null && chat.session().running()) {
            AgentsScreen.item(menu.getMenu(), R.string.agents_again, () -> again(chat, row));
            AgentsScreen.item(menu.getMenu(), R.string.agents_edit, () -> {
                chat.draft = row.message.text;
                chat.changed.run();
            });
            if (!row.message.command) AgentsScreen.item(menu.getMenu(), R.string.agents_rewind_to, () -> actions.rewind(row));
        }
        menu.show();
    }

    static void again(AgentChat chat, AgentRules.Row row) {
        chat.note = null;
        chat.deliver(row.message.text, () -> {}, e -> chat.note = e.getMessage());
    }

    /** "Used Bash 3 times", which opens to what the tools did. Loaded on tap, because it can be long. */
    private final class Tools extends LinearLayout {
        private final LinearLayout inside = pieces.box(VERTICAL);
        private final ImageView mark = pieces.picture(R.drawable.ic_chevron_right, 14, pieces.faint);
        private boolean open;

        Tools(AgentRules.Row row) {
            super(Transcript.this.getContext());
            setOrientation(VERTICAL);
            LinearLayout head = pieces.box(HORIZONTAL);
            head.setMinimumHeight(pieces.dp(36));
            head.addView(mark);
            TextView words = pieces.text(pieces.words(R.string.agents_used, AgentRules.toolText(row.tools, pieces.words(R.string.agents_times))), 13, pieces.faint);
            words.setPadding(pieces.dp(6), 0, 0, 0);
            head.addView(words, Pieces.rest());
            head.setBackground(pieces.touch(null, 8));
            head.setEnabled(!row.at.isEmpty());
            head.setOnClickListener(v -> {
                open = !open;
                mark.setRotation(open ? 90 : 0);
                inside.removeAllViews();
                if (!open) return;
                scroll.atEnd = false;
                inside.addView(pieces.wheel(24));
                chat.tools(row.at, this::show, e -> {
                    inside.removeAllViews();
                    if (open) inside.addView(pieces.text(e.getMessage(), 13, pieces.red));
                });
            });
            addView(head, new LayoutParams(-1, -2));
            addView(inside, new LayoutParams(-1, -2));
        }

        private void show(List<String[]> found) {
            inside.removeAllViews();
            if (!open) return;
            for (String[] tool : found) {
                LinearLayout card = pieces.box(VERTICAL);
                card.setBackground(pieces.shape(pieces.surface, 12));
                card.setPadding(pieces.dp(10), pieces.dp(10), pieces.dp(10), pieces.dp(10));
                TextView name = pieces.text(tool[0], 12, pieces.faint), text = pieces.text(tool[1] + (tool[2].isEmpty() ? "" : "\n\u2026"), 12, pieces.ink);
                name.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
                text.setTypeface(Typeface.MONOSPACE);
                RichText.selectable(text);
                card.addView(name);
                card.addView(text);
                LayoutParams place = new LayoutParams(-1, -2);
                place.bottomMargin = pieces.dp(8);
                inside.addView(card, place);
            }
        }
    }

    private void drawDevices() {
        StringBuilder now = new StringBuilder();
        for (String[] device : chat.devices) now.append(device[0]).append('\n');
        if (devicesDrawn.contentEquals(now)) return;
        devicesDrawn = now.toString();
        tell(devices, false);
        devices.removeAllViews();
        for (String[] device : chat.devices) devices.addView(new DeviceCard(pieces, chat.list.host, device[0], device[1], actions), spaced());
    }

    /** What the agent does now, what waits for it, and what it asks. */
    private void drawWork() {
        boolean busy = chat.busy(), asks = chat.subagent == null && chat.status().equals("waiting");
        String line = chat.work == null ? "" : chat.work.line;
        boolean failing = line.contains("retrying");
        String problem = failing ? line : chat.retry == null ? null
                : pieces.words(R.string.agents_retry, chat.retry.text, chat.retry.attempt, chat.retry.attempts);
        String says = problem != null ? problem : line.contains("\u2026") ? line.substring(0, line.indexOf('\u2026') + 1) : pieces.words(R.string.agents_working) + "\u2026";
        int running = 0;
        for (AgentChat.Subagent agent : chat.agents) if (!agent.finished) running++;
        String now = busy + says + '\0' + running + '\0' + chat.waiting + '\0' + asks + (asks && chat.work != null ? chat.work.asks() : "") + chat.answering;
        if (!now.equals(workDrawn)) {
            boolean more = chat.waiting.size() > 0 && !workDrawn.contains(chat.waiting.toString());
            workDrawn = now;
            work.removeAllViews();
            clock = null;
            if (busy) work.addView(busy(says, problem == null), spaced());
            if (running > 0) work.addView(pieces.link(pieces.words(running == 1 ? R.string.agents_subagent_runs : R.string.agents_subagents_run_n, running), 13, pieces.faint, actions::subagents), spaced());
            if (!chat.waiting.isEmpty()) work.addView(waiting(busy), spaced());
            if (asks) work.addView(question(), spaced());
            // An own message is worth seeing, wherever the person was.
            if (more) scroll.atEnd = true;
        }
        if (clock != null) clock.setText(chat.since > 0 && !failing ? AgentRules.duration(Math.max(0, System.currentTimeMillis() - chat.since)) : "");
    }

    private View busy(String says, boolean well) {
        LinearLayout row = pieces.box(LinearLayout.HORIZONTAL);
        TextView star = pieces.text("\u273B", 15, pieces.busy);
        star.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        if (ValueAnimator.areAnimatorsEnabled()) {
            ObjectAnimator pulse = ObjectAnimator.ofFloat(star, "alpha", 1, 0.35f);
            pulse.setDuration(800);
            pulse.setRepeatCount(ValueAnimator.INFINITE);
            pulse.setRepeatMode(ValueAnimator.REVERSE);
            star.addOnAttachStateChangeListener(new OnAttachStateChangeListener() {
                @Override public void onViewAttachedToWindow(View v) { pulse.start(); }
                @Override public void onViewDetachedFromWindow(View v) { pulse.cancel(); }
            });
        }
        row.addView(star);
        TextView words = pieces.text(says, 15, well ? pieces.busy : pieces.red);
        words.setPadding(pieces.dp(8), 0, pieces.dp(8), 0);
        row.addView(words, new LinearLayout.LayoutParams(-2, -2, 0));
        clock = pieces.text("", 15, pieces.faint);
        clock.setFontFeatureSettings("tnum");
        row.addView(clock);
        return row;
    }

    private View waiting(boolean busy) {
        LinearLayout box = right();
        GestureDetector taps = new GestureDetector(getContext(), new GestureDetector.SimpleOnGestureListener() {
            @Override public boolean onDown(MotionEvent e) { return true; }
            @Override public boolean onDoubleTap(MotionEvent e) {
                if (chat.busy()) chat.sendNow();
                return true;
            }
        });
        for (String text : chat.waiting) {
            TextView bubble = pieces.text(text, 16, pieces.ink);
            bubble.setPadding(pieces.dp(14), pieces.dp(9), pieces.dp(14), pieces.dp(9));
            GradientDrawable dashed = new GradientDrawable();
            dashed.setCornerRadius(pieces.dp(18));
            dashed.setStroke(Math.max(1, pieces.dp(1)), pieces.faint, pieces.dp(4), pieces.dp(3));
            bubble.setBackground(dashed);
            if (busy) {
                bubble.setOnTouchListener((v, event) -> taps.onTouchEvent(event));
                // A screen reader's double tap is one click.
                bubble.setAccessibilityDelegate(new AccessibilityDelegate() {
                    @Override public boolean performAccessibilityAction(View host, int action, android.os.Bundle args) {
                        if (action != android.view.accessibility.AccessibilityNodeInfo.ACTION_CLICK) return super.performAccessibilityAction(host, action, args);
                        chat.sendNow();
                        return true;
                    }
                    @Override public void onInitializeAccessibilityNodeInfo(View host, android.view.accessibility.AccessibilityNodeInfo info) {
                        super.onInitializeAccessibilityNodeInfo(host, info);
                        info.addAction(android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction.ACTION_CLICK);
                    }
                });
            }
            LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-2, -2);
            place.bottomMargin = pieces.dp(6);
            box.addView(bubble, place);
        }
        if (busy) box.addView(pieces.text(pieces.words(R.string.agents_send_now), 12, pieces.faint));
        return box;
    }

    private View question() {
        LinearLayout box = pieces.box(LinearLayout.VERTICAL);
        if (chat.work == null || chat.work.choices.isEmpty()) {
            box.addView(pieces.link(pieces.words(R.string.agents_question), 16, pieces.busy, actions::terminal));
            return box;
        }
        if (!chat.work.question.isEmpty()) box.addView(pieces.text(chat.work.question, 16, pieces.ink));
        for (String[] choice : chat.work.choices) {
            TextView button = pieces.text(choice[1], 16, pieces.ink);
            button.setMinHeight(pieces.dp(48));
            button.setGravity(Gravity.CENTER_VERTICAL);
            button.setPadding(pieces.dp(14), pieces.dp(8), pieces.dp(14), pieces.dp(8));
            button.setBackground(pieces.touch(pieces.shape(pieces.raised, 16), 16));
            button.setEnabled(!chat.answering);
            button.setAlpha(chat.answering ? 0.5f : 1);
            button.setOnClickListener(v -> chat.answer(choice[0]));
            LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-1, -2);
            place.topMargin = pieces.dp(8);
            box.addView(button, place);
        }
        return box;
    }
}
