package io.github.bangmaple.tailremote;

import android.content.Intent;
import android.graphics.Bitmap;
import android.net.Uri;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

/** The files and web pages a message names, and what its tools looked at, shown below it. */
final class Previews {
    private Previews() {}

    /** `sent` came along with an own message and shows even when it cannot be loaded. */
    static void add(Pieces pieces, LinearLayout to, AgentChat chat, AgentRules.Row row, List<String> sent, Transcript.Actions actions) {
        String text = row.message.text;
        Set<String> named = new LinkedHashSet<>();
        if (sent != null) named.addAll(sent);
        int own = named.size();
        for (String path : AgentRules.files(text, chat.session() == null ? "" : chat.session().cwd)) if (named.size() < own + 8) named.add(path);
        List<String> opened = new ArrayList<>(new LinkedHashSet<>(row.documents));
        opened.removeAll(named);
        List<FileCard> cards = new ArrayList<>();
        List<String> pictures = row.pictures.subList(Math.max(0, row.pictures.size() - 20), row.pictures.size());
        opened = opened.subList(Math.max(0, opened.size() - 8), opened.size());
        int count = named.size() + opened.size() + pictures.size(), height = pieces.dp(count == 1 ? 240 : 160);
        for (String path : named) cards.add(new FileCard(pieces, chat, new PreviewFiles.Item(path, null), row.id, sent != null && sent.contains(path), height, actions));
        for (String path : opened) cards.add(new FileCard(pieces, chat, new PreviewFiles.Item(path, null), row.id, false, height, actions));
        for (String picture : pictures) cards.add(new FileCard(pieces, chat, new PreviewFiles.Item(null, picture), row.id, false, height, actions));
        if (count == 1) {
            to.addView(cards.get(0), above(pieces, -2));
        } else if (count > 1) {
            to.addView(new Strip(pieces, cards), above(pieces, -2));
        }
        List<String> links = AgentRules.links(text);
        for (String address : links.subList(0, Math.min(3, links.size()))) to.addView(new LinkCard(pieces, address), above(pieces, -1));
    }

    private static LinearLayout.LayoutParams above(Pieces pieces, int width) {
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(width, -2);
        place.topMargin = pieces.dp(8);
        return place;
    }

    private static final class Strip extends HorizontalScrollView implements Transcript.Near {
        private final List<FileCard> cards;

        Strip(Pieces pieces, List<FileCard> cards) {
            super(pieces.activity);
            this.cards = cards;
            setHorizontalScrollBarEnabled(false);
            LinearLayout row = pieces.box(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.TOP);
            for (FileCard card : cards) {
                LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(-2, -2);
                place.setMarginEnd(pieces.dp(8));
                row.addView(card, place);
            }
            addView(row);
        }

        @Override public void near(boolean near) { for (FileCard card : cards) card.near(near); }
    }

    private static final class FileCard extends FrameLayout implements Transcript.Near {
        private final Pieces pieces;
        private final AgentChat chat;
        private final PreviewFiles.Item item;
        private final String key;
        private final boolean stays;
        private final int height;
        private final Transcript.Actions actions;
        private PreviewFiles.Shown shown;
        private boolean loading;

        FileCard(Pieces pieces, AgentChat chat, PreviewFiles.Item item, String key, boolean stays, int height, Transcript.Actions actions) {
            super(pieces.activity);
            this.pieces = pieces;
            this.chat = chat;
            this.item = item;
            this.key = key;
            this.stays = stays;
            this.height = height;
            this.actions = actions;
            setContentDescription(item.name(pieces));
            setOnClickListener(v -> tap());
            setClipToOutline(true);
            setBackground(pieces.shape(pieces.surface, 14));
            draw(false);
        }

        @Override
        public void near(boolean near) {
            if (near && shown == null && !loading) load(false);
        }

        private void load(boolean open) {
            loading = true;
            draw(false);
            PreviewFiles.load(pieces, chat, item, key, open, found -> {
                loading = false;
                shown = found;
                draw(shown.missing);
                if (open && shown.file != null) open();
            });
        }

        private void tap() {
            if (shown == null) return;
            if (shown.file != null) open();
            else if (!shown.missing && !loading) load(true);
        }

        private void open() { PreviewPage.open(pieces, item.name(pieces), shown, actions.over()); }

