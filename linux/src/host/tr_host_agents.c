#include "tr_host_internal.h"
#include "tr_host_permissions.h"
#include "tr_agents.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* A page of another host can read an error only with the CORS headers on it. */
static void send_problem(tailhttp_conn_t *conn, int status, const char *message, const char *headers) {
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_str(&jb, "error", message);
    tr_jb_obj_end(&jb);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    if (json) tailhttp_send_json(conn, status, json, len, headers);
    else tailhttp_send_error(conn, 500, "Out of memory", NULL, false);
    free(json);
}

static void send_value(tailhttp_conn_t *conn, tr_jb_t *jb, const char *headers) {
    size_t len = 0;
    char *json = tr_jb_take(jb, &len);
    if (json) tailhttp_send_json(conn, 200, json, len, headers);
    else tailhttp_send_error(conn, 500, "Out of memory", NULL, false);
    free(json);
}

/* GET asks?wait=<seconds>&seen=<key>: held until something changes, so that a phone need not ask often. */
static int read_asks(tr_host_t *host, tailhttp_conn_t *conn, tr_jb_t *jb, const tailhttp_req_t *req) {
    char wait[8] = "", seen[20] = "";
    tailhttp_query_param(req, "wait", wait, sizeof(wait));
    tailhttp_query_param(req, "seen", seen, sizeof(seen));
    int left = 2 * atoi(wait);
    if (strspn(wait, "0123456789") != strlen(wait) || left > 120) return 400;
    /* A stopping host waits for its open requests. */
    while (!tr_agents_write_asks(jb, seen)) {
        if (left-- <= 0 || atomic_load(&host->update_stop) || !atomic_load(&host->server_agents) || tailhttp_closed(conn, 500)) {
            tr_agents_write_asks(jb, "");
            break;
        }
    }
    return 200;
}

/* <id>/video: the screen of an emulator. <id>/input: touches, keys and text for it. */
static int use_device(tr_host_t *host, tailhttp_conn_t *conn, tr_jb_t *jb, const tailhttp_req_t *req, const char *path) {
    const char *slash = strchr(path, '/');
    char id[32] = "";
    if (!slash || (size_t)(slash - path) >= sizeof(id)) return 404;
    memcpy(id, path, (size_t)(slash - path));
    if (!strcmp(req->method, "POST")) {
        if (strcmp(slash, "/input")) return 404;
        if (tr_host_off(host, TR_OFF_INPUT)) return 403;
        tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
        int status = tr_agents_device_input(id, body);
        tr_json_free(body);
        tr_jb_obj_begin(jb);
        tr_jb_obj_end(jb);
        return status;
    }
    char from[24] = "";
    tailhttp_query_param(req, "from", from, sizeof(from));
    if (strcmp(slash, "/video") || strspn(from, "0123456789") != strlen(from)) return 404;
    uint8_t *data = NULL;
    size_t size = 0;
    int status = 200;
    /* A stopping host waits for its open requests. */
    for (int left = 20; status == 200 && left > 0 && size <= 16; --left) {
        free(data);
        status = tr_agents_read_video(id, strtoull(from, NULL, 10), 500, &data, &size);
        if (atomic_load(&host->update_stop) || !atomic_load(&host->server_agents) || tailhttp_closed(conn, 0)) break;
    }
    if (status == 200) tailhttp_send_bytes(conn, 200, "application/octet-stream", data, size, "Cache-Control: no-store\r\n");
    free(data);
    return status;
}

static int answer_ask(const tailhttp_req_t *req, tr_jb_t *jb, const char *id) {
    tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
    int status = tr_agents_answer(id, body);
    if (status == 200) {
        fprintf(stderr, "[agents] %s %s question %s\n", req->peer_ip,
                tr_jv_bool(tr_jv_get(body, "allow"), false) ? "allowed" : "refused", id);
        tr_jb_obj_begin(jb);
        tr_jb_obj_end(jb);
    }
    tr_json_free(body);
    return status;
}

/* POST sessions = start or resume; then sessions/<id>/terminal (keys and size), /message, /command,
 * /plugin, /rewind, /profile, /rename, /delete or /stop. */
