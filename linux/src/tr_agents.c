#include "tr_agents.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_PROFILES 32
#define MAX_LIVE 256
#define MAX_SESSIONS 500
#define TITLE_WINDOW (1u << 20)
#define PAGE_WINDOW (4u << 20)
#define PAGE_MESSAGES 50
#define MAX_TEXT (16u << 10)
#define ID_LEN 36

typedef struct {
    char dir[NAME_MAX + 1];
} profile_t;

typedef struct {
    char id[ID_LEN + 1];
    bool busy;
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
                out[count++].busy = !strcmp(tr_jv_str(tr_jv_get(v, "status"), ""), "busy");
            }
            tr_json_free(v);
        }
        closedir(d);
    }
    free(folders);
    return count;
}

bool tr_agents_is_live(const char *home, const char *id) {
    live_t *live = malloc(sizeof(*live) * MAX_LIVE);
    bool found = false;
    for (int i = 0, n = live ? find_live(home, live) : 0; i < n; ++i) found |= !strcmp(live[i].id, id);
    free(live);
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

void tr_agents_write_sessions(tr_jb_t *jb, const char *home) {
    static live_t none;
    size_t count = 0;
    session_t *list = find_sessions(home, &count);
    live_t *live = malloc(sizeof(*live) * MAX_LIVE);
    int live_count = live ? find_live(home, live) : 0;
    char *buf = malloc(PAGE_WINDOW);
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
        char title[256], cwd[PATH_MAX] = "";
        /* One long last line, such as a pasted image, can fill the small window. */
        if (!last_value(buf, len, NULL, "cwd", cwd, sizeof(cwd)) && size > TITLE_WINDOW) {
            len = read_at(fd, buf, PAGE_WINDOW, size > PAGE_WINDOW ? size - PAGE_WINDOW : 0);
            last_value(buf, len, NULL, "cwd", cwd, sizeof(cwd));
        }
        close(fd);
        if (!last_value(buf, len, "custom-title", "customTitle", title, sizeof(title)) &&
            !last_value(buf, len, "ai-title", "aiTitle", title, sizeof(title))) {
            const char *slash = strrchr(cwd, '/');
            copy_text(title, 201, slash && slash[1] ? slash + 1 : s->project);
        }
        const live_t *running = &none;
        for (int j = 0; j < live_count; ++j) if (!strcmp(live[j].id, s->id)) running = &live[j];
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "id", s->id);
        tr_jb_kv_str(jb, "agent", "claude");
        tr_jb_kv_str(jb, "title", title);
        tr_jb_kv_str(jb, "cwd", cwd);
        tr_jb_kv_int(jb, "updated", (int64_t)s->updated);
        tr_jb_kv_str(jb, "status", running == &none ? "closed" : running->busy ? "busy" : "idle");
        tr_jb_kv_bool(jb, "terminal", strstr(terminals, s->id) != NULL);
        tr_jb_obj_end(jb);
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
    free(buf);
    free(live);
    free(list);
}

static bool block_is(const tr_jv_t *block, const char *type) {
    return !strcmp(tr_jv_str(tr_jv_get(block, "type"), ""), type);
}

/* A record that a reader would see: typed or answered text, or a tool call. */
static bool is_message(const tr_jv_t *v) {
    const char *type = tr_jv_str(tr_jv_get(v, "type"), "");
    if ((strcmp(type, "user") && strcmp(type, "assistant")) || tr_jv_bool(tr_jv_get(v, "isSidechain"), false) ||
        tr_jv_bool(tr_jv_get(v, "isMeta"), false)) return false;
    const tr_jv_t *content = tr_jv_get(tr_jv_get(v, "message"), "content");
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

static void write_message(tr_jb_t *jb, const tr_jv_t *v, char *text) {
    const tr_jv_t *content = tr_jv_get(tr_jv_get(v, "message"), "content");
    size_t used = 0, blocks = tr_jv_is_arr(content) ? tr_jv_len(content) : 0;
    if (tr_jv_is_str(content)) append(text, &used, tr_jv_str(content, ""));
    for (size_t i = 0; i < blocks; ++i) {
        const tr_jv_t *b = tr_jv_at(content, i);
        if (!block_is(b, "text")) continue;
        if (used) append(text, &used, "\n\n");
        append(text, &used, tr_jv_str(tr_jv_get(b, "text"), ""));
    }
    tr_jb_obj_begin(jb);
    tr_jb_kv_str(jb, "role", tr_jv_str(tr_jv_get(v, "type"), ""));
    tr_jb_key(jb, "text");
    tr_jb_strn(jb, text, used);
    tr_jb_kv_arr_begin(jb, "tools");
    for (size_t i = 0; i < blocks; ++i) {
        const tr_jv_t *b = tr_jv_at(content, i);
        if (block_is(b, "tool_use")) tr_jb_str(jb, tr_jv_str(tr_jv_get(b, "name"), ""));
    }
    tr_jb_arr_end(jb);
    tr_jb_kv_str(jb, "time", tr_jv_str(tr_jv_get(v, "timestamp"), ""));
    tr_jb_obj_end(jb);
}

int tr_agents_write_messages(tr_jb_t *jb, const char *home, const char *id, uint64_t before) {
    if (!tr_agents_valid_id(id)) return 400;
    size_t count = 0;
    session_t *list = find_sessions(home, &count);
    struct stat st;
    int fd = -1;
    for (size_t i = 0; fd < 0 && i < count; ++i) if (!strcmp(list[i].id, id)) fd = open_session(&list[i], &st);
    free(list);
    if (fd < 0) return 404;
    char *buf = malloc(PAGE_WINDOW), *text = malloc(MAX_TEXT);
    tr_jv_t *found[PAGE_MESSAGES];
    int n = 0;
    uint64_t size = (uint64_t)st.st_size, limit = before && before < size ? before : size;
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
        if (is_message(v)) found[n++] = v;
        else tr_json_free(v);
        end = start;
    }
    tr_jb_obj_begin(jb);
    tr_jb_kv_arr_begin(jb, "messages");
    while (n > 0) {
        write_message(jb, found[--n], text);
        tr_json_free(found[n]);
    }
    tr_jb_arr_end(jb);
    tr_jb_kv_uint(jb, "before", base + end);
    tr_jb_obj_end(jb);
    free(buf);
    free(text);
    return 200;
}
