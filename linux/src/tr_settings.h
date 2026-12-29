#pragma once

#include "tr_json.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TR_DIRECT_DEFAULT_PORT 7444
#define TR_LOCAL_KEY_HEADER "X-TailRemote-Local"
#define TR_LOCAL_KEY_BYTES 32
#define TR_LOCAL_KEY_HEX_LEN (TR_LOCAL_KEY_BYTES * 2)

typedef struct {
    bool enabled;
    bool has_enabled;
    uint16_t port;
    char token[65];
} tr_direct_settings_t;

bool tr_settings_config_dir(char *out, size_t cap);
bool tr_settings_path(char *out, size_t cap);
bool tr_settings_local_key_path(char *out, size_t cap);
bool tr_settings_is_valid_local_key(const char *key);
bool tr_settings_write_local_key(const char *key);
bool tr_settings_read_local_key(char *out, size_t cap);
void tr_settings_remove_local_key(const char *expected_key);
int tr_settings_lock_acquire(const char *path);
void tr_settings_lock_release(int lock_fd);
bool tr_settings_write_atomic_0600(const char *path, const char *data, size_t len);

bool tr_settings_is_valid_direct_port(int port, uint16_t host_port);
bool tr_settings_parse_direct_port_jv(const tr_jv_t *v, uint16_t host_port, uint16_t *port_out);

void tr_settings_load_direct(tr_direct_settings_t *out);
bool tr_settings_resolve_direct_enabled(const tr_direct_settings_t *cfg, bool tailscale_installed);
bool tr_settings_save_direct(const tr_direct_settings_t *cfg);

bool tr_settings_load_share_tab_is_direct(void);
bool tr_settings_save_share_tab_is_direct(bool is_direct);

/* What the host allows its viewers. All zero is the default: nothing is off and nothing is limited. */
enum {
    TR_OFF_SOUND = 1u << 0,
    TR_OFF_INPUT = 1u << 1,
    TR_OFF_MICROPHONE = 1u << 2,
    TR_OFF_CAMERA = 1u << 3,
    TR_OFF_CLIPBOARD = 1u << 4,
    TR_OFF_FILES = 1u << 5,
};
#define TR_SERVER_SWITCH_COUNT 6
extern const char *const tr_server_switch_names[TR_SERVER_SWITCH_COUNT]; /* index = bit number */

typedef struct {
    int max_fps;          /* 30, 60, 90, 120; 0 = no limit */
    int max_bitrate_mbps; /* 1..50; 0 = no limit */
    unsigned off;         /* TR_OFF_* */
    bool agents;          /* viewers may read AI agent conversations */
    int max_viewers;      /* 1..8; 0 = 4 */
    int kick_after_s;     /* 10, 20, 30 without hearing from a device; 0 = 30 */
    char agents_origins[1024]; /* other hosts' pages that may use the agent routes, space separated */
} tr_server_settings_t;

/* Applies the known keys of `obj` to `out`. False, with `out` unchanged, when a value is not valid. */
/* True when `origin` is one of the space separated `list`. */
bool tr_settings_origin_listed(const char *list, const char *origin);
bool tr_settings_apply_server(const tr_jv_t *obj, tr_server_settings_t *out);
void tr_settings_write_server(tr_jb_t *jb, const tr_server_settings_t *s);
void tr_settings_load_server(tr_server_settings_t *out);
bool tr_settings_save_server(const tr_server_settings_t *s);

/* "aiControl" in the settings file; `out` is empty when it is missing. */
void tr_settings_load_ai_mode(char *out, size_t cap);
bool tr_settings_save_ai_mode(const char *mode);

bool tr_settings_is_valid_device_id(const char *s);
bool tr_settings_load_or_create_device_id(char *out, size_t cap);

#ifdef __cplusplus
}
#endif
