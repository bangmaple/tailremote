#include "tr_agents.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#define ASK_ID 32
#define MAX_ASKS 16
#define MAX_EVENT (2u << 20)
#define MAX_TEXT (16u << 10)
#define TICK_US 250000
#define SETTLE_TICKS 40 /* 10 s for the session to say that it waits */

/* <folder>/<id>.json holds the question and is locked while its hook lives; <id>.answer is what the hook prints. */
static bool ask_path(char *out, size_t cap, const char *id, const char *suffix) {
    const char *run = getenv("XDG_RUNTIME_DIR");
    char fallback[32];
    snprintf(fallback, sizeof(fallback), "/run/user/%u", (unsigned)getuid());
    int n = snprintf(out, cap, "%s/tailremote-asks%s%s%s", run && run[0] ? run : fallback, id ? "/" : "", id ? id : "", suffix);
    return n > 0 && (size_t)n < cap;
}

static bool valid(const char *id) {
    return strlen(id) == ASK_ID && strspn(id, "0123456789abcdef") == ASK_ID;
}

static char *read_all(int fd, size_t *len) {
    char *buf = malloc(MAX_EVENT + 1);
    *len = 0;
    for (ssize_t n; buf && *len <= MAX_EVENT; *len += (size_t)n) {
        n = read(fd, buf + *len, MAX_EVENT + 1 - *len);
        if (n < 0 && errno == EINTR) n = 0;
        else if (n <= 0) break;
    }
    if (buf && *len <= MAX_EVENT) return buf;
    free(buf);
    return NULL;
}

static bool write_all(int fd, const char *text, size_t len) {
    for (ssize_t n; len; text += n, len -= (size_t)n) {
        n = write(fd, text, len);
        if (n < 0 && errno == EINTR) n = 0;
        else if (n <= 0) return false;
    }
    return true;
}

/* The question of a living hook, or NULL. What a killed hook left behind goes away here. */
static tr_jv_t *open_ask(const char *id) {
    char path[PATH_MAX];
    if (!valid(id) || !ask_path(path, sizeof(path), id, ".json")) return NULL;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return NULL;
    size_t len = 0;
    char *text = NULL;
    if (flock(fd, LOCK_SH | LOCK_NB) == 0) {
        unlink(path);
        if (ask_path(path, sizeof(path), id, ".answer")) unlink(path);
    } else {
        text = read_all(fd, &len);
    }
    close(fd);
    tr_jv_t *v = text ? tr_json_parse(text, len) : NULL;
    free(text);
    return v;
}

