#include "tr_host_internal.h"
#include "tr_proc.h"

#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Changes the real monitor through gdctl. A systemd timer puts it back after 15 s unless the viewer
 * confirms, so a picture that never arrives, or a host restart, cannot leave the screen unusable.
 * shortcut: GNOME with one monitor only; add arguments per monitor when someone needs more. */

#define REVERT_UNIT "tailremote-monitor-revert"

typedef struct {
    char connector[32], mode[32], transform[16], scale[16];
} monitor_t;

static bool matches(const char *text, const char *pattern) {
    regex_t re;
    if (regcomp(&re, pattern, REG_EXTENDED | REG_NOSUB)) return false;
    bool ok = !regexec(&re, text, 0, NULL, 0);
    regfree(&re);
    return ok;
}

static char *run(const char *const *argv) {
    char *out = NULL;
    size_t len = 0;
    int code = 1;
    if (tr_proc_capture(argv, 8000, 1 << 16, false, &out, &len, &code) != 0 || code != 0) {
        free(out);
        return NULL;
    }
    return out;
}

/* The text after `label` on the line where it first appears, or on the next line. */
static bool field(const char *text, const char *label, char *out, size_t cap) {
    const char *at = strstr(text, label);
    if (!at) return false;
    at += strlen(label);
    while (*at == ':' || *at == ' ') at++;
    if (*at == '\n') {
        at = strstr(at, "──");
        if (!at) return false;
        at += strlen("──");
    }
    size_t n = strcspn(at, "\n ");
    if (!n || n >= cap) return false;
    memcpy(out, at, n);
    out[n] = 0;
    return true;
}

static bool current(monitor_t *m) {
    const char *argv[] = {"gdctl", "show", NULL};
    char *text = run(argv);
    if (!text) return false;
    const char *first = strstr(text, "Monitor ");
    const char *logical = strstr(text, "Logical monitors:");
    const char *second = first ? strstr(first + 1, "Monitor ") : NULL;
    bool one = first && logical && (!second || second > logical);
    bool ok = one && field(first, "Monitor", m->connector, sizeof(m->connector)) &&
              field(text, "Current mode", m->mode, sizeof(m->mode)) &&
              field(logical, "Scale", m->scale, sizeof(m->scale)) &&
              field(logical, "Transform", m->transform, sizeof(m->transform));
    free(text);
    return ok && matches(m->connector, "^[A-Za-z0-9-]+$");
}

static void add_modes(tr_jb_t *jb) {
    const char *argv[] = {"gdctl", "show", "--modes", NULL};
    char *text = run(argv), *save = NULL;
    tr_jb_key(jb, "modes");
    tr_jb_arr_begin(jb);
    for (char *line = text ? strtok_r(text, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) {
        char *mode = strstr(line, "──");
        if (mode && matches(mode + strlen("──"), "^[0-9]+x[0-9]+@[0-9.]+$")) tr_jb_str(jb, mode + strlen("──"));
    }
    tr_jb_arr_end(jb);
    free(text);
}

static int apply_args(const char **argv, const monitor_t *m) {
    int n = 0;
    const char *fixed[] = {"gdctl", "set", "--logical-monitor", "--primary", "--monitor", m->connector,
                           "--mode", m->mode, "--transform", m->transform, "--scale", m->scale};
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) argv[n++] = fixed[i];
    argv[n] = NULL;
    return n;
}

static bool pending(void) {
    const char *argv[] = {"systemctl", "--user", "is-active", "--quiet", REVERT_UNIT ".timer", NULL};
    char *out = run(argv);
    free(out);
    return out != NULL;
}

static void stop_revert(void) {
    const char *argv[] = {"systemctl", "--user", "stop", REVERT_UNIT ".timer", NULL};
    free(run(argv));
}

static int change(const tailhttp_req_t *req) {
    tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
    int status = 200;
    if (tr_jv_bool(tr_jv_get(body, "keep"), false)) {
        stop_revert();
    } else {
        monitor_t old, next;
        const char *mode = tr_jv_str(tr_jv_get(body, "mode"), "");
        const char *transform = tr_jv_str(tr_jv_get(body, "transform"), "");
        if (pending()) {
            status = 409;
        } else if (!current(&old)) {
            status = 404;
        } else {
            next = old;
            if (*mode) snprintf(next.mode, sizeof(next.mode), "%s", mode);
            if (*transform) snprintf(next.transform, sizeof(next.transform), "%s", transform);
            if (!matches(next.mode, "^[0-9]+x[0-9]+@[0-9.]+$") || !matches(next.transform, "^(normal|90|180|270)$")) {
                status = 400;
            } else {
                const char *back[20] = {"systemd-run", "--user", "--collect", "--on-active=15",
                                        "--timer-property=AccuracySec=1", "--unit=" REVERT_UNIT};
                apply_args(back + 6, &old);
                char *armed = run(back);
                const char *now[14];
                apply_args(now, &next);
                char *done = armed ? run(now) : NULL;
                if (!done) {
                    stop_revert();
                    status = 500;
                } else {
                    fprintf(stderr, "[monitor] %s set %s %s\n", req->peer_ip, next.mode, next.transform);
                }
                free(armed);
                free(done);
            }
        }
    }
    tr_json_free(body);
    return status;
}

void tr_host_handle_monitor(tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    static const char headers[] = "Cache-Control: no-store\r\n";
    if (!tailhttp_header(req, "X-TailRemote")) {
        tailhttp_send_error(conn, 403, "Native client only.", NULL, false);
        return;
    }
    if (!strcmp(req->method, "POST")) {
        int status = change(req);
        if (status != 200) {
            tailhttp_send_error(conn, status, "Could not change the screen.", NULL, false);
            return;
        }
        tailhttp_send_json(conn, 200, "{}", 2, headers);
        return;
    }
    monitor_t m;
    if (!current(&m)) {
        tailhttp_send_error(conn, 404, "No single GNOME monitor.", NULL, false);
        return;
    }
    tr_jb_t jb;
    tr_jb_init(&jb, 2048);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_str(&jb, "mode", m.mode);
    tr_jb_kv_str(&jb, "transform", m.transform);
    add_modes(&jb);
    tr_jb_obj_end(&jb);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    if (json) tailhttp_send_json(conn, 200, json, len, headers);
    else tailhttp_send_error(conn, 500, "Out of memory", NULL, false);
    free(json);
}
