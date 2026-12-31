#include "tr_agents.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_PROFILES 32
#define MAX_LIVE 256
#define MAX_SESSIONS 500
#define TITLE_WINDOW (1u << 20)
#define PROMPT_WINDOW (256u << 10)
#define PAGE_WINDOW (4u << 20)
#define PAGE_MESSAGES 50
#define MAX_PICTURES 200
#define MAX_TEXT (16u << 10)
#define ID_LEN 36
#define MAX_AGENTS 32
#define MAX_TOOL_MESSAGES 50
#define AGENT_QUIET_S (30 * 60)
#define MAX_QUEUE 32
#define MAX_WAITING 2048

typedef struct {
    char dir[NAME_MAX + 1];
} profile_t;

typedef struct {
    char id[ID_LEN + 1];
    pid_t pid;
    time_t started;
    const char *status;
    char name[256];
    bool shell; /* idle, with a command in the background */
    int64_t since; /* when the status changed, in ms */
} live_t;

typedef struct {
    char id[ID_LEN + 1];
    char store[PATH_MAX];
    char project[NAME_MAX + 1];
    time_t updated;
} session_t;

bool tr_agents_valid_id(const char *id) {
    if (!id || strlen(id) != ID_LEN) return false;
    for (int i = 0; i < ID_LEN; ++i) {
        bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? id[i] != '-' : !strchr("0123456789abcdef", id[i])) return false;
    }
    return true;
}

static bool exists(const char *home, const char *dir, const char *name) {
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%s/%s/%s", home, dir, name);
    return n > 0 && (size_t)n < sizeof(path) && access(path, F_OK) == 0;
}

static int by_dir(const void *a, const void *b) {
    return strcmp(((const profile_t *)a)->dir, ((const profile_t *)b)->dir);
}

static int find_profiles(const char *home, profile_t *out) {
    DIR *d = opendir(home);
    if (!d) return 0;
    int count = 0;
    for (struct dirent *e; count < MAX_PROFILES && (e = readdir(d));) {
        if (strcmp(e->d_name, ".claude") && strncmp(e->d_name, ".claude-", 8)) continue;
        /* Tools that sit beside Claude Code use similar folders, but have no login and no history. */
        if (!exists(home, e->d_name, "settings.json") || !exists(home, e->d_name, "projects/.") ||
            (!exists(home, e->d_name, "history.jsonl") && !exists(home, e->d_name, ".credentials.json"))) continue;
        snprintf(out[count++].dir, sizeof(out->dir), "%s", e->d_name);
    }
    closedir(d);
    qsort(out, (size_t)count, sizeof(*out), by_dir);
    return count;
}

/* Real paths of <profile>/<name>; profiles that link to one folder give it once. */
static int find_folders(const char *home, const char *name, char (*out)[PATH_MAX]) {
    profile_t profiles[MAX_PROFILES];
    int count = 0, n = find_profiles(home, profiles);
    for (int i = 0; i < n; ++i) {
        char path[PATH_MAX];
        int len = snprintf(path, sizeof(path), "%s/%s/%s", home, profiles[i].dir, name);
        if (len < 0 || (size_t)len >= sizeof(path) || !realpath(path, out[count])) continue;
        bool known = false;
        for (int j = 0; j < count; ++j) known |= !strcmp(out[j], out[count]);
        if (!known) ++count;
    }
    return count;
}

bool tr_agents_has_profile(const char *home, const char *dir) {
    profile_t profiles[MAX_PROFILES];
    for (int i = 0, n = find_profiles(home, profiles); i < n; ++i)
        if (dir && !strcmp(profiles[i].dir, dir)) return true;
    return false;
}

bool tr_agents_find_program(const char *program, const char *path, char *out, size_t cap) {
    for (const char *p = path ? path : ""; *p;) {
        size_t len = strcspn(p, ":");
        char file[PATH_MAX];
        struct stat st;
        int n = snprintf(file, sizeof(file), "%.*s/%s", (int)len, p, program);
        if (*p == '/' && n > 0 && (size_t)n < sizeof(file) && stat(file, &st) == 0 && S_ISREG(st.st_mode) &&
            access(file, X_OK) == 0) return snprintf(out, cap, "%s", file) < (int)cap;
        p += len + (p[len] == ':');
    }
    return false;
}

void tr_agents_write_list(tr_jb_t *jb, const char *home, const char *path) {
    static const char *const agents[][2] = {{"claude", "claude"}, {"codex", "codex"}, {"antigravity", "agy"}};
    tr_jb_obj_begin(jb);
    tr_jb_kv_arr_begin(jb, "agents");
    for (size_t i = 0; i < sizeof(agents) / sizeof(*agents); ++i) {
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "id", agents[i][0]);
        char program[PATH_MAX];
        tr_jb_kv_bool(jb, "installed", tr_agents_find_program(agents[i][1], path, program, sizeof(program)));
        tr_jb_kv_arr_begin(jb, "profiles");
        if (i == 0) {
            profile_t profiles[MAX_PROFILES];
            int n = find_profiles(home, profiles);
            for (int j = 0; j < n; ++j) {
                tr_jb_obj_begin(jb);
                tr_jb_kv_str(jb, "name", profiles[j].dir[7] ? profiles[j].dir + 8 : "default");
                tr_jb_kv_str(jb, "dir", profiles[j].dir);
                tr_jb_obj_end(jb);
            }
        }
        tr_jb_arr_end(jb);
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
    tr_jb_obj_end(jb);
}

static size_t read_at(int fd, char *buf, size_t len, uint64_t offset) {
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, buf + done, len - done, (off_t)(offset + done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += (size_t)n;
    }
    return done;
}

static int open_regular(int dir, const char *name, struct stat *st) {
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0 && (fstat(fd, st) != 0 || !S_ISREG(st->st_mode))) {
        close(fd);
        fd = -1;
    }
    return fd;
}

static void copy_text(char *out, size_t cap, const char *text);

