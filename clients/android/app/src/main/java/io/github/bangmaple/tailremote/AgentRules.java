package io.github.bangmaple.tailremote;

import java.net.URI;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Calendar;
import java.util.Comparator;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.json.JSONArray;
import org.json.JSONObject;

/** The rules of the agents screen that need no screen. AgentsLogic.swift has the same ones for iPhones. */
final class AgentRules {
    static final Map<String, String> NAMES = Map.of("claude", "Claude", "codex", "Codex", "antigravity", "Antigravity");

    static final class Session {
        String id, agent, title, cwd, status, model, effort;
        double updated;
        boolean terminal;
        int context, window;

        Session() {}

        Session(JSONObject from) {
            id = from.optString("id");
            agent = from.optString("agent");
            title = from.optString("title");
            cwd = from.optString("cwd");
            status = from.optString("status", "closed");
            model = from.optString("model");
            effort = from.optString("effort");
            updated = from.optDouble("updated", 0);
            terminal = from.optBoolean("terminal");
            context = from.optInt("context");
            window = from.optInt("window");
        }

        /** An agent that asks something before it opens the conversation has a terminal, but no status yet. */
        boolean running() { return terminal || !status.equals("closed"); }
        /** Runs in a window of its own on the computer. */
        boolean elsewhere() { return running() && !terminal; }
        String folder() { return cwd.replaceFirst("^(/var)?/(home|Users)/[^/]+", "~"); }
        String name() { return title.isEmpty() ? folder() : title; }
    }

    static final class Message {
        /** user, assistant, done, retry, and output, which only `tidy` makes. */
        String role = "", text = "";
        List<String> tools = new ArrayList<>(), documents = new ArrayList<>();
        /** The places of the records with pictures that tools gave the agent, and their numbers there. */
        List<String> pictures = new ArrayList<>();
        long at = -1, time, ms;
        boolean error, command;
        int attempt, attempts;

        Message() {}

        Message(JSONObject from) {
            role = from.optString("role");
            text = from.optString("text");
            tools = strings(from.optJSONArray("tools"));
            documents = strings(from.optJSONArray("documents"));
            JSONArray shown = from.optJSONArray("pictures");
            for (int i = 0; shown != null && i < shown.length(); i++) {
                JSONObject one = shown.optJSONObject(i);
                if (one != null) pictures.add(one.optLong("at") + " " + one.optInt("n"));
            }
            at = from.optLong("at", -1);
            time = date(from.optString("time"));
            ms = (long) from.optDouble("ms", 0);
            error = from.optBoolean("error");
            attempt = from.optInt("attempt", 1);
            attempts = from.optInt("attempts", 1);
        }
    }

    /** What the chat shows as one block. */
    static final class Row {
        String id;
        Message message;
        List<String> tools, documents, pictures;
        List<Long> at = new ArrayList<>();

        /** Two rows with the same look need no new view. */
        String look() { return message.role + message.time + message.error + message.text + '\0' + tools + documents + pictures; }
    }

    private AgentRules() {}

    static List<String> strings(JSONArray from) {
        List<String> all = new ArrayList<>();
        for (int i = 0; from != null && i < from.length(); i++) if (from.opt(i) instanceof String) all.add(from.optString(i));
        return all;
    }

    static long date(String text) {
        try {
            return java.time.OffsetDateTime.parse(text).toInstant().toEpochMilli();
        } catch (java.time.DateTimeException e) {
            return 0;
        }
    }

    /** Ids end up in request paths, so only known shapes pass. */
    static boolean known(Session session) {
        return session.id.matches("[0-9a-fA-F]{8}(-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}") && NAMES.containsKey(session.agent);
    }

    /** Running ones first (0), then today (1), yesterday (2), the last 7 days (3) and older (4). */
    static List<List<Session>> groups(List<Session> sessions, String filter, String text, Calendar now) {
        String wanted = text.trim().toLowerCase(Locale.ROOT);
        double[] limits = new double[3];
        for (int i = 0; i < 3; i++) {
            Calendar day = (Calendar) now.clone();
            for (int field : new int[] {Calendar.HOUR_OF_DAY, Calendar.MINUTE, Calendar.SECOND, Calendar.MILLISECOND}) day.set(field, 0);
            day.add(Calendar.DAY_OF_MONTH, new int[] {0, -1, -6}[i]);
            limits[i] = day.getTimeInMillis() / 1000.0;
        }
        List<List<Session>> found = new ArrayList<>();
        for (int i = 0; i < 5; i++) found.add(new ArrayList<>());
        List<Session> sorted = new ArrayList<>(sessions);
        sorted.sort(Comparator.comparingDouble((Session s) -> -s.updated));
        for (Session session : sorted) {
            if (!filter.isEmpty() && filter.equals("live") != session.running()) continue;
            if (!session.title.toLowerCase(Locale.ROOT).contains(wanted) && !session.cwd.toLowerCase(Locale.ROOT).contains(wanted)) continue;
            int group = 1;
            while (group < 4 && session.updated < limits[group - 1]) group++;
            found.get(session.running() ? 0 : group).add(session);
        }
        // Working agents write all the time; by date they would keep changing places under the finger.
        found.get(0).sort(Comparator.comparing((Session s) -> s.title).thenComparing(s -> s.id));
        return found;
    }

