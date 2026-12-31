package io.github.bangmaple.tailremote;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import java.util.function.Consumer;

/** The parts the agents screen is made of, in the colours of the app's theme. */
final class Pieces {
    static final int BLUE = 0xFF2563EB, ORANGE = 0xFFF59E0B;
    final Activity activity;
    final boolean light;
    final int page, surface, raised, line, ink, faint, busy, red;
    private final float density;

    Pieces(Activity activity, boolean light) {
        this.activity = activity;
        this.light = light;
        page = light ? 0xFFFFFFFF : 0xFF1A1A1A;
        surface = light ? 0xFFF2F2F1 : 0xFF262626;
        raised = light ? 0xFFE8E8E6 : 0xFF323232;
        line = light ? 0xFFDCDCDA : 0xFF3A3A3A;
        ink = light ? 0xFF18181B : 0xFFF4F4F5;
        faint = light ? 0xFF5B5B63 : 0xFFA1A1AA;
        busy = light ? BLUE : 0xFF8AB4F8;
        red = light ? 0xFFB91C1C : 0xFFF87171;
        density = activity.getResources().getDisplayMetrics().density;
    }

    int dp(float value) { return Math.round(value * density); }
    String words(int id, Object... values) { return values.length == 0 ? activity.getString(id) : activity.getString(id, values); }

    int status(String status) { return status.equals("busy") ? busy : status.equals("waiting") ? ORANGE : faint; }

    TextView text(CharSequence text, int size, int color) {
        TextView view = new TextView(activity);
        view.setText(text);
        view.setTextSize(size);
        view.setTextColor(color);
        return view;
    }

    TextView oneLine(TextView view, TextUtils.TruncateAt cut) {
        view.setSingleLine();
        view.setEllipsize(cut);
        return view;
    }

