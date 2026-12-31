package io.github.bangmaple.tailremote;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.OverScroller;
import android.widget.TextView;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import org.json.JSONException;
import org.json.JSONObject;

/** The agent's own screen, with the keys a phone does not have. */
final class TerminalView extends LinearLayout {
    private static final int BACK = 0xFF09090B, INK = 0xFFE4E4E7;
    private static final Object[][] KEYS = {{"Esc", 0, "\u001B"}, {"Tab", 0, "\t"}, {"Shift Tab", 0, "\u001B[Z"}, {"Ctrl C", 0, "\u0003"},
            {"Up", R.drawable.ic_arrow_up, "\u001B[A"}, {"Down", R.drawable.ic_arrow_down, "\u001B[B"}, {"Left", R.drawable.ic_chevron_left, "\u001B[D"},
            {"Right", R.drawable.ic_chevron_right, "\u001B[C"}, {"Enter", 0, "\r"}};

    private final Pieces pieces;
    private final AgentChat chat;
    private final String path;
    private final Grid grid;
    private final TextView trouble, control;
    private Thread loop;
    /** The next letter goes out with Ctrl. */
    private boolean held;
    private final StringBuilder queue = new StringBuilder();
    private boolean sending;
    /** How many columns and rows fit here, for a terminal of our own. */
    private volatile int fitsColumns, fitsRows;

    TerminalView(Pieces pieces, AgentChat chat) {
        super(pieces.activity);
        this.pieces = pieces;
        this.chat = chat;
        path = "/api/agents/sessions/" + chat.id + "/terminal";
        setOrientation(VERTICAL);
        FrameLayout middle = new FrameLayout(getContext());
        grid = new Grid();
        middle.addView(grid, new FrameLayout.LayoutParams(-1, -1));
        trouble = pieces.text("", 13, 0xFFFFFFFF);
        trouble.setPadding(pieces.dp(12), pieces.dp(10), pieces.dp(12), pieces.dp(10));
        trouble.setBackground(pieces.shape(0xE0B91C1C, 10));
        trouble.setVisibility(GONE);
        FrameLayout.LayoutParams top = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        top.setMargins(pieces.dp(8), pieces.dp(8), pieces.dp(8), 0);
        middle.addView(trouble, top);
        addView(middle, new LayoutParams(-1, 0, 1));

        LinearLayout keys = pieces.box(HORIZONTAL);
        keys.setPadding(pieces.dp(8), pieces.dp(2), pieces.dp(8), pieces.dp(2));
        keys.addView(pieces.icon(R.drawable.ic_keyboard, R.string.keyboard, v -> keyboard(!isKeyboardUp())));
        control = key("Ctrl", () -> hold(!held));
        keys.addView(control);
        for (Object[] key : KEYS) {
            Runnable press = () -> type((String) key[2]);
            if ((int) key[1] == 0) {
                keys.addView(key((String) key[0], press));
            } else {
                android.widget.ImageButton arrow = pieces.icon((int) key[1], R.string.keyboard, v -> press.run());
                arrow.setContentDescription((String) key[0]);
                arrow.setTooltipText(null);
                keys.addView(arrow);
            }
        }
        HorizontalScrollView scroll = new HorizontalScrollView(getContext());
        scroll.setHorizontalScrollBarEnabled(false);
        scroll.addView(keys);
        addView(scroll, new LayoutParams(-1, -2));
        hold(false);
    }

    private TextView key(String name, Runnable tapped) {
        TextView key = pieces.text(name, 14, pieces.ink);
        key.setGravity(Gravity.CENTER);
        key.setMinWidth(pieces.dp(48));
        key.setPadding(pieces.dp(12), 0, pieces.dp(12), 0);
        key.setBackground(pieces.touch(pieces.shape(pieces.raised, 10), 10));
        key.setOnClickListener(v -> tapped.run());
        LayoutParams place = new LayoutParams(-2, pieces.dp(44));
        place.setMargins(pieces.dp(3), 0, pieces.dp(3), 0);
        key.setLayoutParams(place);
        return key;
    }

