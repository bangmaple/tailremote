package io.github.bangmaple.tailremote;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

import java.nio.ByteBuffer;

public class WireTest {
    @Test
    public void messagesHaveTheLayoutOfTheHost() {
        assertArrayEquals(new byte[] {1, 2, -1, -1, 0, 0, 7, 0, 0, 0}, Wire.move(Wire.CONTROL, 1.5f, -1, 7));
        assertArrayEquals(new byte[] {3, 0, 2, 0, 0, -1, -1, 1, 0, 0, 0}, Wire.button(false, 0, Wire.RIGHT, 0, 1, 1));
        assertArrayEquals(new byte[] {4, 0, 3, 0, 0, 0, 0, 0, 0, -128, 63, 0, 0, 0, -64}, Wire.wheel(0, 0, 0, 1, -2));
        assertArrayEquals(new byte[] {5, 1, 1, 4, 'K', 'e', 'y', 'A'}, Wire.key(true, Wire.SHIFT, true, "KeyA"));
        assertArrayEquals(new byte[] {12, 0, 0, 3, 'T', 'a', 'b'}, Wire.stroke(0, "Tab"));
        assertArrayEquals(new byte[] {7, 2, 0, (byte) 0xC3, (byte) 0xAA}, Wire.text("ê"));
    }

    @Test
    public void onlyPlainCharactersAreKeys() {
        assertEquals("KeyZ", Wire.code('z'));
        assertEquals("Digit0", Wire.code('0'));
        assertEquals("Slash", Wire.code('/'));
        assertNull(Wire.code('Z'));
        assertNull(Wire.code('ư'));
    }

    @Test
    public void rewrittenWordsChangeOnlyTheirEnd() {
        change("vie", "viê", 1, "ê");
        change("viêt", "việt", 2, "ệt");
        change("", "a", 0, "a");
        change("ab", "ab", 0, "");
        change("a😀", "a😁", 1, "😁");
        change("tiếng ", "tiếng", 1, "");
    }

    private static void change(String old, String now, int erase, String type) {
        Wire.Change change = new Wire.Change(old, now);
        assertEquals(erase, change.erase);
        assertEquals(type, change.type);
    }

    @Test
    public void keyPicturesAreFoundBehindTheirSettings() {
        assertTrue(key(false, 0, 0, 0, 1, 0x67, 1, 0, 0, 1, 0x68, 2, 0, 0, 1, 0x65, 3));
        assertFalse(key(false, 0, 0, 0, 1, 0x41, 1, 2, 3));
        assertTrue(key(true, 0, 0, 0, 1, 0x40, 1, 0, 0, 0, 1, 0x26, 1, 2));
        assertFalse(key(true, 0, 0, 0, 1, 0x02, 1, 2, 3));
        assertFalse(key(true, 0, 0));
    }

    private static boolean key(boolean h265, int... bytes) {
        ByteBuffer data = ByteBuffer.allocate(bytes.length);
        for (int one : bytes) data.put((byte) one);
        data.flip();
        return Remote.isKey(data, h265);
    }
}
