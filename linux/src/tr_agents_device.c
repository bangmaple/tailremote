/* A running Android emulator that an agent works with, seen and touched through the adb server.
 * Phones that are plugged in are left out: only what "adb devices" calls emulator-PORT counts. */
#include "tr_agents.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAX_KEPT (6u << 20)
#define UNSEEN_MS 5000
#define SIZE_CHECK_MS 1000
/* The pieces of one picture nearly always follow each other faster than this (measured: up to 11 ms). */
#define PIECE_MS 12

/* How often a recording may fail before the emulator counts as gone. */
#define TRIES 3

/* One emulator as it is shown now. */
typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t grew;
    bool runs;
    char id[24];
    int width, height;   /* of its screen as it is held now */
    uint8_t *data;       /* the video from position base on */
    size_t len;
    uint64_t base, key;  /* key: position of the newest picture that needs no other */
    uint64_t whole;      /* the pictures up to here are complete */
    uint64_t cut;        /* whole was once here, in the middle of a picture that came slowly */
    uint8_t head[256];   /* what a decoder needs before the first picture */
    size_t head_len;
    int64_t seen;
    /* Taken before mu. An emulator that does not listen must not hold up the picture. */
    pthread_mutex_t typing;
    int keys;            /* a shell in the emulator that takes the input, or -1 */
} view_t;

static view_t views[64] = {[0 ... 63] = {.mu = PTHREAD_MUTEX_INITIALIZER, .grew = PTHREAD_COND_INITIALIZER, .typing = PTHREAD_MUTEX_INITIALIZER, .keys = -1}};

/* Emulators have even ports from 5554 on. */
static view_t *view_of(const char *id) { return &views[atoi(id + 9) / 2 % 64]; }

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool valid_device(const char *id) {
    size_t digits = strncmp(id, "emulator-", 9) ? 0 : strlen(id + 9);
    return digits && digits <= 5 && strspn(id + 9, "0123456789") == digits;
}

static bool send_all(int fd, const char *data, size_t len) {
    while (len) {
        ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data += n;
        len -= (size_t)n;
    }
    return true;
}

static bool ask(int fd, const char *request) {
    char size[5], reply[4];
    snprintf(size, sizeof(size), "%04x", (unsigned)strlen(request) & 0xffff);
    return send_all(fd, size, 4) && send_all(fd, request, strlen(request)) && recv(fd, reply, 4, MSG_WAITALL) == 4 && !memcmp(reply, "OKAY", 4);
}

/* A connection to the adb server after this request, for one emulator or for the server itself. Or -1. */
static int adb(const char *id, const char *request) {
    const char *port = getenv("ANDROID_ADB_SERVER_PORT");
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons((uint16_t)(port ? atoi(port) : 5037)), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    struct timeval limit = {.tv_sec = 3};
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), on = 1;
    char transport[64];
    snprintf(transport, sizeof(transport), "host:transport:%s", id ? id : "");
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    if (!connect(fd, (struct sockaddr *)&to, sizeof(to)) && (!id || ask(fd, transport)) && ask(fd, request)) return fd;
    close(fd);
    return -1;
}

/* What a command in the emulator prints, or "". */
static void adb_text(const char *id, const char *command, char *out, size_t cap) {
    int fd = adb(id, command);
    size_t used = 0;
    for (ssize_t n; fd >= 0 && used + 1 < cap && (n = recv(fd, out + used, cap - 1 - used, 0)) > 0;) used += (size_t)n;
    out[used] = '\0';
    if (fd >= 0) close(fd);
}

