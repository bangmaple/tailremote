package io.github.bangmaple.tailremote;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import java.util.List;
import org.json.JSONException;
import org.json.JSONObject;
import org.junit.Test;

public class AskTest {
    private static final String ID = "0123456789abcdef0123456789abcdef";

    private static List<Ask> parse(String ask) throws JSONException {
        return Ask.parse(new JSONObject("{\"asks\":[{\"id\":\"" + ID + "\",\"name\":\"repo\"," + ask + "}]}"));
    }

    @Test
    public void allowsOnlyWhatIsShownInFull() throws JSONException {
        Ask ask = parse("\"tool\":\"Bash\",\"text\":\"rm a\\n\u202Erm b\",\"cut\":false").get(0);
        assertEquals("Bash: rm a\nrm b", ask.summary());
        assertFalse(ask.allowsQuickly());
        assertTrue(parse("\"tool\":\"Bash\",\"text\":\"rm a\"").get(0).allowsQuickly());
        assertFalse(parse("\"tool\":\"Bash\",\"text\":\"rm a\",\"cut\":true").get(0).allowsQuickly());
        assertFalse(parse("\"tool\":\"Bash\",\"text\":\"" + "a".repeat(151) + "\"").get(0).allowsQuickly());
    }

    @Test
    public void answersEveryQuestionWithItsLabels() throws JSONException {
        Ask ask = parse("\"tool\":\"AskUserQuestion\",\"questions\":["
                + "{\"question\":\"Which?\",\"options\":[{\"label\":\"Red\"},{\"label\":\"Blue\"}]},"
                + "{\"question\":\"Parts?\",\"multiSelect\":true,\"options\":[{\"label\":\"A\"},{\"label\":\"B\"}]}]").get(0);
        assertFalse(ask.single());
        String one = "\"tool\":\"AskUserQuestion\",\"questions\":[{\"question\":\"%s\",\"options\":[{\"label\":\"Red\"}]}]";
        assertTrue(parse(String.format(one, "Which?")).get(0).answersQuickly());
        assertFalse(parse(String.format(one, "a".repeat(241))).get(0).answersQuickly());
        JSONObject answers = new JSONObject(ask.answers(List.of(List.of(1), List.of(0, 1)), List.of("", "C"))).getJSONObject("answers");
        assertEquals("Blue", answers.getString("Which?"));
        assertEquals("[\"A\",\"B\",\"C\"]", answers.getJSONArray("Parts?").toString());
        assertEquals("Which?\n1. Red\n2. Blue\nParts?\n1. A\n2. B", ask.summary());
        answers = new JSONObject(ask.answers(List.of(List.of(), List.of(0)), List.of("Green", ""))).getJSONObject("answers");
        assertEquals("Green", answers.getString("Which?"));
    }

    @Test
    public void skipsWhatItCannotAnswer() throws JSONException {
        assertTrue(parse("\"tool\":\"AskUserQuestion\"").isEmpty());
        assertTrue(Ask.parse(new JSONObject("{\"asks\":[{\"id\":\"../x\",\"tool\":\"Bash\"},4]}")).isEmpty());
        assertTrue(Ask.parse(new JSONObject("{}")).isEmpty());
    }
}
