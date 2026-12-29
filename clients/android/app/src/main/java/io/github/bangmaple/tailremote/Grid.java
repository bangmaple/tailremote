package io.github.bangmaple.tailremote;

import android.content.Context;
import android.view.View;
import android.view.ViewGroup;

/** Rows of equal columns: one on a phone, more where the window has room. Follows resizing by itself. */
final class Grid extends ViewGroup {
    private int columns = 1;

    Grid(Context context) {
        super(context);
    }

    @Override
    protected LayoutParams generateDefaultLayoutParams() {
        return new MarginLayoutParams(-1, -2);
    }

    @Override
    protected boolean checkLayoutParams(LayoutParams params) {
        return params instanceof MarginLayoutParams;
    }

    private int gap() {
        return Math.round(8 * getResources().getDisplayMetrics().density);
    }

    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec);
        columns = Layouts.columns(Math.round(width / getResources().getDisplayMetrics().density),
                getResources().getConfiguration().screenHeightDp);
        int each = (width - gap() * (columns - 1)) / columns;
        int height = 0;
        int row = 0;
        for (int i = 0; i < getChildCount(); i++) {
            View child = getChildAt(i);
            MarginLayoutParams params = (MarginLayoutParams) child.getLayoutParams();
            child.measure(MeasureSpec.makeMeasureSpec(each, MeasureSpec.EXACTLY),
                    MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
            row = Math.max(row, params.topMargin + child.getMeasuredHeight());
            if (i % columns == columns - 1 || i == getChildCount() - 1) {
                height += row;
                row = 0;
            }
        }
        setMeasuredDimension(width, height);
    }

    @Override
    protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
        int y = 0;
        int row = 0;
        for (int i = 0; i < getChildCount(); i++) {
            View child = getChildAt(i);
            MarginLayoutParams params = (MarginLayoutParams) child.getLayoutParams();
            int x = i % columns * (child.getMeasuredWidth() + gap());
            child.layout(x, y + params.topMargin, x + child.getMeasuredWidth(), y + params.topMargin + child.getMeasuredHeight());
            row = Math.max(row, params.topMargin + child.getMeasuredHeight());
            if (i % columns == columns - 1) {
                y += row;
                row = 0;
            }
        }
    }
}
