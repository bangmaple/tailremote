#include "tr_host_permissions.h"
#include "tr_settings.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TR_OFF_ALL ((1u << TR_SERVER_SWITCH_COUNT) - 1u)

typedef struct {
    char address[64];
    char name[128];
    uint64_t seen;
    unsigned off;
} device_t;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static device_t devices[TR_DEVICES_MAX]; /* newest first */
static int count;
static unsigned unknown_off; /* everything, after a damaged file */

static bool devices_path(char *out, size_t cap) {
    char settings[PATH_MAX];
    if (!tr_settings_path(settings, sizeof(settings))) return false;
    char *slash = strrchr(settings, '/');
    int n = slash ? snprintf(out, cap, "%.*s/devices.json", (int)(slash - settings), settings)
                  : snprintf(out, cap, "devices.json");
    return n > 0 && (size_t)n < cap;
}

static bool parse_off(const tr_jv_t *list, unsigned *out) {
    if (!tr_jv_is_arr(list)) return false;
    unsigned off = 0;
    for (size_t i = 0; i < tr_jv_len(list); ++i) {
        const char *name = tr_jv_str(tr_jv_at(list, i), "");
        int bit = 0;
        while (bit < TR_SERVER_SWITCH_COUNT && strcmp(name, tr_server_switch_names[bit])) ++bit;
        if (bit == TR_SERVER_SWITCH_COUNT) return false;
        off |= 1u << bit;
    }
    *out = off;
    return true;
}

static void write_locked(tr_jb_t *jb) {
    tr_jb_kv_arr_begin(jb, "devices");
    for (int i = 0; i < count; ++i) {
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "address", devices[i].address);
        tr_jb_kv_str(jb, "name", devices[i].name);
        tr_jb_kv_uint(jb, "seen", devices[i].seen);
        tr_jb_kv_arr_begin(jb, "off");
        for (int bit = 0; bit < TR_SERVER_SWITCH_COUNT; ++bit) {
            if (devices[i].off & (1u << bit)) tr_jb_str(jb, tr_server_switch_names[bit]);
        }
        tr_jb_arr_end(jb);
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
}

static bool save_locked(void) {
    char path[PATH_MAX];
    if (!devices_path(path, sizeof(path))) return false;
    tr_jb_t jb;
    tr_jb_init(&jb, 1024);
    tr_jb_obj_begin(&jb);
    write_locked(&jb);
    tr_jb_obj_end(&jb);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    bool ok = json && tr_settings_write_atomic_0600(path, json, len);
    free(json);
    return ok;
}

/* False when the file exists and cannot be used in full. */
static bool read_locked(void) {
    char path[PATH_MAX];
    if (!devices_path(path, sizeof(path))) return true;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return errno == ENOENT;
    static char buf[65536];
    size_t len = 0;
    ssize_t n;
    while (len < sizeof(buf) && (n = read(fd, buf + len, sizeof(buf) - len)) > 0) len += (size_t)n;
    close(fd);
    tr_jv_t *root = len < sizeof(buf) ? tr_json_parse(buf, len) : NULL;
    const tr_jv_t *list = tr_jv_get(root, "devices");
    bool ok = tr_jv_is_arr(list);
    for (size_t i = 0; ok && i < tr_jv_len(list) && count < TR_DEVICES_MAX; ++i) {
        const tr_jv_t *row = tr_jv_at(list, i);
        device_t *d = &devices[count];
        const char *address = tr_jv_str(tr_jv_get(row, "address"), "");
        ok = address[0] && parse_off(tr_jv_get(row, "off"), &d->off);
        if (!ok) break;
        snprintf(d->address, sizeof(d->address), "%s", address);
        snprintf(d->name, sizeof(d->name), "%s", tr_jv_str(tr_jv_get(row, "name"), ""));
        d->seen = (uint64_t)tr_jv_i64(tr_jv_get(row, "seen"), 0);
        ++count;
    }
    tr_json_free(root);
    return ok;
}

void tr_devices_load(void) {
    pthread_mutex_lock(&mu);
    count = 0;
    unknown_off = 0;
    if (!read_locked()) {
        /* A damaged file must not give a restricted device everything back. */
        unknown_off = TR_OFF_ALL;
        for (int i = 0; i < count; ++i) devices[i].off = TR_OFF_ALL;
        fprintf(stderr, "settings: devices.json is not valid; devices may only watch until their permissions are saved again\n");
    }
    pthread_mutex_unlock(&mu);
}

static int find_locked(const char *address) {
    for (int i = 0; i < count; ++i) {
        if (!strcmp(devices[i].address, address)) return i;
    }
    return -1;
}

void tr_devices_seen(const char *address, const char *name) {
    pthread_mutex_lock(&mu);
    device_t d = { .off = unknown_off };
    int at = find_locked(address);
    if (at >= 0) {
        d = devices[at];
    } else if (count < TR_DEVICES_MAX) {
        at = count++;
    } else {
        /* The oldest one without restrictions goes, so a new device cannot lift another's. */
        for (at = count - 1; at > 0 && devices[at].off; --at) {}
        if (devices[at].off) at = count - 1;
    }
    snprintf(d.address, sizeof(d.address), "%s", address);
    snprintf(d.name, sizeof(d.name), "%s", name);
    d.seen = (uint64_t)time(NULL);
    memmove(devices + 1, devices, (size_t)at * sizeof(devices[0]));
    devices[0] = d;
    (void)save_locked();
    pthread_mutex_unlock(&mu);
}

unsigned tr_devices_off(const char *address) {
    pthread_mutex_lock(&mu);
    int at = find_locked(address);
    unsigned off = at >= 0 ? devices[at].off : unknown_off;
    pthread_mutex_unlock(&mu);
    return off;
}

bool tr_devices_set(const char *address, unsigned off) {
    pthread_mutex_lock(&mu);
    int at = find_locked(address);
    bool ok = false;
    if (at >= 0) {
        unsigned was = devices[at].off;
        devices[at].off = off;
        ok = save_locked();
        if (!ok) devices[at].off = was | off;
    }
    pthread_mutex_unlock(&mu);
    return ok;
}

void tr_devices_write(tr_jb_t *jb) {
    pthread_mutex_lock(&mu);
    write_locked(jb);
    pthread_mutex_unlock(&mu);
}
