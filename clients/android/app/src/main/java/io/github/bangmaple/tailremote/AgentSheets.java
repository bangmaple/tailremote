package io.github.bangmaple.tailremote;

import android.text.TextUtils;
import android.text.format.DateUtils;
import android.view.Menu;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.PopupMenu;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** What opens over a conversation: settings of the agent, earlier messages, ways back, subagents. */
final class AgentSheets {
    private interface Act { void run(Runnable done, Consumer<AgentsHost.Problem> failed); }

    private final AgentsScreen screen;
    private final Pieces pieces;
    private final AgentChat chat;
    private Pieces.Sheet sheet;

    AgentSheets(AgentsScreen screen, AgentChat chat) {
        this.screen = screen;
        this.chat = chat;
        pieces = screen.pieces;
    }

    /** `done` runs only while the sheet it was asked for is still open. */
    private <T> Consumer<T> here(Consumer<T> done) {
        Pieces.Sheet now = sheet;
        return value -> { if (sheet == now && now.open()) done.accept(value); };
    }

    private void wait(LinearLayout page) {
        LinearLayout.LayoutParams place = new LinearLayout.LayoutParams(pieces.dp(32), pieces.dp(32));
        place.gravity = android.view.Gravity.CENTER_HORIZONTAL;
        place.setMargins(0, pieces.dp(24), 0, pieces.dp(24));
        page.addView(pieces.wheel(32), place);
    }

    /** Runs a change and closes the sheet, because the result shows in the conversation. */
    private void act(LinearLayout page, Act act) {
        Pieces.enable(page, false);
        act.run(() -> {
            chat.offer = null;
            here(x -> sheet.close()).accept(null);
        }, here(e -> {
            Pieces.enable(page, true);
            pieces.failed(e);
        }));
    }

    private void send(LinearLayout page, String command) { act(page, (done, failed) -> chat.deliver(command, done, failed)); }

    private static List<JSONObject> all(JSONObject from, String name) {
        List<JSONObject> all = new ArrayList<>();
        JSONArray some = from.optJSONArray(name);
        for (int i = 0; some != null && i < some.length(); i++) if (some.optJSONObject(i) != null) all.add(some.optJSONObject(i));
        return all;
    }

    // Settings.

    void settings() {
        sheet = screen.openSheet();
        drawSettings();
    }

    private LinearLayout sub(int title) { return sheet.page(pieces.words(title), this::drawSettings); }

    private void drawSettings() {
        LinearLayout page = sheet.page(pieces.words(R.string.agents_settings), null);
        AgentRules.Session session = chat.session();
        int used = chat.context > 0 || session == null ? chat.context : session.context, most = chat.window > 0 || session == null ? chat.window : session.window;
        if (chat.percent() >= 0) pieces.row(pieces.group(page), R.drawable.ic_activity, pieces.words(R.string.agents_context), null,
                pieces.words(R.string.agents_context_of, AgentRules.tokens(used), AgentRules.tokens(most), chat.percent()), null);
        LinearLayout rest = pieces.box(LinearLayout.VERTICAL);
        page.addView(rest);
        if (chat.offer == null) wait(rest);
        chat.offers(here(offer -> {
            if (rest.getParent() == null || !rest.isAttachedToWindow()) return;
            rest.removeAllViews();
            fillSettings(rest, offer);
        }), here(e -> {
            rest.removeAllViews();
            pieces.note(rest, e.getMessage(), pieces.red);
        }));
    }

    private String model() { return !chat.model.isEmpty() || chat.session() == null ? chat.model : chat.session().model; }
    private String effort() { return !chat.effort.isEmpty() || chat.session() == null ? chat.effort : chat.session().effort; }

    private String count(List<JSONObject> some) {
        int on = 0;
        for (JSONObject one : some) if (one.optBoolean("on")) on++;
        return pieces.words(R.string.agents_on_of, on, some.size());
    }

