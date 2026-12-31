package io.github.bangmaple.tailremote;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.FutureTask;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * One open conversation, or the one of a subagent of it. All fields belong to the main thread;
 * the thread that follows the conversation changes them there with `main`.
 */
final class AgentChat {
    private static final class Sent {
        String text;
        long after, at;
        boolean command;
    }

    static final class Subagent {
        final String id, title, model, effort;
        final int context, window;
        final boolean finished;

        Subagent(JSONObject from) {
            id = from.optString("id");
            title = from.optString("title");
            model = from.optString("model");
            effort = from.optString("effort");
            context = from.optInt("context");
            window = from.optInt("window");
            finished = from.optBoolean("finished");
        }
    }

    /** A file for the next message, copied into a folder of its own, because the source may go away. */
    static final class Attachment {
        String name, path;
        File file;

        void remove() {
            file.delete();
            file.getParentFile().delete();
        }
    }

    /** What the agent's screen says. `choices` are {key, label}. */
    static final class Screen {
        final String line, question, conversation, draft;
        final List<String[]> choices = new ArrayList<>();

        Screen(JSONObject from) {
            line = from.optString("line");
            question = from.optString("question");
            conversation = from.optString("conversation");
            draft = from.optString("draft");
            JSONArray all = from.optJSONArray("choices");
            for (int i = 0; all != null && i < all.length(); i++) {
                JSONObject one = all.optJSONObject(i);
                if (one != null) choices.add(new String[] {one.optString("key"), one.optString("label")});
            }
        }

        String asks() {
            StringBuilder all = new StringBuilder(question);
            for (String[] choice : choices) all.append('\0').append(choice[0]).append('\1').append(choice[1]);
            return all.toString();
        }
    }

    final AgentsList list;
    final String id;
    final Subagent subagent;
    private final AgentsHost host;
    private final String path;

    List<AgentRules.Row> rows = new ArrayList<>();
    /** What to say when there is nothing to show. */
    String state;
    boolean older, loading, showsTerminal, sending, answering;
    /** Texts that wait in the agent's own list, and own messages until they are in the conversation. */
    List<String> waiting = new ArrayList<>();
    long since;
    AgentRules.Message retry;
    Screen work;
    List<Subagent> agents = new ArrayList<>();
    /** The running emulators as {id, name}, while the agent works with one. */
    List<String[]> devices = new ArrayList<>();
    String model = "", effort = "";
    int context, window;
    String draft = "", note;
    final List<Attachment> files = new ArrayList<>();
    /** What the agent offers: commands, models, plugins and more. Asking takes about a second, so it is kept until something changes. */
    JSONObject offer;
    /** Told after every change, for the screen that shows it. */
    Runnable changed = () -> {};

    private List<AgentRules.Message> messages = new ArrayList<>();
    private long before, size;
    private String chain = "";
    private List<String> queued = new ArrayList<>();
    private final List<Sent> sent = new ArrayList<>();
    private double rested;
    private boolean usesEmulator;
    private long lookedAt, grewAt, agentsAt;
    private Thread loop;

    AgentChat(AgentsList list, String id, Subagent subagent) {
        this.list = list;
        this.id = id;
        this.subagent = subagent;
        host = list.host;
        path = "/api/agents/sessions/" + id;
    }

    AgentRules.Session session() { return list.session(id); }
    String status() { return session() == null ? "closed" : session().status; }
    boolean busy() { return subagent == null && status().equals("busy"); }

    int percent() {
        AgentRules.Session session = session();
        int used = context > 0 ? context : subagent != null ? subagent.context : session == null ? 0 : session.context;
        int most = window > 0 ? window : subagent != null ? subagent.window : session == null ? 0 : session.window;
        return AgentRules.percent(used, most);
    }

    /** The own messages, oldest first. */
    List<AgentRules.Row> own() {
        List<AgentRules.Row> own = new ArrayList<>();
        for (AgentRules.Row row : rows) if (row.message.role.equals("user") && !row.message.text.isEmpty()) own.add(row);
        return own;
    }

    // Following.