        private void draw(boolean missing) {
            removeAllViews();
            setVisibility(missing && !stays ? GONE : VISIBLE);
            Bitmap picture = shown == null ? null : shown.picture;
            if (item.isImage() && picture != null) {
                // In its own shape, not larger than it is worth.
                ImageView view = image(picture, ImageView.ScaleType.FIT_CENTER);
                float shape = (float) picture.getWidth() / picture.getHeight();
                int most = getResources().getDisplayMetrics().widthPixels - pieces.dp(32), wide = Math.min(most, Math.round(height * shape));
                addView(view, new LayoutParams(wide, Math.max(pieces.dp(44), Math.round(wide / shape))));
                return;
            }
            LinearLayout card = pieces.box(LinearLayout.VERTICAL);
            LinearLayout.LayoutParams top = new LinearLayout.LayoutParams(-1, 0, 1);
            if (loading || shown == null) {
                FrameLayout middle = new FrameLayout(getContext());
                middle.addView(pieces.wheel(24), new LayoutParams(pieces.dp(24), pieces.dp(24), Gravity.CENTER));
                card.addView(middle, top);
            } else if (picture != null) {
                card.addView(image(picture, ImageView.ScaleType.CENTER_CROP), top);
            } else if (shown.text != null) {
                TextView text = pieces.text(shown.text.substring(0, Math.min(1500, shown.text.length())), 8, pieces.ink);
                text.setPadding(pieces.dp(10), pieces.dp(10), pieces.dp(10), 0);
                card.addView(text, top);
            } else {
                ImageView icon = pieces.picture(item.isImage() ? R.drawable.ic_image : R.drawable.ic_file, 28, pieces.faint);
                icon.setScaleType(ImageView.ScaleType.CENTER);
                card.addView(icon, top);
            }
            LinearLayout foot = pieces.box(LinearLayout.VERTICAL);
            foot.setBackgroundColor(pieces.raised);
            foot.setPadding(pieces.dp(10), pieces.dp(8), pieces.dp(10), pieces.dp(8));
            foot.addView(pieces.oneLine(pieces.text(item.name(pieces), 13, pieces.ink), TextUtils.TruncateAt.MIDDLE));
            if (shown != null && shown.file == null && !shown.missing && !loading) foot.addView(pieces.text(pieces.words(R.string.agents_tap_to_load), 12, pieces.faint));
            card.addView(foot, new LinearLayout.LayoutParams(-1, -2));
            addView(card, new LayoutParams(Math.round(height * 0.85f), height));
        }

        private ImageView image(Bitmap picture, ImageView.ScaleType how) {
            ImageView view = new ImageView(getContext());
            view.setImageBitmap(picture);
            view.setScaleType(how);
            return view;
        }
    }

    private static final class LinkCard extends LinearLayout implements Transcript.Near {
        private final Pieces pieces;
        private final String address;
        private final ImageView picture;
        private final TextView title;
        private boolean asked;

        LinkCard(Pieces pieces, String address) {
            super(pieces.activity);
            this.pieces = pieces;
            this.address = address;
            setGravity(Gravity.CENTER_VERTICAL);
            setBackground(pieces.touch(pieces.shape(pieces.surface, 14), 14));
            setClipToOutline(true);
            picture = pieces.picture(R.drawable.ic_link, 64, pieces.faint);
            picture.setScaleType(ImageView.ScaleType.CENTER);
            picture.setBackgroundColor(pieces.raised);
            addView(picture);
            LinearLayout words = pieces.box(VERTICAL);
            words.setPadding(pieces.dp(12), 0, pieces.dp(12), 0);
            title = pieces.text(address, 14, pieces.ink);
            title.setMaxLines(2);
            title.setEllipsize(TextUtils.TruncateAt.END);
            words.addView(title);
            Uri uri = Uri.parse(address);
            words.addView(pieces.oneLine(pieces.text(uri.getHost(), 12, pieces.faint), TextUtils.TruncateAt.END));
            addView(words, Pieces.rest());
            setOnClickListener(v -> {
                try {
                    pieces.activity.startActivity(new Intent(Intent.ACTION_VIEW, uri));
                } catch (android.content.ActivityNotFoundException e) {
                    // No browser on this phone.
                }
            });
        }

        @Override
        public void near(boolean near) {
            if (!near || asked) return;
            asked = true;
            LinkPages.load(address, page -> {
                if (page.title != null) title.setText(page.title);
                if (page.picture == null) return;
                picture.setImageTintList(null);
                picture.setScaleType(ImageView.ScaleType.CENTER_CROP);
                picture.setImageBitmap(page.picture);
            });
        }
    }

}
