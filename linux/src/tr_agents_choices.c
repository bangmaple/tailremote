#include "tr_agents.h"

#include <pthread.h>
#include <time.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define OUTPUT_MAX (2u << 20)
#define FILE_MAX (64u << 20)

/* What a running session can be set to. Claude Code itself is asked, without a request to its model: it starts
 * for a second with the same profile and folder, without hooks and MCP servers, and saves no conversation. */
typedef struct {
    char home[PATH_MAX + 8], path[2 * PATH_MAX + 8], config[PATH_MAX + 40], user[80];
    char cwd[PATH_MAX], claude[PATH_MAX], profile[NAME_MAX + 1];
    char *out;
} asker_t;

static bool ask_claude(asker_t *a, const char *const *args, const char *input, const char *until) {
    char *argv[32] = {"env", "-i", "-C", a->cwd, a->home, a->path, a->user, "LANG=C.UTF-8"};
    int n = 8;
    if (a->config[0]) argv[n++] = a->config;
    argv[n++] = a->claude;
    while (*args) argv[n++] = (char *)*args++;
    return tr_agents_run(argv, input, until, a->out, OUTPUT_MAX);
}

static void copy(tr_jb_t *jb, const tr_jv_t *from, const char *key, const char *as) {
    tr_jb_kv_str(jb, as, tr_jv_str(tr_jv_get(from, key), ""));
}

