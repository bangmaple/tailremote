#include "tr_host_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void send_value(tailhttp_conn_t *conn, tr_jb_t *jb) {
    size_t len = 0;
    char *json = tr_jb_take(jb, &len);
    if (json) tailhttp_send_json(conn, 200, json, len, "Cache-Control: no-store\r\n");
    else tailhttp_send_error(conn, 500, "Out of memory", NULL, false);
    free(json);
}

static void send_field(tailhttp_conn_t *conn, const char *key, const char *value) {
    tr_jb_t jb;
    tr_jb_init(&jb, 128);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_str(&jb, key, value);
    tr_jb_obj_end(&jb);
    send_value(conn, &jb);
}

static void end_ai_session(tr_host_t *host, const char *why) {
    char id[40];
    if (tr_ai_session_id(id, sizeof(id))) tr_host_kick_session(host, id, why);
}

/* Nothing was sent while the session waited, and a still screen sends nothing by itself. */
static void show_picture(tr_host_t *host, const char *id) {
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        tr_session_t *s = host->sessions[i];
        if (!s || strcmp(s->id, id)) continue;
        pthread_mutex_lock(&s->media_mu);
        atomic_store(&s->force_idr, true);
        if (s->cap) tr_capture_request_settle(s->cap);
        pthread_mutex_unlock(&s->media_mu);
    }
    pthread_mutex_unlock(&host->mu);
}

/* A person's POST; 200, or the status to answer with. */
static int change(tr_host_t *host, const tr_jv_t *body, bool is_direct_req) {
    const tr_jv_t *mode_value = tr_jv_get(body, "mode");
    const char *action = tr_jv_str(tr_jv_get(body, "do"), "");
    tr_ai_mode_t mode = TR_AI_OFF;
    if (mode_value && !tr_ai_parse_mode(tr_jv_str(mode_value, ""), &mode)) return 400;
    if (is_direct_req && mode_value && mode != TR_AI_OFF) return 403;
    if (mode_value) {
        bool saved = tr_ai_set_mode(mode);
        if (mode == TR_AI_OFF) end_ai_session(host, "AI control turned off");
        return saved ? 200 : 500;
    }
    if (!strcmp(action, "allow") || !strcmp(action, "deny")) {
        const char *id = tr_jv_str(tr_jv_get(body, "id"), "");
        int result = tr_ai_decide(id, action[0] == 'a');
        if (result == 0) return 404;
        if (result == 2) end_ai_session(host, "AI session denied");
        else if (action[0] == 'a') show_picture(host, id);
        return 200;
    }
    if (!strcmp(action, "pause") || !strcmp(action, "resume")) {
        return tr_ai_pause(action[0] == 'p') ? 200 : 404;
    }
    if (!strcmp(action, "stop")) {
        bool saved = tr_ai_stop();
        end_ai_session(host, "AI session stopped");
        return saved ? 200 : 500;
    }
    return 400;
}

static bool optional_fraction(const tr_jv_t *v, double *out, bool *has) {
    *has = false;
    if (!v) return true;
    if (!tr_jv_is_num(v)) return false;
    *out = tr_jv_num(v, -1);
    *has = true;
    return isfinite(*out) && *out >= 0.0 && *out <= 1.0;
}

/* The AI's routes: only the address that owns the session may use them. */
static void handle_agent(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req, bool is_direct_req) {
    char caller[64];
    tr_host_get_caller_ip(host, req, is_direct_req, caller, sizeof(caller));
    bool post = !strcmp(req->method, "POST");
    if (!post && !strcmp(req->path, "/api/ai/ask")) {
        char id[64] = "", session[40];
        (void)tailhttp_query_param(req, "id", id, sizeof(id));
        const char *answer = tr_ai_session_id(session, sizeof(session)) && tr_ai_is_owner(session, caller)
            ? tr_ai_answer(id) : NULL;
        if (answer) send_field(conn, "answer", answer);
        else tailhttp_send_error(conn, 404, "Unknown question.", NULL, false);
        return;
    }
    bool step = !strcmp(req->path, "/api/ai/step");
    if (!post || (!step && strcmp(req->path, "/api/ai/ask"))) {
        tailhttp_send_error(conn, 404, "Endpoint not implemented", NULL, false);
        return;
    }
    tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
    const char *session = tr_jv_str(tr_jv_get(body, "session"), "");
    char text[1201];
    double x = 0, y = 0;
    bool has_x = false, has_y = false;
    if (!tr_ai_is_owner(session, caller)) {
        tailhttp_send_error(conn, 404, "Unknown session.", NULL, false);
    } else if (!tr_ai_text(tr_jv_str(tr_jv_get(body, "text"), NULL), step ? 200 : 300, false, text, sizeof(text)) ||
               (step && (!optional_fraction(tr_jv_get(body, "x"), &x, &has_x) ||
                         !optional_fraction(tr_jv_get(body, "y"), &y, &has_y)))) {
        tailhttp_send_error(conn, 400, "Invalid text or position.", NULL, false);
    } else if (step) {
        tr_ai_state_t state = tr_ai_step(text, has_x ? &x : NULL, has_y ? &y : NULL);
        send_field(conn, "state", tr_ai_state_name(state));
    } else if (tr_ai_waiting(session)) {
        tailhttp_send_error(conn, 403, "A person has not allowed this session yet.", NULL, false);
    } else {
        char id[33];
        if (tr_ai_ask(text, id, sizeof(id))) send_field(conn, "id", id);
        else tailhttp_send_error(conn, 409, "A question is already open.", NULL, false);
    }
    tr_json_free(body);
}

void tr_host_handle_ai(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req, bool is_direct_req) {
    if (!tailhttp_header(req, "X-TailRemote")) {
        tailhttp_send_error(conn, 403, "Native client only.", NULL, false);
        return;
    }
    if (strcmp(req->path, "/api/ai")) {
        handle_agent(host, conn, req, is_direct_req);
        return;
    }
    if (!strcmp(req->method, "POST")) {
        tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
        int status = change(host, body, is_direct_req);
        tr_json_free(body);
        if (status != 200) {
            tailhttp_send_error(conn, status, status == 403 ? "Tailnet access required."
                                : status == 404 ? "Nothing to answer."
                                : status == 500 ? "Settings could not be saved." : "Invalid request.", NULL, false);
            return;
        }
    } else if (strcmp(req->method, "GET")) {
        tailhttp_send_error(conn, 404, "Endpoint not implemented", NULL, false);
        return;
    }
    char log[8] = "";
    bool with_log = tailhttp_query_param(req, "log", log, sizeof(log)) && !strcmp(log, "1");
    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_ai_write(&jb, with_log);
    send_value(conn, &jb);
}
