#include "tr_host_internal.h"
#include "tr_agents.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static void send_value(tailhttp_conn_t *conn, tr_jb_t *jb) {
    size_t len = 0;
    char *json = tr_jb_take(jb, &len);
    if (json) tailhttp_send_json(conn, 200, json, len, "Cache-Control: no-store\r\n");
    else tailhttp_send_error(conn, 500, "Out of memory", NULL, false);
    free(json);
}

/* Read only. Conversations can hold secrets, so these routes are off by default. Like every switch, a tailnet viewer can turn them on. */
void tr_host_handle_agents(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    static const char sessions[] = "/api/agents/sessions/";
    if (!tailhttp_header(req, "X-TailRemote")) {
        tailhttp_send_error(conn, 403, "Native client only.", NULL, false);
        return;
    }
    if (!atomic_load(&host->server_agents)) {
        tailhttp_send_error(conn, 403, "Turned off in the host's settings.", NULL, false);
        return;
    }
    const char *home = getenv("HOME");
    if (strcmp(req->method, "GET") || !home || !home[0]) {
        tailhttp_send_error(conn, 404, "Endpoint not implemented", NULL, false);
        return;
    }
    tr_jb_t jb;
    tr_jb_init(&jb, 4096);
    int status = 404;
    if (!strcmp(req->path, "/api/agents")) {
        /* A user service often lacks the folder where the agents install themselves. */
        const char *path = getenv("PATH");
        char search[2 * PATH_MAX];
        snprintf(search, sizeof(search), "%s/.local/bin:%s", home, path ? path : "");
        tr_agents_write_list(&jb, home, search);
        status = 200;
    } else if (!strcmp(req->path, "/api/agents/sessions")) {
        tr_agents_write_sessions(&jb, home);
        status = 200;
    } else if (!strncmp(req->path, sessions, sizeof(sessions) - 1)) {
        const char *id = req->path + sizeof(sessions) - 1, *slash = strchr(id, '/');
        if (slash && !strcmp(slash, "/messages")) {
            char name[64] = "", before[24] = "";
            if ((size_t)(slash - id) < sizeof(name)) memcpy(name, id, (size_t)(slash - id));
            tailhttp_query_param(req, "before", before, sizeof(before));
            bool number = strspn(before, "0123456789") == strlen(before);
            status = number ? tr_agents_write_messages(&jb, home, name, strtoull(before, NULL, 10)) : 400;
        }
    }
    if (status == 200) {
        send_value(conn, &jb);
        return;
    }
    tr_jb_free(&jb);
    tailhttp_send_error(conn, status, status == 400 ? "Invalid request." : "Not found.", NULL, false);
}
