package io.github.bangmaple.tailremote;

import android.annotation.SuppressLint;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ImageDecoder;
import android.graphics.Matrix;
import android.graphics.pdf.PdfRenderer;
import android.os.ParcelFileDescriptor;
import android.text.TextUtils;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.io.IOException;

/** One file over the whole screen. */
@SuppressLint("ViewConstructor")
final class PreviewPage extends LinearLayout implements Overlay.Page {
    private PdfRenderer pdf;

    static void open(Pieces pieces, String name, PreviewFiles.Shown shown, Overlay over) {
        boolean image = shown.picture != null && !PreviewFiles.kind(shown.file).equals("pdf"), drawn = shown.picture != null || (shown.text != null && !PreviewFiles.kind(shown.file).startsWith("htm"));
        if (drawn) over.open(new PreviewPage(pieces, name, shown, image, over));
        else elsewhere(pieces, shown.file);
    }

    private static void elsewhere(Pieces pieces, File file) {
        Intent view = new Intent(Intent.ACTION_VIEW).setDataAndType(PreviewFiles.address(pieces.activity, file), PreviewFiles.type(file)).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try {
            pieces.activity.startActivity(Intent.createChooser(view, null));
        } catch (ActivityNotFoundException e) {
            pieces.dialog(R.string.agents_no_app).setPositiveButton(android.R.string.ok, null).show();
        }
    }

    private PreviewPage(Pieces pieces, String name, PreviewFiles.Shown shown, boolean image, Overlay over) {
        super(pieces.activity);
        setOrientation(VERTICAL);
        setBackgroundColor(pieces.page);
        setClickable(true);
        LinearLayout head = pieces.box(HORIZONTAL);
        head.addView(pieces.icon(R.drawable.ic_x, R.string.close, v -> over.goBack()));
        TextView title = pieces.oneLine(pieces.text(name, 16, pieces.ink), TextUtils.TruncateAt.MIDDLE);
        title.setGravity(Gravity.CENTER);
        title.setAccessibilityHeading(true);
        head.addView(title, Pieces.rest());
        head.addView(pieces.icon(R.drawable.ic_upload, R.string.agents_open_elsewhere, v -> elsewhere(pieces, shown.file)));
        addView(head);
        View content = null;
        if (image) {
            Zoom zoom = new Zoom(pieces, shown.picture);
            // The card has a small copy.
            new Thread(() -> {
                try {
                    Bitmap full = PreviewFiles.image(ImageDecoder.createSource(shown.file), 4096);
                    post(() -> zoom.sharper(full));
                } catch (IOException | RuntimeException | OutOfMemoryError e) {
                    // The small one stays.
                }
            }, "picture").start();
            content = zoom;
        } else if (shown.picture != null) {
            try {
                pdf = new PdfRenderer(ParcelFileDescriptor.open(shown.file, ParcelFileDescriptor.MODE_READ_ONLY));
                ListView pages = new ListView(getContext());
                pages.setDivider(new android.graphics.drawable.ColorDrawable(pieces.raised));
                pages.setDividerHeight(pieces.dp(8));
                pages.setSelector(new android.graphics.drawable.ColorDrawable(0));
                pages.setAdapter(new Pages(pieces));
                content = pages;
            } catch (IOException | RuntimeException e) {
                content = new Zoom(pieces, shown.picture);
            }
        } else {
            TextView text = pieces.text(shown.text, 14, pieces.ink);
            if (!PreviewFiles.kind(shown.file).equals("docx")) text.setTypeface(android.graphics.Typeface.MONOSPACE);
            text.setPadding(pieces.dp(16), pieces.dp(8), pieces.dp(16), pieces.dp(24));
            RichText.selectable(text);
            ScrollView scroll = new ScrollView(getContext());
            scroll.addView(text);
            content = scroll;
        }
        addView(content, new LayoutParams(-1, 0, 1));
    }

    @Override public void closed() { if (pdf != null) pdf.close(); }

    private final class Pages extends BaseAdapter {
        private final Pieces pieces;

        Pages(Pieces pieces) { this.pieces = pieces; }

        @Override public int getCount() { return pdf.getPageCount(); }
        @Override public Object getItem(int at) { return at; }
        @Override public long getItemId(int at) { return at; }

        @Override
        public View getView(int at, View old, ViewGroup parent) {
            ImageView view = old != null ? (ImageView) old : new ImageView(getContext());
            view.setAdjustViewBounds(true);
            // Twice as sharp as the screen is wide would be better to read, but needs four times the memory.
            view.setImageBitmap(PreviewFiles.page(pdf, at, Math.max(1, Math.min(2000, parent.getWidth()))));
            view.setContentDescription(pieces.words(R.string.agents_page, at + 1, getCount()));
            return view;
        }
    }

    /** A picture that two fingers make larger. */
    private static final class Zoom extends View {
        private Bitmap picture;
        private float zoom = 1, x, y;
        private final ScaleGestureDetector pinch;
        private final GestureDetector fingers;
        private final Matrix place = new Matrix();
        private final android.graphics.Paint paint = new android.graphics.Paint(android.graphics.Paint.FILTER_BITMAP_FLAG);

        Zoom(Pieces pieces, Bitmap picture) {
            super(pieces.activity);
            this.picture = picture;
            pinch = new ScaleGestureDetector(getContext(), new ScaleGestureDetector.SimpleOnScaleGestureListener() {
                @Override public boolean onScale(ScaleGestureDetector by) {
                    zoom(zoom * by.getScaleFactor(), by.getFocusX(), by.getFocusY());
                    return true;
                }
            });
            fingers = new GestureDetector(getContext(), new GestureDetector.SimpleOnGestureListener() {
                @Override public boolean onDown(MotionEvent e) { return true; }
                @Override public boolean onScroll(MotionEvent from, MotionEvent to, float byX, float byY) {
                    x -= byX;
                    y -= byY;
                    settle();
                    return true;
                }
                @Override public boolean onDoubleTap(MotionEvent e) {
                    zoom(zoom > 1 ? 1 : 3, e.getX(), e.getY());
                    return true;
                }
            });
        }

        void sharper(Bitmap full) {
            picture = full;
            settle();
        }

        private float fit() { return Math.min((float) getWidth() / picture.getWidth(), (float) getHeight() / picture.getHeight()); }

        private void zoom(float to, float atX, float atY) {
            to = Math.max(1, Math.min(12, to));
            x = atX - (atX - x) * to / zoom;
            y = atY - (atY - y) * to / zoom;
            zoom = to;
            settle();
        }

        /** The picture stays over the screen, and in the middle where it is smaller. */
        private void settle() {
            float wide = picture.getWidth() * fit() * zoom, high = picture.getHeight() * fit() * zoom;
            x = wide <= getWidth() ? (getWidth() - wide) / 2 : Math.min(0, Math.max(getWidth() - wide, x));
            y = high <= getHeight() ? (getHeight() - high) / 2 : Math.min(0, Math.max(getHeight() - high, y));
            invalidate();
        }

        @Override protected void onSizeChanged(int width, int height, int oldWidth, int oldHeight) { settle(); }

        @SuppressLint("ClickableViewAccessibility")
        @Override
        public boolean onTouchEvent(MotionEvent event) {
            pinch.onTouchEvent(event);
            if (!pinch.isInProgress()) fingers.onTouchEvent(event);
            return true;
        }

        @Override
        protected void onDraw(Canvas canvas) {
            place.setScale(fit() * zoom, fit() * zoom);
            place.postTranslate(x, y);
            canvas.drawBitmap(picture, place, paint);
        }
    }
}