    private void hold(boolean on) {
        held = on;
        control.setSelected(on);
        control.setTextColor(on ? 0xFFFFFFFF : pieces.ink);
        control.setBackground(pieces.touch(pieces.shape(on ? Pieces.BLUE : pieces.raised, 10), 10));
    }

    private boolean isKeyboardUp() {
        android.view.WindowInsets insets = getRootWindowInsets();
        if (insets == null) return false;
        if (android.os.Build.VERSION.SDK_INT >= 30) return insets.isVisible(android.view.WindowInsets.Type.ime());
        return insets.getSystemWindowInsetBottom() > insets.getStableInsetBottom();
    }

    private void keyboard(boolean on) {
        InputMethodManager keyboard = getContext().getSystemService(InputMethodManager.class);
        grid.requestFocus();
        if (on) keyboard.showSoftInput(grid, 0);
        else keyboard.hideSoftInputFromWindow(getWindowToken(), 0);
    }

    /** A window elsewhere keeps its size; here it is only looked at. */
    private boolean isOwn() { return chat.session() != null && chat.session().terminal; }

    void show(boolean on) {
        if (!on && loop != null) {
            loop.interrupt();
            loop = null;
        } else if (on && loop == null) {
            boolean own = isOwn();
            loop = new Thread(() -> run(own), "terminal");
            loop.start();
        }
    }

