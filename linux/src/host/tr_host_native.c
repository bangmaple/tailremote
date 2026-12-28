/* Extras for the native client: folder listing, download, host clipboard files,
 * and RDP-style audio redirection (null sink as speakers, virtual microphone). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* F_SETPIPE_SZ */
#endif
#include "tr_host_internal.h"
#include "tr_input.h"
#include "tr_proc.h"

#include <dirent.h>
#include <libavcodec/avcodec.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/videodev2.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define TR_LIST_MAX 5000

/* A custom header forces a CORS preflight, so web pages cannot read files with a plain GET. */
static bool native_path(tailhttp_conn_t *conn, const tailhttp_req_t *req, char out[PATH_MAX]) {
    if (!tailhttp_header(req, "X-TailRemote")) {
        tailhttp_send_error(conn, 403, "Native client only.", NULL, false);
        return false;
    }
    char raw[PATH_MAX] = {0};
    const char *home = getenv("HOME");
    if (!tailhttp_query_param(req, "path", raw, sizeof(raw)) || !raw[0]) {
        snprintf(raw, sizeof(raw), "%s", home ? home : "/");
    }
    if (!realpath(raw, out)) {
        tailhttp_send_error(conn, 404, "No such file or folder.", NULL, false);
        return false;
    }
    return true;
}

void tr_host_handle_file_list(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    char path[PATH_MAX];
    if (!native_path(conn, req, path)) return;
    DIR *d = opendir(path);
    if (!d) {
        tailhttp_send_error(conn, 403, "Cannot open folder.", NULL, false);
        return;
    }
    /* Listing a folder permits uploading into it (same lease the drag-and-drop probe uses). */
    tr_transfer_register_probed_folder(host->transfer, path);
    tr_jb_t jb;
    tr_jb_init(&jb, 8192);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_str(&jb, "path", path);
    tr_jb_kv_arr_begin(&jb, "entries");
    struct dirent *e;
    int n = 0;
    while (n < TR_LIST_MAX && (e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, 0) != 0) continue;
        if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) continue;
        tr_jb_obj_begin(&jb);
        tr_jb_kv_str(&jb, "name", e->d_name);
        tr_jb_kv_bool(&jb, "dir", S_ISDIR(st.st_mode));
        tr_jb_kv_uint(&jb, "size", (uint64_t)st.st_size);
        tr_jb_obj_end(&jb);
        n++;
    }
    closedir(d);
    tr_jb_arr_end(&jb);
    tr_jb_obj_end(&jb);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    tailhttp_send_json(conn, 200, json, len, NULL);
    free(json);
}

void tr_host_handle_file_get(tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    char path[PATH_MAX];
    if (!native_path(conn, req, path)) return;
    fprintf(stderr, "download: %s\n", path);
    if (tailhttp_send_file(conn, path, "application/octet-stream", "Cache-Control: no-store\r\n") != 0) {
        tailhttp_send_error(conn, 403, "Cannot read file.", NULL, false);
    }
}

/* Append "files":[paths] when the host clipboard holds copied files. */
void tr_host_clipboard_files(tr_jb_t *jb) {
    char mime[64] = "text/uri-list"; /* preferred; else text, then image/png */
    uint8_t *data = NULL;
    size_t len = 0;
    if (tr_clipboard_read(mime, sizeof(mime), &data, &len) != 0 || !data) return;
    if (strcmp(mime, "image/png") == 0) {
        tr_jb_kv_bool(jb, "image", true);
    } else if (strcmp(mime, "text/uri-list") == 0) {
        char *copy = strndup((const char *)data, len);
        tr_jb_kv_arr_begin(jb, "files");
        char *save = NULL;
        for (char *l = copy ? strtok_r(copy, "\r\n", &save) : NULL; l; l = strtok_r(NULL, "\r\n", &save)) {
            char path[PATH_MAX];
            if (strncmp(l, "file://", 7) == 0 && tailhttp_percent_decode(l + 7, path, sizeof(path))) {
                tr_jb_str(jb, path);
            }
        }
        tr_jb_arr_end(jb);
        free(copy);
    }
    free(data);
}

