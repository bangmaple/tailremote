#undef NDEBUG
#include "tr_agents.h"

#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define A "aaaaaaaa-0000-4000-8000-000000000001"
#define B "bbbbbbbb-0000-4000-8000-000000000002"
#define L "cccccccc-0000-4000-8000-000000000003"
#define WIDE "eeeeeeee-0000-4000-8000-000000000005"
#define BIG "dddddddd-0000-4000-8000-000000000004"

static char home[] = "/tmp/tr-agents-XXXXXX";

static char *at(const char *rel) {
    static char path[4][512];
    static int i;
    i = (i + 1) % 4;
    snprintf(path[i], sizeof(path[i]), "%s/%s", home, rel);
    return path[i];
}

static void put(const char *rel, const char *text) {
    FILE *f = fopen(at(rel), "w");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
}

static tr_jv_t *take(tr_jb_t *jb) {
    size_t len = 0;
    char *json = tr_jb_take(jb, &len);
    assert(json);
    tr_jv_t *v = tr_json_parse(json, len);
    assert(v);
    free(json);
    return v;
}

static tr_jv_t *messages(const char *id, uint64_t before) {
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    assert(tr_agents_write_messages(&jb, home, id, before) == 200);
    return take(&jb);
}

static int status_of(const char *id) {
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    int r = tr_agents_write_messages(&jb, home, id, 0);
    tr_jb_free(&jb);
    return r;
}

static const tr_jv_t *session(const tr_jv_t *root, const char *id) {
    const tr_jv_t *list = tr_jv_get(root, "sessions"), *hit = NULL;
    for (size_t i = 0; i < tr_jv_len(list); ++i) {
        const tr_jv_t *s = tr_jv_at(list, i);
        if (strcmp(tr_jv_str(tr_jv_get(s, "id"), ""), id)) continue;
        assert(!hit); /* profiles that share a store must not repeat a session */
        hit = s;
    }
    return hit;
}

static const char *field(const tr_jv_t *v, const char *key) { return tr_jv_str(tr_jv_get(v, key), ""); }

/* Says that process `pid` has conversation `id` open. */
static void put_live(const char *rel, pid_t pid, const char *id, const char *status) {
    char path[64], stat[1024] = "", json[512], *save = NULL;
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    assert(f && fgets(stat, sizeof(stat), f) && fclose(f) == 0);
    char *p = strtok_r(strrchr(stat, ')') + 1, " ", &save);
    for (int i = 3; i < 22; ++i) p = strtok_r(NULL, " ", &save);
    snprintf(json, sizeof(json), "{\"pid\":%d,\"procStart\":\"%s\",\"sessionId\":\"%s\",\"status\":\"%s\"}", (int)pid, p, id, status);
    put(rel, json);
}

/* A stand-in "claude" that echoes what it gets, on a tmux server below the test home. */
/* Conversation B open in a program outside the host. */
static pid_t start_other(const char *config) {
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "CLAUDE_CONFIG_DIR=%s sleep 20 >/dev/null 2>&1 & echo $!", config);
    FILE *f = popen(cmd, "r");
    pid_t pid = 0;
    assert(f && fscanf(f, "%d", &pid) == 1 && pclose(f) == 0);
    usleep(100000);
    put_live(".claude/sessions/4.json", pid, B, "idle");
    return pid;
}

