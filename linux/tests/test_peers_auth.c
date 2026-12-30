#include "host/tr_host_internal.h"
#include "host/tr_tailscale_proxy_peer.h"
#include "host/tr_host_permissions.h"
#include "tr_json.h"
#include "tr_settings.h"
#include "wol/tr_wol.h"

#undef NDEBUG
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

void tr_transfer_clipboard_begin(tr_transfer_t *t) { (void)t; }
void tr_transfer_clipboard_suppress(tr_transfer_t *t) { (void)t; }
void tr_transfer_download(tr_transfer_t *t, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    (void)t; (void)req;
    tailhttp_send_error(conn, 404, "File is no longer available.", NULL, false);
}

static bool g_trusted_proxy = true;

bool tr_tailscale_is_trusted_loopback_proxy(const char *peer_ip, uint16_t peer_port,
                                            uint16_t server_port) {
    (void)peer_ip;
    (void)peer_port;
    (void)server_port;
    return g_trusted_proxy;
}

/* Minimal stubs for non-/api/peers host symbols referenced by tr_host_http.c */
uint64_t tr_host_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
int tr_host_generate_direct_token(char *out, size_t cap) {
    snprintf(out, cap, "A3K9M7");
    return 0;
}
bool tr_host_direct_token_matches(const char *candidate, const char *expected) {
    return candidate && expected && strcmp(candidate, expected) == 0;
}
void tr_host_refresh_idle_inhibit_locked(tr_host_t *host) { (void)host; }
void tr_host_sync_sleep_inhibit(tr_host_t *host) { (void)host; }
void tr_host_sync_direct_mdns(tr_host_t *host) { (void)host; }
bool tr_host_detach_session_locked(tr_host_t *host, tr_session_t *s) { (void)host; (void)s; return false; }
void tr_host_wake_reaper(tr_host_t *host) { (void)host; }
bool tr_host_update_idle_state_locked(tr_host_t *host) { (void)host; return false; }
void tr_host_reap_stale_sessions(tr_host_t *host) { (void)host; }
void tr_host_teardown_session_resources(tr_session_t *s) { (void)s; }
int tr_capture_list_displays_cached(tr_display_t *out, int max_out) { (void)out; (void)max_out; return 0; }
tr_capture_backend_t tr_capture_detect_backend(void) { return TR_CAPTURE_BACKEND_NONE; }
bool tr_capture_display_hdr(const tr_display_t *display) { (void)display; return false; }
bool tr_host_save_download(tr_host_t *host, tailhttp_conn_t *conn, const char *filename, char *path, size_t cap) {
    (void)host; (void)conn; (void)filename;
    return snprintf(path, cap, "/home/me/Downloads/a.png") > 0;
}
bool tr_stylus_uinput_available(void) { return false; }
void tr_stylus_uinput_close(tr_stylus_uinput_t *st, tr_input_t *in) { (void)st; (void)in; }
void tr_capture_request_settle(tr_capture_t *cap) { (void)cap; }
static int g_input_releases;
static int g_speaker_switches;
static bool g_speakers_are_off;
void tr_host_speakers_off(bool off) { g_speaker_switches++; g_speakers_are_off = off; }
void tr_input_release_all(tr_input_t *in) { (void)in; g_input_releases++; }
bool tr_encoder_supports_hdr10(void) { return false; }
bool tr_encoder_supports_hevc(void) { return false; }
bool tr_capture_supports_virtual_display(void) { return false; }
tr_portal_vdisp_caps_t tr_portal_detect_vdisp_caps(void) {
    tr_portal_vdisp_caps_t c = {0};
    return c;
}
bool tr_panel_autostart_is_enabled(void) { return false; }
void tr_host_write_display_json(tr_jb_t *jb, const tr_display_t *d, bool hdr, tr_capture_backend_t backend) {
    (void)jb; (void)d; (void)hdr; (void)backend;
}
int tailrtc_send_datachannel(tailrtc_t *rtc, const char *utf8, size_t len) { (void)rtc; (void)utf8; (void)len; return 0; }
void tailrtc_get_stats(tailrtc_t *rtc, tailrtc_stats_t *out) {
    (void)rtc;
    if (out) memset(out, 0, sizeof(*out));
}
const char *tr_update_platform_key(void) { return NULL; }
void tr_host_handle_unlock(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    (void)host; (void)req;
    tailhttp_send_json(conn, 200, "{}", 2, NULL);
}

void tr_host_handle_offer(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, bool d, uint64_t g) {
    (void)h; (void)r; (void)d; (void)g;
    tailhttp_send_error(c, 400, "stub", NULL, false);
}
void tr_host_handle_control_state(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, bool d) {
    (void)h; (void)r; (void)d;
    tailhttp_send_json(c, 200, "{}", 2, NULL);
}
void tr_host_handle_session_routes(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, bool d) {
    (void)h; (void)r; (void)d;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}
void tr_host_handle_displays(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r) {
    (void)h; (void)r;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}
void tr_host_handle_drop_target(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r) {
    (void)h; (void)r;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}
static unsigned g_clipboard_off;
void tr_host_handle_clipboard(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, unsigned off) {
    (void)h; (void)r;
    g_clipboard_off = off;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}
void tr_host_handle_upload(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r) {
    (void)h; (void)r;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}

typedef struct {
    int status;
    int discovery_complete;
    char body[4096];
} http_reply_t;