/* GET returns the copied picture as PNG; POST puts one there (request body cap: 4 MiB). */
void tr_host_handle_clipboard_image(tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    if (!tailhttp_header(req, "X-TailRemote")) {
        tailhttp_send_error(conn, 403, "Native client only.", NULL, false);
        return;
    }
    if (strcmp(req->method, "POST") == 0) {
        if (!req->body || req->body_len < 8 || memcmp(req->body, "\x89PNG", 4) != 0 ||
            tr_clipboard_write("image/png", (const uint8_t *)req->body, req->body_len) != 0) {
            tailhttp_send_error(conn, 400, "Clipboard write failed.", NULL, false);
            return;
        }
        tailhttp_send_json(conn, 200, "{}", 2, NULL);
        return;
    }
    char mime[64] = "image/png";
    uint8_t *data = NULL;
    size_t len = 0;
    if (tr_clipboard_read(mime, sizeof(mime), &data, &len) != 0 || !data || strcmp(mime, "image/png") != 0) {
        free(data);
        tailhttp_send_error(conn, 404, "No image on the clipboard.", NULL, false);
        return;
    }
    tailhttp_send_bytes(conn, 200, "image/png", data, len, "Cache-Control: no-store\r\n");
    free(data);
}

/* ---- audio devices, shared by all sessions through a use count ---- */

typedef struct {
    const char *kind;     /* pactl "sink" or "source" */
    const char *name;     /* device the desktop uses */
    int users;
    char previous[256];
} redirect_t;

static pthread_mutex_t g_dev_mu = PTHREAD_MUTEX_INITIALIZER;
static redirect_t g_speakers = { "sink", "tailremote_speakers", 0, "" };
static redirect_t g_mic = { "source", "tailremote_mic", 0, "" };

static bool pactl(const char *const *argv, char *out, size_t cap) {
    char *buf = NULL;
    size_t len = 0;
    int code = 1;
    if (tr_proc_capture(argv, 3000, 1 << 16, false, &buf, &len, &code) != 0) return false;
    if (out && buf) {
        snprintf(out, cap, "%.*s", (int)strcspn(buf, "\n"), buf);
    }
    free(buf);
    return code == 0;
}

/* Unload our modules, including ones left behind by a crashed host. */
static void unload_modules(const char *match) {
    const char *list[] = { "pactl", "list", "short", "modules", NULL };
    char *buf = NULL;
    size_t len = 0;
    int code = 1;
    if (tr_proc_capture(list, 3000, 1 << 18, false, &buf, &len, &code) != 0 || !buf) return;
    char *save = NULL;
    for (char *l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        if (!strstr(l, match)) continue;
        char id[16];
        snprintf(id, sizeof(id), "%.*s", (int)strcspn(l, "\t"), l);
        const char *unload[] = { "pactl", "unload-module", id, NULL };
        pactl(unload, NULL, 0);
    }
    free(buf);
}

static void redirect_acquire(redirect_t *r) {
    pthread_mutex_lock(&g_dev_mu);
    if (r->users++ == 0) {
        bool sink = strcmp(r->kind, "sink") == 0;
        char get[32], set[32];
        snprintf(get, sizeof(get), "get-default-%s", r->kind);
        snprintf(set, sizeof(set), "set-default-%s", r->kind);
        const char *get_argv[] = { "pactl", get, NULL };
        r->previous[0] = '\0';
        pactl(get_argv, r->previous, sizeof(r->previous));
        if (strncmp(r->previous, "tailremote_", 11) == 0) r->previous[0] = '\0';
        unload_modules(r->name);
        if (sink) {
            const char *load[] = { "pactl", "load-module", "module-null-sink",
                                   "sink_name=tailremote_speakers",
                                   "sink_properties=device.description=TailRemote-Speakers", NULL };
            pactl(load, NULL, 0);
        } else {
            const char *feed[] = { "pactl", "load-module", "module-null-sink",
                                   "sink_name=tailremote_mic_feed", "channel_map=mono",
                                   "sink_properties=device.description=TailRemote-Mic-Feed", NULL };
            const char *src[] = { "pactl", "load-module", "module-remap-source",
                                  "master=tailremote_mic_feed.monitor", "source_name=tailremote_mic",
                                  "source_properties=device.description=TailRemote-Microphone", NULL };
            pactl(feed, NULL, 0);
            pactl(src, NULL, 0);
        }
        const char *set_argv[] = { "pactl", set, r->name, NULL };
        pactl(set_argv, NULL, 0);
    }
    pthread_mutex_unlock(&g_dev_mu);
}

