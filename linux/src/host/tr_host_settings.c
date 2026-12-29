#include "tr_host_internal.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void tr_host_server_settings_set(tr_host_t *host, const tr_server_settings_t *s) {
    atomic_store(&host->server_max_fps, s->max_fps);
    atomic_store(&host->server_max_mbps, s->max_bitrate_mbps);
    atomic_store(&host->server_off, s->off);
    atomic_store(&host->server_agents, s->agents);
    atomic_store(&host->server_max_viewers, s->max_viewers);
    atomic_store(&host->server_kick_after_s, s->kick_after_s);
    pthread_mutex_lock(&host->mu);
    snprintf(host->agents_origins, sizeof(host->agents_origins), "%s", s->agents_origins);
    pthread_mutex_unlock(&host->mu);
}

/* A viewer that sends nothing more would otherwise keep its keys and buttons held down. */
static void release_held_input(tr_host_t *host) {
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_SESSIONS; i++) {
        tr_session_t *session = host->sessions[i];
        if (!session) continue;
        tr_input_t *in = tr_session_input(session);
        tr_stylus_uinput_close(&session->stylus, in);
        tr_gamepads_close(&session->pads);
        if (in) tr_input_release_all(in);
    }
    pthread_mutex_unlock(&host->mu);
    tr_ai_release();
}

static void write_sessions(tr_jb_t *jb, tr_host_t *host) {
    tr_jb_key(jb, "sessions");
    tr_jb_arr_begin(jb);
    uint64_t now = tr_host_now_ms();
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_SESSIONS; i++) {
        const tr_session_t *session = host->sessions[i];
        if (!session) continue;
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "id", session->id);
        tr_jb_kv_str(jb, "address", session->peer);
        tr_jb_kv_uint(jb, "seconds", (now - session->created_ms) / 1000);
        tr_jb_obj_end(jb);
    }
    pthread_mutex_unlock(&host->mu);
    tr_jb_arr_end(jb);
}

/* The viewer is told it was replaced, so it does not reconnect by itself. */
void tr_host_kick_session(tr_host_t *host, const char *id, const char *why) {
    tr_session_t *found = NULL;
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_SESSIONS; i++) {
        if (host->sessions[i] && !strcmp(host->sessions[i]->id, id)) found = host->sessions[i];
    }
    if (found) {
        tr_host_detach_session_locked(host, found);
        tr_host_refresh_idle_inhibit_locked(host);
    }
    bool wake = found && tr_host_update_idle_state_locked(host);
    pthread_mutex_unlock(&host->mu);
    if (!found) return;
    tr_host_sync_sleep_inhibit(host);
    /* At once: the AI's next call must answer 404, not act for another 200 ms. */
    if (found->ai) tr_ai_end(found->id);
    if (found->rtc) tailrtc_send_datachannel(found->rtc, "session-replaced", 16);
    fprintf(stderr, "session %.6s: %s\n", found->id, why);
    usleep(200000); /* the send only queues */
    tr_host_teardown_session_resources(found);
    if (wake) tr_host_wake_reaper(host);
}

/* GET returns the settings. POST changes the keys it names, saves them and returns all of them. */
void tr_host_handle_settings(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mu);
    tr_server_settings_t s = {
        .max_fps = atomic_load(&host->server_max_fps),
        .max_bitrate_mbps = atomic_load(&host->server_max_mbps),
        .off = atomic_load(&host->server_off),
        .agents = atomic_load(&host->server_agents),
        .max_viewers = atomic_load(&host->server_max_viewers),
        .kick_after_s = atomic_load(&host->server_kick_after_s),
    };
    pthread_mutex_lock(&host->mu);
    snprintf(s.agents_origins, sizeof(s.agents_origins), "%s", host->agents_origins);
    pthread_mutex_unlock(&host->mu);
    int status = 200;
    if (strcmp(req->method, "POST") == 0) {
        tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
        const char *kick = tr_jv_str(tr_jv_get(body, "kick"), "");
        if (*kick) tr_host_kick_session(host, kick, "disconnected from the settings page");
        if (!tr_settings_apply_server(body, &s)) status = 400;
        else if (!tr_settings_save_server(&s)) status = 500;
        else {
            bool was_off = tr_host_off(host, TR_OFF_INPUT);
            bool sound_was_off = tr_host_off(host, TR_OFF_SOUND);
            tr_host_server_settings_set(host, &s);
            if (!was_off && tr_host_off(host, TR_OFF_INPUT)) release_held_input(host);
            bool sound_off = tr_host_off(host, TR_OFF_SOUND);
            if (sound_off != sound_was_off) tr_host_speakers_off(sound_off);
        }
        tr_json_free(body);
    }
    pthread_mutex_unlock(&mu);
    if (status != 200) {
        tailhttp_send_error(conn, status, status == 400 ? "Invalid setting." : "Settings could not be saved.",
                            NULL, false);
        return;
    }
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    tr_jb_obj_begin(&jb);
    tr_settings_write_server(&jb, &s);
    write_sessions(&jb, host);
    tr_jb_obj_end(&jb);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    if (!json) {
        tailhttp_send_error(conn, 500, "Out of memory", NULL, false);
        return;
    }
    tailhttp_send_json(conn, 200, json, len, NULL);
    free(json);
}