int tr_agents_ask(const char *home) {
    size_t len = 0;
    char *event = read_all(STDIN_FILENO, &len);
    tr_jv_t *v = event ? tr_json_parse(event, len) : NULL;
    char session[37], name[256], id[ASK_ID + 1], dir[PATH_MAX], path[PATH_MAX], hidden[PATH_MAX], answer[PATH_MAX];
    snprintf(session, sizeof(session), "%s", tr_jv_str(tr_jv_get(v, "session_id"), ""));
    bool ok = tr_jv_get(v, "tool_input") && tr_agents_live_name(home, session, name, sizeof(name));
    tr_json_free(v);
    unsigned char raw[ASK_ID / 2];
    ok = ok && getrandom(raw, sizeof(raw), 0) == (ssize_t)sizeof(raw);
    for (size_t i = 0; ok && i < sizeof(raw); ++i) snprintf(id + 2 * i, 3, "%02x", raw[i]);
    ok = ok && ask_path(dir, sizeof(dir), NULL, "") && ask_path(path, sizeof(path), id, ".json") &&
         ask_path(hidden, sizeof(hidden), id, ".new") && ask_path(answer, sizeof(answer), id, ".answer") &&
         (mkdir(dir, 0700) == 0 || errno == EEXIST);
    int fd = ok ? open(hidden, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600) : -1;
    if (fd >= 0) {
        tr_jb_t jb;
        tr_jb_init(&jb, 256);
        tr_jb_str(&jb, name);
        size_t quoted_len = 0;
        char *quoted = tr_jb_take(&jb, &quoted_len);
        ok = quoted && flock(fd, LOCK_EX) == 0 && write_all(fd, "{\"name\":", 8) && write_all(fd, quoted, quoted_len) &&
             write_all(fd, ",\"event\":", 9) && write_all(fd, event, len) && write_all(fd, "}", 1) && rename(hidden, path) == 0;
        free(quoted);
        if (!ok) unlink(hidden);
    }
    free(event);
    if (fd < 0 || !ok) return 0;
    /* Claude Code shows its own dialog meanwhile and does not stop this process when that is answered.
     * shortcut: while the session already asks the next thing, an answered one stays listed; answering it does nothing. */
    bool waited = false;
    for (int tick = 0; getppid() != 1; ++tick) {
        int got = open(answer, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (got >= 0) {
            char *text = read_all(got, &len);
            if (text) write_all(STDOUT_FILENO, text, len);
            free(text);
            close(got);
            break;
        }
        if (tick % 4 == 0) {
            const char *status = NULL;
            pid_t live = tr_agents_live(home, session, &status);
            bool waits = live && !strcmp(status, "waiting");
            waited |= waits;
            if (!live || (!waits && (waited || tick > SETTLE_TICKS))) break;
        }
        usleep(TICK_US);
    }
    unlink(path);
    unlink(answer);
    return 0;
}

static void put_value(tr_jb_t *jb, const tr_jv_t *v) {
    switch (v ? v->type : TR_JV_NULL) {
        case TR_JV_NULL: tr_jb_null(jb); break;
        case TR_JV_BOOL: tr_jb_bool(jb, v->u.b); break;
        case TR_JV_NUMBER:
            if (v->u.num.is_int) tr_jb_int(jb, v->u.num.i);
            else tr_jb_double(jb, v->u.num.d);
            break;
        case TR_JV_STRING: tr_jb_strn(jb, v->u.str.s, v->u.str.len); break;
        case TR_JV_ARRAY:
            tr_jb_arr_begin(jb);
            for (size_t i = 0; i < v->u.arr.count; ++i) put_value(jb, v->u.arr.items[i]);
            tr_jb_arr_end(jb);
            break;
        case TR_JV_OBJECT:
            tr_jb_obj_begin(jb);
            for (size_t i = 0; i < v->u.obj.count; ++i) {
                tr_jb_key(jb, v->u.obj.pairs[i].key);
                put_value(jb, v->u.obj.pairs[i].val);
            }
            tr_jb_obj_end(jb);
            break;
    }
}

/* The one argument that says it all: a command or a plan. Empty when others matter too, such as a sandbox turned off. */
static const char *main_text(const char *tool, const tr_jv_t *input) {
    static const char *const bash[] = {"command", "description", "timeout", "run_in_background", NULL};
    static const char *const plan[] = {"plan", "planFilePath", NULL};
    const char *const *known = !strcmp(tool, "Bash") ? bash : !strcmp(tool, "ExitPlanMode") ? plan : NULL;
    if (!known || !input || input->type != TR_JV_OBJECT) return "";
    for (size_t i = 0; i < input->u.obj.count; ++i) {
        const char *const *k = known;
        while (*k && strcmp(*k, input->u.obj.pairs[i].key)) ++k;
        if (!*k) return "";
    }
    return tr_jv_str(tr_jv_get(input, known[0]), "");
}

/* What the person decides about, in full: the main text, else every argument. */
void tr_agents_put_tool_text(tr_jb_t *jb, const char *tool, const tr_jv_t *input) {
    const char *text = main_text(tool, input);
    char *json = NULL;
    if (!text[0]) {
        size_t len = 0;
        tr_jb_t all;
        tr_jb_init(&all, 256);
        put_value(&all, input);
        json = tr_jb_take(&all, &len);
        text = json ? json : "";
    }
    size_t n = strnlen(text, MAX_TEXT + 1);
    bool cut = n > MAX_TEXT;
    if (cut) for (n = MAX_TEXT; n && ((unsigned char)text[n] & 0xc0) == 0x80;) --n;
    tr_jb_key(jb, "text");
    tr_jb_strn(jb, text, n);
    tr_jb_kv_bool(jb, "cut", cut);
    free(json);
}

static int by_name(const void *a, const void *b) { return strcmp(a, b); }

/* Ids of the open questions, sorted, so that the same ones always give the same key. */
static size_t find_asks(char (*ids)[ASK_ID + 1]) {
    char dir[PATH_MAX];
    DIR *d = ask_path(dir, sizeof(dir), NULL, "") ? opendir(dir) : NULL;
    size_t count = 0;
    for (struct dirent *e; d && count < MAX_ASKS && (e = readdir(d));) {
        char *dot = strchr(e->d_name, '.');
        if (!dot || strcmp(dot, ".json")) continue;
        *dot = '\0';
        if (valid(e->d_name)) memcpy(ids[count++], e->d_name, ASK_ID + 1);
    }
    if (d) closedir(d);
    qsort(ids, count, sizeof(*ids), by_name);
    return count;
}

bool tr_agents_write_asks(tr_jb_t *jb, const char *seen) {
    char ids[MAX_ASKS][ASK_ID + 1], key[17];
    size_t count = find_asks(ids);
    tr_jv_t *asks[MAX_ASKS];
    uint64_t hash = 14695981039346656037u;
    for (size_t i = 0; i < count; ++i) {
        asks[i] = open_ask(ids[i]);
        for (const char *p = asks[i] ? ids[i] : ""; *p; ++p) hash = (hash ^ (unsigned char)*p) * 1099511628211u;
    }
    snprintf(key, sizeof(key), "%016llx", (unsigned long long)hash);
    bool news = strcmp(key, seen) != 0;
    if (news) {
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "key", key);
        tr_jb_kv_arr_begin(jb, "asks");
    }
    for (size_t i = 0; i < count; ++i) {
        const tr_jv_t *event = tr_jv_get(asks[i], "event"), *input = tr_jv_get(event, "tool_input");
        const char *tool = tr_jv_str(tr_jv_get(event, "tool_name"), "");
        if (news && asks[i]) {
            tr_jb_obj_begin(jb);
            tr_jb_kv_str(jb, "id", ids[i]);
            tr_jb_kv_str(jb, "session", tr_jv_str(tr_jv_get(event, "session_id"), ""));
            tr_jb_kv_str(jb, "name", tr_jv_str(tr_jv_get(asks[i], "name"), ""));
            tr_jb_kv_str(jb, "tool", tool);
            if (!strcmp(tool, "AskUserQuestion")) {
                tr_jb_key(jb, "questions");
                put_value(jb, tr_jv_get(input, "questions"));
            } else {
                tr_agents_put_tool_text(jb, tool, input);
            }
            tr_jb_obj_end(jb);
        }
        tr_json_free(asks[i]);
    }
    if (news) {
        tr_jb_arr_end(jb);
        tr_jb_obj_end(jb);
    }
    return news;
}

