package io.github.bangmaple.tailremote;

import java.util.ArrayList;
import java.util.List;

/** What a terminal shows, as pieces of text with one look each. */
final class TerminalText {
    /** The colour of the terminal itself. */
    static final int STANDARD = -1;
    static final int BOLD = 1, DIM = 2, ITALIC = 4, UNDERLINE = 8, INVERSE = 16, STRIKE = 32;

    static final class Run {
        final int column, look, ink, back;
        int width;
        final StringBuilder text = new StringBuilder();

        Run(int column, int look, int ink, int back) {
            this.column = column;
            this.look = look;
            this.ink = ink;
            this.back = back;
        }
    }

    private TerminalText() {}

    /** A snapshot from the host holds text, line ends and colours only. Every line starts plain. */
    static List<List<Run>> parse(String screen) {
        List<List<Run>> lines = new ArrayList<>();
        for (String line : (screen.endsWith("\n") ? screen.substring(0, screen.length() - 1) : screen).split("\n", -1)) lines.add(line(line));
        return lines;
    }

    private static List<Run> line(String line) {
        List<Run> runs = new ArrayList<>();
        int[] look = {0, STANDARD, STANDARD};
        int column = 0;
        Run last = null;
        for (int i = 0; i < line.length(); ) {
            int c = line.codePointAt(i);
            if (c == 0x1B) {
                if (i + 1 >= line.length() || line.charAt(i + 1) != '[') { i += 2; continue; }
                int end = i + 2;
                while (end < line.length() && line.charAt(end) >= '0' && line.charAt(end) <= '?') end++;
                if (end < line.length() && line.charAt(end) == 'm') {
                    change(look, line.substring(i + 2, end).split("[;:]", -1));
                    last = null;
                }
                i = end + 1;
                continue;
            }
            int next = i + Character.charCount(c), cells = width(c);
            if (cells == 0) {
                // An accent, or what joins an emoji, belongs to the letter before it.
                if (last != null && c > 0x7F) last.text.appendCodePoint(c);
                i = next;
                continue;
            }
            // An emoji that is only one with the mark after it.
            if (next < line.length() && line.charAt(next) == 0xFE0F) cells = 2;
            // A character that may not be one cell wide in the font gets a place of its own, so the next ones stay in line.
            if (last == null || c > 0x7E || last.text.charAt(last.text.length() - 1) > 0x7E) {
                last = new Run(column, look[0], look[1], look[2]);
                runs.add(last);
            }
            last.text.appendCodePoint(c);
            last.width += cells;
            column += cells;
            i = next;
        }
        return runs;
    }

    private static int code(String[] codes, int at) {
        try {
            return codes[at].isEmpty() ? 0 : Integer.parseInt(codes[at]);
        } catch (NumberFormatException e) {
            return 0;
        }
    }

    private static void change(int[] look, String[] codes) {
        for (int i = 0; i < codes.length; i++) {
            int code = code(codes, i);
            if (code == 0) { look[0] = 0; look[1] = look[2] = STANDARD; }
            else if (code == 1) look[0] |= BOLD;
            else if (code == 2) look[0] |= DIM;
            else if (code == 3) look[0] |= ITALIC;
            else if (code == 4) look[0] |= UNDERLINE;
            else if (code == 7) look[0] |= INVERSE;
            else if (code == 9) look[0] |= STRIKE;
            else if (code == 22) look[0] &= ~(BOLD | DIM);
            else if (code == 23) look[0] &= ~ITALIC;
            else if (code == 24) look[0] &= ~UNDERLINE;
            else if (code == 27) look[0] &= ~INVERSE;
            else if (code == 29) look[0] &= ~STRIKE;
            else if (code >= 30 && code <= 37) look[1] = palette(code - 30);
            else if (code >= 40 && code <= 47) look[2] = palette(code - 40);
            else if (code >= 90 && code <= 97) look[1] = palette(code - 82);
            else if (code >= 100 && code <= 107) look[2] = palette(code - 92);
            else if (code == 39) look[1] = STANDARD;
            else if (code == 49) look[2] = STANDARD;
            else if (code == 38 || code == 48) {
                int to = code == 38 ? 1 : 2;
                if (i + 2 < codes.length && code(codes, i + 1) == 5) {
                    look[to] = palette(code(codes, i + 2) & 255);
                    i += 2;
                } else if (i + 4 < codes.length && code(codes, i + 1) == 2) {
                    look[to] = (code(codes, i + 2) & 255) << 16 | (code(codes, i + 3) & 255) << 8 | code(codes, i + 4) & 255;
                    i += 4;
                }
            }
        }
    }

    /** How many cells a character takes. */
    static int width(int c) {
        if (c < 0x80) return c < 32 || c == 127 ? 0 : 1;
        switch (Character.getType(c)) {
            case Character.NON_SPACING_MARK: case Character.ENCLOSING_MARK: case Character.FORMAT: case Character.CONTROL: return 0;
            default: break;
        }
        boolean wide = c >= 0x1100 && c <= 0x115F || c >= 0x2E80 && c <= 0x303E || c >= 0x3041 && c <= 0xA4CF || c >= 0xAC00 && c <= 0xD7A3 || c >= 0xF900 && c <= 0xFAFF
                || c >= 0xFE30 && c <= 0xFE6F || c >= 0xFF00 && c <= 0xFF60 || c >= 0xFFE0 && c <= 0xFFE6 || c >= 0x1F300 && c <= 0x1F64F || c >= 0x1F680 && c <= 0x1F6FF
                || c >= 0x1F900 && c <= 0x1F9FF || c >= 0x20000 && c <= 0x3FFFD;
        return wide || "\u231A\u231B\u23E9\u23EA\u23EB\u23EC\u23F0\u23F3\u25FD\u25FE\u2614\u2615\u267F\u2693\u26A1\u26AA\u26AB\u26BD\u26BE\u26C4\u26C5\u26CE\u26D4\u26EA\u26F2\u26F3\u26F5\u26FA\u26FD\u2705\u270A\u270B\u2728\u274C\u274E\u2753\u2754\u2755\u2757\u2795\u2796\u2797\u27B0\u27BF\u2B1B\u2B1C\u2B50\u2B55".indexOf(c) >= 0 ? 2 : 1;
    }

    private static final int[] BASIC = {0x2E3436, 0xEF5350, 0x66BB6A, 0xE5C07B, 0x5C9DF5, 0xC678DD, 0x4DB6C6, 0xD3D7CF,
            0x7F848E, 0xFF7B72, 0x8AE234, 0xFCE94F, 0x79B8FF, 0xD8A0F0, 0x56D4DD, 0xFFFFFF};

    /** The usual 256 colours. */
    static int palette(int n) {
        if (n < 16) return BASIC[Math.max(0, n)];
        if (n >= 232) return (8 + (n - 232) * 10) * 0x10101;
        int v = n - 16;
        return step(v / 36) << 16 | step(v / 6 % 6) << 8 | step(v % 6);
    }

    private static int step(int v) { return v == 0 ? 0 : 55 + v * 40; }
}
