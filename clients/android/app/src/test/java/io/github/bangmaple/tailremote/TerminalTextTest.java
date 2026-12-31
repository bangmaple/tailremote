package io.github.bangmaple.tailremote;

import static org.junit.Assert.*;

import java.util.List;
import org.junit.Test;

public class TerminalTextTest {
    @Test public void readsLooks() {
        List<List<TerminalText.Run>> lines = TerminalText.parse("ab\u001B[1;31mcd\u001B[0m \u001B[38;5;196;48;2;1;2;3mx\u001B[39my\nplain\n");
        assertEquals(2, lines.size());
        List<TerminalText.Run> first = lines.get(0);
        assertEquals("ab", first.get(0).text.toString());
        assertEquals(TerminalText.BOLD, first.get(1).look);
        assertEquals(0xEF5350, first.get(1).ink);
        assertEquals(2, first.get(1).column);
        assertEquals(0xFF0000, first.get(3).ink);
        assertEquals(0x010203, first.get(3).back);
        assertEquals(TerminalText.STANDARD, first.get(4).ink);
        assertEquals(0x010203, first.get(4).back);
        assertEquals(0, lines.get(1).get(0).look);
    }

    @Test public void keepsColumns() {
        List<TerminalText.Run> line = TerminalText.parse("a\u65E5b\u2705c \u2764\uFE0Fd e\u0301f").get(0);
        StringBuilder all = new StringBuilder();
        for (TerminalText.Run run : line) all.append(run.column).append(run.text).append('|');
        assertEquals("0a|1\u65E5|3b|4\u2705|6c |8\u2764\uFE0F|10d e\u0301|13f|", all.toString());
    }

    @Test public void survivesBrokenCodes() {
        for (String bad : new String[] {"\u001B", "\u001B[", "\u001B[99999999999m", "\u001B[38;5m", "\u001B[38;2;1m", "\u001B[4", "\u001Bx"}) TerminalText.parse(bad);
        assertEquals("ok", TerminalText.parse("\u001B[?25h\u001B[;mok").get(0).get(0).text.toString());
    }
}