    private void fillSettings(LinearLayout page, JSONObject offer) {
        List<JSONObject> models = all(offer, "models"), servers = all(offer, "mcp"), plugins = all(offer, "plugins");
        LinearLayout group = pieces.group(page);
        pieces.leads(group, R.drawable.ic_sparkles, pieces.words(R.string.agents_model), model(), () -> {
            LinearLayout list = sub(R.string.agents_model), some = pieces.group(list);
            for (JSONObject one : models) pieces.option(some, one.optString("name"), one.optString("text"), one.optString("name").equals(model()), () -> send(list, "/model " + one.optString("value")));
            pieces.note(list, pieces.words(R.string.agents_new_too), pieces.faint);
        });
        pieces.leads(group, R.drawable.ic_gauge, pieces.words(R.string.agents_effort), effort(), () -> {
            LinearLayout list = sub(R.string.agents_effort), some = pieces.group(list);
            List<String> efforts = new ArrayList<>(efforts(models, model()));
            efforts.add("auto");
            for (String one : efforts) pieces.option(some, one, null, one.equals(effort()), () -> send(list, "/effort " + one));
            pieces.note(list, pieces.words(R.string.agents_new_too), pieces.faint);
        });
        group = pieces.group(page);
        pieces.leads(group, R.drawable.ic_server, pieces.words(R.string.agents_mcp), count(servers), () -> {
            LinearLayout list = sub(R.string.agents_mcp), some = pieces.group(list);
            for (JSONObject one : servers) {
                String name = one.optString("name");
                boolean on = one.optBoolean("on");
                View[] row = new View[1];
                row[0] = pieces.row(some, 0, name, null, pieces.words(on ? R.string.on : R.string.off), () -> {
                    PopupMenu menu = new PopupMenu(screen.getContext(), row[0], android.view.Gravity.END);
                    AgentsScreen.item(menu.getMenu(), on ? R.string.agents_turn_off : R.string.agents_turn_on, () -> send(list, "/mcp " + (on ? "disable " : "enable ") + name));
                    if (on) AgentsScreen.item(menu.getMenu(), R.string.agents_reconnect, () -> send(list, "/mcp reconnect " + name));
                    menu.show();
                });
            }
        });
        pieces.leads(group, R.drawable.ic_plug, pieces.words(R.string.agents_plugins), count(plugins), () -> drawPlugins(plugins));
        pieces.leads(group, R.drawable.ic_book_open, pieces.words(R.string.agents_skills), null, () -> {
            LinearLayout list = sub(R.string.agents_skills);
            pieces.row(pieces.group(list), R.drawable.ic_terminal, pieces.words(R.string.agents_skills_switch), pieces.words(R.string.agents_skills_there), null, () -> act(list, (done, failed) -> chat.deliver("/skills", () -> {
                chat.showsTerminal = true;
                done.run();
                chat.changed.run();
            }, failed)));
            LinearLayout some = pieces.group(list);
            for (JSONObject one : all(offer, "commands")) if (!one.optBoolean("builtin")) pieces.row(some, 0, "/" + one.optString("name"), one.optString("text"), null, () -> {
                chat.draft = "/" + one.optString("name") + " ";
                sheet.close();
                chat.changed.run();
            });
        });
        group = pieces.group(page);
        pieces.leads(group, R.drawable.ic_settings, pieces.words(R.string.agents_config), "/config", () -> drawConfig(all(offer, "config")));
        String now = offer.optString("profile"), called = now;
        for (String[] one : chat.list.profiles) if (one[1].equals(now)) called = one[0];
        pieces.leads(group, R.drawable.ic_user, pieces.words(R.string.agents_profile), called, () -> {
            LinearLayout list = sub(R.string.agents_profile), some = pieces.group(list);
            for (String[] one : chat.list.profiles) pieces.option(some, one[0], null, one[1].equals(now), () -> {
                if (!one[1].equals(now)) pieces.dialog(0).setTitle(pieces.words(R.string.agents_switch_ask, one[0])).setMessage(R.string.agents_switch_note)
                        .setPositiveButton(R.string.agents_switch, (dialog, which) -> act(list, (done, failed) -> chat.switchProfile(one[1], done, failed))).show();
            });
        });
    }