    static String tokens(int n) {
        if (n < 1_000_000) return Math.round(n / 1000.0) + "k";
        long tenths = Math.round(n / 100_000.0);
        return tenths % 10 == 0 ? tenths / 10 + "M" : tenths / 10 + "." + tenths % 10 + "M";
    }

    static int percent(int context, int window) {
        return context <= 0 || window <= 0 ? -1 : (int) Math.round(Math.min(100, 100.0 * context / window));
    }

    /** Agents read files by path, so a message names them. */
    static String withFiles(String text, List<String> paths) {
        if (paths.isEmpty()) return text;
        String words = text.trim();
        return (words.isEmpty() ? "" : words + "\n\n") + "Attached files:\n- " + String.join("\n- ", paths);
    }

    private static final Pattern FILES = Pattern.compile("(^|\\n\\n)Attached files:((?:\\n- /[^\\n]+)+)$");

    /** Undoes `withFiles`: the files, and the text without them in `rest[0]`. */
    static List<String> filesOf(String text, String[] rest) {
        Matcher found = FILES.matcher(text);
        rest[0] = text;
        if (!found.find()) return new ArrayList<>();
        rest[0] = text.substring(0, found.start());
        return new ArrayList<>(Arrays.asList(found.group(2).substring(3).split("\n- ")));
    }

    private static final String IMAGES = "png|jpe?g|gif|webp|heic|bmp|tiff?";
    private static final String END = "\\.(?:" + IMAGES + "|pdf|docx?|xlsx?|pptx?|rtf|html?)";
    private static final Pattern IMAGE = Pattern.compile("\\.(" + IMAGES + ")$", Pattern.CASE_INSENSITIVE);
    private static final Pattern PATHS = Pattern.compile("`([^`\\n]+?" + END + ")`|^\\s*(?:[-*•]\\s+)?((?:~/|/)[^`|\\n]+?" + END + ")\\s*$|\\]\\(([^()\\n]+?" + END
            + ")\\)|(?<![\\w:/.@~-])@?([^\\s`\"'()<>\\[\\]|,;:*@]+" + END + ")(?![\\w/])", Pattern.CASE_INSENSITIVE | Pattern.MULTILINE);

    static boolean isImage(String path) { return IMAGE.matcher(path).find(); }

    /** Paths in a message that a phone can show, each once: in backticks, alone on a line, as a link, or between other words. */
    static List<String> files(String text, String folder) {
        List<String> found = new ArrayList<>();
        for (Matcher m = PATHS.matcher(text); m.find(); ) {
            String path = m.group(1) != null ? m.group(1) : m.group(2) != null ? m.group(2) : m.group(3) != null ? m.group(3) : m.group(4);
            if (path.startsWith("file://")) path = path.substring(7);
            if (m.group(3) != null) try {
                path = java.net.URLDecoder.decode(path.replace("+", "%2B"), "UTF-8");
            } catch (IllegalArgumentException | java.io.UnsupportedEncodingException e) {
                // Not an encoded one.
            }
            if (path.contains("://")) continue;
            if (!path.startsWith("/") && !path.startsWith("~/")) {
                // Code talk is full of "index.html"; only a full path means the page itself.
                String lower = path.toLowerCase(Locale.ROOT);
                if (folder.isEmpty() || lower.endsWith("html") || lower.endsWith("htm")) continue;
                path = folder + "/" + (path.startsWith("./") ? path.substring(2) : path);
            }
            if (!found.contains(path)) found.add(path);
        }
        return found;
    }

    private static final Pattern FENCED = Pattern.compile("(?ms)^\\s*```.*?(^\\s*```|\\z)");
    private static final Pattern LINK = Pattern.compile("https://[^\\s<>()\"'`\\[\\]|*]+[^\\s<>()\"'`\\[\\]|*.,;:!?]");