void tr_agents_write_devices(tr_jb_t *jb) {
    char list[4096] = "", *save = NULL;
    int fd = adb(NULL, "host:devices");
    if (fd >= 0) {
        char size[5] = "";
        size_t len = recv(fd, size, 4, MSG_WAITALL) == 4 ? strtoul(size, NULL, 16) : 0;
        if (len >= sizeof(list)) len = sizeof(list) - 1;
        ssize_t n = len ? recv(fd, list, len, MSG_WAITALL) : 0;
        list[n > 0 ? n : 0] = '\0';
        close(fd);
    }
    tr_jb_obj_begin(jb);
    tr_jb_kv_arr_begin(jb, "devices");
    for (char *line = strtok_r(list, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *state = strchr(line, '\t'), name[128];
        if (!state || strcmp(state, "\tdevice")) continue;
        *state = '\0';
        if (!valid_device(line)) continue;
        adb_text(line, "exec:getprop ro.boot.qemu.avd_name", name, sizeof(name));
        name[strcspn(name, "\r\n")] = '\0';
        for (char *c = name; *c; ++c) if (*c == '_') *c = ' ';
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "id", line);
        tr_jb_kv_str(jb, "name", name[0] ? name : line);
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
    tr_jb_obj_end(jb);
}

/* The screen as it is held now, turned or not. */
static bool read_size(const char *id, int *width, int *height) {
    char text[256];
    adb_text(id, "exec:dumpsys window displays | grep -m1 -o 'cur=[0-9]*x[0-9]*'", text, sizeof(text));
    return sscanf(text, "cur=%dx%d", width, height) == 2 && *width > 0 && *height > 0 && *width <= 8192 && *height <= 8192;
}

/* Adds a piece of video. False when the capture has to begin again. */
static bool keep(view_t *g, const uint8_t *data, size_t len, int *kind) {
    if (g->len + len > MAX_KEPT) {
        size_t old = (size_t)(g->key - g->base);
        if (!old || g->len - old + len > MAX_KEPT) return false;
        memmove(g->data, g->data + old, g->len - old);
        g->len -= old;
        g->base = g->key;
    }
    size_t from = g->len > 3 ? g->len - 3 : 0;
    memcpy(g->data + g->len, data, len);
    g->len += len;
    for (size_t i = from; i + 3 < g->len; ++i) {
        if (g->data[i] || g->data[i + 1] || g->data[i + 2] != 1) continue;
        int type = g->data[i + 3] & 31;
        size_t start = i && !g->data[i - 1] ? i - 1 : i;
        /* A picture can be cut in several parts of the same kind. */
        if (type == 5 && *kind != 5) {
            g->key = g->base + start;
            if (!g->head_len && start <= sizeof(g->head)) memcpy(g->head, g->data, g->head_len = start);
        }
        *kind = type;
        i += 3;
    }
    return true;
}

/* One run of the emulator's own screen recorder, which ends by itself after three minutes. */
static bool record(view_t *g, const char *id) {
    int width, height, kind = 0;
    if (!read_size(id, &width, &height)) return false;
    double scale = 1600.0 / (width > height ? width : height);
    if (scale > 1) scale = 1;
    char command[160];
    snprintf(command, sizeof(command), "exec:screenrecord --output-format=h264 --bit-rate 4000000 --size %dx%d -",
             ((int)(width * scale) + 4) / 8 * 8, ((int)(height * scale) + 4) / 8 * 8);
    int fd = adb(id, command);
    if (fd < 0) return false;
    pthread_mutex_lock(&g->mu);
    g->width = width;
    g->height = height;
    g->base += g->len + 1; /* No position of the run before is one of this run. */
    g->key = g->whole = g->base;
    g->len = g->head_len = 0;
    pthread_mutex_unlock(&g->mu);
    uint8_t piece[1 << 16];
    bool fine = false, on = true, waits = false;
    for (int64_t checked = now_ms(); on;) {
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int ready = poll(&p, 1, waits ? PIECE_MS : 250);
        ssize_t n = ready > 0 ? recv(fd, piece, sizeof(piece), 0) : 0;
        if (ready > 0 && n <= 0) break;
        pthread_mutex_lock(&g->mu);
        /* Inside a picture there are never two zeros followed by a zero or a one. */
        bool starts = n > 2 && !piece[0] && !piece[1] && piece[2] < 2;
        if (n > 0 && !waits && !starts) g->cut = g->whole;
        if (waits && starts) {
            g->whole = g->base + g->len;
            pthread_cond_broadcast(&g->grew);
        }
        if (n > 0) on = keep(g, piece, (size_t)n, &kind);
        /* A reader takes its piece as whole pictures, so it is told when the next one starts or nothing more follows. */
        if (!n && waits) {
            g->whole = g->base + g->len;
            pthread_cond_broadcast(&g->grew);
            fine = g->head_len;
        }
        waits = n > 0;
        on = on && now_ms() - g->seen < UNSEEN_MS;
        pthread_mutex_unlock(&g->mu);
        if (!waits && now_ms() - checked >= SIZE_CHECK_MS) {
            int w, h;
            checked = now_ms();
            if (read_size(id, &w, &h) && (w != width || h != height)) break;
        }
    }
    close(fd);
    return fine;
}

static void *watch(void *arg) {
    view_t *g = arg;
    char id[sizeof(g->id)];
    pthread_mutex_lock(&g->mu);
    snprintf(id, sizeof(id), "%s", g->id);
    pthread_mutex_unlock(&g->mu);
    int failed = 0;
    for (bool ends = false; !ends;) {
        failed = record(g, id) ? 0 : failed + 1;
        if (failed) usleep(500000);
        pthread_mutex_lock(&g->typing);
        pthread_mutex_lock(&g->mu);
        ends = failed == TRIES || now_ms() - g->seen >= UNSEEN_MS;
        if (ends) {
            free(g->data);
            g->data = NULL;
            if (g->keys >= 0) close(g->keys);
            g->keys = -1;
            g->runs = false;
            pthread_cond_broadcast(&g->grew);
        }
        pthread_mutex_unlock(&g->mu);
        pthread_mutex_unlock(&g->typing);
    }
    return NULL;
}

/* Starts showing this emulator. With g->mu held. */
static int show(view_t *g, const char *id) {
    if (g->runs) {
        if (strcmp(g->id, id)) return 409;
        g->seen = now_ms();
        return 200;
    }
    pthread_t thread;
    g->data = malloc(MAX_KEPT);
    if (!g->data) return 500;
    snprintf(g->id, sizeof(g->id), "%s", id);
    g->base += g->len + 1;
    g->key = g->whole = g->base;
    g->len = g->head_len = 0;
    g->width = g->height = 0;
    g->seen = now_ms();
    if (pthread_create(&thread, NULL, watch, g)) {
        free(g->data);
        g->data = NULL;
        return 500;
    }
    pthread_detach(thread);
    g->runs = true;
    return 200;
}

static void put(uint8_t *out, uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out[i] = (uint8_t)(value >> 8 * i);
}

int tr_agents_read_video(const char *id, uint64_t from, int wait_ms, uint8_t **out, size_t *size) {
    *out = NULL;
    if (!valid_device(id)) return 400;
    view_t *g = view_of(id);
    pthread_mutex_lock(&g->mu);
    int status = show(g, id);
    if (status == 200) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += wait_ms % 1000 * 1000000L;
        until.tv_sec += wait_ms / 1000 + until.tv_nsec / 1000000000;
        until.tv_nsec %= 1000000000;
        while (g->runs && (from == g->whole || !g->head_len || g->key >= g->whole) && !pthread_cond_timedwait(&g->grew, &g->mu, &until)) {}
        if (!g->runs || strcmp(g->id, id)) status = 404;
    }
    if (status == 200) {
        bool any = g->head_len && g->key < g->whole, goes_on = any && from >= g->base && from <= g->whole && from != g->cut;
        uint64_t start = goes_on ? from : g->key;
        size_t head = any && !goes_on ? g->head_len : 0, body = any ? (size_t)(g->whole - start) : 0;
        uint8_t *reply = malloc(16 + head + body);
        if (reply) {
            put(reply, any ? g->whole : 0, 8);
            put(reply + 8, (uint64_t)g->width, 2);
            put(reply + 10, (uint64_t)g->height, 2);
            put(reply + 12, !goes_on && body, 4);
            memcpy(reply + 16, g->head, head);
            if (body) memcpy(reply + 16 + head, g->data + (start - g->base), body);
            *out = reply;
            *size = 16 + head + body;
        } else status = 500;
    }
    pthread_mutex_unlock(&g->mu);
    return status;
}