    /** Follows the conversation while it is on the screen: twice a second while its agent runs. */
    void follow(boolean on) {
        // Asked with each drawing, and a new start would throw away what is on its way.
        if (on && loop != null && loop.isAlive()) return;
        if (loop != null) loop.interrupt();
        loop = null;
        AgentRules.Session session = session();
        if (!on || (session != null && !session.agent.equals("claude"))) return;
        loop = new Thread(() -> {
            try {
                while (true) {
                    step();
                    Thread.sleep(main(() -> {
                        drawWaiting();
                        changed.run();
                        return size == 0 || status().equals("closed") ? 3000 : 500;
                    }));
                }
            } catch (InterruptedException e) {
                // The person left the conversation.
            }
        }, "agent chat");
        loop.start();
    }

    private void step() throws InterruptedException {
        if (main(() -> size == 0 && messages.isEmpty())) load(true);
        else followPage();
        if (subagent != null) return;
        long now = System.currentTimeMillis();
        if (main(() -> now - agentsAt >= 3000)) {
            findAgents();
            findDevices();
        }
        look();
    }

    private interface Task<T> { T run(); }

    /** Runs on the main thread and waits for it. */
    private static <T> T main(Task<T> task) throws InterruptedException {
        if (Thread.interrupted()) throw new InterruptedException();
        FutureTask<T> future = new FutureTask<>(task::run);
        AgentsHost.MAIN.post(future);
        try {
            return future.get();
        } catch (ExecutionException e) {
            throw new IllegalStateException(e.getCause());
        }
    }

    private Map<String, String> query(String... pairs) {
        Map<String, String> query = new HashMap<>();
        if (subagent != null) query.put("agent", subagent.id);
        for (int i = 0; i < pairs.length; i += 2) query.put(pairs[i], pairs[i + 1]);
        return query;
    }

    void loadOlder() {
        host.run(() -> {
            load(false);
            return null;
        }, done -> changed.run(), e -> {});
    }

    private void load(boolean first) throws InterruptedException {
        if (main(() -> {
            if (loading || (!first && before <= 0)) return true;
            loading = true;
            changed.run();
            return false;
        })) return;
        try {
            List<AgentRules.Message> found = new ArrayList<>();
            JSONObject newest = null;
            long[] from = {main(() -> before)};
            String next = main(() -> chain);
            // Long stretches of tool output hold no messages, so look a few pages further.
            for (int i = 0; i < 25 && found.size() < 10 && ((first && i == 0) || from[0] > 0); i++) {
                Map<String, String> query = query("before", first && i == 0 ? "0" : String.valueOf(from[0]));
                if (!(first && i == 0) && !next.isEmpty()) query.put("chain", next);
                JSONObject page = host.get(path + "/messages", query, 15000);
                if (first && i == 0) newest = page;
                next = page.optString("chain");
                from[0] = page.optLong("before");
                found.addAll(0, messages(page));
            }
            JSONObject top = newest;
            String last = next;
            main(() -> {
                if (top != null) learn(top);
                chain = last;
                before = from[0];
                add(found);
                if (top != null) size = top.optLong("size");
                older = before > 0;
                state = rows.isEmpty() ? text(R.string.agents_no_messages) : null;
                return null;
            });
        } catch (IOException | JSONException e) {
            // The agent saves a new conversation with its first message.
            main(() -> state = !rows.isEmpty() ? null : list.isNew(id) ? text(R.string.agents_no_messages) : host.problem(e).getMessage());
        } finally {
            // Also when the person left meanwhile, or the next visit could load nothing.
            AgentsHost.MAIN.post(() -> loading = false);
        }
    }

    private static List<AgentRules.Message> messages(JSONObject page) {
        List<AgentRules.Message> all = new ArrayList<>();
        JSONArray some = page.optJSONArray("messages");
        for (int i = 0; some != null && i < some.length(); i++) if (some.optJSONObject(i) != null) all.add(new AgentRules.Message(some.optJSONObject(i)));
        return all;
    }