    GradientDrawable shape(int color, float round) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(color);
        shape.setCornerRadius(dp(round));
        return shape;
    }

    /** `under` with a mark where the finger is. */
    RippleDrawable touch(GradientDrawable under, float round) {
        return new RippleDrawable(ColorStateList.valueOf(0x33A1A1AA), under, shape(0xFFFFFFFF, round));
    }

    LinearLayout box(int orientation) {
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(orientation);
        if (orientation == LinearLayout.HORIZONTAL) box.setGravity(Gravity.CENTER_VERTICAL);
        return box;
    }

    static LinearLayout.LayoutParams rest() { return new LinearLayout.LayoutParams(0, -2, 1); }

    ImageButton icon(int picture, int name, View.OnClickListener tapped) {
        ImageButton button = new ImageButton(activity);
        button.setImageResource(picture);
        button.setContentDescription(words(name));
        button.setTooltipText(words(name));
        button.setImageTintList(ColorStateList.valueOf(ink));
        button.setBackground(touch(null, 24));
        button.setLayoutParams(new LinearLayout.LayoutParams(dp(48), dp(48)));
        button.setOnClickListener(tapped);
        return button;
    }

    ImageView picture(int picture, int size, int color) {
        ImageView view = new ImageView(activity);
        view.setImageResource(picture);
        view.setImageTintList(ColorStateList.valueOf(color));
        view.setLayoutParams(new LinearLayout.LayoutParams(dp(size), dp(size)));
        return view;
    }

    /** Words that can be tapped, without a box around them. */
    TextView link(CharSequence words, int size, int color, Runnable tapped) {
        TextView view = text(words, size, color);
        view.setMinHeight(dp(44));
        view.setGravity(Gravity.CENTER_VERTICAL);
        view.setBackground(touch(null, 8));
        view.setOnClickListener(v -> tapped.run());
        return view;
    }

    TextView button(int name, boolean strong, Runnable tapped) {
        TextView view = text(words(name), 16, strong ? 0xFFFFFFFF : ink);
        view.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        view.setGravity(Gravity.CENTER);
        view.setMinHeight(dp(48));
        view.setPadding(dp(20), 0, dp(20), 0);
        view.setBackground(touch(shape(strong ? BLUE : raised, 24), 24));
        view.setOnClickListener(v -> tapped.run());
        return view;
    }

    ProgressBar wheel(int size) {
        ProgressBar wheel = new ProgressBar(activity);
        wheel.setIndeterminateTintList(ColorStateList.valueOf(faint));
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(dp(size), dp(size));
        place.gravity = Gravity.CENTER_HORIZONTAL;
        wheel.setLayoutParams(place);
        return wheel;
    }

    EditText field(int hint, String value) {
        EditText field = new EditText(activity);
        field.setText(value);
        field.setHint(hint);
        field.setTextColor(ink);
        field.setHintTextColor(faint);
        field.setTextSize(16);
        field.setSingleLine();
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        field.setMinHeight(dp(48));
        field.setPadding(dp(16), 0, dp(16), 0);
        field.setBackground(shape(raised, 14));
        return field;
    }

    AlertDialog.Builder dialog(int title) {
        return new AlertDialog.Builder(activity, light ? android.R.style.Theme_Material_Light_Dialog_Alert : android.R.style.Theme_Material_Dialog_Alert).setTitle(title);
    }

    void ask(int title, int message, int yes, Runnable done) {
        dialog(title).setMessage(message).setPositiveButton(yes, (d, w) -> done.run()).setNegativeButton(R.string.cancel, null).show();
    }

    void failed(AgentsHost.Problem problem) {
        if (activity.isDestroyed()) return;
        dialog(R.string.agents_failed).setMessage(problem.getMessage()).setPositiveButton(android.R.string.ok, null).show();
    }

    /** Asks for one line of text. */
    void ask(String title, int hint, String value, Consumer<String> done) {
        EditText field = field(hint, value);
        field.setSelection(value.length());
        FrameLayout around = new FrameLayout(activity);
        around.setPadding(dp(20), dp(12), dp(20), 0);
        around.addView(field);
        AlertDialog dialog = dialog(R.string.agents_rename).setTitle(title).setView(around)
                .setPositiveButton(R.string.save, (d, w) -> done.accept(field.getText().toString().trim())).setNegativeButton(R.string.cancel, null).create();
        dialog.getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
        dialog.show();
        field.requestFocus();
    }

    /** A card that comes from the bottom of `over`, with pages. */
    final class Sheet {
        private final FrameLayout over, cover;
        private final LinearLayout card;
        Runnable closed = () -> {};
        private Runnable back;

        Sheet(FrameLayout over) {
            this.over = over;
            cover = new FrameLayout(activity);
            cover.setBackgroundColor(0x80000000);
            cover.setOnClickListener(v -> close());
            card = box(LinearLayout.VERTICAL);
            card.setBackground(shape(page, 24));
            card.setClipToOutline(true);
            card.setClickable(true);
            card.setPadding(dp(16), dp(8), dp(16), 0);
            // Room above, so that the conversation behind stays in sight.
            FrameLayout.LayoutParams place = new FrameLayout.LayoutParams(Math.min(dp(560), Math.max(over.getWidth(), dp(280)) - dp(16)), -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
            place.setMargins(0, dp(56), 0, dp(8));
            cover.addView(card, place);
            over.addView(cover, new FrameLayout.LayoutParams(-1, -1));
        }

        /** Shows a new page and returns where its content goes. */
        LinearLayout page(String title, Runnable back) {
            this.back = back;
            card.removeAllViews();
            FrameLayout head = new FrameLayout(activity);
            TextView name = oneLine(text(title, 16, ink), TextUtils.TruncateAt.END);
            name.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
            name.setGravity(Gravity.CENTER);
            name.setPadding(dp(56), 0, dp(56), 0);
            name.setAccessibilityHeading(true);
            head.addView(name, new FrameLayout.LayoutParams(-1, dp(48)));
            head.addView(icon(back == null ? R.drawable.ic_x : R.drawable.ic_chevron_left, back == null ? R.string.close : R.string.back, v -> goBack()),
                    new FrameLayout.LayoutParams(dp(48), dp(48), Gravity.START));
            card.addView(head);
            LinearLayout list = box(LinearLayout.VERTICAL);
            list.setPadding(0, dp(4), 0, dp(16));
            ScrollView scroll = new ScrollView(activity);
            scroll.setVerticalScrollBarEnabled(false);
            scroll.addView(list);
            card.addView(scroll);
            return list;
        }

        /** Something that scrolls by itself, below the title. */
        void fill(View content) {
            card.removeViewAt(1);
            card.setPadding(0, dp(8), 0, 0);
            card.getLayoutParams().height = -1;
            card.addView(content, new LinearLayout.LayoutParams(-1, 0, 1));
        }

        boolean open() { return cover.getParent() != null; }

        void goBack() {
            if (back == null) close();
            else back.run();
        }

        void close() {
            if (!open()) return;
            over.removeView(cover);
            closed.run();
        }
    }

    /** Rows that belong together. */
    LinearLayout group(LinearLayout list) {
        LinearLayout group = box(LinearLayout.VERTICAL);
        group.setBackground(shape(surface, 16));
        group.setClipToOutline(true);
        GradientDrawable between = new GradientDrawable();
        between.setColor(line);
        between.setSize(0, Math.max(1, dp(0.5f)));
        group.setDividerDrawable(between);
        group.setShowDividers(LinearLayout.SHOW_DIVIDER_MIDDLE);
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-1, -2);
        place.bottomMargin = dp(12);
        list.addView(group, place);
        return group;
    }

    void note(LinearLayout list, CharSequence words, int color) {
        TextView view = text(words, 13, color);
        view.setPadding(dp(16), 0, dp(16), dp(12));
        list.addView(view);
    }

    /** A row with an icon (0 for none), a name, a smaller line below it (or null), and what is chosen now (or null). */
    LinearLayout row(LinearLayout group, int icon, CharSequence name, CharSequence below, CharSequence value, Runnable tapped) {
        LinearLayout row = box(LinearLayout.HORIZONTAL);
        row.setMinimumHeight(dp(48));
        row.setPadding(dp(16), dp(6), dp(14), dp(6));
        if (icon != 0) {
            ImageView picture = picture(icon, 20, ink);
            ((LinearLayout.LayoutParams) picture.getLayoutParams()).setMarginEnd(dp(14));
            row.addView(picture);
        }
        LinearLayout names = box(LinearLayout.VERTICAL);
        names.addView(text(name, 16, ink));
        if (below != null && below.length() > 0) {
            TextView small = text(below, 13, faint);
            small.setMaxLines(3);
            small.setEllipsize(TextUtils.TruncateAt.END);
            names.addView(small);
        }
        row.addView(names, rest());
        if (value != null) {
            TextView now = oneLine(text(value, 14, faint), TextUtils.TruncateAt.END);
            now.setMaxWidth(dp(170));
            now.setPadding(dp(8), 0, 0, 0);
            row.addView(now);
        }
        if (tapped != null) {
            row.setBackground(touch(null, 0));
            row.setOnClickListener(v -> tapped.run());
        }
        group.addView(row, new LinearLayout.LayoutParams(-1, -2));
        return row;
    }

    /** A row that leads to another page. */
    void leads(LinearLayout group, int icon, CharSequence name, CharSequence value, Runnable tapped) {
        row(group, icon, name, null, value == null ? "" : value, tapped).addView(picture(R.drawable.ic_chevron_right, 18, faint));
    }

    void option(LinearLayout group, CharSequence name, CharSequence below, boolean chosen, Runnable tapped) {
        LinearLayout row = row(group, 0, name, below, null, tapped);
        row.setSelected(chosen);
        if (chosen) row.addView(picture(R.drawable.ic_check, 18, busy));
    }

    void toggle(LinearLayout group, CharSequence name, CharSequence below, boolean on, Runnable tapped) {
        LinearLayout row = row(group, 0, name, below, null, tapped);
        Switch toggle = new Switch(activity);
        toggle.setChecked(on);
        toggle.setContentDescription(name);
        toggle.setOnClickListener(v -> tapped.run());
        row.addView(toggle);
    }

    static void enable(View view, boolean on) {
        view.setEnabled(on);
        if (view instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) view).getChildCount(); i++) enable(((ViewGroup) view).getChildAt(i), on);
    }
}