static void redirect_release(redirect_t *r) {
    pthread_mutex_lock(&g_dev_mu);
    if (r->users > 0 && --r->users == 0) {
        if (r->previous[0]) {
            char set[32];
            snprintf(set, sizeof(set), "set-default-%s", r->kind);
            const char *set_argv[] = { "pactl", set, r->previous, NULL };
            pactl(set_argv, NULL, 0);
        }
        unload_modules(r->name); /* "tailremote_mic" also matches the feed sink */
    }
    pthread_mutex_unlock(&g_dev_mu);
}

static bool g_speakers_off;

/* Call with g_dev_mu held. */
static void speakers_route(void) {
    const char *sink = g_speakers_off ? g_speakers.previous : g_speakers.name;
    if (g_speakers.users <= 0 || !sink[0]) return;
    const char *argv[] = { "pactl", "set-default-sink", sink, NULL };
    pactl(argv, NULL, 0);
}

/* With sound switched off, connected clients play nothing, so this computer's own speakers take over. */
void tr_host_speakers_off(bool off) {
    pthread_mutex_lock(&g_dev_mu);
    g_speakers_off = off;
    speakers_route();
    pthread_mutex_unlock(&g_dev_mu);
}

void tr_host_speakers_redirect(tr_session_t *s) {
    redirect_acquire(&g_speakers);
    s->redirected_speakers = true;
    pthread_mutex_lock(&g_dev_mu);
    if (g_speakers_off) speakers_route();
    pthread_mutex_unlock(&g_dev_mu);
}

/* 48 kHz mono s16le from the client. */
static bool mic_decoder_open(tr_session_t *s) {
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_OPUS);
    s->mic_decoder = codec ? avcodec_alloc_context3(codec) : NULL;
    s->mic_frame = av_frame_alloc();
    if (!s->mic_decoder || !s->mic_frame) return false;
    s->mic_decoder->sample_rate = 48000;
    av_channel_layout_default(&s->mic_decoder->ch_layout, 1);
    return avcodec_open2(s->mic_decoder, codec, NULL) == 0;
}

/* One Opus packet from the client becomes 48 kHz mono s16le for pacat. */
void tr_host_mic_write(tr_session_t *s, const uint8_t *opus, size_t len) {
    uint8_t padded[1500 + AV_INPUT_BUFFER_PADDING_SIZE] = {0};
    if (len > 1500 || (!s->mic_decoder && !mic_decoder_open(s))) return;
    if (!s->mic) {
        redirect_acquire(&g_mic);
        s->mic = popen("exec pacat --raw --device=tailremote_mic_feed --rate=48000 "
                       "--channels=1 --format=s16le --latency-msec=40", "w");
        if (!s->mic) {
            redirect_release(&g_mic);
            return;
        }
        fcntl(fileno(s->mic), F_SETFL, O_NONBLOCK);
        /* The default 64 KB pipe can hold 0.7 s of late sound: keep it to about 40 ms. */
        fcntl(fileno(s->mic), F_SETPIPE_SZ, 8192);
    }
    memcpy(padded, opus, len);
    AVPacket *packet = av_packet_alloc();
    if (!packet) return;
    packet->data = padded;
    packet->size = (int)len;
    if (avcodec_send_packet(s->mic_decoder, packet) == 0) {
        while (avcodec_receive_frame(s->mic_decoder, s->mic_frame) == 0) {
            int16_t pcm[5760]; /* 120 ms, the longest Opus frame */
            int count = s->mic_frame->nb_samples;
            if (s->mic_frame->format != AV_SAMPLE_FMT_FLTP || count > 5760) continue;
            const float *in = (const float *)s->mic_frame->data[0];
            for (int i = 0; i < count; i++) {
                float v = in[i] > 1.0f ? 1.0f : in[i] < -1.0f ? -1.0f : in[i];
                pcm[i] = (int16_t)(v * 32767.0f);
            }
            /* A full pipe means playback stalled: drop, never block the media thread. */
            ssize_t n = write(fileno(s->mic), pcm, (size_t)count * sizeof(pcm[0]));
            (void)n;
        }
    }
    av_packet_free(&packet);
}