static void test_terminal(void) {
    assert(setenv("TMUX_TMPDIR", home, 1) == 0 && unsetenv("INVOCATION_ID") == 0 && unsetenv("TMUX") == 0);
    assert(mkdir(at("fake"), 0700) == 0);
    put("fake/claude", "#!/bin/sh\necho \"args $*\"\necho \"profile ${CLAUDE_CONFIG_DIR#\"$HOME\"}\"\nexec cat\n");
    assert(chmod(at("fake/claude"), 0700) == 0);
    char path[600], id[37];
    snprintf(path, sizeof(path), "%s:/usr/bin:/bin", at("fake"));
    assert(tr_agents_term_start(home, path, "claude", ".claude-none", NULL, false, home, id) == 400);
    assert(tr_agents_term_start(home, path, "claude", ".claude", "x", false, home, id) == 400);
    assert(tr_agents_term_start(home, path, "claude", ".claude", NULL, false, "relative", id) == 400);
    assert(tr_agents_term_start(home, path, "claude", ".claude", NULL, false, "/tmp/#(id)", id) == 400);
    assert(tr_agents_term_start(home, path, "claude", ".claude", NULL, false, home, id) == 200 && tr_agents_valid_id(id));
    assert(tr_agents_term_exists(id));
    assert(tr_agents_term_resize(id, 120, 40) == 200 && tr_agents_term_resize(id, 1, 1) == 400);
    assert(tr_agents_term_input(id, "Ti\xe1\xba\xbfng $(id);\r") == 200);
    usleep(500000);
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    assert(tr_agents_term_screen(&jb, id) == 200);
    tr_jv_t *v = take(&jb);
    const char *screen = tr_jv_str(tr_jv_get(v, "screen"), "");
    assert(strstr(screen, "--session-id") && strstr(screen, "Ti\xe1\xba\xbfng $(id);"));
    assert(tr_jv_i64(tr_jv_get(v, "cols"), 0) == 120);
    tr_json_free(v);
    static char paste[40001];
    memset(paste, 'a', 40000);
    assert(tr_agents_term_input(id, paste) == 200);
    assert(tr_agents_term_message(id, "hello\x1b") == 400);
    assert(tr_agents_term_message(id, " !id") == 400 && tr_agents_term_message(id, "/permissions") == 400);
    assert(tr_agents_term_message(id, "chat line") == 200);
    assert(tr_agents_term_input(id, "Esc to cancel\r") == 200);
    usleep(300000);
    assert(tr_agents_term_message(id, "yes") == 409);
    assert(tr_agents_term_resize(id, 20, 40) == 200);
    assert(tr_agents_term_input(id, "\rpadpadpadpadpadEsc to cancel\r") == 200);
    usleep(300000);
    assert(tr_agents_term_message(id, "yes") == 409);
    /* Resume: another program has it open, so only a take-over ends that one and starts here with its profile. */
    char again[37];
    pid_t pid = start_other("/tmp");
    /* An unknown profile or a missing program must leave the other one running. */
    assert(tr_agents_term_start(home, path, "claude", ".claude", B, true, home, again) == 409 && kill(pid, 0) == 0);
    assert(kill(pid, SIGKILL) == 0);
    pid = start_other(at(".claude-work/"));
    assert(tr_agents_term_start(home, "/nowhere", "claude", ".claude", B, true, home, again) == 404 && kill(pid, 0) == 0);
    assert(tr_agents_term_start(home, path, "claude", ".claude", B, false, home, again) == 409);
    assert(tr_agents_delete(home, B) == 409);
    assert(tr_agents_term_start(home, path, "claude", ".claude", B, true, home, again) == 200 && !strcmp(again, B));
    assert(kill(pid, 0) != 0 && !tr_agents_is_live(home, B));
    usleep(300000);
    tr_jb_init(&jb, 256);
    assert(tr_agents_term_screen(&jb, B) == 200);
    v = take(&jb);
    assert(strstr(tr_jv_str(tr_jv_get(v, "screen"), ""), "args --resume " B));
    assert(strstr(tr_jv_str(tr_jv_get(v, "screen"), ""), "profile " ) && strstr(tr_jv_str(tr_jv_get(v, "screen"), ""), "-work"));
    tr_json_free(v);
    assert(tr_agents_delete(home, B) == 409 && tr_agents_term_stop(B) == 200);
    char other[37];
    put("fake/codex", "#!/bin/sh\nexec cat\n");
    assert(chmod(at("fake/codex"), 0700) == 0);
    assert(tr_agents_term_start(home, path, "shell", "", NULL, false, home, other) == 400);
    assert(tr_agents_term_start(home, path, "codex", "", NULL, false, home, other) == 200);
    assert(tr_agents_term_message(other, "hello") == 403);
    tr_jb_init(&jb, 256);
    tr_agents_write_sessions(&jb, home);
    tr_jv_t *all = take(&jb);
    const tr_jv_t *rows = tr_jv_get(all, "sessions");
    bool listed = false;
    for (size_t i = 0; i < tr_jv_len(rows); ++i)
        listed |= !strcmp(field(tr_jv_at(rows, i), "id"), other) && !strcmp(field(tr_jv_at(rows, i), "agent"), "codex");
    assert(listed && tr_agents_term_stop(other) == 200);
    tr_json_free(all);
    assert(tr_agents_term_stop(id) == 200 && !tr_agents_term_exists(id) && tr_agents_term_stop(id) == 404);
}

