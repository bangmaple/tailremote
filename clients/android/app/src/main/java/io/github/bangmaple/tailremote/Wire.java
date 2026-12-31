package io.github.bangmaple.tailremote;

import android.view.KeyEvent;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;

/** The input messages of a session, and the names keys have in them (those of the browser's KeyboardEvent.code). */
final class Wire {
    static final int SHIFT = 1, CONTROL = 2, ALT = 4, META = 8;
    static final int LEFT = 0, MIDDLE = 1, RIGHT = 2;

    private Wire() {}

    private static ByteBuffer room(int size) {
        return ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN);
    }

    /** Places are 0 to 1 across the display. */
    static short place(float at) {
        return (short) Math.round(Math.max(0, Math.min(1, at)) * 65535);
    }

    static byte[] move(int mods, float x, float y, int number) {
        return room(10).put((byte) 1).put((byte) mods).putShort(place(x)).putShort(place(y)).putInt(number).array();
    }

    static byte[] button(boolean down, int mods, int button, float x, float y, int number) {
        return room(11).put((byte) (down ? 2 : 3)).put((byte) mods).put((byte) button)
                .putShort(place(x)).putShort(place(y)).putInt(number).array();
    }

    /** In pixels, at a place. */
    static byte[] wheel(int mods, float x, float y, float dx, float dy) {
        return room(15).put((byte) 4).put((byte) mods).put((byte) 3)
                .putShort(place(x)).putShort(place(y)).putFloat(dx).putFloat(dy).array();
    }

    static byte[] key(boolean down, int mods, boolean repeat, String code) {
        return key(down ? 5 : 6, mods, repeat, code);
    }

    /** Down and up in one message, so a stall of the network makes no repeats. Linux hosts only. */
    static byte[] stroke(int mods, String code) {
        return key(12, mods, false, code);
    }

    private static byte[] key(int kind, int mods, boolean repeat, String code) {
        byte[] name = code.getBytes(StandardCharsets.UTF_8);
        return room(4 + name.length).put((byte) kind).put((byte) mods).put((byte) (repeat ? 1 : 0)).put((byte) name.length).put(name).array();
    }

    static byte[] text(String text) {
        byte[] bytes = text.getBytes(StandardCharsets.UTF_8);
        return room(3 + bytes.length).put((byte) 7).putShort((short) bytes.length).put(bytes).array();
    }

    static int mods(int metaState) {
        return ((metaState & KeyEvent.META_SHIFT_ON) != 0 ? SHIFT : 0) | ((metaState & KeyEvent.META_CTRL_ON) != 0 ? CONTROL : 0)
                | ((metaState & KeyEvent.META_ALT_ON) != 0 ? ALT : 0) | ((metaState & KeyEvent.META_META_ON) != 0 ? META : 0);
    }

    /** The key that types a character without Shift on a US keyboard, or null. */
    static String code(char typed) {
        if (typed >= 'a' && typed <= 'z') return "Key" + (char) (typed - 32);
        if (typed >= '0' && typed <= '9') return "Digit" + typed;
        switch (typed) {
            case ' ': return "Space";
            case '\n': return "Enter";
            case '\t': return "Tab";
            case '-': return "Minus";
            case '=': return "Equal";
            case '[': return "BracketLeft";
            case ']': return "BracketRight";
            case '\\': return "Backslash";
            case ';': return "Semicolon";
            case '\'': return "Quote";
            case '`': return "Backquote";
            case ',': return "Comma";
            case '.': return "Period";
            case '/': return "Slash";
            default: return null;
        }
    }

    /** The name of a hardware key, or null. */
    static String code(int key) {
        if (key >= KeyEvent.KEYCODE_A && key <= KeyEvent.KEYCODE_Z) return "Key" + (char) ('A' + key - KeyEvent.KEYCODE_A);
        if (key >= KeyEvent.KEYCODE_0 && key <= KeyEvent.KEYCODE_9) return "Digit" + (key - KeyEvent.KEYCODE_0);
        if (key >= KeyEvent.KEYCODE_F1 && key <= KeyEvent.KEYCODE_F12) return "F" + (1 + key - KeyEvent.KEYCODE_F1);
        if (key >= KeyEvent.KEYCODE_NUMPAD_0 && key <= KeyEvent.KEYCODE_NUMPAD_9) return "Numpad" + (key - KeyEvent.KEYCODE_NUMPAD_0);
        switch (key) {
            case KeyEvent.KEYCODE_ENTER: return "Enter";
            case KeyEvent.KEYCODE_ESCAPE: return "Escape";
            case KeyEvent.KEYCODE_DEL: return "Backspace";
            case KeyEvent.KEYCODE_FORWARD_DEL: return "Delete";
            case KeyEvent.KEYCODE_INSERT: return "Insert";
            case KeyEvent.KEYCODE_TAB: return "Tab";
            case KeyEvent.KEYCODE_SPACE: return "Space";
            case KeyEvent.KEYCODE_MINUS: return "Minus";
            case KeyEvent.KEYCODE_EQUALS: return "Equal";
            case KeyEvent.KEYCODE_LEFT_BRACKET: return "BracketLeft";
            case KeyEvent.KEYCODE_RIGHT_BRACKET: return "BracketRight";
            case KeyEvent.KEYCODE_BACKSLASH: return "Backslash";
            case KeyEvent.KEYCODE_SEMICOLON: return "Semicolon";
            case KeyEvent.KEYCODE_APOSTROPHE: return "Quote";
            case KeyEvent.KEYCODE_GRAVE: return "Backquote";
            case KeyEvent.KEYCODE_COMMA: return "Comma";
            case KeyEvent.KEYCODE_PERIOD: return "Period";
            case KeyEvent.KEYCODE_SLASH: return "Slash";
            case KeyEvent.KEYCODE_CAPS_LOCK: return "CapsLock";
            case KeyEvent.KEYCODE_SHIFT_LEFT: return "ShiftLeft";
            case KeyEvent.KEYCODE_SHIFT_RIGHT: return "ShiftRight";
            case KeyEvent.KEYCODE_CTRL_LEFT: return "ControlLeft";
            case KeyEvent.KEYCODE_CTRL_RIGHT: return "ControlRight";
            case KeyEvent.KEYCODE_ALT_LEFT: return "AltLeft";
            case KeyEvent.KEYCODE_ALT_RIGHT: return "AltRight";
            case KeyEvent.KEYCODE_META_LEFT: return "MetaLeft";
            case KeyEvent.KEYCODE_META_RIGHT: return "MetaRight";
            case KeyEvent.KEYCODE_DPAD_UP: return "ArrowUp";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "ArrowDown";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "ArrowLeft";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "ArrowRight";
            case KeyEvent.KEYCODE_MOVE_HOME: return "Home";
            case KeyEvent.KEYCODE_MOVE_END: return "End";
            case KeyEvent.KEYCODE_PAGE_UP: return "PageUp";
            case KeyEvent.KEYCODE_PAGE_DOWN: return "PageDown";
            case KeyEvent.KEYCODE_SYSRQ: return "PrintScreen";
            case KeyEvent.KEYCODE_MENU: return "ContextMenu";
            case KeyEvent.KEYCODE_NUMPAD_ENTER: return "NumpadEnter";
            case KeyEvent.KEYCODE_NUMPAD_ADD: return "NumpadAdd";
            case KeyEvent.KEYCODE_NUMPAD_SUBTRACT: return "NumpadSubtract";
            case KeyEvent.KEYCODE_NUMPAD_MULTIPLY: return "NumpadMultiply";
            case KeyEvent.KEYCODE_NUMPAD_DIVIDE: return "NumpadDivide";
            case KeyEvent.KEYCODE_NUMPAD_DOT: return "NumpadDecimal";
            default: return null;
        }
    }

    /** What to erase and type so that the text before the cursor becomes the new one. Input methods rewrite words (Telex). */
    static final class Change {
        final int erase;
        final String type;

        Change(String old, String now) {
            int same = 0;
            while (same < old.length() && same < now.length() && old.charAt(same) == now.charAt(same)) same++;
            // Not through the middle of an emoji.
            if (same > 0 && Character.isHighSurrogate(old.charAt(same - 1))) same--;
            erase = old.codePointCount(same, old.length());
            type = now.substring(same);
        }
    }
}
