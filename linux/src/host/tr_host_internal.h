#pragma once

#include <stdio.h>

#include "tr_camera_join.h"
#include "tr_host.h"
#include "tr_capture_fit.h"
#include "tr_vdisp_state.h"
#include "tr_update.h"
#include "tr_audio.h"
#include "tr_capture.h"
#include "capture/tr_portal_session.h"
#include "tr_encoder.h"
#include "tailhttp/tailhttp.h"
#include "tr_input.h"
#include "input/tr_stylus_uinput.h"
#include "input/tr_gamepad_uinput.h"
#include "tr_host_ai.h"
#include "tr_json.h"
#include "tr_settings.h"
#include "tr_omarchy.h"
#include "tr_tailscale.h"
#include "mdns/tr_mdns.h"
#include "transfer/tr_transfer.h"
#include "tailrtc.h"

#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>

#define TR_MAX_SESSIONS              8
#define TR_MAX_DISPLAYS              16
#define TR_MAX_AUTH_TRACK            64

typedef struct {
    bool active;
    uint64_t id;
    char owner[64];
    char client_id[65];
    bool invalidated;
} pending_offer_t;

typedef struct {
    char ip[64];
    int fails;
    uint64_t window_start_ms;
} auth_fail_entry_t;

typedef struct tr_session {
    struct tr_focus_worker *focus;
    bool in_use;
    char id[40];
    char owner[64];
    char client_id[65];
    char display_id[64];
    char host_ips[8][64];
    size_t host_ip_count;
    bool direct;
    char peer[64]; /* address the offer came from */
    int fps;
    uint32_t max_bitrate_bps;
    uint32_t min_bitrate_bps; /* floor the client asked for, so motion stays sharp */
    bool show_cursor;
    bool clipboard_ready;
    uint64_t clipboard_revision;
    bool cursor_shape_sent;
    uint8_t cursor_shape;
    bool audio_enabled;
    bool redirect_audio;
    tr_codec_t codec;
    bool hdr_requested;
    bool hdr;
    tr_capture_limits_t capture_limits;
    uint32_t max_capture_width;
    uint32_t max_capture_height;
    int enc_fps;

    struct tr_host *host;
    tailrtc_t *rtc;
    tr_capture_t *cap;
    tr_encoder_t *enc;
    tr_audio_t *audio;
    bool redirected_speakers;
    FILE *mic;
    struct AVCodecContext *mic_decoder; /* the client sends Opus */
    struct AVFrame *mic_frame;
    tr_camera_join_t camera;
    bool camera_open;
    int camera_fd;
    uint16_t camera_width, camera_height;
    struct AVCodecContext *camera_decoder;
    struct AVFrame *camera_picture;
    uint8_t *camera_raw;
    tr_input_t *input;

    pthread_mutex_t media_mu;
    pthread_cond_t capture_idle;
    unsigned captures_draining;
    pthread_t startup_thread;
    bool startup_started;
    bool startup_done;
    atomic_bool startup_failed;
    atomic_bool force_idr;
    atomic_bool connected;
    atomic_bool pacer_active;
    atomic_bool tearing_down;
    atomic_bool capture_dmabuf;
    bool input_off; /* held keys were released when the input switch went off */
    bool ai;        /* an AI session: video only, input only while it has an open step */
    char device[64];        /* tr_host_device_address() of the owner */
    atomic_uint device_off; /* TR_OFF_* for this session's device */
    tr_gamepads_t pads;
    atomic_bool report_cursor; /* the client draws the pointer and wants its position */
    atomic_bool codec_mismatch;
    atomic_uint_least32_t pending_bitrate_bps;
    atomic_bool pending_bitrate_dirty;
    atomic_uint_fast64_t frames_encoded;
    atomic_uint_fast64_t disconnected_ms;
    uint64_t created_ms;
    double total_encode_sec;
    uint32_t frame_width;
    uint32_t frame_height;
    uint32_t target_bitrate_bps;
    char backend[64];
    char last_error[128];
    bool codec_renegotiate_sent;
    uint32_t last_pointer_seq;
    tr_stylus_uinput_t stylus;
} tr_session_t;

struct tr_host_lock;
void tr_host_lock_start(tr_host_t *host);
void tr_host_lock_stop(tr_host_t *host);
void tr_host_handle_unlock(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);

struct tr_host {
    struct tr_host_lock *lock_watch;
    bool session_locked;
    bool can_unlock;
    unsigned unlock_failures;
    uint64_t unlock_window_ms;
    bool unlock_busy;
    tr_host_config_t cfg;
    char web_dir[PATH_MAX];
    char hostname[128];
    const char *device_type;
    char direct_token[65];
    char local_key[65];
    bool local_key_written;
    char url[320];
    tr_vdisp_state_t vdisp;
    bool serve_started;
    bool serve_owned;

