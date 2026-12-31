package io.github.bangmaple.tailremote;

import android.annotation.SuppressLint;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.TextView;

/** An emulator the agent works with, live in the conversation. A tap opens it to be used. */
@SuppressLint("ViewConstructor")
final class DeviceCard extends LinearLayout implements Transcript.Near {
    private final Pieces pieces;
    private final AgentsHost host;
    private final String id, name;
    private final Transcript.Actions actions;
    private final DeviceStream stream;
    private boolean near, open;

    DeviceCard(Pieces pieces, AgentsHost host, String id, String name, Transcript.Actions actions) {
        super(pieces.activity);
        this.pieces = pieces;
        this.host = host;
        this.id = id;
        this.name = name;
        this.actions = actions;
        setOrientation(VERTICAL);
        setGravity(Gravity.START);
        LinearLayout card = pieces.box(VERTICAL);
        card.setBackground(pieces.shape(pieces.surface, 14));
        card.setClipToOutline(true);
        stream = new DeviceStream(pieces, host, id);
        Shape picture = new Shape(pieces, stream, false);
        card.addView(picture, new LayoutParams(-2, pieces.dp(260)));
        TextView words = pieces.text("\u25CF " + name, 13, pieces.ink);
        words.setPadding(pieces.dp(10), pieces.dp(8), pieces.dp(10), pieces.dp(8));
        android.text.SpannableString marked = new android.text.SpannableString(words.getText());
        marked.setSpan(new android.text.style.ForegroundColorSpan(pieces.red), 0, 1, 0);
        words.setText(marked);
        card.addView(words);
        card.setContentDescription(pieces.words(R.string.agents_emulator, name));
        card.setOnClickListener(v -> open());
        addView(card, new LayoutParams(-2, -2));
    }

    @Override
    public void near(boolean near) {
        this.near = near;
        stream.show(near && !open);
    }

    private void open() {
        open = true;
        near(near);
        new Screen(pieces, new DeviceStream(pieces, host, id), actions.over(), () -> {
            open = false;
            near(near);
        });
    }

    /** The picture in the shape of the emulator's screen, as large as fits. */
    private static final class Shape extends FrameLayout {
        private final DeviceStream stream;
        private final View wheel;
        private final boolean fills;

        Shape(Pieces pieces, DeviceStream stream, boolean fills) {
            super(pieces.activity);
            this.stream = stream;
            this.fills = fills;
            setBackgroundColor(0xFF000000);
            addView(stream.view, new LayoutParams(-1, -1, Gravity.CENTER));
            wheel = pieces.wheel(28);
            addView(wheel, new LayoutParams(pieces.dp(28), pieces.dp(28), Gravity.CENTER));
            stream.sized = () -> {
                wheel.setVisibility(GONE);
                requestLayout();
            };
        }

        @Override
        protected void onMeasure(int width, int height) {
            float shape = stream.height == 0 ? 9f / 19.5f : (float) stream.width / stream.height;
            int most = MeasureSpec.getSize(width), high = MeasureSpec.getSize(height);
            if (most == 0) most = Integer.MAX_VALUE;
            int w = Math.min(most, Math.round(high * shape)), h = Math.round(w / shape);
            LayoutParams place = (LayoutParams) stream.view.getLayoutParams();
            place.width = w;
            place.height = h;
            super.onMeasure(MeasureSpec.makeMeasureSpec(fills ? most : w, MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(fills ? high : h, MeasureSpec.EXACTLY));
        }
    }

    /** The emulator over the whole screen, which takes touches and typing. */
    static final class Screen extends LinearLayout implements Overlay.Page {
        private final DeviceStream stream;
        private final Runnable closed;
        private final Overlay over;
        private final View keys;
        private int finger = -1;