    private void followPage() throws InterruptedException {
        JSONObject page;
        try {
            page = host.get(path + "/messages", query("before", "0", "seen", String.valueOf(main(() -> size))), 15000);
        } catch (IOException | JSONException e) {
            return;
        }
        List<AgentRules.Message> fresh = page.has("messages") ? messages(page) : null;
        double at = main(() -> {
            AgentRules.Session session = session();
            if (subagent == null && session != null && page.has("status")) session.status = page.optString("status");
            if (fresh != null) {
                size = page.optLong("size");
                learn(page);
                // More was written meanwhile than one page holds: start again from it instead of leaving a gap.
                if (!messages.isEmpty() && !fresh.isEmpty() && page.optLong("before") > messages.get(messages.size() - 1).at) {
                    messages = new ArrayList<>();
                    before = page.optLong("before");
                    chain = page.optString("chain");
                    older = true;
                }
                // Messages that the newest page leaves out were taken back by a rewind.
                if (page.has("chain") && !fresh.isEmpty()) {
                    Set<Long> places = places(fresh);
                    messages.removeIf(m -> m.at >= fresh.get(0).at && !places.contains(m.at));
                }
                add(fresh);
                if (!rows.isEmpty()) state = null;
            }
            double now = page.optDouble("rested", 0);
            if (now <= 0 || now == rested) return 0.0;
            return rested = now;
        });
        // The agent did something without writing it down, such as a rewind in its terminal.
        if (at > 0) try {
            Screen screen = new Screen(host.get(path + "/working"));
            main(() -> {
                long place = AgentRules.rewound(screen.conversation, screen.draft, rows);
                if (place >= 0) drop(place);
                return null;
            });
        } catch (IOException | JSONException e) {
            // The next change shows it.
        }
    }

    private static Set<Long> places(List<AgentRules.Message> some) {
        Set<Long> places = new HashSet<>();
        for (AgentRules.Message message : some) places.add(message.at);
        return places;
    }

    private void add(List<AgentRules.Message> fresh) {
        // A step comes again when its tool has given a picture.
        Set<Long> places = places(fresh);
        messages.removeIf(m -> places.contains(m.at));
        messages.addAll(fresh);
        messages.sort(Comparator.comparingLong(m -> m.at));
        draw();
    }

    private void draw() { rows = AgentRules.rows(AgentRules.tidy(messages, text(R.string.agents_interrupted))); }

    private void drop(long place) {
        messages.removeIf(m -> m.at >= place);
        draw();
    }

    /** Takes over what the newest page says about the running turn. */
    private void learn(JSONObject page) {
        List<AgentRules.Message> all = messages(page), clean = AgentRules.tidy(all, "");
        String[] now = AgentRules.changed(clean);
        model = now[0] != null ? now[0] : page.optString("model");
        effort = now[1] != null ? now[1] : page.optString("effort");
        context = page.optInt("context");
        window = page.optInt("window");
        usesEmulator = page.optBoolean("emulator");
        queued = AgentRules.strings(page.optJSONArray("queue"));
        since = AgentRules.turnStart(clean);
        AgentRules.Message last = all.isEmpty() ? null : all.get(all.size() - 1);
        retry = last != null && last.role.equals("retry") ? last : null;
        grewAt = System.currentTimeMillis();
        sent.removeIf(mine -> {
            for (AgentRules.Message message : clean) {
                if (message.role.equals("user") && message.time >= mine.after && AgentRules.same(message.text.trim(), mine.text)) return true;
            }
            return false;
        });
        drawWaiting();
    }

    private boolean isQueued(String text) {
        for (String one : queued) if (AgentRules.same(one.trim(), text)) return true;
        return false;
    }

    private void drawWaiting() {
        // What is neither in the conversation nor waiting was taken by something else, such as a command that leaves no trace.
        long now = System.currentTimeMillis();
        boolean[] lost = {false};
        sent.removeIf(mine -> {
            boolean gone = mine.at > 0 && now - mine.at > 10_000 && !isQueued(mine.text);
            if (gone && !mine.command) lost[0] = true;
            return gone;
        });
        if (lost[0] && !status().equals("busy") && !status().equals("waiting")) note = text(R.string.agents_not_confirmed);
        waiting = new ArrayList<>(queued);
        for (Sent mine : sent) if (!isQueued(mine.text)) waiting.add(mine.text);
    }

    private void findAgents() throws InterruptedException {
        List<Subagent> found = new ArrayList<>();
        try {
            if (main(() -> {
                agentsAt = System.currentTimeMillis();
                return !status().equals("closed");
            })) {
                JSONArray all = host.get(path + "/agents").optJSONArray("agents");
                for (int i = 0; all != null && i < all.length(); i++) {
                    JSONObject one = all.optJSONObject(i);
                    if (one != null && one.optString("id").matches("[\\w-]{1,64}")) found.add(new Subagent(one));
                }
            }
        } catch (IOException | JSONException e) {
            return;
        }
        found.sort(Comparator.comparing(a -> a.id));
        main(() -> agents = found);
    }