    tailhttp_server_t *http;
    tailhttp_server_t *direct_http;
    tr_mdns_t *direct_mdns;
    uint16_t direct_port;
    bool direct_want_enabled;
    char direct_error[192];
    tr_transfer_t *transfer;
    tr_input_t *input;
    tr_ts_status_t ts;
    void *peer_cache;
    tr_omarchy_theme_t omarchy;
    tr_sleep_inhibit_t sleep_inhibit;
    tr_update_info_t update;
    uint64_t update_checked_ms;
    bool update_refresh_requested;
    bool update_install_requested;
    char update_error[128];
    bool update_launching;
    uint64_t update_launch_ms;
    char notified_update_version[64];

    pthread_mutex_t mu;
    pthread_mutex_t direct_ctrl_mu;
    pthread_mutex_t vdisp_mu;
    pthread_mutex_t sleep_inhibit_mu;
    bool stopping;
    uint64_t direct_auth_gen;
    int pending_offers;
    uint64_t next_pending_offer_id;
    pending_offer_t pending_offers_list[TR_MAX_SESSIONS];
    tr_session_t *sessions[TR_MAX_SESSIONS];
    auth_fail_entry_t auth_fails[TR_MAX_AUTH_TRACK];
    char last_session_error[256];

    pthread_t reaper_thread;
    bool reaper_started;
    pthread_mutex_t reaper_mu;
    pthread_cond_t reaper_cv;
    bool reaper_stop;
    atomic_bool update_stop;
    /* Server settings; atomics, because every input event reads them. */
    atomic_uint server_off;
    atomic_bool server_agents;
    char agents_origins[1024]; /* guarded by mu */
    atomic_int server_max_viewers, server_kick_after_s; /* 0 = 4 devices, 30 s */
    atomic_int server_max_fps;
    atomic_int server_max_mbps;
};

static inline bool tr_host_off(tr_host_t *host, unsigned bit) {
    return host && (atomic_load(&host->server_off) & bit) != 0;
}

/* One key per device: a tailnet peer's first address, whichever one it calls from. All Direct Network
 * viewers are one device. Takes host->mu. */
void tr_host_device_address(tr_host_t *host, bool direct, const char *caller, char *out, size_t cap);

/* The host's own switches and those of the session's device. */
static inline bool tr_session_off(tr_session_t *s, unsigned bit) {
    return tr_host_off(s->host, bit) || (atomic_load(&s->device_off) & bit) != 0;
}

/* An AI never uses the shared input context: releasing its keys there would release a person's. */
static inline tr_input_t *tr_session_input(tr_session_t *s) {
    return s->input ? s->input : (s->ai || !s->host ? NULL : s->host->input);
}

static inline void tr_host_cap_stream(tr_host_t *host, int *fps, uint32_t *bps) {
    int max_fps = atomic_load(&host->server_max_fps);
    uint32_t max_bps = (uint32_t)atomic_load(&host->server_max_mbps) * 1000000u;
    if (fps && max_fps && *fps > max_fps) *fps = max_fps;
    if (bps && max_bps && *bps > max_bps) *bps = max_bps;
}

/* tr_host_settings.c */
void tr_host_server_settings_set(tr_host_t *host, const tr_server_settings_t *s);
void tr_host_handle_settings(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);
void tr_host_kick_session(tr_host_t *host, const char *id, const char *why);

/* tr_host_ai_http.c */
void tr_host_handle_ai(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req, bool is_direct_req);

/* tr_host_devices_http.c */
void tr_host_handle_devices(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req, bool is_direct_req);

/* tr_host_agents.c */
void tr_host_handle_monitor(tailhttp_conn_t *conn, const tailhttp_req_t *req);
void tr_host_handle_agents(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req, const char *cors);
/* The body of this route is a file, so it is read as it arrives. */
bool tr_host_is_agent_file(const char *path);

/* tr_host.c */
uint64_t tr_host_now_ms(void);
bool tr_host_generate_random_hex(char *out, size_t nbytes);
int tr_host_generate_direct_token(char *out, size_t cap);
bool tr_host_is_short_direct_token(const char *token);
bool tr_host_direct_token_matches(const char *candidate, const char *expected);
void tr_host_format_direct_share_url(const char *ip, uint16_t port, const char *token,
                                     char *out, size_t cap);