/* The answers belong to exactly these questions: one text, or for multiSelect a list of texts. */
static bool answers_all(const tr_jv_t *questions, const tr_jv_t *answers) {
    size_t n = tr_jv_len(questions);
    if (!n || !answers || answers->type != TR_JV_OBJECT || answers->u.obj.count != n) return false;
    for (size_t i = 0; i < n; ++i) {
        const tr_jv_t *q = tr_jv_at(questions, i), *a = tr_jv_get(answers, tr_jv_str(tr_jv_get(q, "question"), ""));
        bool many = a && a->type == TR_JV_ARRAY && tr_jv_bool(tr_jv_get(q, "multiSelect"), false) && tr_jv_len(a);
        for (size_t k = 0; many && k < tr_jv_len(a); ++k) many = tr_jv_str(tr_jv_at(a, k), "")[0] != '\0';
        if (!many && !tr_jv_str(a, "")[0]) return false;
    }
    return true;
}

/* Claude Code takes several choices as one text with commas. */
static void put_answers(tr_jb_t *jb, const tr_jv_t *answers) {
    tr_jb_kv_obj_begin(jb, "answers");
    for (size_t i = 0; i < answers->u.obj.count; ++i) {
        const tr_jv_t *a = answers->u.obj.pairs[i].val;
        char *text = NULL;
        size_t len = 0;
        FILE *all = a->type == TR_JV_ARRAY ? open_memstream(&text, &len) : NULL;
        for (size_t k = 0; all && k < tr_jv_len(a); ++k) fprintf(all, "%s%s", k ? ", " : "", tr_jv_str(tr_jv_at(a, k), ""));
        if (all) fclose(all);
        tr_jb_kv_str(jb, answers->u.obj.pairs[i].key, text ? text : tr_jv_str(a, ""));
        free(text);
    }
    tr_jb_obj_end(jb);
}