    private void findDevices() throws InterruptedException {
        List<String[]> found = new ArrayList<>();
        try {
            if (main(() -> usesEmulator && !status().equals("closed"))) {
                JSONArray all = host.get("/api/agents/devices").optJSONArray("devices");
                for (int i = 0; all != null && i < all.length(); i++) {
                    JSONObject one = all.optJSONObject(i);
                    if (one != null && one.optString("id").matches("emulator-\\d{1,5}")) found.add(new String[] {one.optString("id"), one.optString("name")});
                }
            }
        } catch (IOException | JSONException e) {
            return;
        }
        main(() -> devices = found);
    }

    /** Reads the agent's words, and its question, from its screen. */
    private void look() throws InterruptedException {
        if (!main(() -> {
            String status = status();
            long now = System.currentTimeMillis();
            if (!status.equals("busy") && !status.equals("waiting")) {
                work = null;
                return false;
            }
            // Reading the screen of another window costs that agent a little, so not while the conversation shows progress.
            if (now - lookedAt < 3000 || (status.equals("busy") && session().elsewhere() && now - grewAt < 5000)) return false;
            lookedAt = now;
            return true;
        })) return;
        try {
            Screen screen = new Screen(host.get(path + "/working"));
            main(() -> {
                if (!status().equals("waiting")) screen.choices.clear();
                return work = screen;
            });
        } catch (IOException | JSONException e) {
            // Asked again in three seconds.
        }
    }

    // Acting.

    private String text(int id) { return host.context.getString(id); }

    /** What the steps at these places did, as {name, text, "cut" or ""}. */
    void tools(List<Long> at, Consumer<List<String[]>> done, Consumer<AgentsHost.Problem> failed) {
        host.run(() -> {
            List<String[]> found = new ArrayList<>();
            for (int i = 0; i < at.size(); i += 50) {
                StringBuilder part = new StringBuilder();
                for (long one : at.subList(i, Math.min(i + 50, at.size()))) part.append(part.length() == 0 ? "" : ",").append(one);
                JSONArray tools = host.get(path + "/tools", query("at", part.toString()), 15000).optJSONArray("tools");
                for (int j = 0; tools != null && j < tools.length(); j++) {
                    JSONObject one = tools.optJSONObject(j);
                    if (one != null) found.add(new String[] {one.optString("name"), one.optString("text"), one.optBoolean("cut") ? "cut" : ""});
                }
            }
            return found;
        }, done, failed);
    }

    /** A picture that a tool gave the agent; `picture` is "place number". */
    byte[] picture(String picture) throws IOException {
        String[] parts = picture.split(" ");
        return host.bytes(path + "/picture", query("at", parts[0], "n", parts[1]), 60000);
    }

    private <T> void noting(AgentsHost.Work<T> work, Runnable done) {
        note = null;
        host.run(work, made -> {
            done.run();
            changed.run();
        }, e -> {
            note = e.getMessage();
            done.run();
            changed.run();
        });
    }

    /** Keys for the agent's terminal. Blocks. */
    void type(String keys) throws IOException, JSONException { host.post(path + "/terminal", new JSONObject().put("input", keys), 15000); }

    /** Claude Code's own keys for this: it leaves what it does and reads the waiting messages. */
    void sendNow() {
        noting(() -> {
            type("\u0018\u0013");
            return null;
        }, () -> {});
    }

    void answer(String key) {
        if (answering || work == null) return;
        answering = true;
        String asked = work.asks();
        noting(() -> {
            // The question may have changed since: a digit must not answer another one.
            if (new Screen(host.get(path + "/working")).asks().equals(asked)) type(key);
            return null;
        }, () -> {
            answering = false;
            lookedAt = 0;
        });
        changed.run();
    }

