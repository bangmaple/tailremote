package io.github.bangmaple.tailremote;

import java.util.HashMap;
import java.util.Map;

/** What GET /api/ai asks of a person, and when a computer may be asked. Everything from it is untrusted. */
final class Ai {
    private Ai() {}

    static final int INTERVAL_MS = 5000;

    static final class Prompt {
        /** The session or question id that Allow and Deny send back. */
        final String id;
        final String name;
        /** The open question, or null when a session waits to be allowed. */
        final String question;

        Prompt(String id, String name, String question) {
            this.id = id;
            this.name = name;
            this.question = question;
        }
    }

    /** `state` is the answer object, with nested objects as maps. Null when nothing waits for the person. */
    static Prompt prompt(Map<?, ?> state) {
        if (state == null || "off".equals(state.get("mode"))) return null;
        Map<?, ?> session = state.get("session") instanceof Map ? (Map<?, ?>) state.get("session") : null;
        String name = session == null ? "" : clean(session.get("name"), 40);
        if (name.isEmpty()) name = "AI";
        if (session != null && "waiting".equals(session.get("state"))) {
            String id = id(session.get("id"));
            if (id != null) return new Prompt(id, name, null);
        }
        if (!(state.get("ask") instanceof Map)) return null;
        Map<?, ?> ask = (Map<?, ?>) state.get("ask");
        String id = id(ask.get("id"));
        String text = clean(ask.get("text"), 300);
        return id == null || text.isEmpty() ? null : new Prompt(id, name, text);
    }

    private static String id(Object value) {
        return value instanceof String && ((String) value).matches("[!-~]{1,128}") ? (String) value : null;
    }

    /** One plain line of at most `max` characters: no control or direction characters. */
    static String clean(Object value, int max) {
        if (!(value instanceof String)) return "";
        StringBuilder out = new StringBuilder();
        int length = 0;
        boolean space = false;
        for (int point : (Iterable<Integer>) ((String) value).codePoints()::iterator) {
            int type = Character.getType(point);
            if (Character.isWhitespace(point) || type == Character.CONTROL || type == Character.FORMAT
                    || type == Character.SURROGATE || type == Character.LINE_SEPARATOR || type == Character.PARAGRAPH_SEPARATOR) {
                space = length > 0;
                continue;
            }
            if (length + (space ? 1 : 0) >= max) return out.append('…').toString();
            if (space) {
                out.append(' ');
                length++;
                space = false;
            }
            out.appendCodePoint(point);
            length++;
        }
        return out.toString();
    }

    /** The Origin header a browser would send, which hosts compare with Host: no default port. */
    static String originHeader(String origin) {
        return origin.replaceFirst(origin.startsWith("https:") ? ":443$" : ":80$", "");
    }

    /** Nothing is read while the app is in the background or a session is on screen. */
    static boolean polls(boolean resumed, boolean inSession) {
        return resumed && !inSession;
    }

    /** Leaves alone a computer that refused: a Direct Network host locks the address out after a few bad cookies. */
    static final class Refused {
        private final Map<String, String> badCookie = new HashMap<>();
        private final Map<String, Long> until = new HashMap<>();

        synchronized boolean may(String origin, String cookie, long now) {
            if (badCookie.containsKey(origin)) {
                if (badCookie.get(origin).equals(String.valueOf(cookie))) return false;
                badCookie.remove(origin);
            }
            Long wait = until.get(origin);
            return wait == null || now >= wait;
        }

        synchronized void answered(String origin, String cookie, int status, long now) {
            if (status == 401) badCookie.put(origin, String.valueOf(cookie));
            else if (status == 403 || status == 404 || status == 429) until.put(origin, now + 60_000);
        }
    }
}
