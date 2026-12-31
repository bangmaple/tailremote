package io.github.bangmaple.tailremote;

import android.graphics.Typeface;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.method.LinkMovementMethod;
import android.text.style.BackgroundColorSpan;
import android.text.style.ClickableSpan;
import android.text.style.StyleSpan;
import android.text.style.TypefaceSpan;
import android.text.style.URLSpan;
import android.view.View;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TableLayout;
import android.widget.TableRow;
import android.widget.TextView;
import java.util.List;
import java.util.regex.Matcher;

/** Markdown as the agents write it, as views. */
final class RichText {
    private RichText() {}

    static void add(Pieces pieces, LinearLayout to, String text) {
        for (AgentRules.Block block : AgentRules.blocks(text)) {
            View view = view(pieces, block);
            LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-1, block.kind == AgentRules.Kind.LINE ? Math.max(1, pieces.dp(0.5f)) : -2);
            if (to.getChildCount() > 0) place.topMargin = pieces.dp(block.kind == AgentRules.Kind.ITEM ? 6 : 10);
            to.addView(view, place);
        }
    }

    private static View view(Pieces pieces, AgentRules.Block block) {
        switch (block.kind) {
            case HEADING:
                TextView heading = words(pieces, block.text, pieces.ink);
                heading.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
                heading.setAccessibilityHeading(true);
                return heading;
            case QUOTE:
                return barred(pieces, words(pieces, block.text, pieces.faint));
            case CODE:
                TextView code = pieces.text(block.text, 13, pieces.ink);
                code.setTypeface(Typeface.MONOSPACE);
                code.setPadding(pieces.dp(12), pieces.dp(12), pieces.dp(12), pieces.dp(12));
                selectable(code);
                return wide(pieces, code);
            case LINE:
                View line = new View(pieces.activity);
                line.setBackgroundColor(pieces.line);
                return line;
            case ITEM:
                LinearLayout item = pieces.box(LinearLayout.HORIZONTAL);
                item.setBaselineAligned(true);
                item.setGravity(android.view.Gravity.TOP);
                item.setPadding(pieces.dp(16 * block.depth), 0, 0, 0);
                TextView mark = pieces.text(block.mark, 16, pieces.faint);
                mark.setMinWidth(pieces.dp(20));
                mark.setPadding(0, 0, pieces.dp(8), 0);
                item.addView(mark);
                item.addView(words(pieces, block.text, pieces.ink), Pieces.rest());
                return item;
            case TABLE:
                return table(pieces, block.table);
            default:
                return words(pieces, block.text, pieces.ink);
        }
    }

    /** Text with a line at its left. */
    static View barred(Pieces pieces, TextView text) {
        LinearLayout box = pieces.box(LinearLayout.HORIZONTAL);
        View bar = new View(pieces.activity);
        bar.setBackgroundColor(pieces.raised);
        box.addView(bar, new LinearLayout.LayoutParams(pieces.dp(3), -1));
        text.setPadding(pieces.dp(12), 0, 0, 0);
        box.addView(text, Pieces.rest());
        return box;
    }

    /** Scrolls sideways when it is wider than the screen. */
    private static View wide(Pieces pieces, View content) {
        HorizontalScrollView scroll = new HorizontalScrollView(pieces.activity);
        scroll.setHorizontalScrollBarEnabled(false);
        scroll.setBackground(pieces.shape(pieces.surface, 12));
        scroll.setClipToOutline(true);
        scroll.addView(content);
        return scroll;
    }

    private static View table(Pieces pieces, List<List<String>> rows) {
        TableLayout table = new TableLayout(pieces.activity);
        table.setPadding(pieces.dp(12), pieces.dp(6), 0, pieces.dp(6));
        for (int i = 0; i < rows.size(); i++) {
            TableRow row = new TableRow(pieces.activity);
            for (String cell : rows.get(i)) {
                TextView text = words(pieces, cell, pieces.ink);
                text.setTextSize(15);
                if (i == 0) text.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
                text.setMaxWidth(pieces.dp(240));
                text.setPadding(0, pieces.dp(4), pieces.dp(16), pieces.dp(4));
                row.addView(text);
            }
            table.addView(row);
        }
        return wide(pieces, table);
    }

    static TextView words(Pieces pieces, String text, int color) {
        CharSequence styled = styled(pieces, text);
        TextView view = pieces.text(styled, 16, color);
        view.setLineSpacing(pieces.dp(3), 1);
        view.setLinkTextColor(pieces.busy);
        selectable(view);
        if (((Spanned) styled).getSpans(0, styled.length(), ClickableSpan.class).length > 0) view.setMovementMethod(LinkMovementMethod.getInstance());
        return view;
    }

    static void selectable(TextView view) {
        view.setTextIsSelectable(true);
        // Else the conversation jumps to a text when the finger touches it.
        view.setRevealOnFocusHint(false);
    }

    private static CharSequence styled(Pieces pieces, String text) {
        SpannableStringBuilder all = new SpannableStringBuilder();
        Matcher span = AgentRules.SPAN.matcher(text);
        int from = 0;
        while (span.find()) {
            all.append(text, from, span.start());
            from = span.end();
            int start = all.length();
            if (span.group(1) != null) {
                all.append(span.group(1));
                all.setSpan(new TypefaceSpan("monospace"), start, all.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                all.setSpan(new BackgroundColorSpan(pieces.surface), start, all.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            } else if (span.group(2) != null) {
                all.append(styled(pieces, span.group(2)));
                all.setSpan(new StyleSpan(Typeface.BOLD), start, all.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            } else {
                all.append(span.group(3));
                all.setSpan(new URLSpan(span.group(4)), start, all.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
        }
        return all.append(text, from, text.length());
    }
}