    /** The efforts of the running model, or of any that has some. */
    static List<String> efforts(List<JSONObject> models, String running) {
        List<String> some = Collections.emptyList();
        for (JSONObject one : models) {
            List<String> has = AgentRules.strings(one.optJSONArray("efforts"));
            if (one.optString("name").equals(running)) return has;
            if (some.isEmpty()) some = has;
        }
        for (JSONObject one : models) if (!running.isEmpty() && running.toLowerCase(Locale.ROOT).startsWith(one.optString("value"))) return AgentRules.strings(one.optJSONArray("efforts"));
        return some;
    }

    private void drawPlugins(List<JSONObject> plugins) {
        LinearLayout list = sub(R.string.agents_plugins), some = pieces.group(list);
        for (JSONObject one : plugins) pieces.toggle(some, one.optString("id"), one.optString("scope"), one.optBoolean("on"), () -> {
            Pieces.enable(list, false);
            chat.setPlugin(one, () -> {
                try {
                    one.put("on", !one.optBoolean("on"));
                } catch (JSONException e) {
                    throw new IllegalStateException(e);
                }
                here(x -> drawPlugins(plugins)).accept(null);
            }, here(e -> {
                drawPlugins(plugins);
                pieces.failed(e);
            }));
        });
    }

    private void drawConfig(List<JSONObject> config) {
        LinearLayout list = sub(R.string.agents_config), some = pieces.group(list);
        for (JSONObject one : config) {
            String key = one.optString("key");
            List<String> values = AgentRules.strings(one.optJSONArray("values"));
            View[] row = new View[1];
            row[0] = pieces.row(some, 0, key, values.isEmpty() ? null : TextUtils.join(", ", values), null, () -> {
                if (values.isEmpty()) {
                    pieces.ask(key, R.string.agents_value, "", value -> send(list, "/config " + key + "=" + value));
                    return;
                }
                PopupMenu popup = new PopupMenu(screen.getContext(), row[0], android.view.Gravity.END);
                Menu menu = popup.getMenu();
                for (String value : values) menu.add(value).setOnMenuItemClickListener(item -> {
                    send(list, "/config " + key + "=" + value);
                    return true;
                });
                popup.show();
            });
        }
    }

    // The person's own messages, newest first.

    void earlier() {
        sheet = screen.openSheet();
        drawEarlier();
    }

    private void drawEarlier() {
        LinearLayout page = sheet.page(pieces.words(R.string.agents_earlier), null);
        List<AgentRules.Row> own = new ArrayList<>(chat.own());
        Collections.reverse(own);
        if (own.isEmpty() && !chat.older) pieces.note(page, pieces.words(R.string.agents_no_messages), pieces.faint);
        if (!own.isEmpty()) {
            LinearLayout group = pieces.group(page);
            long now = System.currentTimeMillis();
            for (AgentRules.Row row : own) {
                String when = row.message.time <= 0 ? null : DateUtils.getRelativeTimeSpanString(Math.min(now, row.message.time), now, DateUtils.MINUTE_IN_MILLIS).toString();
                pieces.leads(group, 0, two(row.message.text), when, () -> drawMessage(row));
            }
        }
        if (chat.older) {
            TextView[] more = new TextView[1];
            more[0] = pieces.button(R.string.agents_load_older, false, () -> {
                more[0].setEnabled(false);
                more[0].setText(R.string.agents_loading);
                int had = own.size();
                chat.loadOlder();
                again(had, 0);
            });
            page.addView(more[0]);
        }
    }

    /** Draws again once older messages are here. */
    private void again(int had, int turn) {
        Pieces.Sheet now = sheet;
        AgentsHost.MAIN.postDelayed(() -> {
            if (sheet != now || !now.open()) return;
            if (!chat.loading || chat.own().size() != had || turn > 100) drawEarlier();
            else again(had, turn + 1);
        }, 200);
    }

    private static String two(String text) {
        String line = text.trim().replaceAll("\\s+", " ");
        return line.length() > 90 ? line.substring(0, line.offsetByCodePoints(0, line.codePointCount(0, 89))) + "…" : line;
    }