/* The commands for the shell in the emulator. Only numbers, known names and quoted text get into them. */
static size_t write_input(const tr_jv_t *body, int width, int height, char *out, size_t cap) {
    static const struct { const char *name; int code; } keys[] = {{"back", 4}, {"home", 3}, {"recents", 187}, {"enter", 66}, {"delete", 67}, {"power", 26}};
    static const char *const kinds[] = {"DOWN", "MOVE", "UP"};
    const tr_jv_t *points = tr_jv_get(body, "touch");
    const char *key = tr_jv_str(tr_jv_get(body, "key"), ""), *text = tr_jv_str(tr_jv_get(body, "text"), "");
    size_t used = 0;
    if (tr_jv_len(points) > 64 || strlen(text) > 500) return 0;
    for (size_t i = 0; tr_jv_is_arr(points) && i < tr_jv_len(points); ++i) {
        const tr_jv_t *p = tr_jv_at(points, i);
        int64_t kind = tr_jv_i64(tr_jv_at(p, 0), -1), x = tr_jv_i64(tr_jv_at(p, 1), -1), y = tr_jv_i64(tr_jv_at(p, 2), -1);
        if (kind < 0 || kind > 2 || x < 0 || x > 10000 || y < 0 || y > 10000) return 0;
        used += (size_t)snprintf(out + used, cap - used, "cmd input motionevent %s %d %d\n", kinds[kind], (int)(x * (width - 1) / 10000), (int)(y * (height - 1) / 10000));
    }
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i)
        if (!strcmp(key, keys[i].name)) used += (size_t)snprintf(out + used, cap - used, "cmd input keyevent %d\n", keys[i].code);
    if (text[0]) {
        used += (size_t)snprintf(out + used, cap - used, "cmd input text '");
        for (; *text; ++text) {
            /* Android's own command knows no other letters. */
            if (*text < ' ' || *text > '~') return 0;
            used += (size_t)snprintf(out + used, cap - used, *text == '\'' ? "'\\''" : *text == ' ' ? "%%s" : "%c", *text);
        }
        used += (size_t)snprintf(out + used, cap - used, "'\n");
    }
    return used;
}

int tr_agents_device_input(const char *id, const tr_jv_t *body) {
    if (!valid_device(id)) return 400;
    char commands[8192], old[1024];
    view_t *g = view_of(id);
    pthread_mutex_lock(&g->typing);
    pthread_mutex_lock(&g->mu);
    int status = g->runs && !strcmp(g->id, id) && g->width ? 200 : 409, width = g->width, height = g->height;
    pthread_mutex_unlock(&g->mu);
    size_t len = status == 200 ? write_input(body, width, height, commands, sizeof(commands)) : 0;
    if (status == 200 && !len) status = 400;
    bool sent = false;
    for (int i = 0; status == 200 && !sent && i < 2; ++i) {
        if (g->keys < 0) g->keys = adb(id, "exec:sh");
        if (g->keys < 0) break;
        ssize_t n;
        while ((n = recv(g->keys, old, sizeof(old), MSG_DONTWAIT)) > 0) {}
        sent = n < 0 && send_all(g->keys, commands, len);
        if (sent) break;
        /* The emulator was started again. */
        close(g->keys);
        g->keys = -1;
    }
    pthread_mutex_unlock(&g->typing);
    return status == 200 && !sent ? 500 : status;
}
