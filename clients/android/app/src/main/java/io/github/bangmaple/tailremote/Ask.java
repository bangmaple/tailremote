package io.github.bangmaple.tailremote;

import java.util.ArrayList;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** What an agent session waits for: a permission, a plan, or questions with choices. Everything in it is untrusted. */
final class Ask {
    static final class Question {
        /** As the host sent it, because the answer repeats it. */
        final String text;
        final List<String> labels = new ArrayList<>();
        final List<String> details = new ArrayList<>();
        final boolean many;

        Question(JSONObject value) {
            text = value.optString("question");
            many = value.optBoolean("multiSelect");
            JSONArray options = value.optJSONArray("options");
            for (int i = 0; options != null && i < options.length(); i++) {
                JSONObject option = options.optJSONObject(i);
                if (option == null) continue;
                labels.add(option.optString("label"));
                details.add(option.optString("description"));
            }
        }

        String numbered(int index) {
            return (index + 1) + ". " + Ai.clean(labels.get(index), 200);
        }
    }

    final String id;
    final String name;
    final String tool;
    final String text;
    /** The host left out the end, so nobody should allow it from here. */
    final boolean cut;
    final List<Question> questions = new ArrayList<>();

    private Ask(JSONObject value) {
        id = value.optString("id");
        name = Ai.clean(value.optString("name"), 64);
        tool = Ai.clean(value.optString("tool"), 64);
        text = lines(value.optString("text"));
        cut = value.optBoolean("cut");
        JSONArray list = value.optJSONArray("questions");
        for (int i = 0; list != null && i < list.length(); i++) {
            if (list.optJSONObject(i) != null) questions.add(new Question(list.optJSONObject(i)));
        }
    }

    static List<Ask> parse(JSONObject reply) {
        List<Ask> all = new ArrayList<>();
        JSONArray list = reply.optJSONArray("asks");
        for (int i = 0; list != null && i < list.length(); i++) {
            JSONObject value = list.optJSONObject(i);
            if (value == null || !value.optString("id").matches("[0-9a-f]{32}")) continue;
            Ask ask = new Ask(value);
            if (!ask.tool.equals("AskUserQuestion") || !ask.questions.isEmpty()) all.add(ask);
        }
        return all;
    }

    /** Clean text that keeps its line breaks. */
    static String lines(String text) {
        StringBuilder out = new StringBuilder();
        for (String line : text.split("\n")) out.append(out.length() == 0 ? "" : "\n").append(Ai.clean(line, 20000));
        return out.toString();
    }

    String summary() {
        if (questions.isEmpty()) return tool + ": " + text;
        StringBuilder all = new StringBuilder();
        for (Question question : questions) {
            all.append(all.length() == 0 ? "" : "\n").append(lines(question.text));
            for (int i = 0; i < question.labels.size(); i++) all.append("\n").append(question.numbered(i));
        }
        return all.toString();
    }

    /** Short and on one line, so the notification hides nothing. */
    boolean allowsQuickly() {
        return questions.isEmpty() && !cut && text.length() <= 150 && !text.contains("\n");
    }

    /** A notification shows all of it, so its buttons cannot answer something unseen. */
    boolean answersQuickly() {
        return single() && questions.get(0).text.length() <= 240 && questions.get(0).text.lines().count() <= 4;
    }

    /** One choice out of a few, for buttons. Android shows three. */
    boolean single() {
        return questions.size() == 1 && !questions.get(0).many;
    }

    static String verdict(boolean allow) {
        return allow ? "{\"allow\":true}" : "{\"allow\":false}";
    }

    /** `picked` has the chosen option numbers of every question, `typed` the person's own answer or "". */
    String answers(List<List<Integer>> picked, List<String> typed) {
        try {
            JSONObject answers = new JSONObject();
            for (int i = 0; i < questions.size(); i++) {
                Question question = questions.get(i);
                JSONArray labels = new JSONArray();
                for (int option : picked.get(i)) labels.put(question.labels.get(option));
                if (!typed.get(i).isEmpty()) labels.put(typed.get(i));
                answers.put(question.text, question.many ? labels : labels.getString(0));
            }
            return new JSONObject().put("allow", true).put("answers", answers).toString();
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }
}