static http_reply_t send_http(uint16_t port, const char *raw_req) {
    http_reply_t rep;
    memset(&rep, 0, sizeof(rep));

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    assert(inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) == 1);
    assert(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);

    size_t len = strlen(raw_req);
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, raw_req + off, len - off);
        assert(n > 0);
        off += (size_t)n;
    }

    char buf[8192];
    size_t total = 0;
    while (total + 1 < sizeof(buf)) {
        ssize_t n = read(fd, buf + total, sizeof(buf) - 1 - total);
        if (n <= 0) break;
        total += (size_t)n;
    }
    buf[total] = '\0';
    close(fd);

    rep.discovery_complete = strstr(buf, "X-Discovery-Complete: 1\r\n") ? 1 :
                             strstr(buf, "X-Discovery-Complete: 0\r\n") ? 0 : -1;
    char *sp = strchr(buf, ' ');
    if (sp) rep.status = atoi(sp + 1);
    char *sep = strstr(buf, "\r\n\r\n");
    if (sep) {
        snprintf(rep.body, sizeof(rep.body), "%s", sep + 4);
    }
    return rep;
}

/* Status of one request; `body` receives the answer's body. POSTs carry the matching Origin. */
static int ai_request(tr_host_t *host, uint16_t port, bool direct, const char *method, const char *path,
                      bool native, const char *json, char *body, size_t cap) {
    char req[2048], auth[256];
    if (direct) snprintf(auth, sizeof(auth), "Cookie: tr_auth=%s\r\n", host->direct_token);
    else snprintf(auth, sizeof(auth), TR_LOCAL_KEY_HEADER ": %s\r\n", host->local_key);
    snprintf(req, sizeof(req),
             "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nOrigin: http://127.0.0.1:%u\r\n%s%s"
             "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
             method, path, (unsigned)port, (unsigned)port, auth, native ? "X-TailRemote: 1\r\n" : "",
             json ? strlen(json) : 0, json ? json : "");
    http_reply_t reply = send_http(port, req);
    if (body) snprintf(body, cap, "%s", reply.body);
    return reply.status;
}