        Screen(Pieces pieces, DeviceStream stream, Overlay over, Runnable closed) {
            super(pieces.activity);
            this.stream = stream;
            this.closed = closed;
            this.over = over;
            setOrientation(VERTICAL);
            setBackgroundColor(0xFF000000);
            setClickable(true);
            FrameLayout middle = new FrameLayout(getContext());
            middle.addView(new Shape(pieces, stream, true), new FrameLayout.LayoutParams(-1, -1));
            keys = new Keys();
            middle.addView(keys, new FrameLayout.LayoutParams(-1, -1));
            TextView trouble = pieces.text("", 13, 0xFFFFFFFF);
            trouble.setPadding(pieces.dp(12), pieces.dp(10), pieces.dp(12), pieces.dp(10));
            trouble.setBackground(pieces.shape(0xE0B91C1C, 10));
            trouble.setVisibility(GONE);
            FrameLayout.LayoutParams top = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
            top.setMargins(pieces.dp(8), pieces.dp(8), pieces.dp(8), 0);
            middle.addView(trouble, top);
            stream.problem = text -> {
                trouble.setText(text);
                trouble.setVisibility(text == null ? GONE : VISIBLE);
            };
            addView(middle, new LayoutParams(-1, 0, 1));
            LinearLayout row = pieces.box(HORIZONTAL);
            row.addView(key(pieces, R.drawable.ic_x, R.string.close, () -> this.over.goBack()));
            row.addView(key(pieces, R.drawable.ic_chevron_left, R.string.back, () -> stream.press("back")));
            row.addView(key(pieces, R.drawable.ic_house, R.string.agents_home, () -> stream.press("home")));
            row.addView(key(pieces, R.drawable.ic_copy, R.string.agents_recent, () -> stream.press("recents")));
            row.addView(key(pieces, R.drawable.ic_keyboard, R.string.keyboard, () -> {
                keys.requestFocus();
                getContext().getSystemService(InputMethodManager.class).toggleSoftInput(InputMethodManager.SHOW_IMPLICIT, 0);
            }));
            addView(row, new LayoutParams(-1, -2));
            this.over.open(this);
        }

        private static View key(Pieces pieces, int icon, int name, Runnable press) {
            ImageButton key = pieces.icon(icon, name, v -> press.run());
            key.setImageTintList(android.content.res.ColorStateList.valueOf(0xFFFFFFFF));
            key.setLayoutParams(new LayoutParams(0, pieces.dp(48), 1));
            return key;
        }

        @Override public void shown(boolean on) { stream.show(on); }

        @Override
        public void closed() {
            getContext().getSystemService(InputMethodManager.class).hideSoftInputFromWindow(getWindowToken(), 0);
            stream.leave();
            closed.run();
        }

        /** Lies over the picture, takes the fingers and the keyboard. */
        private final class Keys extends View {
            Keys() {
                super(Screen.this.getContext());
                setFocusable(true);
                setFocusableInTouchMode(true);
                setDefaultFocusHighlightEnabled(false);
            }

            @SuppressLint("ClickableViewAccessibility")
            @Override
            public boolean onTouchEvent(MotionEvent event) {
                int action = event.getActionMasked(), at = event.getActionIndex();
                if (action == MotionEvent.ACTION_DOWN) {
                    finger = event.getPointerId(0);
                    tell(0, event, 0);
                } else if (action == MotionEvent.ACTION_MOVE && event.findPointerIndex(finger) >= 0) {
                    tell(1, event, event.findPointerIndex(finger));
                } else if (finger >= 0 && (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL
                        || (action == MotionEvent.ACTION_POINTER_UP && event.getPointerId(at) == finger))) {
                    tell(2, event, Math.max(0, event.findPointerIndex(finger)));
                    finger = -1;
                }
                return true;
            }

            private void tell(int kind, MotionEvent event, int at) {
                View picture = stream.view;
                if (picture.getWidth() == 0 || picture.getHeight() == 0) return;
                stream.touch(kind, (event.getX(at) - picture.getLeft()) / picture.getWidth(), (event.getY(at) - picture.getTop()) / picture.getHeight());
            }

            @Override public boolean onCheckIsTextEditor() { return true; }

            @Override
            public InputConnection onCreateInputConnection(EditorInfo info) {
                return new Typing(this, info) {
                    @Override void erase() { stream.press("delete"); }
                    @Override void write(String text) { stream.type(text); }
                    @Override boolean press(KeyEvent event) { return key(event); }
                };
            }

            @Override public boolean onKeyDown(int code, KeyEvent event) { return key(event) || super.onKeyDown(code, event); }

            private boolean key(KeyEvent event) {
                int letter = event.getUnicodeChar();
                if (event.getKeyCode() == KeyEvent.KEYCODE_ENTER) stream.press("enter");
                else if (event.getKeyCode() == KeyEvent.KEYCODE_DEL) stream.press("delete");
                else if (letter > 0) stream.type(String.valueOf((char) letter));
                else return false;
                return true;
            }
        }
    }
}