static int change(tr_jb_t *jb, const tailhttp_req_t *req, const char *home, const char *path) {
    static const char sessions[] = "/api/agents/sessions";
    if (strncmp(req->path, sessions, sizeof(sessions) - 1)) return 404;
    const char *rest = req->path + sizeof(sessions) - 1;
    tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
    int status = 404;
    if (!*rest) {
        char id[37] = "";
        const char *resume = tr_jv_str(tr_jv_get(body, "id"), "");
        status = tr_agents_term_start(home, path, tr_jv_str(tr_jv_get(body, "agent"), "claude"),
                                      tr_jv_str(tr_jv_get(body, "profile"), ""), *resume ? resume : NULL,
                                      tr_jv_str(tr_jv_get(body, "cwd"), ""), id);
        if (status == 200) {
            fprintf(stderr, "[agents] %s %s session %s\n", req->peer_ip, *resume ? "resumed" : "started", id);
            tr_jb_obj_begin(jb);
            tr_jb_kv_str(jb, "id", id);
            tr_jb_obj_end(jb);
        }
    } else if (*rest == '/') {
        const char *slash = strchr(rest + 1, '/');
        char id[64] = "";
        if (slash && (size_t)(slash - rest - 1) < sizeof(id)) memcpy(id, rest + 1, (size_t)(slash - rest - 1));
        if (slash && !strcmp(slash, "/stop")) {
            status = tr_agents_term_stop(id);
            if (status == 200) fprintf(stderr, "[agents] %s stopped session %s\n", req->peer_ip, id);
        } else if (slash && !strcmp(slash, "/rename")) {
            status = tr_agents_rename(home, id, tr_jv_str(tr_jv_get(body, "title"), ""));
            if (status == 200) fprintf(stderr, "[agents] %s renamed session %s\n", req->peer_ip, id);
        } else if (slash && !strcmp(slash, "/delete")) {
            status = tr_agents_delete(home, id);
            if (status == 200) fprintf(stderr, "[agents] %s moved session %s to the trash\n", req->peer_ip, id);
        } else if (slash && !strcmp(slash, "/show")) {
            status = tr_agents_term_show(id);
            if (status == 200) fprintf(stderr, "[agents] %s showed session %s on this screen\n", req->peer_ip, id);
        } else if (slash && !strcmp(slash, "/message")) {
            status = tr_agents_term_message(home, id, tr_jv_str(tr_jv_get(body, "text"), ""));
        } else if (slash && !strcmp(slash, "/command")) {
            status = tr_agents_term_command(home, id, tr_jv_str(tr_jv_get(body, "text"), ""));
            if (status == 200) fprintf(stderr, "[agents] %s sent a command to session %s\n", req->peer_ip, id);
        } else if (slash && !strcmp(slash, "/plugin")) {
            status = tr_agents_set_plugin(home, path, id, tr_jv_str(tr_jv_get(body, "plugin"), ""),
                                          tr_jv_str(tr_jv_get(body, "scope"), ""), tr_jv_bool(tr_jv_get(body, "on"), false));
            if (status == 200) fprintf(stderr, "[agents] %s changed a plugin of session %s\n", req->peer_ip, id);
        } else if (slash && !strcmp(slash, "/profile")) {
            status = tr_agents_term_switch(home, path, id, tr_jv_str(tr_jv_get(body, "profile"), ""));
            if (status == 200) fprintf(stderr, "[agents] %s moved session %s to another profile\n", req->peer_ip, id);
        } else if (slash && !strcmp(slash, "/rewind")) {
            const char *choice = tr_jv_str(tr_jv_get(body, "choice"), "");
            status = tr_agents_term_rewind(jb, home, id, tr_jv_str(tr_jv_get(body, "text"), ""),
                                           tr_jv_get(body, "newer"), choice);
            if (status == 200 && *choice) fprintf(stderr, "[agents] %s rewound session %s\n", req->peer_ip, id);
            if (status == 200 && !*choice) {
                tr_json_free(body);
                return status;
            }
        } else if (slash && !strcmp(slash, "/terminal")) {
            int cols = (int)tr_jv_i64(tr_jv_get(body, "cols"), 0), rows = (int)tr_jv_i64(tr_jv_get(body, "rows"), 0);
            const char *input = tr_jv_str(tr_jv_get(body, "input"), "");
            status = cols || rows ? tr_agents_term_resize(id, cols, rows) : 200;
            if (status == 200 && *input) status = tr_agents_term_input(home, id, input);
        }
        if (status == 200) {
            tr_jb_obj_begin(jb);
            tr_jb_obj_end(jb);
        }
    }
    tr_json_free(body);
    return status;
}