static void write_commands(tr_jb_t *jb, asker_t *a) {
    static const char *const args[] = {"-p", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose",
                                       "--no-session-persistence", "--strict-mcp-config", "--settings",
                                       "{\"disableAllHooks\":true}", NULL};
    static const char request[] = "{\"type\":\"control_request\",\"request_id\":\"1\",\"request\":{\"subtype\":\"initialize\"}}\n";
    a->out[0] = '\0';
    ask_claude(a, args, request, "\"control_response\"");
    tr_jv_t *v = NULL;
    for (char *line = a->out, *save = NULL; !v && (line = strtok_r(line, "\n", &save)); line = NULL)
        if (strstr(line, "\"control_response\"")) v = tr_json_parse(line, strlen(line));
    /* The answer also holds the account, which stays here. */
    const tr_jv_t *all = tr_jv_get(tr_jv_get(v, "response"), "response");
    const tr_jv_t *commands = tr_jv_get(all, "commands"), *models = tr_jv_get(all, "models");
    tr_jb_kv_arr_begin(jb, "commands");
    for (size_t i = 0; tr_jv_is_arr(commands) && i < tr_jv_len(commands); ++i) {
        const tr_jv_t *c = tr_jv_at(commands, i);
        tr_jb_obj_begin(jb);
        copy(jb, c, "name", "name");
        copy(jb, c, "description", "text");
        copy(jb, c, "argumentHint", "hint");
        tr_jb_kv_bool(jb, "builtin", tr_jv_bool(tr_jv_get(c, "builtin"), false));
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
    tr_jb_kv_arr_begin(jb, "models");
    for (size_t i = 0; tr_jv_is_arr(models) && i < tr_jv_len(models); ++i) {
        const tr_jv_t *m = tr_jv_at(models, i), *levels = tr_jv_get(m, "supportedEffortLevels");
        tr_jb_obj_begin(jb);
        copy(jb, m, "value", "value");
        copy(jb, m, "displayName", "name");
        copy(jb, m, "description", "text");
        tr_jb_kv_arr_begin(jb, "efforts");
        for (size_t j = 0; tr_jv_is_arr(levels) && j < tr_jv_len(levels); ++j) tr_jb_str(jb, tr_jv_str(tr_jv_at(levels, j), ""));
        tr_jb_arr_end(jb);
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
    tr_json_free(v);
}

/* Lines such as "  theme=auto|dark|light". */
static void write_config(tr_jb_t *jb, asker_t *a) {
    static const char *const args[] = {"-p", "/config --help", "--no-session-persistence", "--strict-mcp-config", "--settings",
                                       "{\"disableAllHooks\":true}", NULL};
    a->out[0] = '\0';
    ask_claude(a, args, NULL, NULL);
    tr_jb_kv_arr_begin(jb, "config");
    for (char *line = a->out, *save = NULL; (line = strtok_r(line, "\n", &save)); line = NULL) {
        char *key = line + strspn(line, " "), *is = strchr(key, '=');
        if (key == line || !is || strcspn(key, " ") < (size_t)(is - key)) continue;
        *is = '\0';
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "key", key);
        tr_jb_kv_arr_begin(jb, "values");
        /* "<value>" = any text. */
        for (char *value = is + 1, *more = NULL; is[1] != '<' && (value = strtok_r(value, "|", &more)); value = NULL) tr_jb_str(jb, value);
        tr_jb_arr_end(jb);
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
}

static void write_plugins(tr_jb_t *jb, asker_t *a) {
    static const char *const args[] = {"plugin", "list", "--json", NULL};
    a->out[0] = '\0';
    ask_claude(a, args, NULL, NULL);
    tr_jv_t *v = tr_json_parse(a->out, strlen(a->out));
    tr_jb_kv_arr_begin(jb, "plugins");
    for (size_t i = 0; tr_jv_is_arr(v) && i < tr_jv_len(v); ++i) {
        const tr_jv_t *p = tr_jv_at(v, i);
        tr_jb_obj_begin(jb);
        copy(jb, p, "id", "id");
        copy(jb, p, "scope", "scope");
        tr_jb_kv_bool(jb, "on", tr_jv_bool(tr_jv_get(p, "enabled"), false));
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
    tr_json_free(v);
}

static tr_jv_t *read_json(const char *file) {
    struct stat st;
    int fd = open(file, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    char *buf = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size < FILE_MAX ? malloc((size_t)st.st_size + 1) : NULL;
    size_t used = 0;
    for (ssize_t n; buf && used < (size_t)st.st_size && (n = read(fd, buf + used, (size_t)st.st_size - used)) > 0;) used += (size_t)n;
    if (fd >= 0) close(fd);
    tr_jv_t *v = buf ? tr_json_parse(buf, used) : NULL;
    free(buf);
    return v;
}

static bool lists(const tr_jv_t *names, const char *name) {
    for (size_t i = 0; tr_jv_is_arr(names) && i < tr_jv_len(names); ++i)
        if (!strcmp(tr_jv_str(tr_jv_at(names, i), ""), name)) return true;
    return false;
}

/* Only the names: a server's settings can hold passwords. */
static void write_servers(tr_jb_t *jb, const char *home, const char *profile, const char *cwd) {
    char file[PATH_MAX + 300], shared[PATH_MAX + 16];
    /* The default profile keeps this file beside its folder. */
    if (!strcmp(profile, ".claude")) snprintf(file, sizeof(file), "%s/.claude.json", home);
    else snprintf(file, sizeof(file), "%s/%s/.claude.json", home, profile);
    snprintf(shared, sizeof(shared), "%s/.mcp.json", cwd);
    tr_jv_t *own = read_json(file), *project = read_json(shared);
    const tr_jv_t *here = tr_jv_get(tr_jv_get(own, "projects"), cwd), *off = tr_jv_get(here, "disabledMcpServers");
    const tr_jv_t *from[] = {tr_jv_get(own, "mcpServers"), tr_jv_get(here, "mcpServers"), tr_jv_get(project, "mcpServers")};
    tr_jb_kv_arr_begin(jb, "mcp");
    for (size_t i = 0; i < sizeof(from) / sizeof(*from); ++i) {
        for (size_t j = 0; tr_jv_is_obj(from[i]) && j < from[i]->u.obj.count; ++j) {
            const char *name = from[i]->u.obj.pairs[j].key;
            tr_jb_obj_begin(jb);
            tr_jb_kv_str(jb, "name", name);
            tr_jb_kv_bool(jb, "on", !lists(off, name));
            tr_jb_obj_end(jb);
        }
    }
    tr_jb_arr_end(jb);
    tr_json_free(own);
    tr_json_free(project);
}

static void done(asker_t *a) {
    if (a) free(a->out);
    free(a);
}

/* Ready to ask with the profile and folder of a running session. */
static asker_t *asker(const char *home, const char *path, pid_t agent) {
    asker_t *a = calloc(1, sizeof(*a));
    char link[64];
    snprintf(link, sizeof(link), "/proc/%d/cwd", (int)agent);
    if (!a || !(a->out = calloc(1, OUTPUT_MAX)) || readlink(link, a->cwd, sizeof(a->cwd) - 1) <= 0 ||
        !tr_agents_find_program("claude", path, a->claude, sizeof(a->claude)) ||
        !tr_agents_profile_of(home, agent, a->profile, sizeof(a->profile))) {
        done(a);
        return NULL;
    }
    const char *user = getenv("USER");
    snprintf(a->home, sizeof(a->home), "HOME=%s", home);
    snprintf(a->path, sizeof(a->path), "PATH=%s", path);
    snprintf(a->user, sizeof(a->user), "USER=%s", user ? user : "");
    if (strcmp(a->profile, ".claude")) snprintf(a->config, sizeof(a->config), "CLAUDE_CONFIG_DIR=%s/%s", home, a->profile);
    return a;
}

int tr_agents_write_choices(tr_jb_t *jb, const char *home, const char *path, const char *id) {
    if (!tr_agents_valid_id(id)) return 400;
    pid_t agent = tr_agents_live(home, id, NULL);
    if (!agent) return 404;
    /* Each look starts programs, also for a device that may only watch: one at a time. */
    static pthread_mutex_t asking = PTHREAD_MUTEX_INITIALIZER;
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 10;
    if (pthread_mutex_timedlock(&asking, &until)) return 409;
    asker_t *a = asker(home, path, agent);
    if (!a) {
        pthread_mutex_unlock(&asking);
        return 500;
    }
    tr_jb_obj_begin(jb);
    tr_jb_kv_str(jb, "profile", a->profile);
    write_commands(jb, a);
    write_config(jb, a);
    write_plugins(jb, a);
    write_servers(jb, home, a->profile, a->cwd);
    tr_jb_obj_end(jb);
    done(a);
    pthread_mutex_unlock(&asking);
    return 200;
}

int tr_agents_set_plugin(const char *home, const char *path, const char *id, const char *plugin, const char *scope, bool on) {
    static const char allowed[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._@-";
    if (!tr_agents_valid_id(id) || !*plugin || *plugin == '-' || strlen(plugin) > 200 || plugin[strspn(plugin, allowed)] ||
        (strcmp(scope, "user") && strcmp(scope, "project") && strcmp(scope, "local"))) return 400;
    pid_t agent = tr_agents_live(home, id, NULL);
    if (!agent) return 404;
    asker_t *a = asker(home, path, agent);
    if (!a) return 500;
    const char *const args[] = {"plugin", on ? "enable" : "disable", "--scope", scope, plugin, NULL};
    bool ok = ask_claude(a, args, NULL, NULL);
    done(a);
    return ok ? tr_agents_term_command(home, id, "/reload-plugins") : 500;
}