static void test_ai_and_devices_routes(tr_host_t *host, uint16_t main_port, uint16_t direct_port) {
    char body[4096], json[256];
#define LOCAL(m, p, j) ai_request(host, main_port, false, m, p, true, j, body, sizeof(body))
#define DIRECT(m, p, j) ai_request(host, direct_port, true, m, p, true, j, body, sizeof(body))
    tr_ai_load();
    tr_devices_load();
    assert(ai_request(host, main_port, false, "GET", "/api/ai", false, NULL, NULL, 0) == 403);
    assert(LOCAL("GET", "/api/ai", NULL) == 200);
    assert(strstr(body, "\"mode\":\"off\"") && strstr(body, "\"session\":null"));
    assert(LOCAL("GET", "/api/status", NULL) == 200 && strstr(body, "\"aiControl\":\"off\""));
    assert(LOCAL("POST", "/api/ai", "{\"mode\":\"always\"}") == 400);
    assert(DIRECT("POST", "/api/ai", "{\"mode\":\"on\"}") == 403);
    assert(LOCAL("POST", "/api/ai", "{\"mode\":\"ask\"}") == 200);
    assert(tr_ai_mode() == TR_AI_ASK);
    assert(DIRECT("POST", "/api/ai", "{\"do\":\"pause\"}") == 404);
    assert(LOCAL("POST", "/api/ai", "{\"do\":\"pause\"}") == 404);

    /* The AI's routes belong to the address that owns the session. */
    tr_ai_start("s1", "bot", "100.64.0.9", NULL);
    assert(LOCAL("POST", "/api/ai/step", "{\"session\":\"s1\",\"text\":\"a\"}") == 404);
    tr_ai_start("s1", "bot", "127.0.0.1", NULL);
    assert(LOCAL("POST", "/api/ai/step", "{\"session\":\"s2\",\"text\":\"a\"}") == 404);
    assert(LOCAL("POST", "/api/ai/step", "{\"session\":\"s1\",\"text\":\"a\"}") == 200);
    assert(strstr(body, "\"state\":\"waiting\""));
    assert(LOCAL("POST", "/api/ai", "{\"do\":\"allow\",\"id\":\"nope\"}") == 404);
    assert(LOCAL("POST", "/api/ai", "{\"do\":\"allow\",\"id\":\"s1\"}") == 200);
    assert(LOCAL("POST", "/api/ai/step", "{\"session\":\"s1\",\"text\":\"a\",\"x\":1.5}") == 400);
    assert(LOCAL("POST", "/api/ai/step", "{\"session\":\"s1\",\"text\":\"\"}") == 400);
    assert(LOCAL("POST", "/api/ai/step", "{\"session\":\"s1\",\"text\":\"Open it\",\"x\":0.5,\"y\":0}") == 200);
    assert(strstr(body, "\"state\":\"active\""));
    assert(LOCAL("POST", "/api/ai/ask", "{\"session\":\"s1\",\"text\":\"Delete?\"}") == 200);
    tr_jv_t *root = tr_json_parse(body, strlen(body));
    char ask[64];
    snprintf(ask, sizeof(ask), "%s", tr_jv_str(tr_jv_get(root, "id"), ""));
    tr_json_free(root);
    assert(ask[0]);
    assert(LOCAL("POST", "/api/ai/ask", "{\"session\":\"s1\",\"text\":\"Again?\"}") == 409);
    char path[128];
    snprintf(path, sizeof(path), "/api/ai/ask?id=%s", ask);
    assert(LOCAL("GET", path, NULL) == 200 && strstr(body, "pending"));
    assert(LOCAL("GET", "/api/ai?log=1", NULL) == 200);
    assert(strstr(body, "\"text\":\"Open it\"") && strstr(body, "\"event\":\"ask\""));
    snprintf(json, sizeof(json), "{\"do\":\"deny\",\"id\":\"%s\"}", ask);
    assert(LOCAL("POST", "/api/ai", json) == 200);
    assert(LOCAL("GET", path, NULL) == 200 && strstr(body, "deny"));
    /* A Direct Network viewer may stop an AI, not turn AI control on. */
    assert(DIRECT("POST", "/api/ai", "{\"do\":\"stop\"}") == 200);
    assert(tr_ai_mode() == TR_AI_OFF);
    assert(DIRECT("POST", "/api/ai", "{\"mode\":\"off\"}") == 200);
    tr_ai_end("s1");

    /* Devices: tailnet only, known addresses only, and a change reaches open sessions. */
    assert(DIRECT("GET", "/api/devices", NULL) == 403);
    assert(LOCAL("POST", "/api/devices", "{\"address\":\"100.64.0.9\",\"off\":[]}") == 404);
    tr_devices_seen("127.0.0.1", "panel");
    assert(LOCAL("POST", "/api/devices", "{\"address\":\"127.0.0.1\",\"off\":[\"screen\"]}") == 400);
    static tr_session_t viewer;
    viewer.input = (tr_input_t *)&viewer;
    viewer.host = host;
    snprintf(viewer.device, sizeof(viewer.device), "127.0.0.1");
    tr_session_t *slot = host->sessions[0];
    host->sessions[0] = &viewer;
    g_input_releases = 0;
    assert(LOCAL("POST", "/api/devices", "{\"address\":\"127.0.0.1\",\"off\":[\"files\",\"input\"]}") == 200);
    assert(strstr(body, "\"off\":[\"input\",\"files\"]") && strstr(body, "\"can\":["));
    assert(g_input_releases == 1 && atomic_load(&viewer.device_off) == (TR_OFF_INPUT | TR_OFF_FILES));
    host->sessions[0] = slot;
    assert(LOCAL("GET", "/api/files/list?path=", NULL) == 403);
    assert(LOCAL("POST", "/api/clipboard", "{}") == 404 && g_clipboard_off == (TR_OFF_INPUT | TR_OFF_FILES));
    /* A peer is one device, whichever of its addresses it calls from. */
    char device[64];
    tr_ts_peer_t *peer = &host->ts.peers[253];
    snprintf(peer->ipv4, sizeof(peer->ipv4), "100.64.0.7");
    snprintf(peer->ipv6, sizeof(peer->ipv6), "fd7a:115c:a1e0::7");
    tr_host_device_address(host, false, "fd7a:115c:a1e0::7", device, sizeof(device));
    assert(!strcmp(device, "100.64.0.7"));
    tr_host_device_address(host, false, "100.64.0.7", device, sizeof(device));
    assert(!strcmp(device, "100.64.0.7"));
    tr_host_device_address(host, false, "100.64.0.8", device, sizeof(device));
    assert(!strcmp(device, "100.64.0.8"));
    tr_host_device_address(host, true, "100.64.0.7", device, sizeof(device));
    assert(!strcmp(device, "direct"));
    peer->ipv4[0] = peer->ipv6[0] = '\0';
    assert(LOCAL("GET", "/api/status", NULL) == 200 && strstr(body, "\"gamepad\":false"));
    tr_devices_load(); /* saved */
    assert(tr_devices_off("127.0.0.1") == (TR_OFF_INPUT | TR_OFF_FILES));
    assert(LOCAL("POST", "/api/devices", "{\"address\":\"127.0.0.1\",\"off\":[]}") == 200);
    /* A device with limits can neither lift them nor type into an agent's terminal. */
    tr_devices_seen("100.64.0.9", "phone");
    const char *lift = "{\"address\":\"100.64.0.9\",\"off\":[]}";
    bool agents = atomic_exchange(&host->server_agents, true);
    for (int limited = 0; limited < 2; ++limited) {
        if (limited) assert(LOCAL("POST", "/api/devices", "{\"address\":\"100.64.0.9\",\"off\":[\"input\"]}") == 200);
        const char *paths[] = {"/api/devices", "/api/agents/sessions"};
        const int open_status[] = {200, 400};
        for (int i = 0; i < 2; ++i) {
            char req[1024];
            snprintf(req, sizeof(req),
                     "POST %s HTTP/1.1\r\nHost: linux.ts.net:7443\r\nOrigin: https://linux.ts.net:7443\r\nX-TailRemote: 1\r\n"
                     "X-Forwarded-For: 100.64.0.9\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
                     "Connection: close\r\n\r\n%s", paths[i], strlen(lift), lift);
            http_reply_t got = send_http(main_port, req);
            assert(got.status == (limited ? 403 : open_status[i]));
            assert(!limited || strstr(got.body, "his device"));
        }
    }
    assert(tr_devices_off("100.64.0.9") == TR_OFF_INPUT);
    atomic_store(&host->server_agents, agents);
#undef LOCAL
#undef DIRECT
}

static void assert_peer_row_json(const char *body) {
    tr_jv_t *arr = tr_json_parse(body, strlen(body));
    assert(tr_jv_is_arr(arr));
    assert(tr_jv_len(arr) == 2);
    const tr_jv_t *legacy = tr_jv_at(arr, 0);
    const tr_jv_t *row = tr_jv_at(arr, 1);
    if (strcmp(tr_jv_str(tr_jv_get(row, "id"), ""), "peer-1") != 0) {
        const tr_jv_t *tmp = row;
        row = legacy;
        legacy = tmp;
    }
    assert(tr_jv_is_obj(row));
    assert(strcmp(tr_jv_str(tr_jv_get(row, "id"), ""), "peer-1") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "deviceId"), ""), "0123456789abcdef0123456789abcdef") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "name"), ""), "Studio") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "dns"), ""), "studio.ts.net") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "os"), ""), "macOS") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "url"), ""), "https://studio.ts.net:7443") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "deviceType"), ""), "desktop") == 0);
    assert(tr_jv_bool(tr_jv_get(row, "available"), true) == false);
    assert(tr_jv_bool(tr_jv_get(row, "canWake"), false) == true);
    assert(tr_jv_bool(tr_jv_get(row, "viewing"), true) == false);

    assert(tr_jv_is_obj(legacy));
    assert(strcmp(tr_jv_str(tr_jv_get(legacy, "id"), ""), "peer-legacy") == 0);
    assert(tr_jv_get(legacy, "deviceId") == NULL);
    tr_json_free(arr);
}