    /** Web pages in a message, each once, without those in code. */
    static List<String> links(String text) {
        List<String> found = new ArrayList<>();
        for (Matcher m = LINK.matcher(FENCED.matcher(text).replaceAll("")); m.find(); ) {
            if (m.group().length() > 200 || found.contains(m.group())) continue;
            try {
                URI address = new URI(m.group());
                if (address.getHost() != null && address.getHost().contains(".") && address.getUserInfo() == null) found.add(m.group());
            } catch (java.net.URISyntaxException e) {
                // Not an address.
            }
        }
        return found;
    }

    /** "2h 5m", "1m 31s" or "4s". */
    static String duration(long ms) {
        long s = Math.max(0, Math.round(ms / 1000.0));
        if (s >= 3600) return s / 3600 + "h " + s / 60 % 60 + "m";
        return s >= 60 ? s / 60 + "m " + s % 60 + "s" : s + "s";
    }

    private static final Pattern COMMAND = Pattern.compile("^/[\\w:-]+(\\s|$)");

    static boolean isCommand(String text) { return COMMAND.matcher(text).find(); }

    private static final Pattern NAME = Pattern.compile("^\\s*(?:<command-message>[^<]*</command-message>\\s*)?<command-name>([^<]*)</command-name>");
    private static final Pattern ARGS = Pattern.compile("<command-args>([\\s\\S]*?)</command-args>");
    private static final Pattern STOPPED = Pattern.compile("^\\s*\\[Request interrupted by user[^\\]]*\\]\\s*$");
    private static final Pattern OUTPUT = Pattern.compile("^\\s*<local-command-std(?:out|err)>([\\s\\S]*?)(?:</local-command-std(?:out|err)>|$)");

    /** Claude Code saves its commands and their answers as marked text. Shows them as typed, the answer with the role "output". */
    static List<Message> tidy(List<Message> messages, String interrupted) {
        List<Message> all = new ArrayList<>();
        for (Message message : messages) {
            // Most messages have no mark, and patterns over long texts take time.
            String head = message.text.substring(0, Math.min(200, message.text.length())).trim();
            if (!head.startsWith("<") && !head.startsWith("[Request interrupted")) {
                all.add(message);
                continue;
            }
            if (head.startsWith("<local-command-caveat>")) continue;
            Message made = new Message();
            made.at = message.at;
            made.time = message.time;
            Matcher name = NAME.matcher(message.text), output = OUTPUT.matcher(message.text);
            if (name.find()) {
                Matcher args = ARGS.matcher(message.text);
                made.role = "user";
                made.command = true;
                made.text = (name.group(1) + " " + (args.find() ? args.group(1) : "")).trim();
            } else if (STOPPED.matcher(message.text).find()) {
                made.role = "output";
                made.text = interrupted;
            } else if (output.find()) {
                made.role = "output";
                made.text = output.group(1).replaceAll("\u001B\\[[0-9;]*m", "").trim();
                if (made.text.isEmpty()) continue;
            } else {
                made = message;
            }
            all.add(made);
        }
        return all;
    }

    private static final Pattern MODEL = Pattern.compile("(?m)^Set model to (.+?)(?= and saved| \\(|$)");
    private static final Pattern EFFORT = Pattern.compile("(?m)^Set effort level to (\\w+)");

    /** The model and effort chosen since the agent's last answer, which still names the old ones; null when unchanged. */
    static String[] changed(List<Message> tidy) {
        String[] found = new String[2];
        for (Message message : tidy) {
            if (message.role.equals("assistant") && !message.error) found = new String[2];
            if (!message.role.equals("output")) continue;
            Matcher model = MODEL.matcher(message.text), effort = EFFORT.matcher(message.text);
            if (model.find()) found[0] = model.group(1);
            if (effort.find()) found[1] = effort.group(1);
        }
        return found;
    }

    /** When the running turn began: the first own message after the end of the one before. */
    static long turnStart(List<Message> tidy) {
        long start = 0;
        for (Message message : tidy) {
            if (message.role.equals("done")) start = 0;
            else if (message.role.equals("user") && !message.command && start == 0) start = message.time;
        }
        return start;
    }

