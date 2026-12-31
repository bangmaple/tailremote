package io.github.bangmaple.tailremote;

import android.content.Context;
import android.view.View;
import android.view.accessibility.AccessibilityEvent;
import android.widget.FrameLayout;

/** Room over a whole screen for one page at a time, such as a picture or an emulator. */
final class Overlay extends FrameLayout {
    interface Page {
        /** On the screen and in front, or not. */
        default void shown(boolean on) {}
        default void closed() {}
    }

    private boolean on;

    Overlay(Context context) {
        super(context);
        setVisibility(GONE);
    }

    <V extends View & Page> void open(V page) {
        goBack();
        addView(page, new LayoutParams(-1, -1));
        setVisibility(VISIBLE);
        page.shown(on);
        page.sendAccessibilityEvent(AccessibilityEvent.TYPE_VIEW_FOCUSED);
    }

    void show(boolean on) {
        this.on = on;
        if (getChildCount() > 0) ((Page) getChildAt(0)).shown(on);
    }

    /** False when nothing was open. */
    boolean goBack() {
        if (getChildCount() == 0) return false;
        Page page = (Page) getChildAt(0);
        page.shown(false);
        page.closed();
        removeAllViews();
        setVisibility(GONE);
        return true;
    }
}