int tr_agents_answer(const char *id, const tr_jv_t *body) {
    tr_jv_t *ask = open_ask(id);
    if (!ask) return 404;
    const tr_jv_t *event = tr_jv_get(ask, "event"), *input = tr_jv_get(event, "tool_input");
    const tr_jv_t *allow = tr_jv_get(body, "allow"), *answers = tr_jv_get(body, "answers");
    const tr_jv_t *questions = tr_jv_get(input, "questions");
    const char *tool = tr_jv_str(tr_jv_get(event, "tool_name"), "");
    bool asks = !strcmp(tool, "AskUserQuestion");
    bool yes = tr_jv_bool(allow, false);
    if (!allow || allow->type != TR_JV_BOOL || (yes && asks && !answers_all(questions, answers))) {
        tr_json_free(ask);
        return 400;
    }
    tr_jb_t jb;
    tr_jb_init(&jb, 1024);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_obj_begin(&jb, "hookSpecificOutput");
    tr_jb_kv_str(&jb, "hookEventName", "PermissionRequest");
    tr_jb_kv_obj_begin(&jb, "decision");
    tr_jb_kv_str(&jb, "behavior", yes ? "allow" : "deny");
    if (!yes) tr_jb_kv_str(&jb, "message", "The user said no on their phone.");
    /* Questions and plans count as answered only with their input sent back. */
    if (yes && (asks || !strcmp(tool, "ExitPlanMode"))) {
        tr_jb_kv_obj_begin(&jb, "updatedInput");
        for (size_t i = 0; input->type == TR_JV_OBJECT && i < input->u.obj.count; ++i) {
            if (asks && !strcmp(input->u.obj.pairs[i].key, "answers")) continue;
            tr_jb_key(&jb, input->u.obj.pairs[i].key);
            put_value(&jb, input->u.obj.pairs[i].val);
        }
        if (asks) put_answers(&jb, answers);
        tr_jb_obj_end(&jb);
    }
    tr_jb_obj_end(&jb);
    tr_jb_obj_end(&jb);
    tr_jb_obj_end(&jb);
    tr_json_free(ask);
    size_t len = 0;
    char *text = tr_jb_take(&jb, &len), path[PATH_MAX], hidden[PATH_MAX], suffix[32];
    static _Atomic unsigned tries;
    snprintf(suffix, sizeof(suffix), ".%u.new", ++tries);
    int status = 500;
    int fd = text && ask_path(path, sizeof(path), id, ".answer") && ask_path(hidden, sizeof(hidden), id, suffix)
                 ? open(hidden, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600) : -1;
    if (fd >= 0) {
        bool written = write_all(fd, text, len);
        close(fd);
        /* link, not rename: the first answer stays. */
        if (written) status = link(hidden, path) == 0 ? 200 : errno == EEXIST ? 409 : 500;
        unlink(hidden);
    }
    free(text);
    return status;
}