/* The start time tells a running agent from another process that got the same pid. */
static bool process_matches(int64_t pid, const char *start) {
    char path[64], buf[1024];
    if (pid <= 0 || !start[0]) return false;
    snprintf(path, sizeof(path), "/proc/%lld/stat", (long long)pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    size_t n = read_at(fd, buf, sizeof(buf) - 1, 0);
    close(fd);
    buf[n] = '\0';
    char *save = NULL, *p = strrchr(buf, ')');
    char *field = p ? strtok_r(p + 1, " ", &save) : NULL;
    for (int i = 3; field && i < 22; ++i) field = strtok_r(NULL, " ", &save);
    return field && !strcmp(field, start);
}

static int find_live(const char *home, live_t *out) {
    char (*folders)[PATH_MAX] = malloc(sizeof(*folders) * MAX_PROFILES);
    if (!folders) return 0;
    int count = 0, n = find_folders(home, "sessions", folders);
    for (int i = 0; i < n; ++i) {
        DIR *d = opendir(folders[i]);
        if (!d) continue;
        for (struct dirent *e; count < MAX_LIVE && (e = readdir(d));) {
            size_t len = strlen(e->d_name);
            struct stat st;
            if (len < 6 || strcmp(e->d_name + len - 5, ".json")) continue;
            int fd = open_regular(dirfd(d), e->d_name, &st);
            if (fd < 0) continue;
            char buf[16384];
            size_t got = read_at(fd, buf, sizeof(buf), 0);
            close(fd);
            tr_jv_t *v = tr_json_parse(buf, got);
            const char *id = tr_jv_str(tr_jv_get(v, "sessionId"), "");
            if (tr_agents_valid_id(id) && process_matches(tr_jv_i64(tr_jv_get(v, "pid"), 0),
                                                          tr_jv_str(tr_jv_get(v, "procStart"), ""))) {
                snprintf(out[count].id, sizeof(out->id), "%s", id);
                out[count].pid = (pid_t)tr_jv_i64(tr_jv_get(v, "pid"), 0);
                out[count].started = (time_t)(tr_jv_i64(tr_jv_get(v, "startedAt"), 0) / 1000);
                const char *cwd = tr_jv_str(tr_jv_get(v, "cwd"), ""), *folder = strrchr(cwd, '/');
                copy_text(out[count].name, sizeof(out->name), tr_jv_str(tr_jv_get(v, "name"), folder ? folder + 1 : cwd));
                /* "waiting" = it asks something, "idle" = its turn is over, "shell" = over, with a command in the background. An unknown state counts as asking, so nothing is typed. */
                const char *status = tr_jv_str(tr_jv_get(v, "status"), "");
                out[count].shell = !strcmp(status, "shell");
                out[count].since = tr_jv_i64(tr_jv_get(v, "statusUpdatedAt"), 0);
                out[count++].status = !strcmp(status, "busy") ? "busy" : !strcmp(status, "idle") || !strcmp(status, "shell") ? "idle" : "waiting";
            }
            tr_json_free(v);
        }
        closedir(d);
    }
    free(folders);
    return count;
}

static bool find_one(const char *home, const char *id, live_t *out) {
    live_t *live = malloc(sizeof(*live) * MAX_LIVE);
    bool found = false;
    for (int i = 0, n = live ? find_live(home, live) : 0; i < n; ++i) {
        if (strcmp(live[i].id, id)) continue;
        *out = live[i];
        found = true;
    }
    free(live);
    return found;
}

pid_t tr_agents_live(const char *home, const char *id, const char **status) {
    live_t one;
    bool found = find_one(home, id, &one);
    if (status) *status = found ? one.status : "closed";
    return found ? one.pid : 0;
}

bool tr_agents_has_shell(const char *home, const char *id) {
    live_t one;
    return find_one(home, id, &one) && one.shell;
}

bool tr_agents_live_name(const char *home, const char *id, char *out, size_t cap) {
    live_t one;
    bool found = find_one(home, id, &one);
    if (found) snprintf(out, cap, "%s", one.name);
    return found;
}

static int open_project(const char *store, const char *project) {
    int root = open(store, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (root < 0) return -1;
    int fd = openat(root, project, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(root);
    return fd;
}

static int newest_first(const void *a, const void *b) {
    const session_t *x = a, *y = b;
    return (x->updated < y->updated) - (x->updated > y->updated);
}

static session_t *find_sessions(const char *home, size_t *count) {
    char (*stores)[PATH_MAX] = malloc(sizeof(*stores) * MAX_PROFILES);
    session_t *list = NULL;
    size_t cap = 0;
    *count = 0;
    int n = stores ? find_folders(home, "projects", stores) : 0;
    for (int i = 0; i < n; ++i) {
        DIR *root = opendir(stores[i]);
        if (!root) continue;
        for (struct dirent *p; (p = readdir(root));) {
            if (p->d_name[0] == '.') continue;
            int fd = open_project(stores[i], p->d_name);
            DIR *project = fd >= 0 ? fdopendir(fd) : NULL;
            if (!project) {
                if (fd >= 0) close(fd);
                continue;
            }
            for (struct dirent *e; (e = readdir(project));) {
                char id[ID_LEN + 1];
                struct stat st;
                if (strlen(e->d_name) != ID_LEN + 6 || strcmp(e->d_name + ID_LEN, ".jsonl")) continue;
                memcpy(id, e->d_name, ID_LEN);
                id[ID_LEN] = '\0';
                if (!tr_agents_valid_id(id) || fstatat(dirfd(project), e->d_name, &st, AT_SYMLINK_NOFOLLOW) ||
                    !S_ISREG(st.st_mode)) continue;
                if (*count == cap) {
                    size_t next = cap ? cap * 2 : 64;
                    session_t *grown = realloc(list, next * sizeof(*list));
                    if (!grown) break;
                    list = grown;
                    cap = next;
                }
                session_t *s = &list[(*count)++];
                memcpy(s->id, id, sizeof(id));
                snprintf(s->store, sizeof(s->store), "%s", stores[i]);
                snprintf(s->project, sizeof(s->project), "%s", p->d_name);
                s->updated = st.st_mtime;
            }
            closedir(project);
        }
        closedir(root);
    }
    free(stores);
    if (*count) qsort(list, *count, sizeof(*list), newest_first);
    return list;
}

static int open_session(const session_t *s, struct stat *st) {
    char name[ID_LEN + 7];
    snprintf(name, sizeof(name), "%s.jsonl", s->id);
    int dir = open_project(s->store, s->project);
    if (dir < 0) return -1;
    int fd = open_regular(dir, name, st);
    close(dir);
    return fd;
}

/* Copies at most cap - 1 bytes without splitting a UTF-8 character. */
static void copy_text(char *out, size_t cap, const char *text) {
    size_t n = strnlen(text, cap - 1);
    while (text[n] && n && ((unsigned char)text[n] & 0xc0) == 0x80) --n;
    memcpy(out, text, n);
    out[n] = '\0';
}

/* Copies string `key` of the newest record in buf that has it. `type` NULL = any record. */
static bool last_value(const char *buf, size_t len, const char *type, const char *key, char *out, size_t cap) {
    char needle[64];
    int needle_len = snprintf(needle, sizeof(needle), "\"%s\"", key);
    size_t end = len;
    for (int tries = 0; end > 0 && tries < 50;) {
        const char *nl = memrchr(buf, '\n', end);
        size_t start = nl ? (size_t)(nl - buf) + 1 : 0;
        if (memmem(buf + start, end - start, needle, (size_t)needle_len)) {
            ++tries;
            tr_jv_t *v = tr_json_parse(buf + start, end - start);
            const char *value = tr_jv_str(tr_jv_get(v, key), "");
            bool found = value[0] && (!type || !strcmp(tr_jv_str(tr_jv_get(v, "type"), ""), type));
            if (found) copy_text(out, cap, value);
            tr_json_free(v);
            if (found) return true;
        }
        end = start ? start - 1 : 0;
    }
    return false;
}

static bool is_message(const tr_jv_t *v, bool subagent);
static bool block_is(const tr_jv_t *b, const char *type);

/* The first line a person typed, for a conversation without a title. */
static bool first_prompt(int fd, char *buf, char *out, size_t cap) {
    size_t len = read_at(fd, buf, PROMPT_WINDOW, 0);
    for (char *line = buf, *end; (end = memchr(line, '\n', len - (size_t)(line - buf))); line = end + 1) {
        if (!memmem(line, (size_t)(end - line), "\"user\"", 6)) continue;
        tr_jv_t *v = tr_json_parse(line, (size_t)(end - line));
        const char *text = "";
        if (is_message(v, false) && !strcmp(tr_jv_str(tr_jv_get(v, "type"), ""), "user")) {
            const tr_jv_t *content = tr_jv_get(tr_jv_get(v, "message"), "content");
            text = tr_jv_str(content, "");
            for (size_t i = 0; tr_jv_is_arr(content) && !text[0] && i < tr_jv_len(content); ++i)
                if (block_is(tr_jv_at(content, i), "text")) text = tr_jv_str(tr_jv_get(tr_jv_at(content, i), "text"), "");
        }
        text += strspn(text, " \t\r\n");
        /* Claude Code saves its own notes, such as a typed command, as a tag. */
        bool found = text[0] && text[0] != '<';
        if (found) {
            copy_text(out, cap, text);
            out[strcspn(out, "\r\n")] = '\0';
        }
        tr_json_free(v);
        if (found) return true;
    }
    return false;
}

/* What Claude Code knows about its models, or NULL. Only some profiles keep a copy. */
static tr_jv_t *read_catalog(const char *home) {
    char (*folders)[PATH_MAX] = malloc(sizeof(*folders) * MAX_PROFILES);
    tr_jv_t *catalog = NULL;
    time_t newest = 0;
    for (int i = 0, n = folders ? find_folders(home, "cache/model-catalog", folders) : 0; i < n; ++i) {
        DIR *d = opendir(folders[i]);
        for (struct dirent *e; d && (e = readdir(d));) {
            struct stat st;
            size_t len = strlen(e->d_name);
            if (len < 8 || strcmp(e->d_name + len - 8, "-cc.json")) continue;
            int fd = open_regular(dirfd(d), e->d_name, &st);
            char *buf = fd >= 0 && st.st_mtime > newest && st.st_size < (1 << 20) ? malloc((size_t)st.st_size + 1) : NULL;
            tr_jv_t *v = buf ? tr_json_parse(buf, read_at(fd, buf, (size_t)st.st_size, 0)) : NULL;
            if (v) {
                tr_json_free(catalog);
                catalog = v;
                newest = st.st_mtime;
            }
            free(buf);
            if (fd >= 0) close(fd);
        }
        if (d) closedir(d);
    }
    free(folders);
    return catalog;
}

/* The newest answer of the model in buf, or NULL. */
static tr_jv_t *newest_answer(const char *buf, size_t len) {
    size_t end = len;
    for (int tries = 0; end > 0 && tries < 50;) {
        const char *nl = memrchr(buf, '\n', end);
        size_t start = nl ? (size_t)(nl - buf) + 1 : 0;
        if (memmem(buf + start, end - start, "\"usage\"", 7)) {
            ++tries;
            tr_jv_t *v = tr_json_parse(buf + start, end - start);
            const tr_jv_t *message = tr_jv_get(v, "message");
            /* "<synthetic>" is a notice of Claude Code itself. */
            if (block_is(v, "assistant") && tr_jv_get(message, "usage") && tr_jv_str(tr_jv_get(message, "model"), "<")[0] != '<') return v;
            tr_json_free(v);
        }
        end = start ? start - 1 : 0;
    }
    return NULL;
}

/* Adds "model", "effort", "context" (tokens in use) and "window" (tokens that fit), as far as they are known. */
static void write_model(tr_jb_t *jb, const tr_jv_t *answer, const tr_jv_t *catalog) {
    const tr_jv_t *message = tr_jv_get(answer, "message"), *usage = tr_jv_get(message, "usage");
    if (!usage) return;
    const char *id = tr_jv_str(tr_jv_get(message, "model"), ""), *name = id;
    const tr_jv_t *models = tr_jv_get(tr_jv_get(tr_jv_get(catalog, "catalog"), "config"), "models");
    int64_t window = 0;
    for (size_t i = 0; tr_jv_is_arr(models) && i < tr_jv_len(models); ++i) {
        const tr_jv_t *m = tr_jv_at(models, i);
        if (strcmp(tr_jv_str(tr_jv_get(m, "id"), ""), id)) continue;
        name = tr_jv_str(tr_jv_get(m, "name"), id);
        window = tr_jv_i64(tr_jv_get(tr_jv_get(m, "runtime"), "max_input_tokens"), 0);
    }
    tr_jb_kv_str(jb, "model", name);
    tr_jb_kv_str(jb, "effort", tr_jv_str(tr_jv_get(answer, "effort"), ""));
    tr_jb_kv_int(jb, "context", tr_jv_i64(tr_jv_get(usage, "input_tokens"), 0) +
                                    tr_jv_i64(tr_jv_get(usage, "cache_creation_input_tokens"), 0) +
                                    tr_jv_i64(tr_jv_get(usage, "cache_read_input_tokens"), 0));
    if (window > 0) tr_jb_kv_int(jb, "window", window);
}

void tr_agents_write_sessions(tr_jb_t *jb, const char *home) {
    size_t count = 0;
    session_t *list = find_sessions(home, &count);
    live_t *live = malloc(sizeof(*live) * MAX_LIVE);
    int live_count = live ? find_live(home, live) : 0;
    char *buf = malloc(PAGE_WINDOW);
    tr_jv_t *catalog = live_count ? read_catalog(home) : NULL;
    char terminals[64u << 10];
    tr_agents_term_list(terminals, sizeof(terminals));
    tr_jb_obj_begin(jb);
    tr_jb_kv_arr_begin(jb, "sessions");
    for (size_t i = 0; buf && i < count && i < MAX_SESSIONS; ++i) {
        const session_t *s = &list[i];
        struct stat st;
        int fd = open_session(s, &st);
        if (fd < 0) continue;
        uint64_t size = (uint64_t)st.st_size;
        size_t len = read_at(fd, buf, TITLE_WINDOW, size > TITLE_WINDOW ? size - TITLE_WINDOW : 0);
        char title[801], cwd[PATH_MAX] = "";
        /* One long last line, such as a pasted image, can fill the small window. */
        if (!last_value(buf, len, NULL, "cwd", cwd, sizeof(cwd)) && size > TITLE_WINDOW) {
            len = read_at(fd, buf, PAGE_WINDOW, size > PAGE_WINDOW ? size - PAGE_WINDOW : 0);
            last_value(buf, len, NULL, "cwd", cwd, sizeof(cwd));
        }
        const char *status = "closed";
        for (int j = 0; j < live_count; ++j) if (!strcmp(live[j].id, s->id)) status = live[j].status;
        bool terminal = strstr(terminals, s->id) != NULL;
        /* Before it opens a conversation the agent may ask, for example whether to trust the folder. */
        if (terminal && !strcmp(status, "closed")) status = "waiting";
        tr_jv_t *answer = strcmp(status, "closed") ? newest_answer(buf, len) : NULL;
        if (!last_value(buf, len, "custom-title", "customTitle", title, sizeof(title)) &&
            !last_value(buf, len, "ai-title", "aiTitle", title, sizeof(title)) && !first_prompt(fd, buf, title, 201)) {
            const char *slash = strrchr(cwd, '/');
            copy_text(title, 201, slash && slash[1] ? slash + 1 : s->project);
        }
        close(fd);
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "id", s->id);
        tr_jb_kv_str(jb, "agent", "claude");
        tr_jb_kv_str(jb, "title", title);
        tr_jb_kv_str(jb, "cwd", cwd);
        tr_jb_kv_int(jb, "updated", (int64_t)s->updated);
        tr_jb_kv_str(jb, "status", status);
        tr_jb_kv_bool(jb, "terminal", terminal);
        write_model(jb, answer, catalog);
        tr_jb_obj_end(jb);
        tr_json_free(answer);
    }
    /* Codex and Antigravity: no history is read, so only their running terminals show. */
    for (char *line = terminals, *end; (end = strchr(line, '\n')); line = end + 1) {
        char id[ID_LEN + 1], agent[16], cwd[PATH_MAX];
        long long created;
        *end = '\0';
        if (sscanf(line, "%36[^\t]\t%15[^\t]\t%lld\t%4095[^\n]", id, agent, &created, cwd) != 4 ||
            !tr_agents_valid_id(id) || (strcmp(agent, "codex") && strcmp(agent, "antigravity"))) continue;
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "id", id);
        tr_jb_kv_str(jb, "agent", agent);
        tr_jb_kv_str(jb, "title", agent[0] == 'c' ? "Codex" : "Antigravity");
        tr_jb_kv_str(jb, "cwd", cwd);
        tr_jb_kv_int(jb, "updated", (int64_t)created);
        tr_jb_kv_str(jb, "status", "idle");
        tr_jb_kv_bool(jb, "terminal", true);
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
    tr_jb_obj_end(jb);
    tr_json_free(catalog);
    free(buf);
    free(live);
    free(list);
}

static bool block_is(const tr_jv_t *block, const char *type) {
    return !strcmp(tr_jv_str(tr_jv_get(block, "type"), ""), type);
}

/* What was said. A message typed while the agent worked is saved as an attachment; other agents' messages are "isMeta". */
static const tr_jv_t *content_of(const tr_jv_t *v) {
    const tr_jv_t *queued = tr_jv_get(v, "attachment");
    if (block_is(queued, "queued_command"))
        return strcmp(tr_jv_str(tr_jv_get(queued, "commandMode"), ""), "prompt") || tr_jv_bool(tr_jv_get(queued, "isMeta"), false)
                   ? NULL : tr_jv_get(queued, "prompt");
    if (block_is(v, "system")) return tr_jv_get(v, "content");
    return tr_jv_get(tr_jv_get(v, "message"), "content");
}

/* What Claude Code notes about its own work: the end of a turn, a failed request or the answer of a command. */
static bool is_notice(const tr_jv_t *v) {
    const char *kind = tr_jv_str(tr_jv_get(v, "subtype"), "");
    return block_is(v, "system") && !tr_jv_bool(tr_jv_get(v, "isSidechain"), false) &&
           (!strcmp(kind, "turn_duration") || !strcmp(kind, "api_error") || !strcmp(kind, "local_command"));
}

/* A record that a reader would see: typed or answered text, or a tool call. */
static bool is_message(const tr_jv_t *v, bool subagent) {
    const char *type = tr_jv_str(tr_jv_get(v, "type"), "");
    if ((strcmp(type, "user") && strcmp(type, "assistant") && strcmp(type, "attachment")) || tr_jv_bool(tr_jv_get(v, "isSidechain"), false) != subagent ||
        tr_jv_bool(tr_jv_get(v, "isMeta"), false)) return false;
    /* Claude Code's own notices, such as a finished background command, are saved as the user's. */
    if (strcmp(tr_jv_str(tr_jv_get(tr_jv_get(v, "origin"), "kind"), "human"), "human")) return false;
    const tr_jv_t *content = content_of(v);
    if (tr_jv_is_str(content)) return tr_jv_str(content, "")[0];
    for (size_t i = 0; tr_jv_is_arr(content) && i < tr_jv_len(content); ++i) {
        const tr_jv_t *b = tr_jv_at(content, i);
        if (block_is(b, "tool_use") || (block_is(b, "text") && tr_jv_str(tr_jv_get(b, "text"), "")[0])) return true;
    }
    return false;
}

static void append(char *out, size_t *used, const char *text) {
    size_t room = MAX_TEXT - *used, n = strnlen(text, room);
    if (text[n]) while (n && ((unsigned char)text[n] & 0xc0) == 0x80) --n;
    memcpy(out + *used, text, n);
    *used += n;
}

/* A picture in the answer of a tool: which call it answers, the start of its record and its number there. */
typedef struct { char call[64]; uint64_t at; int n; } picture_t;

/* The n-th picture that tools gave back in this record, with the call it answers, or NULL. */
static const tr_jv_t *picture_of(const tr_jv_t *v, int n, const char **call) {
    const tr_jv_t *content = block_is(v, "user") ? content_of(v) : NULL;
    for (size_t i = 0; tr_jv_is_arr(content) && i < tr_jv_len(content); ++i) {
        const tr_jv_t *b = tr_jv_at(content, i), *parts = block_is(b, "tool_result") ? tr_jv_get(b, "content") : NULL;
        for (size_t k = 0; tr_jv_is_arr(parts) && k < tr_jv_len(parts); ++k) {
            const tr_jv_t *source = block_is(tr_jv_at(parts, k), "image") ? tr_jv_get(tr_jv_at(parts, k), "source") : NULL;
            if (!block_is(source, "base64") || n--) continue;
            if (call) *call = tr_jv_str(tr_jv_get(b, "tool_use_id"), "");
            return source;
        }
    }
    return NULL;
}

/* A document that this step opened or wrote and that a phone can show, or "". What it saw of a picture is in the answer. */
static const char *document_of(const tr_jv_t *call) {
    static const char *const kinds[] = {".pdf", ".docx", ".doc", ".xlsx", ".xls", ".pptx", ".ppt", ".rtf", ".html", ".htm"};
    const char *path = tr_jv_str(tr_jv_get(tr_jv_get(call, "input"), "file_path"), ""), *kind = strrchr(path, '.');
    for (size_t i = 0; path[0] == '/' && kind && i < sizeof(kinds) / sizeof(*kinds); ++i) if (!strcasecmp(kind, kinds[i])) return path;
    return "";
}

/* Whether a step ran something on an Android emulator. */
static bool uses_emulator(const tr_jv_t *v) {
    const tr_jv_t *content = content_of(v);
    for (size_t i = 0; tr_jv_is_arr(content) && i < tr_jv_len(content); ++i) {
        const char *command = tr_jv_str(tr_jv_get(tr_jv_get(tr_jv_at(content, i), "input"), "command"), "");
        if (strstr(command, "adb ") || strstr(command, "emulator")) return true;
    }
    return false;
}

static void write_message(tr_jb_t *jb, const tr_jv_t *v, uint64_t at, char *text, const picture_t *pictures, int count) {
    const tr_jv_t *content = content_of(v);
    size_t used = 0, blocks = tr_jv_is_arr(content) ? tr_jv_len(content) : 0;
    const char *kind = block_is(v, "system") ? tr_jv_str(tr_jv_get(v, "subtype"), "") : "";
    bool failed = !strcmp(kind, "api_error"), done = !strcmp(kind, "turn_duration");
    if (failed) {
        const tr_jv_t *error = tr_jv_get(v, "error");
        append(text, &used, tr_jv_str(tr_jv_get(error, "formatted"), tr_jv_str(tr_jv_get(error, "message"), "API Error")));
    } else if (tr_jv_is_str(content)) append(text, &used, tr_jv_str(content, ""));
    for (size_t i = 0; i < blocks; ++i) {
        const tr_jv_t *b = tr_jv_at(content, i);
        if (!block_is(b, "text")) continue;
        if (used) append(text, &used, "\n\n");
        append(text, &used, tr_jv_str(tr_jv_get(b, "text"), ""));
    }
    tr_jb_obj_begin(jb);
    tr_jb_kv_str(jb, "role", failed ? "retry" : done ? "done" : block_is(v, "assistant") ? "assistant" : "user");
    if (done) tr_jb_kv_int(jb, "ms", tr_jv_i64(tr_jv_get(v, "durationMs"), 0));
    if (failed) {
        tr_jb_kv_int(jb, "wait", tr_jv_i64(tr_jv_get(v, "retryInMs"), 0));
        tr_jb_kv_int(jb, "attempt", tr_jv_i64(tr_jv_get(v, "retryAttempt"), 0));
        tr_jb_kv_int(jb, "attempts", tr_jv_i64(tr_jv_get(v, "maxRetries"), 0));
    }
    if (tr_jv_bool(tr_jv_get(v, "isApiErrorMessage"), false)) tr_jb_kv_bool(jb, "error", true);
    tr_jb_key(jb, "text");
    tr_jb_strn(jb, text, used);
    tr_jb_kv_arr_begin(jb, "tools");
    for (size_t i = 0; i < blocks; ++i) {
        const tr_jv_t *b = tr_jv_at(content, i);
        if (block_is(b, "tool_use")) tr_jb_str(jb, tr_jv_str(tr_jv_get(b, "name"), ""));
    }
    tr_jb_arr_end(jb);
    tr_jb_kv_arr_begin(jb, "documents");
    for (size_t i = 0; i < blocks; ++i) {
        const char *path = block_is(tr_jv_at(content, i), "tool_use") ? document_of(tr_jv_at(content, i)) : "";
        if (path[0]) tr_jb_str(jb, path);
    }
    tr_jb_arr_end(jb);
    tr_jb_kv_arr_begin(jb, "pictures");
    for (size_t i = 0; i < blocks; ++i) {
        const tr_jv_t *b = tr_jv_at(content, i);
        /* Found from the newest to the oldest. */
        for (int k = count - 1; k >= 0 && block_is(b, "tool_use"); --k) {
            if (strcmp(pictures[k].call, tr_jv_str(tr_jv_get(b, "id"), ""))) continue;
            tr_jb_obj_begin(jb);
            tr_jb_kv_uint(jb, "at", pictures[k].at);
            tr_jb_kv_int(jb, "n", pictures[k].n);
            tr_jb_obj_end(jb);
        }
    }
    tr_jb_arr_end(jb);
    tr_jb_kv_uint(jb, "at", at);
    tr_jb_kv_str(jb, "time", tr_jv_str(tr_jv_get(v, "timestamp"), ""));
    tr_jb_obj_end(jb);
}

/* The folder with the conversation's subagents, or -1. */
static int open_subagents(const session_t *s) {
    int project = open_project(s->store, s->project);
    int own = project >= 0 ? openat(project, s->id, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
    int dir = own >= 0 ? openat(own, "subagents", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
    if (project >= 0) close(project);
    if (own >= 0) close(own);
    return dir;
}

static bool valid_agent(const char *agent) {
    size_t len = strlen(agent);
    return len <= 64 && strspn(agent, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == len;
}

/* The file of a conversation or of one of its subagents, or -1. */
static int open_messages(const char *home, const char *id, const char *agent, struct stat *st) {
    size_t count = 0;
    session_t *list = find_sessions(home, &count);
    int fd = -1;
    for (size_t i = 0; fd < 0 && i < count; ++i) {
        if (strcmp(list[i].id, id)) continue;
        if (!agent[0]) {
            fd = open_session(&list[i], st);
            continue;
        }
        char name[96];
        snprintf(name, sizeof(name), "agent-%s.jsonl", agent);
        int dir = open_subagents(&list[i]);
        if (dir >= 0) {
            fd = open_regular(dir, name, st);
            close(dir);
        }
    }
    free(list);
    return fd;
}

int tr_agents_write_subagents(tr_jb_t *jb, const char *home, const char *id) {
    if (!tr_agents_valid_id(id)) return 400;
    live_t *live = malloc(sizeof(*live) * MAX_LIVE);
    time_t since = 0;
    for (int i = 0, n = live ? find_live(home, live) : 0; i < n; ++i) if (!strcmp(live[i].id, id)) since = live[i].started;
    free(live);
    size_t count = 0;
    session_t *list = since ? find_sessions(home, &count) : NULL;
    int dir = -1;
    for (size_t i = 0; dir < 0 && i < count; ++i) if (!strcmp(list[i].id, id)) dir = open_subagents(&list[i]);
    free(list);
    DIR *d = dir >= 0 ? fdopendir(dir) : NULL;
    if (dir >= 0 && !d) close(dir);
    /* One that ended with its Claude Code never gets marked as finished, so its file must be newer than that start. */
    if (since < time(NULL) - AGENT_QUIET_S) since = time(NULL) - AGENT_QUIET_S;
    char *buf = d ? malloc(TITLE_WINDOW) : NULL;
    tr_jv_t *catalog = d ? read_catalog(home) : NULL;
    int written = 0;
    tr_jb_obj_begin(jb);
    tr_jb_kv_arr_begin(jb, "agents");
    for (struct dirent *e; buf && written < MAX_AGENTS && (e = readdir(d));) {
        char agent[65], name[96];
        struct stat st;
        size_t len = strlen(e->d_name);
        if (len < 13 || len > 6 + 64 + 6 || strncmp(e->d_name, "agent-", 6) || strcmp(e->d_name + len - 6, ".jsonl")) continue;
        /* Old conversations have thousands, so the time comes first. */
        if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) || st.st_mtime < since) continue;
        snprintf(agent, sizeof(agent), "%.*s", (int)(len - 12), e->d_name + 6);
        if (!valid_agent(agent)) continue;
        snprintf(name, sizeof(name), "agent-%s.meta.json", agent);
        int fd = open_regular(dirfd(d), name, &st);
        tr_jv_t *meta = fd >= 0 ? tr_json_parse(buf, read_at(fd, buf, TITLE_WINDOW, 0)) : NULL;
        if (fd >= 0) close(fd);
        bool runs = meta && !tr_jv_bool(tr_jv_get(meta, "finished"), false) && !tr_jv_bool(tr_jv_get(meta, "stoppedByUser"), false) &&
                    !tr_jv_bool(tr_jv_get(meta, "sweptByStop"), false);
        fd = runs ? open_regular(dirfd(d), e->d_name, &st) : -1;
        if (fd >= 0) {
            uint64_t size = (uint64_t)st.st_size;
            size_t got = read_at(fd, buf, TITLE_WINDOW, size > TITLE_WINDOW ? size - TITLE_WINDOW : 0);
            close(fd);
            tr_jv_t *answer = newest_answer(buf, got);
            tr_jb_obj_begin(jb);
            tr_jb_kv_str(jb, "id", agent);
            tr_jb_kv_str(jb, "title", tr_jv_str(tr_jv_get(meta, "description"), tr_jv_str(tr_jv_get(meta, "agentType"), "")));
            write_model(jb, answer, catalog);
            tr_jb_obj_end(jb);
            tr_json_free(answer);
            ++written;
        }
        tr_json_free(meta);
    }
    tr_jb_arr_end(jb);
    tr_jb_obj_end(jb);
    tr_json_free(catalog);
    free(buf);
    if (d) closedir(d);
    return 200;
}

/* The record that starts here, or NULL: anything but the start of a record is not something this host gave out. */
static tr_jv_t *read_record(int fd, uint64_t size, uint64_t start, char *buf) {
    if (start >= size || (start && (read_at(fd, buf, 1, start - 1) != 1 || buf[0] != '\n'))) return NULL;
    size_t len = read_at(fd, buf, PROMPT_WINDOW, start);
    if (!memchr(buf, '\n', len) && len == PROMPT_WINDOW) len += read_at(fd, buf + len, PAGE_WINDOW - len, start + len);
    const char *end = memchr(buf, '\n', len);
    return tr_json_parse(buf, end ? (size_t)(end - buf) : len);
}

static unsigned char *decode_base64(const char *text, size_t *size) {
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t len = strcspn(text, "="), used = 0;
    unsigned char *out = malloc(len / 4 * 3 + 3);
    uint32_t bits = 0;
    for (size_t i = 0; out && i < len; ++i) {
        const char *digit = memchr(digits, text[i], 64);
        if (!digit) { free(out); return NULL; }
        bits = bits << 6 | (uint32_t)(digit - digits);
        if (i % 4) out[used++] = (unsigned char)(bits >> (6 - 2 * (i % 4)));
    }
    *size = used;
    return out;
}

int tr_agents_read_picture(const char *home, const char *id, const char *agent, uint64_t at, int n, unsigned char **data, size_t *size,
                           const char **type) {
    static const char *const types[] = {"image/png", "image/jpeg", "image/webp", "image/gif"};
    if (!tr_agents_valid_id(id) || !valid_agent(agent) || n < 0) return 400;
    struct stat st;
    int fd = open_messages(home, id, agent, &st);
    if (fd < 0) return 404;
    char *buf = malloc(PAGE_WINDOW);
    tr_jv_t *v = buf ? read_record(fd, (uint64_t)st.st_size, at, buf) : NULL;
    const tr_jv_t *source = picture_of(v, n, NULL);
    *data = NULL;
    for (size_t i = 0; source && i < sizeof(types) / sizeof(*types); ++i) {
        if (strcmp(tr_jv_str(tr_jv_get(source, "media_type"), ""), types[i])) continue;
        *type = types[i];
        *data = decode_base64(tr_jv_str(tr_jv_get(source, "data"), ""), size);
    }
    tr_json_free(v);
    free(buf);
    close(fd);
    return *data ? 200 : 404;
}

int tr_agents_write_tools(tr_jb_t *jb, const char *home, const char *id, const char *agent, const char *at) {
    if (!tr_agents_valid_id(id) || !valid_agent(agent) || !at[0] || strspn(at, "0123456789,") != strlen(at)) return 400;
    struct stat st;
    int fd = open_messages(home, id, agent, &st);
    if (fd < 0) return 404;
    char *buf = malloc(PAGE_WINDOW);
    tr_jb_obj_begin(jb);
    tr_jb_kv_arr_begin(jb, "tools");
    uint64_t after = 0;
    for (int i = 0; buf && i < MAX_TOOL_MESSAGES && *at; ++i) {
        char *next;
        uint64_t start = strtoull(at, &next, 10);
        bool number = next != at;
        at = *next == ',' ? next + 1 : next;
        /* Each one once. */
        if (!number || start < after) continue;
        after = start + 1;
        tr_jv_t *v = read_record(fd, (uint64_t)st.st_size, start, buf);
        const tr_jv_t *content = is_message(v, agent[0]) ? content_of(v) : NULL;
        for (size_t k = 0; tr_jv_is_arr(content) && k < tr_jv_len(content); ++k) {
            const tr_jv_t *b = tr_jv_at(content, k);
            if (!block_is(b, "tool_use")) continue;
            const char *name = tr_jv_str(tr_jv_get(b, "name"), "");
            tr_jb_obj_begin(jb);
            tr_jb_kv_str(jb, "name", name);
            tr_agents_put_tool_text(jb, name, tr_jv_get(b, "input"));
            tr_jb_obj_end(jb);
        }
        tr_json_free(v);
    }
    tr_jb_arr_end(jb);
    tr_jb_obj_end(jb);
    free(buf);
    close(fd);
    return 200;
}

/* Whether this text was typed into the conversation in the records from p to end. */
static bool arrived(const char *p, const char *end, const char *text) {
    size_t len = strlen(text);
    bool found = false;
    for (const char *eol; p < end && !found; p = eol + 1) {
        eol = memchr(p, '\n', (size_t)(end - p));
        if (!eol) eol = end;
        size_t size = (size_t)(eol - p);
        if ((!memmem(p, size, "\"type\":\"user\"", 13) && !memmem(p, size, "\"queued_command\"", 16)) || memmem(p, size, "\"tool_use_id\"", 13)) continue;
        tr_jv_t *v = tr_json_parse(p, size);
        const tr_jv_t *content = is_message(v, false) ? content_of(v) : NULL;
        for (size_t i = 0; content && !found && i < (tr_jv_is_arr(content) ? tr_jv_len(content) : 1); ++i) {
            const char *said = tr_jv_is_arr(content) ? tr_jv_str(tr_jv_get(tr_jv_at(content, i), "text"), "") : tr_jv_str(content, "");
            /* A long one is kept cut. */
            found = !strncmp(said, text, len) && (!said[len] || len > MAX_WAITING - 5);
        }
        tr_json_free(v);
    }
    return found;
}

/* The messages that wait for the agent: Claude Code notes each one it takes in and each one it hands over. */
static void write_queue(tr_jb_t *jb, const char *buf, size_t len) {
    char *waiting[MAX_QUEUE];
    const char *after[MAX_QUEUE];
    size_t n = 0;
    for (const char *p = buf, *end = buf + len, *eol; (p = memmem(p, (size_t)(end - p), "{\"type\":\"queue-operation\"", 25)); p = eol) {
        eol = memchr(p, '\n', (size_t)(end - p));
        if (!eol) eol = end;
        if (p != buf && p[-1] != '\n') continue;
        tr_jv_t *v = tr_json_parse(p, (size_t)(eol - p));
        const char *what = tr_jv_str(tr_jv_get(v, "operation"), ""), *text = tr_jv_str(tr_jv_get(v, "content"), "");
        size_t i = 0;
        if (!strcmp(what, "enqueue")) {
            char *copy = n < MAX_QUEUE ? malloc(MAX_WAITING) : NULL;
            if (copy) {
                copy_text(copy, MAX_WAITING, text);
                after[n] = eol;
                waiting[n++] = copy;
            }
        } else if (!strcmp(what, "popAll")) {
            while (n) free(waiting[--n]);
        } else if (n) {
            while (text[0] && i < n && (!waiting[i][0] || strncmp(waiting[i], text, strlen(waiting[i])))) ++i;
            /* Some are noted without their text, and named only when they leave. */
            if (i == n) for (i = 0; i < n && waiting[i][0]; ++i) {}
            if (i < n) {
                free(waiting[i]);
                memmove(waiting + i, waiting + i + 1, (--n - i) * sizeof(*waiting));
                memmove(after + i, after + i + 1, (n - i) * sizeof(*after));
            }
        }
        tr_json_free(v);
    }
    tr_jb_kv_arr_begin(jb, "queue");
    for (size_t i = 0; i < n; ++i) {
        /* Its own notices wait there too. One without a text leaves in an order that is not noted, so the conversation has the last word. */
        if (waiting[i][0] && strncmp(waiting[i], "<task-notification>", 19) && !arrived(after[i], buf + len, waiting[i])) tr_jb_str(jb, waiting[i]);
        free(waiting[i]);
    }
    tr_jb_arr_end(jb);
}

/* Whether a rewind took this record away. Records name the one before them; after a rewind the next one names an
 * older one, and those between are no longer part of the conversation. `want` is the record named last. Answers and
 * results of tools that ran side by side skip records too: "~" in front of `want` says that those between count. */
static bool rewound(const tr_jv_t *v, char want[ID_LEN + 2], bool *checked, const char *buf, size_t start) {
    const char *uuid = tr_jv_str(tr_jv_get(v, "uuid"), "");
    if (!tr_agents_valid_id(uuid) || tr_jv_bool(tr_jv_get(v, "isSidechain"), false)) return false;
    if (!want[0] || !strcmp(want + (want[0] == '~'), uuid)) {
        bool aside = block_is(v, "assistant") || block_is(tr_jv_at(content_of(v), 0), "tool_result");
        const char *parent = tr_jv_str(tr_jv_get(v, "parentUuid"), "");
        snprintf(want, ID_LEN + 2, "%s%s", aside && tr_agents_valid_id(parent) ? "~" : "", tr_agents_valid_id(parent) ? parent : "-");
        *checked = false;
        return false;
    }
    if (want[0] == '-' || want[0] == '~') return false;
    if (!*checked) {
        char needle[64];
        int n = snprintf(needle, sizeof(needle), "\"uuid\":\"%s\"", want);
        *checked = memmem(buf, start, needle, (size_t)n) != NULL;
        /* Without the older record there is no telling, so everything shows. */
        if (!*checked) snprintf(want, ID_LEN + 1, "-");
    }
    return *checked;
}

int tr_agents_write_messages(tr_jb_t *jb, const char *home, const char *id, const char *agent, uint64_t before, uint64_t seen,
                             const char *chain) {
    if (!tr_agents_valid_id(id) || !valid_agent(agent) || (chain[0] && strcmp(chain, "-") && !tr_agents_valid_id(chain + (chain[0] == '~')))) return 400;
    struct stat st;
    int fd = open_messages(home, id, agent, &st);
    if (fd < 0) return 404;
    uint64_t size = (uint64_t)st.st_size;
    live_t now;
    const char *status = find_one(home, id, &now) ? now.status : tr_agents_term_exists(id) ? "waiting" : "closed";
    tr_jb_obj_begin(jb);
    tr_jb_kv_uint(jb, "size", size);
    tr_jb_kv_str(jb, "status", status);
    /* A rewind in the terminal is not saved before the next message. All it leaves is an agent that did something and wrote nothing. */
    if (!agent[0] && !strcmp(status, "idle") && now.since > (int64_t)st.st_mtim.tv_sec * 1000 + st.st_mtim.tv_nsec / 1000000 + 1000)
        tr_jb_kv_uint(jb, "rested", (uint64_t)now.since);
    if (seen && seen == size) {
        close(fd);
        tr_jb_obj_end(jb);
        return 200;
    }
    char *buf = malloc(PAGE_WINDOW), *text = malloc(MAX_TEXT);
    tr_jv_t *found[PAGE_MESSAGES];
    uint64_t at[PAGE_MESSAGES];
    picture_t pictures[MAX_PICTURES];
    int n = 0, shown = 0;
    char want[ID_LEN + 2];
    bool checked = false, emulator = false;
    /* An older page goes on with the chain of the newer one. */
    snprintf(want, sizeof(want), "%s", agent[0] || (before && !chain[0]) ? "-" : chain);
    uint64_t limit = before && before < size ? before : size;
    uint64_t base = limit > PAGE_WINDOW ? limit - PAGE_WINDOW : 0;
    size_t len = buf && text ? read_at(fd, buf, (size_t)(limit - base), base) : 0, end = len;
    close(fd);
    while (end > 0 && n < PAGE_MESSAGES) {
        if (buf[end - 1] == '\n') { --end; continue; }
        const char *nl = memrchr(buf, '\n', end);
        /* The window cut this line. The next page reads it whole, or passes it when it fills the window. */
        if (!nl && base) {
            if (end == len) end = 0;
            break;
        }
        size_t start = nl ? (size_t)(nl - buf) + 1 : 0;
        tr_jv_t *v = tr_json_parse(buf + start, end - start);
        bool gone = rewound(v, want, &checked, buf, start);
        if (!gone && (is_message(v, agent[0]) || (!agent[0] && is_notice(v)))) {
            at[n] = base + start;
            found[n++] = v;
        } else {
            int count = 0;
            const char *call;
            if (!gone && tr_jv_bool(tr_jv_get(v, "isSidechain"), false) == (agent[0] != 0)) while (count < MAX_PICTURES - shown && picture_of(v, count, NULL)) ++count;
            while (count-- > 0) {
                picture_of(v, count, &call);
                snprintf(pictures[shown].call, sizeof(pictures[shown].call), "%s", call);
                pictures[shown].at = base + start;
                pictures[shown++].n = count;
            }
            tr_json_free(v);
        }
        end = start;
    }
    tr_jb_kv_arr_begin(jb, "messages");
    while (n > 0) {
        --n;
        emulator |= uses_emulator(found[n]);
        write_message(jb, found[n], at[n], text, pictures, shown);
        tr_json_free(found[n]);
    }
    tr_jb_arr_end(jb);
    if (!before && emulator) tr_jb_kv_bool(jb, "emulator", true);
    if (!before) {
        tr_jv_t *answer = newest_answer(buf, len), *catalog = answer ? read_catalog(home) : NULL;
        write_model(jb, answer, catalog);
        tr_json_free(answer);
        tr_json_free(catalog);
        /* An agent at rest has read everything. */
        if (!agent[0] && strcmp(status, "closed") && strcmp(status, "idle")) write_queue(jb, buf, len);
    }
    tr_jb_kv_str(jb, "chain", want);
    tr_jb_kv_uint(jb, "before", base + end);
    tr_jb_obj_end(jb);
    free(buf);
    free(text);
    return 200;
}

bool tr_agents_file(const char *home, const char *id, char *out, size_t cap) {
    if (!tr_agents_valid_id(id)) return false;
    size_t count = 0;
    session_t *list = find_sessions(home, &count);
    bool found = false;
    for (size_t i = 0; !found && i < count; ++i)
        if (!strcmp(list[i].id, id))
            found = snprintf(out, cap, "%s/%s/%s.jsonl", list[i].store, list[i].project, id) < (int)cap;
    free(list);
    return found;
}

int tr_agents_rename(const char *home, const char *id, const char *title) {
    title += strspn(title, " ");
    size_t len = strlen(title), letters = 0;
    for (size_t i = 0; i < len; ++i) {
        if ((unsigned char)title[i] < ' ' || title[i] == 0x7f) return 400;
        letters += ((unsigned char)title[i] & 0xc0) != 0x80;
    }
    if (!tr_agents_valid_id(id) || !letters || letters > 200 || len > 800) return 400;
    char file[PATH_MAX];
    if (!tr_agents_file(home, id, file, sizeof(file))) return 404;
    int fd = open(file, O_RDWR | O_APPEND | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) {
        if (fd >= 0) close(fd);
        return 404;
    }
    /* The record Claude Code itself writes for /rename. The newest one counts. */
    char last = '\n';
    if (st.st_size && pread(fd, &last, 1, st.st_size - 1) != 1) last = '\n';
    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_str(&jb, "type", "custom-title");
    tr_jb_kv_str(&jb, "customTitle", title);
    tr_jb_kv_str(&jb, "sessionId", id);
    tr_jb_obj_end(&jb);
    char *json = tr_jb_take(&jb, &len), line[2048];
    int n = json ? snprintf(line, sizeof(line), "%s%s\n", last == '\n' ? "" : "\n", json) : -1;
    free(json);
    /* One write, so a running agent cannot get a line in between. */
    bool ok = n > 0 && n < (int)sizeof(line) && write(fd, line, (size_t)n) == n;
    /* Naming a conversation is no activity: it keeps its place in the list. */
    struct timespec times[2] = {st.st_atim, st.st_mtim};
    if (ok) futimens(fd, times);
    close(fd);
    return ok ? 200 : 500;
}