    private void drawMessage(AgentRules.Row row) {
        LinearLayout page = sheet.page(pieces.words(R.string.agents_message), this::drawEarlier);
        TextView text = pieces.text(row.message.text, 15, pieces.ink);
        text.setMaxLines(12);
        text.setEllipsize(TextUtils.TruncateAt.END);
        text.setPadding(pieces.dp(4), 0, pieces.dp(4), pieces.dp(12));
        page.addView(text);
        LinearLayout group = pieces.group(page);
        pieces.row(group, R.drawable.ic_rotate_cw, pieces.words(R.string.agents_again), null, null, () -> {
            sheet.close();
            Transcript.again(chat, row);
        });
        pieces.row(group, R.drawable.ic_pencil, pieces.words(R.string.agents_edit), null, null, () -> {
            chat.draft = row.message.text;
            sheet.close();
            chat.changed.run();
        });
        if (!row.message.command) pieces.leads(group, R.drawable.ic_undo_2, pieces.words(R.string.agents_rewind_to), null, () -> drawRewind(row, () -> drawMessage(row)));
    }

    // Going back.

    void rewind(AgentRules.Row row) {
        sheet = screen.openSheet();
        drawRewind(row, null);
    }

    private void drawRewind(AgentRules.Row row, Runnable back) {
        LinearLayout page = sheet.page(pieces.words(R.string.agents_rewind), back);
        TextView text = pieces.text(row.message.text, 14, pieces.faint);
        text.setMaxLines(6);
        text.setEllipsize(TextUtils.TruncateAt.END);
        text.setPadding(pieces.dp(4), 0, pieces.dp(4), pieces.dp(12));
        page.addView(text);
        LinearLayout ways = pieces.box(LinearLayout.VERTICAL);
        page.addView(ways);
        wait(ways);
        chat.rewindWays(row, here(some -> {
            ways.removeAllViews();
            LinearLayout group = pieces.group(ways);
            for (String way : some) pieces.row(group, 0, way, null, null, () -> act(ways, (done, failed) -> chat.rewind(row, way, done, failed)));
        }), here(e -> {
            ways.removeAllViews();
            pieces.note(ways, e.getMessage(), pieces.red);
        }));
    }

    // Subagents.

    void subagents() {
        sheet = screen.openSheet();
        drawSubagents();
    }

    private void drawSubagents() {
        LinearLayout page = sheet.page(pieces.words(R.string.agents_subagents), null);
        if (chat.agents.isEmpty()) {
            pieces.note(page, pieces.words(R.string.agents_no_subagents), pieces.faint);
            return;
        }
        LinearLayout group = pieces.group(page);
        for (AgentChat.Subagent agent : chat.agents) {
            List<String> note = new ArrayList<>();
            note.add(pieces.words(agent.finished ? R.string.agents_done : R.string.agents_working));
            for (String one : new String[] {agent.model, agent.effort}) if (!TextUtils.isEmpty(one)) note.add(one);
            pieces.row(group, agent.finished ? R.drawable.ic_check : R.drawable.ic_activity, agent.title.isEmpty() ? agent.id : agent.title, TextUtils.join(", ", note), null, () -> drawSubagent(agent));
        }
    }

    private void drawSubagent(AgentChat.Subagent agent) {
        AgentChat own = new AgentChat(chat.list, chat.id, agent);
        Transcript[] view = new Transcript[1];
        Runnable leave = () -> {
            own.changed = () -> {};
            own.follow(false);
            view[0].leave();
            sheet.closed = () -> {};
        };
        sheet.page(agent.title.isEmpty() ? agent.id : agent.title, () -> {
            leave.run();
            // The full height belongs to the messages only.
            sheet.close();
            subagents();
        });
        view[0] = new Transcript(pieces, own, new Transcript.Actions() {
            @Override public void rewind(AgentRules.Row row) {}
            @Override public void subagents() {}
            @Override public void terminal() {}
            @Override public Overlay over() { return screen.over(); }
        });
        sheet.fill(view[0]);
        sheet.closed = leave;
        own.changed = view[0]::draw;
        own.follow(true);
    }
}
