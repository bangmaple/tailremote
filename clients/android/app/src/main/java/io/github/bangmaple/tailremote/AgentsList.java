package io.github.bangmaple.tailremote;

import android.content.Context;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** The conversations on one computer. It stays in memory with its open conversation when the screen closes. Main thread only. */
final class AgentsList {
    private static final Map<String, AgentsList> KEPT = new HashMap<>();

    static AgentsList of(Context context, Computers.Computer computer) {
        // The texts of the problems follow the language of the app.
        Context app = MainActivity.localized(context.getApplicationContext());
        String key = Address.origin(computer.address) + " " + app.getResources().getConfiguration().getLocales().get(0);
        AgentsList list = KEPT.computeIfAbsent(key, k -> new AgentsList(app, computer));
        list.computer = computer;
        return list;
    }

    final AgentsHost host;
    Computers.Computer computer;
    List<AgentRules.Session> sessions = new ArrayList<>();
    /** The ids of the installed agents, and Claude's profiles as {name, folder}. */
    List<String> installed = new ArrayList<>();
    List<String[]> profiles = new ArrayList<>();
    String problem, selection, filter = "", search = "";
    boolean loaded, off;
    /** Told after every change, for the screen that shows it. */
    Runnable changed = () -> {};
    /** A new conversation is not in the list until the agent saves it. */
    private AgentRules.Session started;
    private final Map<String, AgentChat> chats = new HashMap<>();
    private final Runnable turn = this::refresh;
    private boolean on, asking;

    private AgentsList(Context context, Computers.Computer computer) {
        this.computer = computer;
        host = new AgentsHost(context, computer);
    }

    /** Folders that were used before, newest first. */
    List<String> folders() {
        List<AgentRules.Session> sorted = new ArrayList<>(sessions);
        sorted.sort(Comparator.comparingDouble(s -> -s.updated));
        LinkedHashSet<String> all = new LinkedHashSet<>();
        for (AgentRules.Session session : sorted) all.add(session.cwd);
        return new ArrayList<>(all);
    }

    AgentRules.Session session(String id) {
        for (AgentRules.Session session : sessions) if (session.id.equals(id)) return session;
        return started != null && started.id.equals(id) ? started : null;
    }

    boolean isNew(String id) { return started != null && session(id) == started; }

    AgentChat chat(String id) { return chats.computeIfAbsent(id, i -> new AgentChat(this, i, null)); }

    /** Looks every three seconds while its screen is open. */
    void follow(boolean on) {
        this.on = on;
        AgentsHost.MAIN.removeCallbacks(turn);
        if (!on) return;
        host.again();
        refresh();
    }

    void refresh() {
        AgentsHost.MAIN.removeCallbacks(turn);
        if (asking) return;
        asking = true;
        host.run(() -> new JSONObject[] {host.get("/api/agents"), host.get("/api/agents/sessions")}, found -> {
            take(found[0].optJSONArray("agents"), found[1].optJSONArray("sessions"));
            problem = null;
            off = false;
            looked();
        }, e -> {
            problem = e.getMessage();
            off = e.status == 403 && problem != null && problem.startsWith("Turned off");
            if (off) sessions = new ArrayList<>();
            looked();
        });
    }

    private void looked() {
        asking = false;
        loaded = true;
        if (on) AgentsHost.MAIN.postDelayed(turn, 3000);
        changed.run();
    }

    private void take(JSONArray programs, JSONArray list) {
        installed = new ArrayList<>();
        profiles = new ArrayList<>();
        for (int i = 0; programs != null && i < programs.length(); i++) {
            JSONObject program = programs.optJSONObject(i);
            if (program == null) continue;
            String id = program.optString("id");
            if (program.optBoolean("installed") && AgentRules.NAMES.containsKey(id)) installed.add(id);
            JSONArray some = id.equals("claude") ? program.optJSONArray("profiles") : null;
            for (int j = 0; some != null && j < some.length(); j++) {
                JSONObject profile = some.optJSONObject(j);
                if (profile != null) profiles.add(new String[] {profile.optString("name"), profile.optString("dir")});
            }
        }
        List<AgentRules.Session> found = new ArrayList<>();
        for (int i = 0; list != null && i < list.length(); i++) {
            JSONObject one = list.optJSONObject(i);
            if (one == null) continue;
            AgentRules.Session session = new AgentRules.Session(one);
            if (AgentRules.known(session)) found.add(session);
        }
        sessions = found;
    }

    void turnOn(Consumer<AgentsHost.Problem> failed) {
        host.run(() -> host.post("/api/settings", new JSONObject().put("agents", true), 15000), done -> refresh(), failed);
    }

    void start(String agent, String profile, String folder, Runnable done, Consumer<AgentsHost.Problem> failed) {
        host.run(() -> {
            AgentRules.Session made = new AgentRules.Session();
            made.id = host.post("/api/agents/sessions", new JSONObject().put("agent", agent).put("profile", profile).put("cwd", folder), 15000).optString("id");
            made.agent = agent;
            made.title = host.context.getString(R.string.agents_new);
            made.cwd = folder;
            made.status = "idle";
            made.model = made.effort = "";
            made.terminal = true;
            if (!AgentRules.known(made)) throw new AgentsHost.Problem(200, host.context.getString(R.string.agents_unknown_answer));
            return made;
        }, made -> {
            started = made;
            // It may ask something first, such as whether the folder can be trusted.
            chat(made.id).showsTerminal = agent.equals("claude");
            selection = made.id;
            done.run();
            changed.run();
        }, failed);
    }

    /** The folder of a saved conversation belongs to every profile; the first one can resume it. */
    void resume(AgentRules.Session session, Runnable done, Consumer<AgentsHost.Problem> failed) {
        String profile = profiles.isEmpty() ? "" : profiles.get(0)[1];
        host.run(() -> host.post("/api/agents/sessions", new JSONObject().put("profile", profile).put("id", session.id).put("cwd", session.cwd), 15000), reply -> {
            done.run();
            // Until the next look at the list, so that a second tap cannot start it again.
            AgentRules.Session now = session(session.id);
            if (now != null) {
                now.terminal = true;
                now.status = "idle";
            }
            chat(session.id).showsTerminal = true;
            changed.run();
        }, failed);
    }

    /** rename (with a title), show, stop or delete. */
    void change(AgentRules.Session session, String action, String title, Consumer<AgentsHost.Problem> failed) {
        host.run(() -> host.post("/api/agents/sessions/" + session.id + "/" + action, title == null ? new JSONObject() : new JSONObject().put("title", title), 15000), done -> {
            if (action.equals("stop") || action.equals("delete")) {
                if (started != null && started.id.equals(session.id)) started = null;
                if (session.id.equals(selection)) selection = null;
                AgentChat chat = chats.remove(session.id);
                if (chat != null) chat.follow(false);
            }
            changed.run();
            refresh();
        }, failed);
    }
}
