package io.github.bangmaple.tailremote;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import java.util.Map;
import org.junit.Test;

public class AiTest {
    private static Map<String, Object> session(String state) {
        return Map.of("id", "s1", "name", "Claude", "state", state);
    }

    @Test
    public void showsAWaitingSessionOrAnOpenQuestion() {
        Ai.Prompt prompt = Ai.prompt(Map.of("mode", "ask", "session", session("waiting")));
        assertEquals("s1", prompt.id);
        assertEquals("Claude", prompt.name);
        assertNull(prompt.question);
        prompt = Ai.prompt(Map.of("mode", "on", "session", session("active"), "ask", Map.of("id", "q1", "text", "Delete\nit?")));
        assertEquals("q1", prompt.id);
        assertEquals("Delete it?", prompt.question);
    }

    @Test
    public void showsNothingOtherwise() {
        assertNull(Ai.prompt(null));
        assertNull(Ai.prompt(Map.of()));
        assertNull(Ai.prompt(Map.of("mode", "on", "session", session("active"))));
        assertNull(Ai.prompt(Map.of("mode", "off", "session", session("waiting"))));
        assertNull(Ai.prompt(Map.of("mode", "ask", "session", Map.of("id", "a b", "state", "waiting"))));
        assertNull(Ai.prompt(Map.of("mode", "ask", "session", "waiting", "ask", Map.of("id", 4, "text", "x"))));
    }

    @Test
    public void makesTextPlainAndShort() {
        assertEquals("a b c", Ai.clean(" a\u0007\u202E b\r\n\tc ", 10));
        assertEquals("abcd…", Ai.clean("abcdef", 4));
        assertEquals("abcd", Ai.clean("abcd  ", 4));
        assertEquals("", Ai.clean(12, 4));
    }

    @Test
    public void pollsOnlyInTheForegroundOutsideASession() {
        assertTrue(Ai.polls(true, false));
        assertFalse(Ai.polls(false, false));
        assertFalse(Ai.polls(true, true));
    }

    @Test
    public void leavesARefusingComputerAlone() {
        Ai.Refused refused = new Ai.Refused();
        refused.answered("a", "old", 401, 0);
        assertFalse(refused.may("a", "old", 1_000_000));
        assertTrue(refused.may("a", "new", 0));
        refused.answered("b", null, 404, 0);
        assertFalse(refused.may("b", null, 59_000));
        assertTrue(refused.may("b", null, 60_000));
        assertTrue(refused.may("c", null, 0));
    }

    @Test
    public void originHeaderDropsTheDefaultPort() {
        assertEquals("https://pc.ts.net", Ai.originHeader(Address.origin("https://PC.ts.net/x")));
        assertEquals("http://10.0.0.5:7080", Ai.originHeader(Address.origin("http://10.0.0.5:7080/?token=x")));
        assertEquals("https://pc.ts.net:8443", Ai.originHeader(Address.origin("https://pc.ts.net:8443")));
    }
}
