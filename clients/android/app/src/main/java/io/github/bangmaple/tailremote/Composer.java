package io.github.bangmaple.tailremote;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentResolver;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.Menu;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.PopupMenu;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONObject;

/** The message box with everything around it: commands, files, dictation. */
final class Composer extends LinearLayout {
    private static final String[][] LANGUAGES = {{"vi-VN", "Tiếng Việt"}, {"en-US", "English"}};

    private final AgentsScreen screen;
    private final Pieces pieces;
    private final AgentChat chat;
    private final AgentSheets sheets;
    private final Runnable sent;
    private final LinearLayout suggestions, files, voice;
    private final ScrollView suggested;
    private final HorizontalScrollView filed;
    private final TextView note, voiceState, voiceLanguage;
    private final EditText field;
    private final ImageButton mic, send;
    private final View wheel;
    private List<AgentChat.Attachment> drawn = new ArrayList<>();
    /** Files still being copied into the app. */
    private int loading;
    private boolean drawing;

    private boolean listening;
    private String before = "", written = "", language, trouble;

    Composer(AgentsScreen screen, AgentChat chat, AgentSheets sheets, Runnable sent) {
        super(screen.pieces.activity);
        this.screen = screen;
        this.chat = chat;
        this.sheets = sheets;
        this.sent = sent;
        pieces = screen.pieces;
        setOrientation(VERTICAL);
        setPadding(pieces.dp(12), pieces.dp(4), pieces.dp(12), pieces.dp(8));

        suggestions = pieces.box(VERTICAL);
        suggested = new ScrollView(getContext()) {
            @Override
            protected void onMeasure(int width, int height) { super.onMeasure(width, MeasureSpec.makeMeasureSpec(pieces.dp(225), MeasureSpec.AT_MOST)); }
        };
        suggested.setBackground(pieces.shape(pieces.surface, 16));
        suggested.setClipToOutline(true);
        suggested.addView(suggestions);
        addView(suggested, spaced());

        note = pieces.text("", 13, pieces.red);
        note.setPadding(pieces.dp(8), 0, pieces.dp(8), 0);
        addView(note, spaced());

        files = pieces.box(HORIZONTAL);
        filed = new HorizontalScrollView(getContext());
        filed.setHorizontalScrollBarEnabled(false);
        filed.addView(files);
        addView(filed, spaced());

        voice = pieces.box(HORIZONTAL);
        voiceState = pieces.text("", 13, pieces.faint);
        voice.addView(voiceState, Pieces.rest());
        language = kept().getString("voiceLanguage", getResources().getConfiguration().getLocales().get(0).getLanguage().equals("vi") ? "vi-VN" : "en-US");
        voiceLanguage = pieces.link("", 13, pieces.ink, this::chooseLanguage);
        voice.addView(voiceLanguage);
        addView(voice, spaced());

        LinearLayout box = pieces.box(HORIZONTAL);
        box.setGravity(Gravity.BOTTOM);
        box.setBackground(pieces.shape(pieces.surface, 24));
        box.addView(pieces.icon(R.drawable.ic_plus, R.string.agents_add, this::add));
        field = new EditText(getContext());
        field.setBackground(null);
        field.setTextColor(pieces.ink);
        field.setHintTextColor(pieces.faint);
        field.setTextSize(16);
        field.setHint(R.string.agents_message_hint);
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | InputType.TYPE_TEXT_FLAG_AUTO_CORRECT);
        field.setImeOptions(EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        field.setMaxLines(6);
        field.setPadding(0, pieces.dp(12), 0, pieces.dp(12));
        field.setMinHeight(pieces.dp(48));
        field.setText(chat.draft);
        field.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
            @Override public void afterTextChanged(Editable text) {
                if (drawing) return;
                chat.draft = text.toString();
                // What the person types wins: the next words would replace it.
                if (listening && !chat.draft.equals(written)) mute();
                suggest();
                draw();
            }
        });
        field.setOnKeyListener((view, key, event) -> {
            if (key != KeyEvent.KEYCODE_ENTER || !event.isCtrlPressed()) return false;
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) send();
            return true;
        });
        box.addView(field, Pieces.rest());
        mic = pieces.icon(R.drawable.ic_mic, R.string.agents_dictate, v -> {
            if (listening) mute();
            else listen();
        });
        box.addView(mic);
        FrameLayout end = new FrameLayout(getContext());
        send = pieces.icon(R.drawable.ic_arrow_up, R.string.agents_send, v -> send());
        end.addView(send, new FrameLayout.LayoutParams(pieces.dp(36), pieces.dp(36), Gravity.CENTER));
        send.setPadding(pieces.dp(8), pieces.dp(8), pieces.dp(8), pieces.dp(8));
        wheel = pieces.wheel(24);
        end.addView(wheel, new FrameLayout.LayoutParams(pieces.dp(24), pieces.dp(24), Gravity.CENTER));
        box.addView(end, new LayoutParams(pieces.dp(48), pieces.dp(48)));
        addView(box, new LayoutParams(-1, -2));
        suggest();
    }

    private LayoutParams spaced() {
        LayoutParams place = new LayoutParams(-1, -2);
        place.bottomMargin = pieces.dp(6);
        return place;
    }

    private SharedPreferences kept() { return getContext().getSharedPreferences("agents", Activity.MODE_PRIVATE); }

    void draw() {
        if (!field.getText().toString().equals(chat.draft)) {
            drawing = true;
            field.setText(chat.draft);
            field.setSelection(field.length());
            drawing = false;
            suggest();
        }
        note.setText(chat.note);
        note.setVisibility(TextUtils.isEmpty(chat.note) ? GONE : VISIBLE);
        boolean busy = chat.sending || loading > 0, empty = chat.draft.trim().isEmpty() && chat.files.isEmpty();
        send.setVisibility(busy ? GONE : VISIBLE);
        wheel.setVisibility(busy ? VISIBLE : GONE);
        send.setEnabled(!empty);
        send.setBackground(pieces.touch(pieces.shape(empty ? pieces.raised : Pieces.BLUE, 18), 18));
        send.setColorFilter(empty ? pieces.faint : 0xFFFFFFFF);
        mic.setColorFilter(listening ? pieces.busy : pieces.ink);
        mic.setContentDescription(pieces.words(listening ? R.string.agents_dictate_stop : R.string.agents_dictate));
        voice.setVisibility(listening || trouble != null ? VISIBLE : GONE);
        voiceState.setText(trouble != null ? trouble : pieces.words(written.equals(before) || !listening ? R.string.agents_listening : R.string.agents_writing));
        voiceState.setTextColor(trouble != null ? pieces.red : pieces.faint);
        for (String[] one : LANGUAGES) if (one[0].equals(language)) voiceLanguage.setText(one[1]);
        drawFiles();
    }

    void send() {
        if (chat.sending || loading > 0 || (chat.draft.trim().isEmpty() && chat.files.isEmpty())) return;
        mute();
        trouble = null;
        chat.send();
        sent.run();
        draw();
    }

    void leave() { mute(); }

    // Commands.

    private void suggest() {
        String text = chat.draft;
        if (!text.matches("/\\S*")) {
            suggested.setVisibility(GONE);
            return;
        }
        suggested.setVisibility(VISIBLE);
        if (chat.offer == null) hint(pieces.words(R.string.agents_loading_commands));
        chat.offers(offer -> {
            if (!chat.draft.equals(text)) return;
            suggestions.removeAllViews();
            JSONArray all = offer.optJSONArray("commands");
            for (JSONObject command : AgentRules.matching(all == null ? new JSONArray() : all, text)) suggestions.addView(suggestion(command));
            if (suggestions.getChildCount() == 0) hint(pieces.words(R.string.agents_no_command));
        }, e -> hint(e.getMessage()));
    }

    private void hint(String text) {
        suggestions.removeAllViews();
        TextView view = pieces.text(text, 13, pieces.faint);
        view.setPadding(pieces.dp(14), pieces.dp(12), pieces.dp(14), pieces.dp(12));
        suggestions.addView(view);
    }

    private View suggestion(JSONObject command) {
        String name = "/" + command.optString("name"), hint = command.optString("hint");
        android.text.SpannableString line = new android.text.SpannableString(hint.isEmpty() ? name : name + " " + hint);
        line.setSpan(new android.text.style.ForegroundColorSpan(pieces.faint), name.length(), line.length(), 0);
        LinearLayout row = pieces.box(VERTICAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(pieces.dp(50));
        row.setPadding(pieces.dp(14), pieces.dp(4), pieces.dp(14), pieces.dp(4));
        row.setBackground(pieces.touch(null, 0));
        row.addView(pieces.oneLine(pieces.text(line, 15, pieces.ink), TextUtils.TruncateAt.END));
        if (!command.optString("text").isEmpty()) row.addView(pieces.oneLine(pieces.text(command.optString("text"), 12, pieces.faint), TextUtils.TruncateAt.END));
        row.setOnClickListener(v -> {
            field.setText(name + " ");
            field.setSelection(field.length());
        });
        return row;
    }

    // Files.

    private void add(View from) {
        PopupMenu popup = new PopupMenu(getContext(), from, Gravity.START);
        Menu menu = popup.getMenu();
        menu.setGroupDividerEnabled(true);
        if (getContext().getPackageManager().hasSystemFeature(PackageManager.FEATURE_CAMERA_ANY)) AgentsScreen.item(menu, R.string.agents_camera, () -> screen.actions.pick(null));
        AgentsScreen.item(menu, R.string.agents_photos, () -> screen.actions.pick("image/*"));
        AgentsScreen.item(menu, R.string.agents_files, () -> screen.actions.pick("*/*"));
        AgentsScreen.item(menu, R.string.agents_paste, this::paste);
        menu.add(1, 0, 0, R.string.agents_earlier).setOnMenuItemClickListener(item -> {
            sheets.earlier();
            return true;
        });
        menu.add(1, 0, 0, R.string.agents_settings).setOnMenuItemClickListener(item -> {
            sheets.settings();
            return true;
        });
        popup.show();
    }

    private void paste() {
        ClipData clip = getContext().getSystemService(ClipboardManager.class).getPrimaryClip();
        ClipData.Item item = clip == null || clip.getItemCount() == 0 ? null : clip.getItemAt(0);
        if (item != null && item.getUri() != null) attach(java.util.Collections.singletonList(item.getUri()));
        else if (item != null && !TextUtils.isEmpty(item.getText())) field.getText().replace(Math.max(0, field.getSelectionStart()), Math.max(0, field.getSelectionEnd()), item.getText().toString());
        else {
            chat.note = pieces.words(R.string.agents_paste_empty);
            draw();
        }
    }

    /** Copies the files into the app, because the right to read them can end before they are sent. */
    void attach(List<Uri> chosen) {
        for (Uri uri : chosen) {
            loading++;
            chat.list.host.run(() -> copy(uri), file -> {
                loading--;
                chat.files.add(file);
                draw();
            }, e -> {
                loading--;
                chat.note = pieces.words(R.string.agents_file_unreadable);
                draw();
            });
        }
        draw();
    }

    private AgentChat.Attachment copy(Uri uri) throws IOException {
        // Another app could hand over a file of this app as if it were its own.
        if (!ContentResolver.SCHEME_CONTENT.equals(uri.getScheme()) || String.valueOf(uri.getAuthority()).startsWith(getContext().getPackageName())) throw new IOException("Not a shared file");
        ContentResolver resolver = getContext().getContentResolver();
        String name = null;
        try (Cursor cursor = resolver.query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) name = cursor.getString(0);
        } catch (RuntimeException e) {
            // Some apps do not tell the name.
        }
        String type = android.webkit.MimeTypeMap.getSingleton().getExtensionFromMimeType(resolver.getType(uri));
        if (TextUtils.isEmpty(name)) name = "file-" + System.currentTimeMillis() + (type == null ? "" : "." + type);
        AgentChat.Attachment file = new AgentChat.Attachment();
        file.name = name.replaceAll("[/\\\\\\p{Cntrl}]", "_");
        File root = new File(getContext().getCacheDir(), "sending");
        root.mkdirs();
        file.file = new File(Files.createTempDirectory(root.toPath(), "").toFile(), "file");
        try (InputStream in = resolver.openInputStream(uri)) {
            if (in == null) throw new IOException("No content");
            Files.copy(in, file.file.toPath());
        } catch (IOException | RuntimeException e) {
            file.remove();
            throw e;
        }
        return file;
    }

    private void drawFiles() {
        filed.setVisibility(chat.files.isEmpty() ? GONE : VISIBLE);
        for (int i = 0; i < files.getChildCount(); i++) ((LinearLayout) files.getChildAt(i)).getChildAt(2).setEnabled(!chat.sending);
        if (drawn.equals(chat.files)) return;
        drawn = new ArrayList<>(chat.files);
        files.removeAllViews();
        for (AgentChat.Attachment file : drawn) {
            LinearLayout chip = pieces.box(HORIZONTAL);
            chip.setBackground(pieces.shape(pieces.surface, 12));
            chip.setPadding(pieces.dp(8), 0, 0, 0);
            ImageView picture = pieces.picture(R.drawable.ic_file, 20, pieces.faint);
            chip.addView(picture);
            if (AgentRules.isImage(file.name)) chat.list.host.run(() -> PreviewFiles.image(android.graphics.ImageDecoder.createSource(file.file), pieces.dp(32)), image -> {
                picture.clearColorFilter();
                picture.setImageBitmap(image);
                picture.setScaleType(ImageView.ScaleType.CENTER_CROP);
                picture.setLayoutParams(new LayoutParams(pieces.dp(32), pieces.dp(32)));
            }, e -> {});
            TextView name = pieces.oneLine(pieces.text(file.name, 13, pieces.ink), TextUtils.TruncateAt.MIDDLE);
            name.setMaxWidth(pieces.dp(160));
            name.setPadding(pieces.dp(6), 0, 0, 0);
            chip.addView(name);
            ImageButton remove = pieces.icon(R.drawable.ic_x, R.string.close, v -> chat.remove(file));
            remove.setContentDescription(pieces.words(R.string.agents_remove, file.name));
            remove.setPadding(pieces.dp(14), pieces.dp(14), pieces.dp(14), pieces.dp(14));
            remove.setEnabled(!chat.sending);
            chip.addView(remove);
            LayoutParams place = new LayoutParams(-2, pieces.dp(48));
            place.setMarginEnd(pieces.dp(8));
            files.addView(chip, place);
        }
    }

    // Dictation.

    private void listen() {
        trouble = null;
        before = chat.draft.isEmpty() || Character.isWhitespace(chat.draft.charAt(chat.draft.length() - 1)) ? chat.draft : chat.draft + " ";
        written = before;
        listening = true;
        screen.speech.listen(language, (text, end, error) -> {
            if (!listening) return;
            if (!error.isEmpty()) {
                listening = false;
                trouble = error.equals("not-allowed") ? pieces.words(R.string.agents_mic_refused) : pieces.words(R.string.agents_speech_failed, error);
            } else {
                written = before + text;
                chat.draft = written;
                // Android stops after each sentence; the person decides when it is enough.
                if (end) listen();
            }
            draw();
        });
        draw();
    }

    private void mute() {
        if (!listening) return;
        listening = false;
        screen.speech.mute();
        draw();
    }

    private void chooseLanguage() {
        PopupMenu menu = new PopupMenu(getContext(), voiceLanguage, Gravity.END);
        for (String[] one : LANGUAGES) menu.getMenu().add(one[1]).setOnMenuItemClickListener(item -> {
            language = one[0];
            kept().edit().putString("voiceLanguage", language).apply();
            if (listening) {
                screen.speech.mute();
                listen();
            }
            draw();
            return true;
        });
        menu.show();
    }
}
