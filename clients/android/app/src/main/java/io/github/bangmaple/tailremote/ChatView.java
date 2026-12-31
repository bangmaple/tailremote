package io.github.bangmaple.tailremote;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.net.Uri;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.Menu;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.PopupMenu;
import android.widget.TextView;
import java.util.List;

/** One conversation: its messages or its terminal, and the message box. */
final class ChatView extends LinearLayout implements Transcript.Actions {
    private final AgentsScreen screen;
    private final Pieces pieces;
    private final AgentChat chat;
    private final AgentSheets sheets;
    private final View back;
    private final TextView title, state;
    private final Ring ring;
    private final ImageButton talk;
    private final FrameLayout body;
    private final Transcript transcript;
    private final Composer composer;
    private final TextView resume;
    private TerminalView terminal;
    private boolean shown, resuming;

    ChatView(AgentsScreen screen, AgentChat chat) {
        super(screen.pieces.activity);
        this.screen = screen;
        this.chat = chat;
        pieces = screen.pieces;
        sheets = new AgentSheets(screen, chat);
        setOrientation(VERTICAL);

        LinearLayout head = pieces.box(HORIZONTAL);
        back = pieces.icon(R.drawable.ic_chevron_left, R.string.back, v -> screen.back());
        head.addView(back);
        LinearLayout names = pieces.box(VERTICAL);
        names.setPadding(pieces.dp(8), 0, pieces.dp(4), 0);
        title = pieces.oneLine(pieces.text("", 16, pieces.ink), TextUtils.TruncateAt.END);
        title.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        title.setAccessibilityHeading(true);
        state = pieces.oneLine(pieces.text("", 12, pieces.faint), TextUtils.TruncateAt.MIDDLE);
        names.addView(title);
        names.addView(state);
        head.addView(names, Pieces.rest());
        ring = new Ring(pieces);
        ring.setOnClickListener(v -> sheets.settings());
        head.addView(ring, new LayoutParams(pieces.dp(44), pieces.dp(44)));
        talk = pieces.icon(R.drawable.ic_message_square, R.string.agents_chat, v -> showTerminal(false));
        head.addView(talk);
        head.addView(pieces.icon(R.drawable.ic_ellipsis, R.string.more, this::more));
        addView(head, new LayoutParams(-1, pieces.dp(52)));

        body = new FrameLayout(getContext());
        addView(body, new LayoutParams(-1, 0, 1));
        transcript = new Transcript(pieces, chat, this);
        body.addView(transcript, new FrameLayout.LayoutParams(-1, -1));
        composer = new Composer(screen, chat, sheets, transcript::toEnd);
        addView(composer, new LayoutParams(-1, -2));
        resume = pieces.button(R.string.agents_resume, true, this::resume);
        LayoutParams place = new LayoutParams(-1, -2);
        place.setMargins(pieces.dp(16), pieces.dp(8), pieces.dp(16), pieces.dp(12));
        addView(resume, place);
        draw();
    }

    String id() { return chat.id; }

    void show(boolean on) {
        shown = on;
        chat.changed = on ? this::draw : () -> {};
        if (!on) composer.leave();
        draw();
        if (!on) transcript.leave();
    }

    void attach(List<Uri> files) { composer.attach(files); }

    private boolean isClaude() { return chat.session() == null || chat.session().agent.equals("claude"); }

    void draw() {
        AgentRules.Session session = chat.session();
        boolean running = session != null && session.running();
        boolean inTerminal = running && (!isClaude() || chat.showsTerminal);
        chat.follow(shown && !inTerminal);

        back.setVisibility(screen.wide() ? GONE : VISIBLE);
        title.setText(session == null ? "" : session.name());
        state.setText(session == null ? "" : screen.state(session) + "  " + session.folder());
        state.setTextColor(pieces.status(chat.status()));
        ring.set(chat.percent());
        ring.setVisibility(chat.percent() < 0 || inTerminal ? GONE : VISIBLE);
        talk.setVisibility(inTerminal && isClaude() ? VISIBLE : GONE);

        if (inTerminal && terminal == null) {
            terminal = new TerminalView(pieces, chat);
            body.addView(terminal, new FrameLayout.LayoutParams(-1, -1));
        } else if (!inTerminal && terminal != null) {
            terminal.show(false);
            body.removeView(terminal);
            terminal = null;
        }
        if (terminal != null) terminal.show(shown);
        transcript.setVisibility(inTerminal ? GONE : VISIBLE);
        if (!inTerminal) transcript.draw();
        composer.setVisibility(running && !inTerminal ? VISIBLE : GONE);
        if (running && !inTerminal) composer.draw();
        // A conversation that just started is not in the list yet.
        resume.setVisibility(session != null && !running ? VISIBLE : GONE);
        Pieces.enable(resume, !resuming);
    }

    private void showTerminal(boolean on) {
        chat.showsTerminal = on;
        draw();
    }

    private void resume() {
        AgentRules.Session session = chat.session();
        if (session == null || resuming) return;
        resuming = true;
        draw();
        screen.list.resume(session, () -> {
            resuming = false;
            draw();
        }, e -> {
            resuming = false;
            draw();
            pieces.failed(e);
        });
    }

    private void more(View from) {
        PopupMenu popup = new PopupMenu(getContext(), from, Gravity.END);
        Menu menu = popup.getMenu();
        AgentRules.Session session = chat.session();
        if (session != null && session.running() && isClaude() && !chat.showsTerminal) AgentsScreen.item(menu, R.string.agents_terminal, () -> showTerminal(true));
        if (!chat.agents.isEmpty()) menu.add(pieces.words(R.string.agents_subagents_n, chat.agents.size())).setOnMenuItemClickListener(item -> {
            subagents();
            return true;
        });
        screen.changes(menu, chat.id);
        popup.show();
    }

    // What the messages ask for.

    @Override public void rewind(AgentRules.Row row) { sheets.rewind(row); }
    @Override public void subagents() { sheets.subagents(); }
    @Override public void terminal() { showTerminal(true); }
    @Override public Overlay over() { return screen.over(); }

    /** How full the context window is. */
    static final class Ring extends View {
        private final Pieces pieces;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private int percent = -1;

        Ring(Pieces pieces) {
            super(pieces.activity);
            this.pieces = pieces;
            setBackground(pieces.touch(null, 22));
        }

        void set(int percent) {
            if (this.percent == percent) return;
            this.percent = percent;
            setContentDescription(pieces.words(R.string.agents_context) + " " + percent + "%");
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float x = getWidth() / 2f, y = getHeight() / 2f, round = pieces.dp(12);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(pieces.dp(2.5f));
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setColor(pieces.raised);
            canvas.drawCircle(x, y, round, paint);
            paint.setColor(percent < 80 ? pieces.busy : Pieces.ORANGE);
            canvas.drawArc(x - round, y - round, x + round, y + round, -90, 3.6f * Math.max(0, Math.min(100, percent)), false, paint);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(pieces.ink);
            paint.setTextAlign(Paint.Align.CENTER);
            paint.setTextSize(pieces.dp(10));
            canvas.drawText(String.valueOf(percent), x, y + pieces.dp(3.5f), paint);
        }
    }
}