/* The v4l2loopback device set up as "TailRemote Camera" (modprobe.d/tailremote-camera.conf). */
#define TR_CAMERA_DEVICE "/dev/video10"

/* v4l2loopback reports whether some program is capturing from the device. Only changes reach a
 * listener (the state sent on subscribing gets lost in the kernel), so listen on the writing fd. */
#define TR_CAMERA_USAGE_EVENT (V4L2_EVENT_PRIVATE_START + 0x08E00000 + 1)

static pthread_mutex_t g_usage_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_usage_fd = -1;
static uint32_t g_readers;

static void camera_watch(int fd) {
    struct v4l2_event_subscription sub = { .type = TR_CAMERA_USAGE_EVENT };
    pthread_mutex_lock(&g_usage_mu);
    g_readers = 0;
    g_usage_fd = ioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &sub) == 0 ? fd : -1;
    pthread_mutex_unlock(&g_usage_mu);
}

static void camera_unwatch(int fd) {
    pthread_mutex_lock(&g_usage_mu);
    if (g_usage_fd == fd) {
        g_usage_fd = -1;
        g_readers = 0;
    }
    pthread_mutex_unlock(&g_usage_mu);
}

static bool camera_in_use(void) {
    struct v4l2_event ev;
    pthread_mutex_lock(&g_usage_mu);
    memset(&ev, 0, sizeof(ev));
    while (g_usage_fd >= 0 && ioctl(g_usage_fd, VIDIOC_DQEVENT, &ev) == 0) {
        memcpy(&g_readers, ev.u.data, sizeof(g_readers));
    }
    bool used = g_readers > 0;
    pthread_mutex_unlock(&g_usage_mu);
    return used;
}

static void camera_close(tr_session_t *s) {
    if (s->camera_open) {
        camera_unwatch(s->camera_fd);
        close(s->camera_fd);
    }
    s->camera_open = false;
}

static bool camera_open(tr_session_t *s, unsigned width, unsigned height) {
    int fd = open(TR_CAMERA_DEVICE, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct v4l2_capability cap;
    memset(&cap, 0, sizeof(cap));
    struct v4l2_format f;
    memset(&f, 0, sizeof(f));
    f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    f.fmt.pix.width = width;
    f.fmt.pix.height = height;
    f.fmt.pix.pixelformat = V4L2_PIX_FMT_YUV420;
    f.fmt.pix.bytesperline = width;
    f.fmt.pix.field = V4L2_FIELD_NONE;
    f.fmt.pix.colorspace = V4L2_COLORSPACE_REC709;
    f.fmt.pix.sizeimage = width * height * 3 / 2;
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) < 0 ||
        strncmp((const char *)cap.card, "TailRemote Camera", sizeof(cap.card)) != 0 ||
        ioctl(fd, VIDIOC_S_FMT, &f) < 0) {
        close(fd);
        return false;
    }
    s->camera_fd = fd;
    s->camera_open = true;
    camera_watch(fd);
    s->camera_width = (uint16_t)width;
    s->camera_height = (uint16_t)height;
    return true;
}

void tr_host_handle_camera(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    if (!tailhttp_header(req, "X-TailRemote")) {
        tailhttp_send_error(conn, 403, "Native client only.", NULL, false);
        return;
    }
    const char *json = !tr_host_off(host, TR_OFF_CAMERA) && camera_in_use() ? "{\"wanted\":true}" : "{\"wanted\":false}";
    tailhttp_send_json(conn, 200, json, strlen(json), NULL);
}

