#include "tr_host_internal.h"
#include "tr_host_permissions.h"

#include <stdlib.h>
#include <string.h>

/* A change works at once on the open sessions of that device. */
static void apply(tr_host_t *host, const char *address, unsigned off) {
    bool release_ai = false, redirected = false, heard = false;
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        tr_session_t *s = host->sessions[i];
        if (!s) continue;
        if (!strcmp(s->device, address)) {
            atomic_store(&s->device_off, off);
            if (off & TR_OFF_INPUT) {
                tr_input_t *in = tr_session_input(s);
                tr_stylus_uinput_close(&s->stylus, in);
                tr_gamepads_close(&s->pads);
                if (s->ai) release_ai = true;
                else if (in) tr_input_release_all(in);
            }
        }
        if (s->redirect_audio) {
            redirected = true;
            if (!(atomic_load(&s->device_off) & TR_OFF_SOUND)) heard = true;
        }
    }
    pthread_mutex_unlock(&host->mu);
    if (release_ai) tr_ai_release();
    /* When nobody who took the sound may hear it, this computer's speakers take over. */
    if (redirected) tr_host_speakers_off(tr_host_off(host, TR_OFF_SOUND) || !heard);
}

void tr_host_handle_devices(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req, bool is_direct_req) {
    if (!tailhttp_header(req, "X-TailRemote")) {
        tailhttp_send_error(conn, 403, "Native client only.", NULL, false);
        return;
    }
    if (is_direct_req) {
        tailhttp_send_error(conn, 403, "Tailnet access required.", NULL, false);
        return;
    }
    if (!strcmp(req->method, "POST")) {
        char caller[64], own[64];
        tr_host_get_caller_ip(host, req, false, caller, sizeof(caller));
        tr_host_device_address(host, false, caller, own, sizeof(own));
        if (tr_devices_off(own) && !tr_host_is_local_request(host, req, false)) {
            tailhttp_send_error(conn, 403, "This device has limits, so it cannot change them.", NULL, false);
            return;
        }
        tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
        const char *address = tr_jv_str(tr_jv_get(body, "address"), "");
        const tr_jv_t *list = tr_jv_get(body, "off");
        unsigned off = 0;
        int status = address[0] && strlen(address) < 64 && tr_jv_is_arr(list) ? 200 : 400;
        for (size_t i = 0; status == 200 && i < tr_jv_len(list); ++i) {
            int bit = 0;
            const char *name = tr_jv_str(tr_jv_at(list, i), "");
            while (bit < TR_SERVER_SWITCH_COUNT && strcmp(name, tr_server_switch_names[bit])) ++bit;
            if (bit == TR_SERVER_SWITCH_COUNT) status = 400;
            else off |= 1u << bit;
        }
        if (status == 200) {
            if (tr_devices_set(address, off)) apply(host, address, off);
            else status = 404;
        }
        tr_json_free(body);
        if (status != 200) {
            tailhttp_send_error(conn, status, status == 400 ? "Invalid setting." : "Unknown device.", NULL, false);
            return;
        }
    }
    tr_jb_t jb;
    tr_jb_init(&jb, 1024);
    tr_jb_obj_begin(&jb);
    tr_devices_write(&jb);
    tr_jb_kv_arr_begin(&jb, "can");
    for (int bit = 0; bit < TR_SERVER_SWITCH_COUNT; ++bit) tr_jb_str(&jb, tr_server_switch_names[bit]);
    tr_jb_arr_end(&jb);
    tr_jb_obj_end(&jb);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    if (json) tailhttp_send_json(conn, 200, json, len, "Cache-Control: no-store\r\n");
    else tailhttp_send_error(conn, 500, "Out of memory", NULL, false);
    free(json);
}