int main(void) {
    assert(mkdtemp(home));
    const char *dirs[] = {".claude", ".claude/projects", ".claude/projects/p", ".claude/sessions", ".claude-work",
                          ".claude-mem", ".claude-mem/projects", "bin"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(*dirs); ++i) assert(mkdir(at(dirs[i]), 0700) == 0);
    put(".claude/settings.json", "{}");
    put(".claude/history.jsonl", "");
    put(".claude-work/settings.json", "{}");
    put(".claude-work/.credentials.json", "");
    assert(symlink(at(".claude/projects"), at(".claude-work/projects")) == 0);
    assert(symlink(at(".claude/sessions"), at(".claude-work/sessions")) == 0);
    put(".claude-mem/settings.json", "{}");
    put("bin/claude", "");
    assert(chmod(at("bin/claude"), 0700) == 0);

    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    tr_agents_write_list(&jb, home, at("bin"));
    tr_jv_t *v = take(&jb);
    const tr_jv_t *claude = tr_jv_at(tr_jv_get(v, "agents"), 0), *profiles = tr_jv_get(claude, "profiles");
    assert(tr_jv_bool(tr_jv_get(claude, "installed"), false) && tr_jv_len(profiles) == 2);
    assert(!strcmp(field(tr_jv_at(profiles, 0), "name"), "default"));
    assert(!strcmp(field(tr_jv_at(profiles, 1), "name"), "work"));
    assert(!tr_jv_bool(tr_jv_get(tr_jv_at(tr_jv_get(v, "agents"), 1), "installed"), true));
    tr_json_free(v);

    assert(tr_agents_valid_id(A) && !tr_agents_valid_id("../../x") && !tr_agents_valid_id(NULL));
    assert(!tr_agents_valid_id("AAAAAAAA-0000-4000-8000-000000000001"));

    FILE *f = fopen(at(".claude/projects/p/" A ".jsonl"), "w");
    assert(f);
    for (int i = 0; i < 120; ++i) {
        fprintf(f, "{\"type\":\"user\",\"cwd\":\"/work/app\",\"message\":{\"content\":\"m%d\"},\"timestamp\":\"t\"}\n", i);
        fprintf(f, "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"content\":\"hide\"}]}}\n");
        fprintf(f, "{\"type\":\"assistant\",\"isSidechain\":true,\"message\":{\"content\":\"hide\"}}\n");
        if (i == 60) { /* one line larger than the window */
            fputs("{\"type\":\"attachment\",\"x\":\"", f);
            for (int k = 0; k < 9 << 20; ++k) fputc('x', f);
            fputs("\"}\n", f);
        }
    }
    fputs("{\"type\":\"custom-title\",\"customTitle\":\"Mine\"}\n{\"type\":\"ai-title\",\"aiTitle\":\"Robot\"}\n", f);
    fputs("{\"type\":\"user\",\"message\":{\"content\":\"half", f);
    assert(fclose(f) == 0);

    bool seen[120] = {false};
    uint64_t before = 0;
    int total = 0, pages = 0;
    do {
        v = messages(A, before);
        const tr_jv_t *list = tr_jv_get(v, "messages");
        int last = -1;
        assert(tr_jv_len(list) <= 50 && ++pages < 20);
        for (size_t i = 0; i < tr_jv_len(list); ++i) {
            int n = -1;
            assert(sscanf(field(tr_jv_at(list, i), "text"), "m%d", &n) == 1 && n > last && !seen[n]);
            seen[n] = true;
            last = n;
            ++total;
        }
        before = (uint64_t)tr_jv_i64(tr_jv_get(v, "before"), 0);
        tr_json_free(v);
    } while (before);
    assert(total == 120);

    put(".claude/projects/p/" B ".jsonl",
        "{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"thinking\",\"thinking\":\"hide\"},"
        "{\"type\":\"text\",\"text\":\"one\"},{\"type\":\"text\",\"text\":\"two\"},"
        "{\"type\":\"tool_use\",\"name\":\"Bash\"}]}}\n");
    v = messages(B, 0);
    const tr_jv_t *m = tr_jv_at(tr_jv_get(v, "messages"), 0);
    assert(tr_jv_len(tr_jv_get(v, "messages")) == 1 && !strcmp(field(m, "text"), "one\n\ntwo"));
    assert(!strcmp(tr_jv_str(tr_jv_at(tr_jv_get(m, "tools"), 0), ""), "Bash"));
    tr_json_free(v);

    assert(symlink("/etc/passwd", at(".claude/projects/p/" L ".jsonl")) == 0);
    assert(status_of(L) == 404 && status_of("../../x") == 400);

    /* A is run by this process; B names this pid with another start time. */
    char json[512];
    put_live(".claude/sessions/1.json", getpid(), A, "busy");
    snprintf(json, sizeof(json), "{\"pid\":%d,\"procStart\":\"1\",\"sessionId\":\"" B "\",\"status\":\"busy\"}", getpid());
    put(".claude/sessions/2.json", json);
    put(".claude/sessions/3.json", "{broken");

    int fd = open(at(".claude/projects/p/" BIG ".jsonl"), O_CREAT | O_WRONLY, 0600);
    const char tail[] = "\n{\"type\":\"user\",\"message\":{\"content\":\"end\"}}\n";
    assert(fd >= 0 && pwrite(fd, tail, sizeof(tail) - 1, 1 << 30) == (ssize_t)sizeof(tail) - 1 && close(fd) == 0);
    /* A last line longer than the title window, and a folder name whose 200th byte is inside a character. */
    f = fopen(at(".claude/projects/p/" WIDE ".jsonl"), "w");
    assert(f);
    fputs("{\"cwd\":\"/work/a", f);
    for (int i = 0; i < 120; ++i) fputs("\u00e9", f);
    fputs("\"}\n{\"x\":\"", f);
    for (int i = 0; i < 2 << 20; ++i) fputc('x', f);
    assert(fclose(f) == 0);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    tr_json_free(messages(BIG, 0));
    tr_jb_init(&jb, 256);
    tr_agents_write_sessions(&jb, home);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    assert(t1.tv_sec - t0.tv_sec < 2);
    v = take(&jb);
    assert(tr_jv_len(tr_jv_get(v, "sessions")) == 4 && !session(v, L));
    assert(!strcmp(field(session(v, A), "title"), "Mine") && !strcmp(field(session(v, A), "cwd"), "/work/app"));
    assert(!strncmp(field(session(v, WIDE), "cwd"), "/work/a", 7));
    assert(strlen(field(session(v, WIDE), "title")) == 199);
    assert(!strcmp(field(session(v, A), "status"), "busy") && !strcmp(field(session(v, B), "status"), "closed"));
    tr_json_free(v);

    /* Another title, then the trash. The stand-in moves what it is given. */
    assert(tr_agents_rename(home, B, "") == 400 && tr_agents_rename(home, B, "a\nb") == 400 && tr_agents_rename(home, L, "x") == 404);
    char longest[604] = "";
    for (int i = 0; i < 200; ++i) strcat(longest, "\xe1\xba\xbf");
    assert(tr_agents_rename(home, B, longest) == 200);
    tr_jb_init(&jb, 256);
    tr_agents_write_sessions(&jb, home);
    v = take(&jb);
    assert(!strcmp(field(session(v, B), "title"), longest));
    tr_json_free(v);
    assert(tr_agents_rename(home, B, strcat(longest, "x")) == 400);
    assert(tr_agents_rename(home, B, " Ti\xe1\xba\xbfng \"Vi\xe1\xbb\x87t\"") == 200);
    tr_jb_init(&jb, 256);
    tr_agents_write_sessions(&jb, home);
    v = take(&jb);
    assert(!strcmp(field(session(v, B), "title"), "Ti\xe1\xba\xbfng \"Vi\xe1\xbb\x87t\""));
    tr_json_free(v);

    test_terminal();
    put("fake/gio", "#!/bin/sh\n[ \"$1 $2\" = 'trash --' ] && mv \"$3\" \"$HOME/trash/\"\n");
    assert(chmod(at("fake/gio"), 0700) == 0 && mkdir(at("trash"), 0700) == 0 && mkdir(at(".claude/projects/p/" WIDE), 0700) == 0);
    char path[600];
    snprintf(path, sizeof(path), "%s:/usr/bin:/bin", at("fake"));
    assert(setenv("PATH", path, 1) == 0 && setenv("HOME", home, 1) == 0);
    assert(tr_agents_delete(home, WIDE) == 200 && tr_agents_delete(home, WIDE) == 404 && tr_agents_delete(home, L) == 404);
    assert(access(at("trash/" WIDE ".jsonl"), F_OK) == 0 && access(at("trash/" WIDE), F_OK) == 0);
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", home);
    assert(system(cmd) == 0);
    puts("test_agents: PASS");
    return 0;
}