    /** Joins agent messages that only used tools, which can be dozens in a row. */
    static List<Row> rows(List<Message> tidy) {
        List<Row> rows = new ArrayList<>();
        Map<String, Integer> used = new HashMap<>();
        for (Message message : tidy) {
            if (message.role.equals("retry")) continue;
            Row last = rows.isEmpty() ? null : rows.get(rows.size() - 1);
            if (last != null && last.message.role.equals("assistant") && message.role.equals("assistant") && last.message.text.isEmpty() && message.text.isEmpty()) {
                last.tools.addAll(message.tools);
                last.documents.addAll(message.documents);
                last.pictures.addAll(message.pictures);
                if (!message.tools.isEmpty()) last.at.add(message.at);
                continue;
            }
            Row row = new Row();
            // One record can give several messages.
            String name = message.at + " " + message.role;
            row.id = name + " " + used.merge(name, 1, Integer::sum);
            row.message = message;
            row.tools = new ArrayList<>(message.tools);
            row.documents = new ArrayList<>(message.documents);
            row.pictures = new ArrayList<>(message.pictures);
            if (!message.tools.isEmpty()) row.at.add(message.at);
            rows.add(row);
        }
        return rows;
    }

    /** "Bash 3 times, Read" */
    static String toolText(List<String> tools, String times) {
        Map<String, Integer> counts = new LinkedHashMap<>();
        for (String tool : tools) counts.merge(tool, 1, Integer::sum);
        List<String> parts = new ArrayList<>();
        counts.forEach((tool, count) -> parts.add(count > 1 ? String.format(times, tool, count) : tool));
        return String.join(", ", parts);
    }

    /** The commands for what is typed after "/": names that start with it first. */
    static List<JSONObject> matching(JSONArray commands, String text) {
        List<JSONObject> starts = new ArrayList<>(), holds = new ArrayList<>();
        if (!text.matches("/\\S*")) return starts;
        String wanted = text.substring(1).toLowerCase(Locale.ROOT);
        for (int i = 0; commands != null && i < commands.length(); i++) {
            JSONObject command = commands.optJSONObject(i);
            String name = command == null ? "" : command.optString("name").toLowerCase(Locale.ROOT);
            if (name.isEmpty()) continue;
            if (name.startsWith(wanted)) starts.add(command);
            else if (name.contains(wanted)) holds.add(command);
        }
        starts.addAll(holds);
        return starts.subList(0, Math.min(50, starts.size()));
    }

    /** A long text can come back cut. */
    static boolean same(String x, String y) {
        int n = Math.min(x.length(), y.length());
        return x.equals(y) || (n > 300 && x.regionMatches(0, y, 0, n));
    }

    private static String letters(String text) {
        StringBuilder all = new StringBuilder();
        text.codePoints().filter(c -> Character.isLetter(c) || Character.getType(c) == Character.DECIMAL_DIGIT_NUMBER
                || Character.getType(c) == Character.LETTER_NUMBER || Character.getType(c) == Character.OTHER_NUMBER).forEach(all::appendCodePoint);
        return all.toString().toLowerCase(Locale.ROOT);
    }

    /**
     * The place of the first message that a rewind in the terminal took away, or -1. Claude Code saves nothing about it,
     * so this compares what the terminal shows with the messages on the screen, oldest first.
     */
    static long rewound(String conversation, String draft, List<Row> rows) {
        List<String[]> turns = new ArrayList<>();
        List<Long> places = new ArrayList<>();
        for (Row row : rows) {
            if (row.message.text.isEmpty()) continue;
            if (row.message.role.equals("user")) {
                turns.add(new String[] {letters(row.message.text), ""});
                places.add(Math.max(0, row.message.at));
            } else if (!turns.isEmpty() && !row.message.role.equals("done")) {
                String end = letters(plainText(row.message.text));
                turns.get(turns.size() - 1)[1] = end.substring(Math.max(0, end.length() - 30));
            }
        }
        if (conversation == null || conversation.isEmpty() || turns.isEmpty()) return -1;
        String[] lines = conversation.split("\n", -1);
        int from = lines.length - 1;
        while (from >= 0 && !lines[from].startsWith("\u276F ")) from--;
        String prompt = from < 0 ? "" : letters(lines[from]);
        String below = letters(String.join("", Arrays.copyOfRange(lines, from + 1, lines.length)));
        String typed = letters(draft);
        for (int i = turns.size() - 1; i >= 0; i--) {
            String text = turns.get(i)[0], end = turns.get(i)[1];
            // Without the message itself in sight, a short answer such as "Done" proves nothing.
            if (prompt.isEmpty() ? end.length() < 20 : !text.startsWith(prompt)) continue;
            boolean shows = !end.isEmpty() && below.contains(end);
            if (i == turns.size() - 1) {
                if (shows || end.isEmpty()) return -1;
            } else if (shows || (!prompt.isEmpty() && !typed.isEmpty() && typed.equals(turns.get(i + 1)[0]))) {
                return places.get(i + 1);
            }
        }
        // Back to before the first message: nothing but the greeting is left.
        boolean greeting = Pattern.compile("Claude Code v\\d").matcher(conversation).find();
        return prompt.isEmpty() && !typed.isEmpty() && typed.equals(turns.get(0)[0]) && greeting ? places.get(0) : -1;
    }

