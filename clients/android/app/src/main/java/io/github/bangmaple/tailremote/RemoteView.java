package io.github.bangmaple.tailremote;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.VelocityTracker;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;

/** The picture of the computer, with its pointer, touch and typing. */
@SuppressLint("ViewConstructor")
final class RemoteView extends ViewGroup implements SurfaceHolder.Callback {
    private static final float MOST = 8;

    /** Fingers act where they touch; else they push the pointer like on a trackpad. */
    boolean direct;
    /** Keys held for the next key only, from the row above the keyboard. */
    int held;
    Runnable heldChanged = () -> {};
    private final Remote remote;
    private final SurfaceView video;
    private final float density;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), edge = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path arrow = new Path();
    private int videoWidth = 16, videoHeight = 9;
    private float zoom = 1, left, top;
    private float x = 0.5f, y = 0.5f;
    private boolean pointer = true, linux;
    private int number, buttons;

    RemoteView(Context context, Remote remote) {
        super(context);
        this.remote = remote;
        density = getResources().getDisplayMetrics().density;
        setBackgroundColor(0xFF000000);
        setFocusable(true);
        setFocusableInTouchMode(true);
        setDefaultFocusHighlightEnabled(false);
        setWillNotDraw(false);
        video = new SurfaceView(context);
        video.getHolder().addCallback(this);
        addView(video);
        fill.setColor(0xFFFFFFFF);
        edge.setColor(0xFF000000);
        edge.setStyle(Paint.Style.STROKE);
        edge.setStrokeWidth(density);
        float[] points = {0, 17, 4, 13.2f, 6.6f, 19, 9.2f, 17.9f, 6.7f, 12.2f, 12, 12.2f};
        arrow.moveTo(0, 0);
        for (int i = 0; i < points.length; i += 2) arrow.lineTo(points[i] * density, points[i + 1] * density);
        arrow.close();
    }

    void linux(boolean on) {
        linux = on;
    }

    void size(int width, int height) {
        if (width == videoWidth && height == videoHeight) return;
        videoWidth = width;
        videoHeight = height;
        requestLayout();
    }

    /** From the computer. Our own finger is ahead of what it reports. */
    void pointer(float atX, float atY, boolean visible) {
        pointer = visible;
        if (tracker == null && !flinging) {
            x = atX;
            y = atY;
        }
        invalidate();
    }

    void cursor(String shape) {
        pointer = !shape.equals("none");
        invalidate();
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        remote.surface(holder.getSurface());
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        remote.surface(null);
    }

    // Where the picture is.

    private float wide() {
        return Math.min(getWidth(), getHeight() * (float) videoWidth / videoHeight) * zoom;
    }

    private float high() {
        return wide() * videoHeight / videoWidth;
    }

    @Override
    protected void onLayout(boolean changed, int l, int t, int r, int b) {
        float whole = wide() / zoom;
        video.setPivotX(0);
        video.setPivotY(0);
        video.layout(0, 0, Math.round(whole), Math.round(whole * videoHeight / videoWidth));
        place();
    }

    @Override
    protected void onMeasure(int width, int height) {
        super.onMeasure(width, height);
        video.measure(MeasureSpec.makeMeasureSpec(getMeasuredWidth(), MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(getMeasuredHeight(), MeasureSpec.EXACTLY));
    }

    private static float inside(float at, float picture, float view) {
        return picture <= view ? (view - picture) / 2 : Math.max(view - picture, Math.min(0, at));
    }

    private void place() {
        left = inside(left, wide(), getWidth());
        top = inside(top, high(), getHeight());
        video.setTranslationX(left);
        video.setTranslationY(top);
        video.setScaleX(zoom);
        video.setScaleY(zoom);
        invalidate();
    }

    private void zoomTo(float next, float atX, float atY) {
        next = Math.max(1, Math.min(MOST, next));
        left = atX - (atX - left) * next / zoom;
        top = atY - (atY - top) * next / zoom;
        zoom = next;
        place();
    }

    void wholePicture() {
        zoomTo(1, 0, 0);
    }

    /** Keeps the pointer in sight when the picture is larger than the view. */
    private void follow() {
        float margin = Math.min(32 * density, 0.12f * getWidth()), atX = left + x * wide(), atY = top + y * high();
        left += Math.max(0, margin - atX) - Math.max(0, atX - getWidth() + margin);
        top += Math.max(0, margin - atY) - Math.max(0, atY - getHeight() + margin);
        place();
    }

    @Override
    protected void dispatchDraw(Canvas canvas) {
        super.dispatchDraw(canvas);
        if (!pointer) return;
        canvas.save();
        canvas.translate(left + x * wide(), top + y * high());
        canvas.drawPath(arrow, fill);
        canvas.drawPath(arrow, edge);
        canvas.restore();
    }

    // What is sent.

    private final Runnable settle = this::settle;

    private void settle() {
        remote.send(Core.INPUT, Wire.move(held, x, y, ++number));
    }

    private void moveTo(float nextX, float nextY) {
        x = Math.max(0, Math.min(1, nextX));
        y = Math.max(0, Math.min(1, nextY));
        // Moves may get lost on the fast channel, so the last one is sent again on the safe one.
        remote.send(buttons == 0 ? Core.MOUSE : Core.INPUT, Wire.move(held, x, y, ++number));
        removeCallbacks(settle);
        if (buttons == 0) postDelayed(settle, 60);
        invalidate();
    }

    private void moveToView(float atX, float atY) {
        moveTo((atX - left) / wide(), (atY - top) / high());
    }

    private void press(int button, boolean down) {
        int bit = 1 << button;
        if (((buttons & bit) != 0) == down) return;
        buttons ^= bit;
        removeCallbacks(settle);
        remote.send(Core.INPUT, Wire.button(down, held, button, x, y, ++number));
        if (down) forgetText();
    }

    private void click(int button) {
        press(button, true);
        press(button, false);
    }

    private void wheel(float dx, float dy) {
        remote.send(Core.INPUT, Wire.wheel(held, x, y, dx, dy));
    }

    /** One key, with the held ones around it. */
    void stroke(String code) {
        int mods = held;
        hold(mods, true);
        if (linux) {
            remote.send(Core.INPUT, Wire.stroke(mods, code));
        } else {
            remote.send(Core.INPUT, Wire.key(true, mods, false, code));
            remote.send(Core.INPUT, Wire.key(false, mods, false, code));
        }
        hold(mods, false);
        if (mods == 0) return;
        held = 0;
        heldChanged.run();
    }

    private void hold(int mods, boolean down) {
        String[] names = {"ShiftLeft", "ControlLeft", "AltLeft", "MetaLeft"};
        for (int i = 0; i < names.length; i++) {
            if ((mods & 1 << i) != 0) remote.send(Core.INPUT, Wire.key(down, down ? mods : 0, false, names[i]));
        }
    }

    void type(String text) {
        StringBuilder rest = new StringBuilder();
        for (int i = 0; i < text.length(); i++) {
            char typed = text.charAt(i);
            String code = Wire.code(held == 0 ? typed : Character.toLowerCase(typed));
            if (code == null) {
                rest.append(typed);
                continue;
            }
            flush(rest);
            stroke(code);
        }
        flush(rest);
    }

    private void flush(StringBuilder text) {
        if (text.length() == 0) return;
        remote.send(Core.INPUT, Wire.text(text.toString()));
        text.setLength(0);
    }

    // Touch.

    private VelocityTracker tracker;
    private float lastX, lastY, startX, startY, spread, speed, middleX, middleY;
    private long lastTime;
    private int most;
    private boolean moved, dragging, pinching, scrolling, flinging, caught;
    private final Runnable hold = () -> {
        dragging = true;
        performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
        press(Wire.LEFT, true);
    };

    @SuppressLint("ClickableViewAccessibility")
    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) {
            moveToView(event.getX(), event.getY());
            return true;
        }
        int fingers = event.getPointerCount();
        if (tracker != null) tracker.addMovement(event);
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                requestFocus();
                caught = flinging;
                flinging = false;
                tracker = VelocityTracker.obtain();
                tracker.addMovement(event);
                most = 1;
                moved = dragging = pinching = scrolling = false;
                speed = 0;
                lastX = startX = event.getX();
                lastY = startY = event.getY();
                lastTime = event.getEventTime();
                if (direct) moveToView(startX, startY);
                postDelayed(hold, direct ? 380 : 480);
                break;
            case MotionEvent.ACTION_POINTER_DOWN:
                removeCallbacks(hold);
                most = Math.max(most, fingers);
                startPair(event);
                break;
            case MotionEvent.ACTION_MOVE:
                if (most == 1) one(event);
                else if (fingers >= 2) more(event);
                break;
            case MotionEvent.ACTION_POINTER_UP:
                break;
            case MotionEvent.ACTION_UP:
                removeCallbacks(hold);
                if (dragging) press(Wire.LEFT, false);
                else if (!moved && !caught && most <= 2) click(most == 2 ? Wire.RIGHT : Wire.LEFT);
                else if (moved && !pinching && (scrolling || direct && most == 1)) fling();
                done();
                break;
            case MotionEvent.ACTION_CANCEL:
                removeCallbacks(hold);
                if (dragging) press(Wire.LEFT, false);
                done();
                break;
            default:
        }
        return true;
    }

    private void done() {
        dragging = false;
        if (tracker != null) tracker.recycle();
        tracker = null;
    }

    private void one(MotionEvent event) {
        float atX = event.getX(), atY = event.getY(), dx = atX - lastX, dy = atY - lastY;
        if (!moved && Math.hypot(atX - startX, atY - startY) < 3 * density) return;
        if (!moved) removeCallbacks(hold);
        moved = true;
        long time = event.getEventTime();
        if (!direct) {
            float now = (float) Math.hypot(dx, dy) / density / Math.max(1, time - lastTime);
            speed = time - lastTime > 80 ? now : 0.55f * speed + 0.45f * now;
            float t = Math.max(0, Math.min(1, (speed - 0.35f) / 1.15f)), gain = 1 + 0.6f * t * t * (3 - 2 * t);
            moveTo(x + dx * gain / wide(), y + dy * gain / high());
            follow();
        } else if (dragging) {
            moveToView(atX, atY);
        } else {
            left += dx;
            top += dy;
            place();
        }
        lastX = atX;
        lastY = atY;
        lastTime = time;
    }

    private void startPair(MotionEvent event) {
        middleX = startX = (event.getX(0) + event.getX(1)) / 2;
        middleY = startY = (event.getY(0) + event.getY(1)) / 2;
        spread = distance(event);
    }

    private static float distance(MotionEvent event) {
        return (float) Math.hypot(event.getX(0) - event.getX(1), event.getY(0) - event.getY(1));
    }

    private void more(MotionEvent event) {
        if (dragging) return;
        float atX = (event.getX(0) + event.getX(1)) / 2, atY = (event.getY(0) + event.getY(1)) / 2, now = distance(event);
        if (!moved) {
            float travel = (float) Math.hypot(atX - startX, atY - startY), wider = Math.abs(now - spread);
            if (Math.max(travel, wider) < 12 * density) return;
            moved = true;
            pinching = most == 2 && wider >= 0.7f * travel && wider >= 10 * density;
            scrolling = most == 2 && !pinching;
            spread = now;
        } else if (pinching) {
            left += atX - middleX;
            top += atY - middleY;
            zoomTo(zoom * now / Math.max(1, spread), atX, atY);
            spread = now;
        } else if (scrolling) {
            wheel((middleX - atX) / density, (middleY - atY) / density);
        } else {
            left += atX - middleX;
            top += atY - middleY;
            place();
        }
        middleX = atX;
        middleY = atY;
    }

    private void fling() {
        tracker.computeCurrentVelocity(1000, 2800 * density);
        float[] pace = {tracker.getXVelocity(), tracker.getYVelocity()};
        if (Math.hypot(pace[0], pace[1]) < 140 * density) return;
        boolean wheels = scrolling;
        flinging = true;
        long[] before = {System.nanoTime()};
        postOnAnimation(new Runnable() {
            @Override
            public void run() {
                if (!flinging) return;
                long now = System.nanoTime();
                float seconds = Math.min(0.05f, (now - before[0]) / 1e9f), slower = (float) Math.exp(-(wheels ? 5.5f : 7.5f) * seconds);
                before[0] = now;
                float dx = pace[0] * seconds, dy = pace[1] * seconds;
                if (wheels) {
                    wheel(-dx / density, -dy / density);
                } else {
                    left += dx;
                    top += dy;
                    place();
                }
                pace[0] *= slower;
                pace[1] *= slower;
                flinging = Math.hypot(pace[0], pace[1]) > 18 * density;
                if (flinging) postOnAnimation(this);
            }
        });
    }

    // A real mouse.

    @Override
    public boolean onHoverEvent(MotionEvent event) {
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) moveToView(event.getX(), event.getY());
        return true;
    }

    @Override
    public boolean onGenericMotionEvent(MotionEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_MOUSE)) return super.onGenericMotionEvent(event);
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_SCROLL:
                wheel(event.getAxisValue(MotionEvent.AXIS_HSCROLL) * 100, -event.getAxisValue(MotionEvent.AXIS_VSCROLL) * 100);
                return true;
            case MotionEvent.ACTION_BUTTON_PRESS:
            case MotionEvent.ACTION_BUTTON_RELEASE:
                int button = event.getActionButton();
                moveToView(event.getX(), event.getY());
                press(button == MotionEvent.BUTTON_SECONDARY || button == MotionEvent.BUTTON_BACK ? Wire.RIGHT
                        : button == MotionEvent.BUTTON_TERTIARY ? Wire.MIDDLE : Wire.LEFT, event.getActionMasked() == MotionEvent.ACTION_BUTTON_PRESS);
                return true;
            default:
                return super.onGenericMotionEvent(event);
        }
    }

    // Keys.

    @Override
    public boolean onKeyDown(int key, KeyEvent event) {
        return key(event, true) || super.onKeyDown(key, event);
    }

    @Override
    public boolean onKeyUp(int key, KeyEvent event) {
        return key(event, false) || super.onKeyUp(key, event);
    }

    private boolean key(KeyEvent event, boolean down) {
        String code = Wire.code(event.getKeyCode());
        if (code != null) {
            remote.send(Core.INPUT, Wire.key(down, Wire.mods(event.getMetaState()), event.getRepeatCount() > 0, code));
            return true;
        }
        int typed = event.getUnicodeChar();
        if (typed == 0 || (typed & android.view.KeyCharacterMap.COMBINING_ACCENT) != 0) return false;
        if (down) remote.send(Core.INPUT, Wire.text(new String(Character.toChars(typed))));
        return true;
    }

    void rightClick() {
        click(Wire.RIGHT);
    }

    /** Before the session goes out of sight, so that nothing stays pressed over there. */
    void letGo() {
        removeCallbacks(hold);
        flinging = false;
        for (int button = 0; button < 3; button++) press(button, false);
        hold(Wire.SHIFT | Wire.CONTROL | Wire.ALT | Wire.META, false);
    }

    void keyboard(boolean show) {
        InputMethodManager keyboard = getContext().getSystemService(InputMethodManager.class);
        requestFocus();
        if (show) keyboard.showSoftInput(this, 0);
        else keyboard.hideSoftInputFromWindow(getWindowToken(), 0);
    }

    // Typing on the screen keyboard.

    private Typing typing;

    @Override
    public boolean onCheckIsTextEditor() {
        return true;
    }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo info) {
        typing = new Typing(this, info) {
            @Override void erase() { stroke("Backspace"); }
            @Override void eraseNext() { stroke("Delete"); }
            @Override void write(String text) { type(text); }
            @Override boolean press(KeyEvent event) {
                String code = Wire.code(event.getKeyCode());
                if (code == null) return false;
                stroke(code);
                forgetText();
                return true;
            }
        };
        return typing;
    }

    /** After a click or a special key the cursor over there is somewhere else. */
    void forgetText() {
        if (typing == null || typing.isEmpty()) return;
        getContext().getSystemService(InputMethodManager.class).restartInput(this);
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (!focused) letGo();
    }

    @Override
    protected void onVisibilityChanged(View changed, int visibility) {
        super.onVisibilityChanged(changed, visibility);
        if (visibility != VISIBLE && isAttachedToWindow()) letGo();
    }
}