    private void run(boolean own) {
        int columns = 0, rows = 0;
        String before = "";
        while (!Thread.interrupted()) {
            String problem = null;
            try {
                int nowColumns = fitsColumns, nowRows = fitsRows;
                if (own && nowColumns > 0 && (nowColumns != columns || nowRows != rows)) {
                    chat.list.host.post(path, new JSONObject().put("cols", nowColumns).put("rows", nowRows), 15000);
                    columns = nowColumns;
                    rows = nowRows;
                }
                JSONObject now = chat.list.host.get(path, Map.of(), 15000);
                String look = now.toString();
                if (!look.equals(before)) {
                    before = look;
                    List<List<TerminalText.Run>> lines = TerminalText.parse(now.optString("screen"));
                    post(() -> grid.show(lines, now, own));
                }
            } catch (IOException | JSONException e) {
                problem = chat.list.host.problem(e).getMessage();
            }
            if (Thread.interrupted()) return;
            String says = problem;
            post(() -> trouble(says));
            try {
                Thread.sleep(problem == null ? 200 : 2000);
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private void trouble(String text) {
        trouble.setText(text);
        trouble.setVisibility(text == null ? GONE : VISIBLE);
    }

    /** One request at a time, so that letters arrive in the order they were typed. */
    private void type(String text) {
        if (held && !text.isEmpty()) {
            char first = Character.toUpperCase(text.charAt(0));
            if (first >= 0x40 && first <= 0x5F) text = (char) (first & 0x1F) + text.substring(1);
        }
        if (held) hold(false);
        queue.append(text);
        if (!sending) send();
    }

    private void send() {
        sending = queue.length() > 0;
        if (!sending) return;
        int end = Math.min(500, queue.length());
        if (Character.isHighSurrogate(queue.charAt(end - 1)) && end < queue.length()) end++;
        String part = queue.substring(0, end);
        queue.delete(0, end);
        chat.list.host.run(() -> {
            chat.type(part);
            return null;
        }, ok -> send(), e -> {
            queue.setLength(0);
            sending = false;
            trouble(e.getMessage());
        });
    }

    /** Draws the cells and takes the keys. */
    private final class Grid extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Typeface plain = Typeface.MONOSPACE, bold = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD);
        private final OverScroller scroller = new OverScroller(getContext());
        private final GestureDetector fingers;
        private List<List<TerminalText.Run>> lines = new ArrayList<>();
        private int columns = 80, rows = 1, cursorX = -1, cursorY = -1;
        private boolean own = true, started;
        private float cellWidth, cellHeight, up;

        Grid() {
            super(TerminalView.this.getContext());
            setBackgroundColor(BACK);
            setFocusable(true);
            setFocusableInTouchMode(true);
            setDefaultFocusHighlightEnabled(false);
            setContentDescription(pieces.words(R.string.agents_terminal));
            size(12);
            fingers = new GestureDetector(getContext(), new GestureDetector.SimpleOnGestureListener() {
                @Override public boolean onDown(MotionEvent e) {
                    scroller.forceFinished(true);
                    return true;
                }
                @Override public boolean onSingleTapUp(MotionEvent e) {
                    performClick();
                    return true;
                }
                @Override public boolean onScroll(MotionEvent from, MotionEvent to, float x, float y) {
                    move(getScrollX() + Math.round(x), getScrollY() + Math.round(y));
                    return true;
                }
                @Override public boolean onFling(MotionEvent from, MotionEvent to, float x, float y) {
                    scroller.fling(getScrollX(), getScrollY(), -Math.round(x), -Math.round(y), 0, mostX(), 0, mostY());
                    postInvalidateOnAnimation();
                    return true;
                }
            });
        }

        @Override
        public boolean performClick() {
            super.performClick();
            keyboard(true);
            return true;
        }

        private void size(float size) {
            paint.setTextSize(size * getResources().getDisplayMetrics().scaledDensity);
            paint.setTypeface(plain);
            Paint.FontMetrics font = paint.getFontMetrics();
            cellWidth = paint.measureText("M");
            cellHeight = (float) Math.ceil(font.descent - font.ascent);
            up = -font.ascent;
        }

        private int mostX() { return Math.max(0, (int) Math.ceil(columns * cellWidth) + pieces.dp(8) - getWidth()); }
        private int mostY() { return Math.max(0, (int) Math.ceil(rows * cellHeight) - getHeight()); }
        private void move(int x, int y) { scrollTo(Math.max(0, Math.min(x, mostX())), Math.max(0, Math.min(y, mostY()))); }

        @Override
        public void computeScroll() {
            if (!scroller.computeScrollOffset()) return;
            move(scroller.getCurrX(), scroller.getCurrY());
            postInvalidateOnAnimation();
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) { return fingers.onTouchEvent(event); }

        @Override
        protected void onSizeChanged(int width, int height, int oldWidth, int oldHeight) {
            boolean low = oldHeight == 0 || getScrollY() >= Math.ceil(rows * cellHeight) - oldHeight - pieces.dp(4);
            size(12);
            fitsColumns = Math.max(20, Math.min(400, (int) ((width - pieces.dp(8)) / cellWidth)));
            fitsRows = Math.max(5, Math.min(200, (int) (height / cellHeight)));
            fit();
            move(getScrollX(), low ? mostY() : getScrollY());
        }

        private void fit() {
            size(12);
            if (!own && getWidth() > 0) size(Math.max(9, Math.min(14, 12 * (getWidth() - pieces.dp(8)) / (columns * cellWidth))));
        }

        void show(List<List<TerminalText.Run>> now, JSONObject from, boolean isOwn) {
            // The input of the agent is at the bottom.
            boolean low = !started || getScrollY() >= mostY() - pieces.dp(4);
            started = true;
            lines = now;
            own = isOwn;
            columns = Math.max(1, from.optInt("cols", 80));
            rows = Math.max(1, Math.max(from.optInt("rows"), now.size()));
            cursorX = from.optInt("x", -1);
            cursorY = from.optInt("y", -1);
            fit();
            move(getScrollX(), low ? mostY() : getScrollY());
            invalidate();
        }

        @Override
        public void onInitializeAccessibilityNodeInfo(android.view.accessibility.AccessibilityNodeInfo info) {
            super.onInitializeAccessibilityNodeInfo(info);
            StringBuilder all = new StringBuilder();
            for (List<TerminalText.Run> line : lines) {
                int from = all.length();
                for (TerminalText.Run run : line) all.append(run.text);
                if (all.substring(from).trim().isEmpty()) all.setLength(from);
                else all.append('\n');
            }
            info.setText(all);
        }

        private int color(int color, int standard) { return color == TerminalText.STANDARD ? standard : 0xFF000000 | color; }

        @Override
        protected void onDraw(Canvas canvas) {
            float left = pieces.dp(4);
            int first = Math.max(0, (int) (getScrollY() / cellHeight)), end = Math.min(lines.size(), (int) ((getScrollY() + getHeight()) / cellHeight) + 1);
            for (int row = first; row < end; row++) {
                float y = row * cellHeight;
                for (TerminalText.Run run : lines.get(row)) {
                    boolean inverse = (run.look & TerminalText.INVERSE) != 0, line = (run.look & TerminalText.UNDERLINE) != 0;
                    int ink = color(run.ink, INK), back = color(run.back, BACK);
                    float x = left + run.column * cellWidth;
                    if (inverse || run.back != TerminalText.STANDARD) {
                        paint.setColor(inverse ? ink : back);
                        canvas.drawRect(x, y, x + run.width * cellWidth, y + cellHeight, paint);
                    }
                    if (run.text.length() == 1 && run.text.charAt(0) == ' ' && !line) continue;
                    paint.setColor(inverse ? back : ink);
                    if ((run.look & TerminalText.DIM) != 0) paint.setAlpha(153);
                    paint.setTypeface((run.look & TerminalText.BOLD) != 0 ? bold : plain);
                    paint.setTextSkewX((run.look & TerminalText.ITALIC) != 0 ? -0.2f : 0);
                    paint.setUnderlineText(line);
                    paint.setStrikeThruText((run.look & TerminalText.STRIKE) != 0);
                    canvas.drawText(run.text, 0, run.text.length(), x, y + up, paint);
                }
            }
            paint.setTextSkewX(0);
            paint.setUnderlineText(false);
            paint.setStrikeThruText(false);
            if (cursorX >= 0 && cursorY >= 0) {
                paint.setColor(INK & 0x00FFFFFF | 0x8C000000);
                canvas.drawRect(left + cursorX * cellWidth, cursorY * cellHeight, left + (cursorX + 1) * cellWidth, (cursorY + 1) * cellHeight, paint);
            }
        }

        // Keys.

        @Override
        public boolean onCheckIsTextEditor() { return true; }

        @Override
        public InputConnection onCreateInputConnection(EditorInfo info) {
            return new Typing(this, info) {
                @Override void erase() { type("\u007F"); }
                @Override void write(String text) { type(text.replace('\n', '\r')); }
                @Override boolean press(KeyEvent event) { return key(event); }
            };
        }

        @Override
        public boolean onKeyDown(int code, KeyEvent event) { return key(event) || super.onKeyDown(code, event); }

        private boolean key(KeyEvent event) {
            String text = special(event);
            if (text == null) {
                int letter = event.getUnicodeChar(event.getMetaState() & ~KeyEvent.META_CTRL_MASK);
                if (letter <= 0) return false;
                if (event.isCtrlPressed()) hold(true);
                text = new String(Character.toChars(letter));
            }
            type(text);
            return true;
        }

        private String special(KeyEvent event) {
            switch (event.getKeyCode()) {
                case KeyEvent.KEYCODE_ESCAPE: return "\u001B";
                case KeyEvent.KEYCODE_TAB: return event.isShiftPressed() ? "\u001B[Z" : "\t";
                case KeyEvent.KEYCODE_ENTER: case KeyEvent.KEYCODE_NUMPAD_ENTER: return "\r";
                case KeyEvent.KEYCODE_DEL: return "\u007F";
                case KeyEvent.KEYCODE_FORWARD_DEL: return "\u001B[3~";
                case KeyEvent.KEYCODE_DPAD_UP: return "\u001B[A";
                case KeyEvent.KEYCODE_DPAD_DOWN: return "\u001B[B";
                case KeyEvent.KEYCODE_DPAD_RIGHT: return "\u001B[C";
                case KeyEvent.KEYCODE_DPAD_LEFT: return "\u001B[D";
                case KeyEvent.KEYCODE_MOVE_HOME: return "\u001B[H";
                case KeyEvent.KEYCODE_MOVE_END: return "\u001B[F";
                case KeyEvent.KEYCODE_PAGE_UP: return "\u001B[5~";
                case KeyEvent.KEYCODE_PAGE_DOWN: return "\u001B[6~";
                default: return null;
            }
        }
    }
}