/* Black while nobody watches, else one H.264 access unit, shown as planar 4:2:0. */
static void camera_show(tr_session_t *s, unsigned width, unsigned height, const AVFrame *picture) {
    if (width < 2 || height < 2 || width > 1920 || height > 1200 || (width | height) % 2) return;
    if (s->camera_open && (width != s->camera_width || height != s->camera_height)) camera_close(s);
    if (!s->camera_open && !camera_open(s, width, height)) return;
    size_t luma = (size_t)width * height, size = luma * 3 / 2;
    if (!s->camera_raw) s->camera_raw = malloc(1920u * 1200u * 3u / 2u);
    if (!s->camera_raw) return;
    if (!picture) {
        memset(s->camera_raw, 16, luma);
        memset(s->camera_raw + luma, 128, size - luma);
    } else {
        uint8_t *out = s->camera_raw;
        for (int plane = 0; plane < 3; plane++) {
            unsigned w = plane ? width / 2 : width, h = plane ? height / 2 : height;
            for (unsigned y = 0; y < h; y++, out += w) {
                memcpy(out, picture->data[plane] + (size_t)y * picture->linesize[plane], w);
            }
        }
    }
    /* A reader that fell behind loses this frame; never block the media thread. */
    ssize_t n = write(s->camera_fd, s->camera_raw, size);
    (void)n;
}

static bool camera_decoder_open(tr_session_t *s) {
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    s->camera_decoder = codec ? avcodec_alloc_context3(codec) : NULL;
    s->camera_picture = av_frame_alloc();
    if (!s->camera_decoder || !s->camera_picture) return false;
    s->camera_decoder->flags |= AV_CODEC_FLAG_LOW_DELAY;
    s->camera_decoder->thread_count = 1; /* frame threads would hold pictures back */
    return avcodec_open2(s->camera_decoder, codec, NULL) == 0;
}

/* shortcut: decodes on the datachannel thread (about 2 ms at 720p); give it its own thread if input
 * ever waits behind it. */
void tr_host_camera_write(tr_session_t *s, const uint8_t *msg, size_t len) {
    if (msg[4] == 0) {
        camera_close(s);
        return;
    }
    if (!s->camera.data) {
        s->camera.data = malloc((size_t)TR_CAMERA_PART * TR_CAMERA_PARTS + AV_INPUT_BUFFER_PADDING_SIZE);
    }
    if (!tr_camera_join(&s->camera, msg, len)) return;
    if (s->camera.len == 1) {
        camera_show(s, s->camera.width, s->camera.height, NULL);
        return;
    }
    if (!s->camera_decoder && !camera_decoder_open(s)) return;
    memset(s->camera.data + s->camera.len, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    AVPacket *packet = av_packet_alloc();
    if (!packet) return;
    packet->data = s->camera.data;
    packet->size = (int)s->camera.len;
    if (avcodec_send_packet(s->camera_decoder, packet) == 0) {
        while (avcodec_receive_frame(s->camera_decoder, s->camera_picture) == 0) {
            const AVFrame *p = s->camera_picture;
            if (p->format == AV_PIX_FMT_YUV420P || p->format == AV_PIX_FMT_YUVJ420P) {
                camera_show(s, (unsigned)p->width, (unsigned)p->height, p);
            }
        }
    }
    av_packet_free(&packet);
}

void tr_host_devices_release(tr_session_t *s) {
    camera_close(s);
    free(s->camera.data);
    s->camera.data = NULL;
    free(s->camera_raw);
    s->camera_raw = NULL;
    av_frame_free(&s->camera_picture);
    avcodec_free_context(&s->camera_decoder);
    avcodec_free_context(&s->mic_decoder);
    av_frame_free(&s->mic_frame);
    if (s->mic) {
        pclose(s->mic);
        s->mic = NULL;
        redirect_release(&g_mic);
    }
    if (s->redirected_speakers) {
        s->redirected_speakers = false;
        redirect_release(&g_speakers);
    }
}
