package io.github.bangmaple.tailremote;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Calendar;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

public class AgentRulesTest {
    private static List<AgentRules.Message> messages(String json) throws Exception {
        List<AgentRules.Message> all = new ArrayList<>();
        JSONArray list = new JSONArray(json);
        for (int i = 0; i < list.length(); i++) all.add(new AgentRules.Message(list.getJSONObject(i)));
        return AgentRules.tidy(all, "Interrupted");
    }

    @Test
    public void joinsStepsWithoutText() throws Exception {
        List<AgentRules.Row> rows = AgentRules.rows(messages("[{'role':'assistant','tools':['Read'],'at':1,'documents':['/a.pdf']},"
                + "{'role':'assistant','tools':['Read','Bash'],'at':2,'pictures':[{'at':3,'n':1}]},{'role':'retry','at':4},{'role':'assistant','text':'done','at':5}]"));
        assertEquals(2, rows.size());
        assertEquals(Arrays.asList("/a.pdf"), rows.get(0).documents);
        assertEquals(Arrays.asList("3 1"), rows.get(0).pictures);
        assertEquals(Arrays.asList(1L, 2L), rows.get(0).at);
        assertEquals("Read 2 times, Bash", AgentRules.toolText(rows.get(0).tools, "%s %d times"));
    }

    @Test
    public void showsCommandsAsTyped() throws Exception {
        List<AgentRules.Message> all = messages("[{'role':'user','text':'<command-name>/model</command-name><command-args>opus</command-args>'},"
                + "{'role':'user','text':'<local-command-stdout>Set model to \\u001b[1mOpus 5\\u001b[22m and saved</local-command-stdout>'},"
                + "{'role':'user','text':'<local-command-caveat>x</local-command-caveat>'},{'role':'user','text':'[Request interrupted by user]'}]");
        assertEquals(3, all.size());
        assertEquals("/model opus", all.get(0).text);
        assertTrue(all.get(0).command);
        assertEquals("Opus 5", AgentRules.changed(all)[0]);
        assertEquals("Interrupted", all.get(2).text);
    }

    @Test
    public void readsMarkdown() throws Exception {
        List<AgentRules.Block> blocks = AgentRules.blocks("# Title\ntext\nmore\n\n- one\n  goes on\n  2. two\n\n| a | b |\n|---|---|\n| 1 |\n\n```\nx\n```\n---\n> q\n> r");
        StringBuilder kinds = new StringBuilder();
        for (AgentRules.Block block : blocks) kinds.append(block.kind).append(' ');
        assertEquals("HEADING PARAGRAPH ITEM ITEM TABLE CODE LINE QUOTE ", kinds.toString());
        assertEquals("text\nmore", blocks.get(1).text);
        assertEquals("one\ngoes on", blocks.get(2).text);
        assertEquals(1, blocks.get(3).depth);
        assertEquals(Arrays.asList("1", ""), blocks.get(4).table.get(1));
        assertEquals("q\nr", blocks.get(7).text);
    }

    @Test
    public void findsFilesAndLinks() throws Exception {
        assertEquals(Arrays.asList("/w/a b.png", "/w/out/x.pdf", "/tmp/c.docx"),
                AgentRules.files("See `a b.png` and ./out/x.pdf, index.html\n- /tmp/c.docx\nhttps://a.b/c.png", "/w"));
        assertEquals(Arrays.asList("https://a.example/x"), AgentRules.links("https://a.example/x. https://u:p@b.example/ https://local/\n```\nhttps://c.example/\n```"));
        String[] rest = new String[1];
        assertEquals(Arrays.asList("/a.png", "/b.png"), AgentRules.filesOf(AgentRules.withFiles("look ", Arrays.asList("/a.png", "/b.png")), rest));
        assertEquals("look", rest[0]);
    }

    @Test
    public void noticesARewind() throws Exception {
        List<AgentRules.Row> rows = AgentRules.rows(messages("[{'role':'user','text':'Reply only: one','at':1},{'role':'assistant','text':'one','at':2},"
                + "{'role':'user','text':'Reply only: two','at':3},{'role':'assistant','text':'two','at':4}]"));
        assertEquals(-1, AgentRules.rewound("\u276F Reply only: two\n\u25CF two", "", rows));
        assertEquals(3, AgentRules.rewound("\u276F Reply only: one\n\u25CF one", "Reply only: two", rows));
        assertEquals(1, AgentRules.rewound("Claude Code v2", "Reply only: one", rows));
        assertEquals(-1, AgentRules.rewound("", "", rows));
    }

    @Test
    public void sortsSessions() throws Exception {
        Calendar now = Calendar.getInstance();
        now.set(2026, Calendar.DECEMBER, 31, 12, 0, 0);
        double noon = now.getTimeInMillis() / 1000.0;
        List<AgentRules.Session> all = new ArrayList<>();
        for (double age : new double[] {0, 1, 3, 30}) all.add(session("closed", false, noon - age * 86400));
        // It asks whether the folder can be trusted.
        all.add(session("closed", true, noon));
        List<List<AgentRules.Session>> groups = AgentRules.groups(all, "", "", now);
        for (List<AgentRules.Session> group : groups) assertEquals(1, group.size());
        assertEquals(1, AgentRules.groups(all, "live", "", now).get(0).size());
        assertTrue(AgentRules.groups(all, "", "nothing", now).stream().allMatch(List::isEmpty));
        assertTrue(AgentRules.known(all.get(0)));
        all.get(0).id = "../x";
        assertFalse(AgentRules.known(all.get(0)));
    }

    private static AgentRules.Session session(String status, boolean terminal, double updated) throws Exception {
        return new AgentRules.Session(new JSONObject().put("id", "446ac11b-6225-4a1d-98e1-da93b623855e").put("agent", "claude").put("title", "T").put("cwd", "/home/me/app")
                .put("status", status).put("terminal", terminal).put("updated", updated));
    }

    @Test
    public void saysNumbers() throws Exception {
        assertEquals("1m 31s", AgentRules.duration(91_000));
        assertEquals("543k", AgentRules.tokens(543_210));
        assertEquals("1M", AgentRules.tokens(1_000_000));
        assertEquals("1.2M", AgentRules.tokens(1_234_000));
        assertEquals(1, AgentRules.matching(new JSONArray("[{'name':'model'},{'name':'xmo'},{'name':'effort'}]"), "/mod").size());
        assertEquals("model", AgentRules.matching(new JSONArray("[{'name':'xmo'},{'name':'model'}]"), "/mo").get(0).getString("name"));
    }
}