bool tr_host_refresh_tailscale_state(tr_host_t *host, bool force_query);
void tr_host_refresh_idle_inhibit_locked(tr_host_t *host);
void tr_host_sync_sleep_inhibit(tr_host_t *host);
bool tr_host_detach_session_locked(tr_host_t *host, tr_session_t *s);
void tr_host_wake_reaper(tr_host_t *host);
bool tr_host_update_idle_state_locked(tr_host_t *host);
void tr_host_reap_stale_sessions(tr_host_t *host);

/* tr_host_http.c */
void tr_host_get_caller_ip(const tr_host_t *host, const tailhttp_req_t *req, bool is_direct_req,
                           char *out, size_t cap);
bool tr_host_is_local_request(const tr_host_t *host, const tailhttp_req_t *req, bool is_direct_req);
tailhttp_server_t *tr_host_start_direct_listener(tr_host_t *host, uint16_t port);
void tr_host_sync_direct_mdns(tr_host_t *host);
int tr_host_start_http(tr_host_t *host);

/* tr_host_status.c */
void tr_host_write_display_json(tr_jb_t *jb, const tr_display_t *d, bool hdr, tr_capture_backend_t backend);
void tr_host_handle_status(tr_host_t *host, tailhttp_conn_t *conn,
                           const tailhttp_req_t *req, bool is_direct_req);
void tr_host_handle_update_install(tr_host_t *host, tailhttp_conn_t *conn);
void tr_host_handle_index_html(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req,
                               bool is_direct_req, bool inline_status, const char *extra_headers);
void tr_host_handle_device(tr_host_t *host, tailhttp_conn_t *conn,
                           const tailhttp_req_t *req, bool is_direct_req);
void tr_host_handle_wake(tr_host_t *host, tailhttp_conn_t *conn,
                         const tailhttp_req_t *req, bool is_direct_req, bool local);

/* tr_host_peers.c */
void tr_host_peers_cancel(tr_host_t *host);
void tr_host_peers_stop(tr_host_t *host);
void tr_host_handle_peers(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);

/* tr_host_media.c */
void tr_host_media_on_datachannel_open(tr_session_t *s, const char *label);
void tr_host_media_on_datachannel_message(tr_session_t *s, const uint8_t *data, size_t len);
tailrtc_t *tr_host_create_rtc(tr_session_t *s);
tr_capture_t *tr_host_create_capture(tr_session_t *s);
void tr_host_start_audio(tr_session_t *s);
void tr_host_speakers_redirect(tr_session_t *s);
void tr_host_speakers_off(bool off);
void tr_host_mic_write(tr_session_t *s, const uint8_t *pcm, size_t len);
void tr_host_camera_write(tr_session_t *s, const uint8_t *msg, size_t len);
void tr_host_devices_release(tr_session_t *s);
void tr_host_handle_camera(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);
void tr_host_handle_file_list(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);
void tr_host_handle_file_get(tailhttp_conn_t *conn, const tailhttp_req_t *req);
void tr_host_clipboard_files(tr_jb_t *jb);
void tr_host_handle_clipboard_image(tailhttp_conn_t *conn, const tailhttp_req_t *req);
void *tr_host_start_media(void *userdata);
void tr_host_teardown_session_resources(tr_session_t *s);

/* tr_host_offer.c */
void tr_host_handle_offer(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req,
                          bool is_direct_req, uint64_t offer_direct_gen);

/* tr_host_sessions.c */
bool tr_host_parse_valid_fps(const tr_jv_t *v, int *out);
bool tr_host_parse_bitrate_limit(const tr_jv_t *obj, uint32_t *out);
void tr_host_handle_control_state(tr_host_t *host, tailhttp_conn_t *conn,
                                  const tailhttp_req_t *req, bool is_direct_req);
void tr_host_handle_session_routes(tr_host_t *host, tailhttp_conn_t *conn,
                                   const tailhttp_req_t *req, bool is_direct_req);
void tr_host_handle_displays(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);

/* tr_host_transfer.c */
void tr_host_handle_drop_target(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);
/* off: the TR_OFF_* switches of the host and of the caller's device. */
void tr_host_handle_clipboard(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req, unsigned off);
void tr_host_handle_upload(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);
/* Saves the request's body in Downloads. `path` gets where. */
bool tr_host_save_download(tr_host_t *host, tailhttp_conn_t *conn, const char *filename, char *path, size_t cap);

void tr_host_media_cursor_shape(tr_session_t *s, uint8_t shape);

void tr_host_focus_start(tr_session_t *s);
void tr_host_focus_request(tr_session_t *s);
void tr_host_focus_stop(tr_session_t *s);
void tr_host_focus_destroy(tr_session_t *s);