/* POST sessions/<id>/file, body = the file: a picture or document for a chat message, kept in Downloads. */
static int take_file(tr_host_t *host, tailhttp_conn_t *conn, tr_jb_t *jb, const tailhttp_req_t *req) {
    char path[1024];
    if (!tr_host_save_download(host, conn, tailhttp_header(req, "X-Filename"), path, sizeof(path))) return 500;
    fprintf(stderr, "[agents] %s sent a file for a chat\n", req->peer_ip);
    tr_jb_obj_begin(jb);
    tr_jb_kv_str(jb, "path", path);
    tr_jb_obj_end(jb);
    return 200;
}

bool tr_host_is_agent_file(const char *path) {
    size_t len = strlen(path);
    return !strncmp(path, "/api/agents/sessions/", 21) && len > 26 && !strcmp(path + len - 5, "/file");
}

/* Conversations can hold secrets and a terminal can run any command, so these routes are off by default.
 * Like every switch, a tailnet viewer can turn them on. */
void tr_host_handle_agents(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req, const char *cors) {
    static const char sessions[] = "/api/agents/sessions/", ask[] = "/api/agents/asks/", device_path[] = "/api/agents/devices/";
    char headers[1300];
    snprintf(headers, sizeof(headers), "Cache-Control: no-store\r\n%s", cors);
    if (!tailhttp_header(req, "X-TailRemote")) {
        send_problem(conn, 403, "Native client only.", headers);
        return;
    }
    if (!atomic_load(&host->server_agents)) {
        send_problem(conn, 403, "Turned off in the host's settings.", headers);
        return;
    }
    const char *home = getenv("HOME");
    bool post = !strcmp(req->method, "POST");
    char caller[64], device[64];
    tr_host_get_caller_ip(host, req, false, caller, sizeof(caller));
    tr_host_device_address(host, false, caller, device, sizeof(device));
    if (post && (tr_devices_off(device) & TR_OFF_INPUT)) {
        send_problem(conn, 403, "Keyboard and mouse are turned off for this device.", headers);
        return;
    }
    bool file = post && tr_host_is_agent_file(req->path);
    if (file && (tr_host_off(host, TR_OFF_FILES) || (tr_devices_off(device) & TR_OFF_FILES))) {
        send_problem(conn, 403, "Files are turned off for this device.", headers);
        return;
    }
    if ((!post && strcmp(req->method, "GET")) || !home || !home[0]) {
        send_problem(conn, 404, "Endpoint not implemented", headers);
        return;
    }
    tr_jb_t jb;
    tr_jb_init(&jb, 4096);
    int status = 404;
    /* A user service often lacks the folder where the agents install themselves. */
    const char *path = getenv("PATH");
    char search[2 * PATH_MAX];
    snprintf(search, sizeof(search), "%s/.local/bin:%s", home, path ? path : "");
    if (post && !strncmp(req->path, ask, sizeof(ask) - 1)) {
        status = answer_ask(req, &jb, req->path + sizeof(ask) - 1);
    } else if (!strncmp(req->path, device_path, sizeof(device_path) - 1)) {
        status = use_device(host, conn, &jb, req, req->path + sizeof(device_path) - 1);
        if (status == 200 && !post) {
            tr_jb_free(&jb);
            return;
        }
    } else if (!post && !strcmp(req->path, "/api/agents/devices")) {
        tr_agents_write_devices(&jb);
        status = 200;
    } else if (!post && !strcmp(req->path, "/api/agents/asks")) {
        status = read_asks(host, conn, &jb, req);
    } else if (file) {
        status = take_file(host, conn, &jb, req);
    } else if (post) {
        status = change(&jb, req, home, search);
    } else if (!strcmp(req->path, "/api/agents")) {
        tr_agents_write_list(&jb, home, search);
        status = 200;
    } else if (!strcmp(req->path, "/api/agents/sessions")) {
        tr_agents_write_sessions(&jb, home);
        status = 200;
    } else if (!strncmp(req->path, sessions, sizeof(sessions) - 1)) {
        const char *id = req->path + sizeof(sessions) - 1, *slash = strchr(id, '/');
        char name[64] = "", agent[80] = "";
        if (slash && (size_t)(slash - id) < sizeof(name)) memcpy(name, id, (size_t)(slash - id));
        tailhttp_query_param(req, "agent", agent, sizeof(agent));
        if (slash && !strcmp(slash, "/messages")) {
            char before[24] = "", seen[24] = "", chain[40] = "";
            tailhttp_query_param(req, "chain", chain, sizeof(chain));
            tailhttp_query_param(req, "before", before, sizeof(before));
            tailhttp_query_param(req, "seen", seen, sizeof(seen));
            bool number = strspn(before, "0123456789") == strlen(before) && strspn(seen, "0123456789") == strlen(seen);
            status = number ? tr_agents_write_messages(&jb, home, name, agent, strtoull(before, NULL, 10), strtoull(seen, NULL, 10), chain)
                            : 400;
        } else if (slash && !strcmp(slash, "/tools")) {
            char at[1024] = "";
            tailhttp_query_param(req, "at", at, sizeof(at));
            status = tr_agents_write_tools(&jb, home, name, agent, at);
        } else if (slash && !strcmp(slash, "/picture")) {
            char at[24] = "", n[4] = "";
            tailhttp_query_param(req, "at", at, sizeof(at));
            tailhttp_query_param(req, "n", n, sizeof(n));
            unsigned char *data = NULL;
            size_t size = 0;
            const char *type = "";
            status = at[0] && strspn(at, "0123456789") == strlen(at) && strspn(n, "0123456789") == strlen(n)
                         ? tr_agents_read_picture(home, name, agent, strtoull(at, NULL, 10), atoi(n), &data, &size, &type) : 400;
            if (status == 200) {
                tr_jb_free(&jb);
                tailhttp_send_bytes(conn, 200, type, data, size, "Cache-Control: private, no-store\r\nX-Content-Type-Options: nosniff\r\n");
                free(data);
                return;
            }
        } else if (slash && !strcmp(slash, "/agents")) {
            status = tr_agents_write_subagents(&jb, home, name);
        } else if (slash && !strcmp(slash, "/choices")) {
            status = tr_agents_write_choices(&jb, home, search, name);
        } else if (slash && !strcmp(slash, "/working")) {
            status = tr_agents_term_working(&jb, home, name);
        } else if (slash && !strcmp(slash, "/terminal")) {
            status = tr_agents_term_screen(&jb, home, name);
        }
    }
    if (status == 200) {
        send_value(conn, &jb, headers);
        return;
    }
    tr_jb_free(&jb);
    send_problem(conn, status,
                        !strncmp(req->path, device_path, sizeof(device_path) - 1)
                        ? (status == 403   ? "Keyboard and mouse are turned off on this computer."
                           : status == 409 ? "Another emulator is being watched, or this one has no picture yet."
                           : status == 400 ? "Invalid request."
                                           : "This emulator cannot be reached.")
                        : status == 403 ? "Chat works with Claude only. Type in the terminal."
                        : status == 410 ? "The folder of this conversation no longer exists, so the agent cannot start in it."
                        : status == 400   ? (strstr(req->path, "/rename") ? "A title needs 1 to 200 characters on one line."
                                             : strstr(req->path, "/message") ? "A message cannot start with ! or /. Type that in the terminal."
                                             : strstr(req->path, "/command") ? "A command is one line that starts with /."
                                             : strstr(req->path, "/profile") ? "This session cannot go on with that profile, so it was left as it is."
                                                          : "Invalid request.")
                        : status == 409 ? (strstr(req->path, "/asks/") ? "This was already answered."
                                         : strstr(req->path, "/message") || strstr(req->path, "/command") ? "The agent is asking a question. Answer it in its terminal."
                                                                        : strstr(req->path, "/delete") ? "This conversation is running. Stop it first."
                                                                        : strstr(req->path, "/rewind") || strstr(req->path, "/profile") ? "The agent or a command of it is still running. Wait until it is done."
                                                                        : strstr(req->path, "/choices") ? "Another device is asking for this list. Try again."
                                                                        : "This session is open in another program.")
                        : status == 500 ? (file ? "The file could not be saved on that computer."
                                           : strstr(req->path, "/message") || strstr(req->path, "/command") || strstr(req->path, "/terminal") ? "This agent's window cannot be reached from here."
                                           : strstr(req->path, "/rewind") ? "Claude Code did not answer as expected. Look at its terminal."
                                           : strstr(req->path, "/profile") ? "The profile could not be changed. Look at its terminal."
                                           : strstr(req->path, "/choices") ? "Claude Code did not answer."
                                           : strstr(req->path, "/plugin") ? "Claude Code did not change the plugin."
                                           : strstr(req->path, "/delete") ? "Could not move it to the trash."
                                           : strstr(req->path, "/rename") ? "Could not save the title."
                                                                          : "Could not start the terminal.")
                                        : "Not found.",
                        headers);
}