static double precise_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000 + (double)ts.tv_nsec / 1000000;
}

static atomic_int probe_count;
static void *slow_tls_peer(void *arg) {
    int listener = *(int *)arg;
    for (;;) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) break;
        atomic_fetch_add(&probe_count, 1);
        usleep(300000);
        close(fd);
    }
    return NULL;
}
typedef struct { uint16_t port; const char *request; const char *last_seen; } peer_call_t;
static void *concurrent_peers(void *arg) {
    peer_call_t *call = arg;
    http_reply_t reply = send_http(call->port, call->request);
    assert(reply.status == 200);
    assert_peer_row_json(reply.body);
    tr_jv_t *json = tr_json_parse(reply.body, strlen(reply.body));
    const tr_jv_t *r0 = tr_jv_at(json, 0);
    const tr_jv_t *r1 = tr_jv_at(json, 1);
    const tr_jv_t *studio = strcmp(tr_jv_str(tr_jv_get(r0, "id"), ""), "peer-1") == 0 ? r0 : r1;
    assert(strcmp(tr_jv_str(tr_jv_get(studio, "lastSeen"), ""), call->last_seen) == 0);
    tr_json_free(json);
    return NULL;
}

int main(void) {
    alarm(20);
    char tmpl[] = "/tmp/tr-peers-auth-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);
    char settings_path[512];
    snprintf(settings_path, sizeof(settings_path), "%s/settings.json", dir);
    assert(setenv("TAILREMOTE_SETTINGS_PATH", settings_path, 1) == 0);

    tr_wol_cached_peer_t cached[2];
    memset(cached, 0, sizeof(cached));
    snprintf(cached[0].id, sizeof(cached[0].id), "peer-1");
    snprintf(cached[0].device_id, sizeof(cached[0].device_id), "0123456789abcdef0123456789abcdef");
    snprintf(cached[0].dns, sizeof(cached[0].dns), "studio.ts.net");
    snprintf(cached[0].name, sizeof(cached[0].name), "Studio");
    snprintf(cached[0].host_name, sizeof(cached[0].host_name), "Studio");
    snprintf(cached[0].device_type, sizeof(cached[0].device_type), "desktop");
    tr_lan_iface_t cached_lan[2];
    memset(cached_lan, 0, sizeof(cached_lan));
    cached[0].lans = &cached_lan[0];
    cached[0].lan_count = 1;
    snprintf(cached[0].lans[0].mac, sizeof(cached[0].lans[0].mac), "aa:bb:cc:dd:ee:ff");
    snprintf(cached[0].lans[0].broadcast, sizeof(cached[0].lans[0].broadcast), "192.168.1.255");
    snprintf(cached[0].lans[0].subnet, sizeof(cached[0].lans[0].subnet), "192.168.1.0/24");

    snprintf(cached[1].id, sizeof(cached[1].id), "peer-legacy");
    snprintf(cached[1].dns, sizeof(cached[1].dns), "legacy.ts.net");
    snprintf(cached[1].name, sizeof(cached[1].name), "Legacy");
    snprintf(cached[1].host_name, sizeof(cached[1].host_name), "Legacy");
    snprintf(cached[1].device_type, sizeof(cached[1].device_type), "desktop");
    cached[1].lans = &cached_lan[1];
    cached[1].lan_count = 1;
    snprintf(cached[1].lans[0].mac, sizeof(cached[1].lans[0].mac), "aa:bb:cc:dd:ee:11");
    snprintf(cached[1].lans[0].broadcast, sizeof(cached[1].lans[0].broadcast), "192.168.1.255");
    snprintf(cached[1].lans[0].subnet, sizeof(cached[1].lans[0].subnet), "192.168.1.0/24");
    assert(tr_wol_cache_merge_and_save(cached, 2));

    tr_host_t *host = (tr_host_t *)calloc(1, sizeof(*host));
    assert(host != NULL);
    pthread_mutex_init(&host->mu, NULL);
    pthread_mutex_init(&host->direct_ctrl_mu, NULL);
    pthread_mutex_init(&host->reaper_mu, NULL);
    pthread_cond_init(&host->reaper_cv, NULL);
    snprintf(host->hostname, sizeof(host->hostname), "Omarchy-Test");
    snprintf(host->local_key, sizeof(host->local_key),
             "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    snprintf(host->direct_token, sizeof(host->direct_token), "A3K9M7");
    host->ts.running = true;
    snprintf(host->ts.url, sizeof(host->ts.url), "https://linux.ts.net:7443");
    host->ts.peers = calloc(601, sizeof(*host->ts.peers));
    assert(host->ts.peers != NULL);
    host->ts.peer_count = 601;
    for (size_t i = 0; i < host->ts.peer_count; ++i) {
        host->ts.peers[i].online = true;
        host->ts.peers[i].mullvad_exit_node = true;
        snprintf(host->ts.peers[i].os, sizeof(host->ts.peers[i].os), "linux");
        snprintf(host->ts.peers[i].dns, sizeof(host->ts.peers[i].dns), "exit%zu.mullvad.ts.net", i);
    }
    host->ts.peers[253].mullvad_exit_node = false;
    snprintf(host->ts.peers[253].id, sizeof(host->ts.peers[253].id), "peer-legacy");
    snprintf(host->ts.peers[253].hostname, sizeof(host->ts.peers[253].hostname), "Legacy");
    snprintf(host->ts.peers[253].dns, sizeof(host->ts.peers[253].dns), "legacy.ts.net");
    snprintf(host->ts.peers[253].os, sizeof(host->ts.peers[253].os), "linux");
    host->ts.peers[253].online = false;

    host->ts.peers[254].mullvad_exit_node = false;
    host->ts.peers[255].mullvad_exit_node = false;
    host->ts.peers[580].mullvad_exit_node = false;
    snprintf(host->ts.peers[580].os, sizeof(host->ts.peers[580].os), "ios");
    snprintf(host->ts.peers[254].id, sizeof(host->ts.peers[254].id), "peer-1");
    snprintf(host->ts.peers[254].hostname, sizeof(host->ts.peers[254].hostname), "Studio");
    snprintf(host->ts.peers[254].dns, sizeof(host->ts.peers[254].dns), "studio.ts.net");
    snprintf(host->ts.peers[254].os, sizeof(host->ts.peers[254].os), "macOS");
    host->ts.peers[254].online = false;

    int slow = socket(AF_INET, SOCK_STREAM, 0);
    assert(slow >= 0);
    int reuse = 1;
    setsockopt(slow, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct sockaddr_in slow_addr = {.sin_family = AF_INET, .sin_port = htons(7443)};
    slow_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(bind(slow, (struct sockaddr *)&slow_addr, sizeof(slow_addr)) == 0);
    assert(listen(slow, 16) == 0);
    pthread_t slow_thread;
    assert(pthread_create(&slow_thread, NULL, slow_tls_peer, &slow) == 0);
    snprintf(host->ts.peers[255].id, sizeof(host->ts.peers[255].id), "slow-peer");
    snprintf(host->ts.peers[255].dns, sizeof(host->ts.peers[255].dns), "127.0.0.1");
    snprintf(host->ts.peers[255].os, sizeof(host->ts.peers[255].os), "linux");
    host->ts.peers[255].online = true;

    assert(tr_host_start_http(host) == 0);
    uint16_t main_port = tailhttp_port(host->http);
    assert(main_port > 0);

    host->direct_http = tr_host_start_direct_listener(host, 0);
    assert(host->direct_http != NULL);
    uint16_t direct_port = tailhttp_port(host->direct_http);
    assert(direct_port > 0);

    char req[1024];

    /* Server settings: local callers read and change them, bad values change nothing, Direct Network may not. */
    {
        const char *const bodies[] = { "{\"files\":false,\"maxFps\":60}", "{\"files\":true,\"maxFps\":61}" };
        for (int i = 0; i < 2; ++i) {
            snprintf(req, sizeof(req),
                     "POST /api/settings HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nOrigin: http://127.0.0.1:%u\r\n"
                     "%s: %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                     (unsigned)main_port, (unsigned)main_port, TR_LOCAL_KEY_HEADER, host->local_key,
                     strlen(bodies[i]), bodies[i]);
            assert(send_http(main_port, req).status == (i == 0 ? 200 : 400));
        }
        tr_server_settings_t saved;
        tr_settings_load_server(&saved);
        assert(saved.off == TR_OFF_FILES && saved.max_fps == 60 && saved.max_bitrate_mbps == 0);
        int fps = 120;
        uint32_t bps = 50000000u;
        tr_host_cap_stream(host, &fps, &bps);
        assert(fps == 60 && bps == 50000000u);
        snprintf(req, sizeof(req),
                 "GET /api/files/list?path= HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n%s: %s\r\nConnection: close\r\n\r\n",
                 (unsigned)main_port, TR_LOCAL_KEY_HEADER, host->local_key);
        assert(send_http(main_port, req).status == 403);
        snprintf(req, sizeof(req),
                 "GET /api/settings HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nCookie: tr_auth=%s\r\nConnection: close\r\n\r\n",
                 (unsigned)direct_port, host->direct_token);
        assert(send_http(direct_port, req).status == 403);
        /* Turning input off lets go of what connected viewers hold, and sound off switches the speakers, once. */
        static tr_session_t viewer;
        viewer.input = (tr_input_t *)&viewer;
        tr_session_t *slot = host->sessions[0];
        host->sessions[0] = &viewer;
        g_input_releases = 0;
        g_speaker_switches = 0;
        for (int i = 0; i < 2; i++) {
            const char *off = "{\"input\":false,\"sound\":false}";
            snprintf(req, sizeof(req),
                     "POST /api/settings HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nOrigin: http://127.0.0.1:%u\r\n"
                     TR_LOCAL_KEY_HEADER ": %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                     (unsigned)main_port, (unsigned)main_port, host->local_key, strlen(off), off);
            assert(send_http(main_port, req).status == 200);
        }
        assert(g_input_releases == 1);
        assert(g_speaker_switches == 1 && g_speakers_are_off);
        host->sessions[0] = slot;

        assert(tr_settings_origin_listed("https://a.example https://b.example:7443", "https://b.example:7443"));
        assert(!tr_settings_origin_listed("https://a.example", "https://a.exampl") &&
               !tr_settings_origin_listed("", "") && !tr_settings_origin_listed("https://a.example", NULL));
        {
            tr_server_settings_t s = {0};
            const char *bad[] = {"{\"agentsOrigins\":\"http://a\"}", "{\"agentsOrigins\":\"https://a/\"}",
                                 "{\"agentsOrigins\":\"*\"}", "{\"agentsOrigins\":\"https://a\\r\\nX: y\"}"};
            for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i) {
                tr_jv_t *v = tr_json_parse(bad[i], strlen(bad[i]));
                assert(v && !tr_settings_apply_server(v, &s));
                tr_json_free(v);
            }
        }
        /* AI agents: closed until turned on, never open to Direct Network, and only for our own clients. */
        {
            const struct { bool on, direct, header; const char *method, *path; int status; } cases[] = {
                {false, false, true, "GET", "/api/agents", 403},
                {true, false, true, "GET", "/api/agents", 200},
                {true, false, true, "GET", "/api/agents/sessions", 200},
                {true, false, false, "GET", "/api/agents/sessions", 403},
                {true, true, true, "GET", "/api/agents/sessions", 403},
                {true, false, true, "GET", "/api/agents/sessions/nope/messages", 400},
                {true, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/messages?before=x", 400},
                {true, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/messages?seen=x", 400},
                {true, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/messages", 404},
                {true, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/messages?agent=../x", 400},
                {true, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/tools", 400},
                {true, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/tools?at=0", 404},
                {true, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/agents", 200},
                {false, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/agents", 403},
                {true, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/file", 200},
                {false, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/file", 403},
                {true, false, false, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/file", 403},
                {true, true, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/file", 403},
                {true, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/command", 400},
                {true, false, false, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/command", 403},
                {false, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/command", 403},
                {true, true, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/command", 403},
                {true, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/rewind", 400},
                {true, false, false, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/rewind", 403},
                {false, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/rewind", 403},
                {true, true, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/rewind", 403},
                {true, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/profile", 400},
                {true, false, false, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/profile", 403},
                {false, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/profile", 403},
                {true, true, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/profile", 403},
                {true, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/plugin", 400},
                {true, false, false, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/plugin", 403},
                {false, false, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/plugin", 403},
                {true, true, true, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/plugin", 403},
                {true, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/choices", 404},
                {false, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/choices", 403},
                {true, true, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/choices", 403},
                {true, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/working", 404},
                {false, false, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/working", 403},
                {true, true, true, "GET", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/working", 403},
                {true, false, true, "POST", "/api/agents/sessions", 400},
                {true, false, true, "GET", "/api/agents/asks", 200},
                {true, false, true, "GET", "/api/agents/asks?wait=61", 400},
                {true, false, true, "POST", "/api/agents/asks/nope", 404},
                {true, true, true, "GET", "/api/agents/asks", 403},
                {false, false, true, "GET", "/api/agents/asks", 403},
                {true, false, false, "POST", "/api/agents/asks/nope", 403},
                {true, true, true, "POST", "/api/agents/sessions", 403},
                {false, false, true, "POST", "/api/agents/sessions", 403},
                {true, false, false, "POST", "/api/agents/sessions", 403},
                {false, false, false, "GET", "/agents", 200},
                {false, false, false, "GET", "/agents/", 200},
                {false, false, false, "GET", "/settings/", 200},
            };
            snprintf(host->web_dir, sizeof(host->web_dir), "%s", TR_TEST_WEB_DIR);
            unsigned off = atomic_exchange(&host->server_off, 0);
            for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
                atomic_store(&host->server_agents, cases[i].on);
                uint16_t port = cases[i].direct ? direct_port : main_port;
                snprintf(req, sizeof(req),
                         "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nOrigin: http://127.0.0.1:%u\r\n%s%s: %s\r\n"
                         "Content-Length: 0\r\nConnection: close\r\n\r\n",
                         cases[i].method, cases[i].path, (unsigned)port, (unsigned)port,
                         cases[i].header ? "X-TailRemote: 1\r\n" : "", TR_LOCAL_KEY_HEADER, host->local_key);
                if (cases[i].direct)
                    snprintf(req, sizeof(req),
                             "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nX-TailRemote: 1\r\nCookie: tr_auth=%s\r\n"
                             "Connection: close\r\n\r\n", cases[i].path, (unsigned)port, host->direct_token);
                assert(send_http(port, req).status == cases[i].status);
            }
            /* A page listed in the settings reaches the agent routes across origins, and nothing else. */
            atomic_store(&host->server_agents, true);
            atomic_store(&host->server_off, TR_OFF_FILES);
            char refused[256];
            assert(ai_request(host, main_port, false, "POST", "/api/agents/sessions/aaaaaaaa-0000-4000-8000-000000000001/file", true, "x",
                              refused, sizeof(refused)) == 403);
            atomic_store(&host->server_off, off);
            pthread_mutex_lock(&host->mu);
            snprintf(host->agents_origins, sizeof(host->agents_origins), "https://other.example");
            pthread_mutex_unlock(&host->mu);
            const struct { const char *method, *path, *origin; int status; } cross[] = {
                {"OPTIONS", "/api/agents/sessions", "https://other.example", 204},
                {"GET", "/api/agents", "https://other.example", 200},
                {"POST", "/api/agents/sessions", "https://other.example", 400},
                {"POST", "/api/agents/sessions", "https://evil.example", 403},
                {"POST", "/api/settings", "https://other.example", 403},
            };
            for (size_t i = 0; i < sizeof(cross) / sizeof(*cross); ++i) {
                snprintf(req, sizeof(req),
                         "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\nOrigin: %s\r\nX-TailRemote: 1\r\n%s: %s\r\n"
                         "Content-Length: 0\r\nConnection: close\r\n\r\n",
                         cross[i].method, cross[i].path, (unsigned)main_port, cross[i].origin, TR_LOCAL_KEY_HEADER,
                         host->local_key);
                assert(send_http(main_port, req).status == cross[i].status);
            }
            tr_server_settings_t agents = {.agents = true};
            assert(tr_settings_save_server(&agents));
            tr_settings_load_server(&saved);
            assert(saved.agents && saved.off == 0);
        }

        /* A damaged file turns everything off; a missing one is a fresh install. */
        char settings_path[4096];
        assert(tr_settings_path(settings_path, sizeof(settings_path)));
        FILE *damaged = fopen(settings_path, "w");
        assert(damaged && fputs("{\"server\":", damaged) >= 0 && fclose(damaged) == 0);
        tr_settings_load_server(&saved);
        assert(saved.off == (1u << TR_SERVER_SWITCH_COUNT) - 1u && !saved.agents);
        assert(unlink(settings_path) == 0);
        tr_settings_load_server(&saved);
        assert(saved.off == 0 && !saved.agents);
        tr_host_server_settings_set(host, &(tr_server_settings_t){0});
    }

    test_ai_and_devices_routes(host, main_port, direct_port);

    /* 1. Local panel request -> 200 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\n"
             "X-TailRemote-Local: %s\r\n"
             "Connection: close\r\n\r\n",
             (unsigned)main_port, host->local_key);
    snprintf(host->ts.peers[254].last_seen, sizeof(host->ts.peers[254].last_seen), "first");
    peer_call_t first = {main_port, req, "first"};
    peer_call_t call = {main_port, req, "second"};
    pthread_t callers[8];
    double cold_start = precise_ms();
    assert(pthread_create(&callers[0], NULL, concurrent_peers, &first) == 0);
    while (atomic_load(&probe_count) == 0) usleep(1000);
    pthread_mutex_lock(&host->mu);
    snprintf(host->ts.peers[254].last_seen, sizeof(host->ts.peers[254].last_seen), "second");
    pthread_mutex_unlock(&host->mu);
    for (size_t i = 1; i < 8; ++i)
        assert(pthread_create(&callers[i], NULL, concurrent_peers, &call) == 0);
    for (size_t i = 0; i < 8; ++i) pthread_join(callers[i], NULL);
    double cold_ms = precise_ms() - cold_start;
    assert(cold_ms >= 250);
    assert(atomic_load(&probe_count) == 1);
    double warm_start = precise_ms();
    http_reply_t r = send_http(main_port, req);
    assert(r.status == 200);
    assert(r.discovery_complete == 1);
    assert_peer_row_json(r.body);

    double warm_ms = precise_ms() - warm_start;
    assert(warm_ms < 10);
    assert(atomic_load(&probe_count) == 1);
    char manual[1024];
    snprintf(manual, sizeof(manual), "GET /api/peers?refresh=1 HTTP/1.1\r\n"
        "Host: 127.0.0.1:%u\r\nX-TailRemote-Local: %s\r\nConnection: close\r\n\r\n",
        (unsigned)main_port, host->local_key);
    warm_start = precise_ms();
    assert(send_http(main_port, manual).status == 200);
    assert(precise_ms() - warm_start < 10);
    for (size_t i = 0; i < 8; ++i) assert(send_http(main_port, manual).status == 200);
    usleep(400000);
    assert(atomic_load(&probe_count) == 2);
    usleep(5100000);
    warm_start = precise_ms();
    assert(send_http(main_port, req).status == 200);
    assert(precise_ms() - warm_start < 10);
    usleep(400000);
    assert(atomic_load(&probe_count) == 3);
    printf("peer cache: cold=%.3f ms warm=%.3f ms, 8 cold callers=1 sweep, manual/stale refresh=1 sweep each\n",
           cold_ms, warm_ms);

    /* 1b. /api/status and /api/device return matching persistent deviceId (and omit in --direct) */
    {
        char dev_req[512], st_req[512];
        snprintf(dev_req, sizeof(dev_req),
                 "GET /api/device HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n"
                 "X-TailRemote-Local: %s\r\nConnection: close\r\n\r\n",
                 (unsigned)main_port, host->local_key);
        snprintf(st_req, sizeof(st_req),
                 "GET /api/status HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n"
                 "X-TailRemote-Local: %s\r\nConnection: close\r\n\r\n",
                 (unsigned)main_port, host->local_key);
        http_reply_t dev_rep = send_http(main_port, dev_req);
        http_reply_t st_rep = send_http(main_port, st_req);
        assert(dev_rep.status == 200 && st_rep.status == 200);
        tr_jv_t *dev_jv = tr_json_parse(dev_rep.body, strlen(dev_rep.body));
        tr_jv_t *st_jv = tr_json_parse(st_rep.body, strlen(st_rep.body));
        const char *did_dev = tr_jv_str(tr_jv_get(dev_jv, "deviceId"), "");
        const char *did_st = tr_jv_str(tr_jv_get(st_jv, "deviceId"), "");
        assert(tr_settings_is_valid_device_id(did_dev));
        assert(strcmp(did_dev, did_st) == 0);
        tr_json_free(dev_jv);
        tr_json_free(st_jv);

        char ephem_settings[512];
        snprintf(ephem_settings, sizeof(ephem_settings), "%s/ephemeral-settings.json", dir);
        snprintf(dev_req, sizeof(dev_req),
                 "GET /api/device HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n"
                 "Cookie: tr_auth=%s\r\nConnection: close\r\n\r\n",
                 (unsigned)main_port, host->direct_token);
        snprintf(st_req, sizeof(st_req),
                 "GET /api/status HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n"
                 "Cookie: tr_auth=%s\r\nConnection: close\r\n\r\n",
                 (unsigned)main_port, host->direct_token);
        assert(setenv("TAILREMOTE_SETTINGS_PATH", ephem_settings, 1) == 0);
        host->cfg.direct_mode = true;
        dev_rep = send_http(main_port, dev_req);
        st_rep = send_http(main_port, st_req);
        host->cfg.direct_mode = false;
        assert(setenv("TAILREMOTE_SETTINGS_PATH", settings_path, 1) == 0);
        assert(dev_rep.status == 200 && st_rep.status == 200);
        dev_jv = tr_json_parse(dev_rep.body, strlen(dev_rep.body));
        st_jv = tr_json_parse(st_rep.body, strlen(st_rep.body));
        assert(tr_jv_get(dev_jv, "deviceId") == NULL);
        assert(tr_jv_get(st_jv, "deviceId") == NULL);
        assert(access(ephem_settings, F_OK) != 0);
        tr_json_free(dev_jv);
        tr_json_free(st_jv);
    }

    /* 2. Tailscale-authenticated remote request -> 200 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Connection: close\r\n\r\n");
    r = send_http(main_port, req);
    assert(r.status == 200);
    assert_peer_row_json(r.body);

    snprintf(req, sizeof(req), "POST /api/unlock HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\nOrigin: http://127.0.0.1:%u\r\n"
             "Content-Length: 2\r\nConnection: close\r\n\r\n{}",
             (unsigned)direct_port, (unsigned)direct_port);
    assert(send_http(direct_port, req).status == 401);
    snprintf(req, sizeof(req), "POST /api/unlock HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\nOrigin: https://other.example\r\n"
             "Cookie: tr_auth=%s\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}",
             (unsigned)direct_port, host->direct_token);
    assert(send_http(direct_port, req).status == 403);
    snprintf(req, sizeof(req), "POST /api/unlock HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\nOrigin: http://127.0.0.1:%u\r\n"
             "Cookie: tr_auth=%s\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}",
             (unsigned)direct_port, (unsigned)direct_port, host->direct_token);
    assert(send_http(direct_port, req).status == 200);

    /* 3. Direct Network authenticated remote request -> 403 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\n"
             "Cookie: tr_auth=%s\r\n"
             "Connection: close\r\n\r\n",
             (unsigned)direct_port, host->direct_token);
    r = send_http(direct_port, req);
    assert(r.status == 403);

    /* 4. Direct Network unauthenticated remote request -> 401 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\n"
             "Connection: close\r\n\r\n",
             (unsigned)direct_port);
    r = send_http(direct_port, req);
    assert(r.status == 401);

    /* 5. Unauthenticated / untrusted remote requests on main listener -> 403 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);

    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: other.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);

    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 192.168.1.50\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);

    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Tailscale-Funnel-Request: ?1\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);

    g_trusted_proxy = false;
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);
    g_trusted_proxy = true;

    /* 6. Local-only admin route remains 403 for Tailscale remote viewer */
    snprintf(req, sizeof(req),
             "POST /api/direct HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Origin: https://linux.ts.net:7443\r\n"
             "Content-Type: application/json\r\n"
             "Content-Length: 17\r\n"
             "Connection: close\r\n\r\n"
             "{\"enabled\":false}");
    assert(send_http(main_port, req).status == 403);

    tr_host_peers_stop(host);
    for (size_t i = 0; i < host->ts.peer_count; ++i) {
        if (i == 253 || i == 254) continue;
        tr_ts_peer_t *peer = &host->ts.peers[i];
        peer->mullvad_exit_node = false;
        snprintf(peer->os, sizeof(peer->os), "linux");
        snprintf(peer->dns, sizeof(peer->dns), "127.0.0.1");
    }
    double large_start = precise_ms();
    r = send_http(main_port, manual);
    double large_ms = precise_ms() - large_start;
    assert(r.status == 200);
    assert_peer_row_json(r.body);
    assert(r.discovery_complete == 0);
    assert(large_ms < 1000);
    peer_call_t pending = {main_port, manual, "second"};
    pthread_t pending_thread;
    assert(pthread_create(&pending_thread, NULL, concurrent_peers, &pending) == 0);
    usleep(20000);
    uint64_t stop_start = tr_host_now_ms();
    pthread_mutex_lock(&host->mu);
    host->stopping = true;
    pthread_mutex_unlock(&host->mu);
    tr_host_peers_cancel(host);
    tailhttp_stop(host->direct_http);
    tailhttp_destroy(host->direct_http);
    tailhttp_stop(host->http);
    tailhttp_destroy(host->http);
    tr_host_peers_stop(host);
    pthread_join(pending_thread, NULL);
    uint64_t stop_ms = tr_host_now_ms() - stop_start;
    assert(stop_ms < 250);
    printf("large sweep: first response=%.3f ms, in-flight request and probe shutdown=%llu ms\n",
           large_ms, (unsigned long long)stop_ms);
    pthread_cond_destroy(&host->reaper_cv);
    pthread_mutex_destroy(&host->reaper_mu);
    pthread_mutex_destroy(&host->direct_ctrl_mu);
    pthread_mutex_destroy(&host->mu);
    tr_ts_status_free(&host->ts);
    free(host);
    shutdown(slow, SHUT_RDWR);
    close(slow);
    pthread_join(slow_thread, NULL);

    char wol_path[512];
    snprintf(wol_path, sizeof(wol_path), "%s/wol-cache.json", dir);
    (void)unlink(wol_path);
    (void)unlink(settings_path);
    (void)rmdir(dir);
    unsetenv("TAILREMOTE_SETTINGS_PATH");

    printf("test_peers_auth: PASS\n");
    return 0;
}

void tr_host_handle_file_list(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) { (void)host; (void)conn; (void)req; }
void tr_host_handle_camera(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) { (void)host; (void)conn; (void)req; }
void tr_host_handle_file_get(tailhttp_conn_t *conn, const tailhttp_req_t *req) { (void)conn; (void)req; }
void tr_host_handle_clipboard_image(tailhttp_conn_t *conn, const tailhttp_req_t *req) { (void)conn; (void)req; }