    /** Markdown as the terminal shows it: links by their name only. */
    static String plainText(String text) { return text.replaceAll("\\[([^\\[\\]\\n]+)\\]\\(https?://[^\\s)]+\\)", "$1"); }

    // Markdown

    enum Kind { PARAGRAPH, HEADING, QUOTE, CODE, LINE, ITEM, TABLE }

    static final class Block {
        final Kind kind;
        String text;
        String mark;
        int depth;
        List<List<String>> table;

        Block(Kind kind, String text) {
            this.kind = kind;
            this.text = text;
        }
    }

    private static final Pattern HEADING = Pattern.compile("^#{1,6}\\s+(.+)"), RULER = Pattern.compile("^(?=.*-)[\\s|:-]*$"),
            ITEM = Pattern.compile("^(\\s*)([-*+]|\\d+[.)])\\s+(.*)"), LINE = Pattern.compile("^\\s*([-*_])(\\s*\\1){2,}\\s*$");

    private static List<String> cells(String line) {
        line = line.trim();
        if (line.startsWith("|")) line = line.substring(1);
        if (line.endsWith("|")) line = line.substring(0, line.length() - 1);
        List<String> all = new ArrayList<>();
        for (String cell : line.split("\\|", -1)) all.add(cell.trim());
        return all;
    }

    /** The Markdown that agents write: headings, lists, tables, quotes and code. Anything else stays as it is. */
    static List<Block> blocks(String text) {
        String[] lines = text.split("\n", -1);
        List<Block> blocks = new ArrayList<>();
        // The last block is a paragraph, quote or list item that the next line may continue.
        boolean open = false;
        for (int i = 0; i < lines.length; i++) {
            String line = lines[i], trimmed = line.trim();
            Matcher heading = HEADING.matcher(line), item = ITEM.matcher(line);
            if (trimmed.isEmpty()) {
                open = false;
            } else if (trimmed.startsWith("```") || trimmed.startsWith("~~~")) {
                int length = 0;
                while (length < trimmed.length() && trimmed.charAt(length) == trimmed.charAt(0)) length++;
                String fence = trimmed.substring(0, length);
                List<String> code = new ArrayList<>();
                while (++i < lines.length && !lines[i].trim().startsWith(fence)) code.add(lines[i]);
                blocks.add(new Block(Kind.CODE, String.join("\n", code)));
                open = false;
            } else if (heading.find()) {
                blocks.add(new Block(Kind.HEADING, heading.group(1)));
                open = false;
            } else if (trimmed.startsWith("|") && i + 1 < lines.length && RULER.matcher(lines[i + 1]).find()) {
                Block table = new Block(Kind.TABLE, "");
                table.table = new ArrayList<>();
                table.table.add(cells(line));
                int width = table.table.get(0).size();
                i++;
                while (i + 1 < lines.length && lines[i + 1].trim().startsWith("|")) {
                    List<String> row = cells(lines[++i]);
                    while (row.size() < width) row.add("");
                    table.table.add(row.subList(0, width));
                }
                blocks.add(table);
                open = false;
            } else if (LINE.matcher(line).find()) {
                blocks.add(new Block(Kind.LINE, ""));
                open = false;
            } else if (item.find()) {
                Block block = new Block(Kind.ITEM, item.group(3));
                block.mark = Character.isDigit(item.group(2).charAt(0)) ? item.group(2) : "\u2022";
                block.depth = Math.min(4, item.group(1).length() / 2);
                blocks.add(block);
                open = true;
            } else {
                String said = trimmed.startsWith(">") ? trimmed.substring(1).trim() : trimmed;
                Block last = open ? blocks.get(blocks.size() - 1) : null;
                if (last != null) last.text += "\n" + (last.kind == Kind.QUOTE ? said : trimmed);
                else blocks.add(trimmed.startsWith(">") ? new Block(Kind.QUOTE, said) : new Block(Kind.PARAGRAPH, line));
                open = true;
            }
        }
        return blocks;
    }

    /** `code` (1), **bold** (2) and [name](https://...) (3, 4) inside one line. */
    static final Pattern SPAN = Pattern.compile("`([^`\\n]+)`|\\*\\*([^*\\n]+)\\*\\*|\\[([^\\[\\]\\n]+)\\]\\((https?://[^\\s)]+)\\)");
}