    /** Sends a message or a command, which waits on the screen until it is in the conversation. */
    void deliver(String text, Runnable done, Consumer<AgentsHost.Problem> failed) {
        Sent mine = new Sent();
        mine.text = text.trim();
        // The computer's clock differs a little.
        mine.after = System.currentTimeMillis() - 60_000;
        mine.command = AgentRules.isCommand(text);
        sent.add(mine);
        drawWaiting();
        changed.run();
        // The computer types one thing after the other, which can take longer than a usual request.
        host.run(() -> host.post(path + (mine.command ? "/command" : "/message"), new JSONObject().put("text", mine.command ? mine.text : text), 60000), ok -> {
            mine.at = System.currentTimeMillis();
            done.run();
            changed.run();
        }, e -> {
            sent.remove(mine);
            drawWaiting();
            failed.accept(e);
            changed.run();
        });
    }

    /** Sends what is in the message box. */
    void send() {
        String typed = draft;
        if (sending || (files.isEmpty() && typed.trim().isEmpty())) return;
        sending = true;
        List<Attachment> all = new ArrayList<>(files);
        noting(() -> {
            for (int i = 0; i < all.size(); i++) {
                Attachment file = all.get(i);
                if (file.path != null) continue;
                String says = all.size() > 1 ? host.context.getString(R.string.agents_sending_files, i + 1, all.size()) : text(R.string.agents_sending_file);
                main(() -> {
                    note = says;
                    changed.run();
                    return null;
                });
                file.path = host.upload(path + "/file", file.name, file.file);
            }
            return main(() -> {
                note = null;
                // It moves to the chat at once and comes back when it could not be sent.
                if (draft.equals(typed)) draft = "";
                List<String> paths = new ArrayList<>();
                for (Attachment file : all) paths.add(file.path);
                deliver(AgentRules.withFiles(typed, paths), () -> {
                    for (Attachment file : all) remove(file);
                }, e -> {
                    note = e.getMessage();
                    draft = typed.isEmpty() || draft.isEmpty() ? typed + draft : typed + "\n" + draft;
                });
                return null;
            });
        }, () -> sending = false);
        changed.run();
    }

    void remove(Attachment file) {
        if (files.remove(file)) file.remove();
        changed.run();
    }

    void offers(Consumer<JSONObject> done, Consumer<AgentsHost.Problem> failed) {
        if (offer != null) {
            done.accept(offer);
            return;
        }
        host.run(() -> host.get(path + "/choices", Map.of(), 60000), found -> done.accept(offer = found), failed);
    }

    void setPlugin(JSONObject plugin, Runnable done, Consumer<AgentsHost.Problem> failed) {
        host.run(() -> host.post(path + "/plugin", new JSONObject().put("plugin", plugin.optString("id")).put("scope", plugin.optString("scope"))
                .put("on", !plugin.optBoolean("on")), 60000), ok -> {
            offer = null;
            done.run();
        }, failed);
    }

    void switchProfile(String folder, Runnable done, Consumer<AgentsHost.Problem> failed) {
        for (Subagent agent : agents) {
            if (agent.finished) continue;
            failed.accept(new AgentsHost.Problem(409, text(R.string.agents_subagents_run)));
            return;
        }
        host.run(() -> host.post(path + "/profile", new JSONObject().put("profile", folder), 60000), ok -> {
            offer = null;
            done.run();
        }, failed);
    }

    /** The ways the agent offers to go back to before this message. */
    void rewindWays(AgentRules.Row row, Consumer<List<String>> done, Consumer<AgentsHost.Problem> failed) {
        JSONObject target = target(row);
        host.run(() -> AgentRules.strings(host.post(path + "/rewind", target, 30000).optJSONArray("choices")), done, failed);
    }

    void rewind(AgentRules.Row row, String way, Runnable done, Consumer<AgentsHost.Problem> failed) {
        JSONObject target = target(row);
        host.run(() -> host.post(path + "/rewind", target.put("choice", way), 30000), ok -> {
            if (way.contains("conversation") && row.message.at >= 0) {
                drop(row.message.at);
                draft = row.message.text;
            }
            done.run();
            changed.run();
        }, failed);
    }

    /** Claude Code lists messages by how they start, so the computer needs the newer ones to count those that look the same. */
    private JSONObject target(AgentRules.Row row) {
        List<String> newer = new ArrayList<>();
        for (AgentRules.Row one : own()) {
            if (!one.message.command && one.message.at > row.message.at) newer.add(one.message.text.substring(0, Math.min(1000, one.message.text.length())));
        }
        return new JSONObject(Map.of("text", row.message.text, "newer", new JSONArray(newer.subList(Math.max(0, newer.size() - 1000), newer.size()))));
    }
}
