#ifdef TAILREMOTE_HAS_PIPEWIRE
#include "tr_capture_pipewire_internal.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void load_theme(tr_capture_pw_t *pw, tr_cursor_theme_t *loaded) {
    tr_cursor_theme_t next;
    tr_cursor_theme_settings(&next);
    if (!memcmp(&next, loaded, sizeof(next))) return;
    tr_cursor_hash_t *table = malloc(sizeof(*table));
    if (!table) return;
    tr_cursor_hash_load(table, &next);
    pw_thread_loop_lock(pw->loop);
    tr_pw_cursor_state_t *cs = &pw->cursor;
    tr_cursor_hash_t *old = cs->shapes;
    cs->shapes = table;
    if (cs->shape != 1 && cs->has_bitmap)
        cs->shape = tr_cursor_bitmap_match(table, cs->pixels, (size_t)cs->stride * cs->height,
            cs->width, cs->height, cs->stride,
            cs->drm_format == TR_DRM_FORMAT_ARGB8888 || cs->drm_format == TR_DRM_FORMAT_XRGB8888,
            cs->drm_format == TR_DRM_FORMAT_XRGB8888 || cs->drm_format == TR_DRM_FORMAT_XBGR8888,
            &cs->bitmap_hash);
    tr_capture_pw_request_settle(pw);
    pw_thread_loop_unlock(pw->loop);
    free(old);
    *loaded = next;
}

/* Reading a theme takes 200 ms, so the first picture does not wait for it. */
static void *watch_theme(void *userdata) {
    tr_capture_pw_t *pw = userdata;
    tr_cursor_theme_t loaded = {0};
    while (!atomic_load(&pw->stopping)) {
        load_theme(pw, &loaded);
        struct timespec deadline;
        clock_gettime(CLOCK_MONOTONIC, &deadline);
        deadline.tv_sec++;
        pthread_mutex_lock(&pw->size_mu);
        int rc = 0;
        while (!atomic_load(&pw->stopping) && rc != ETIMEDOUT)
            rc = pthread_cond_timedwait(&pw->size_cv, &pw->size_mu, &deadline);
        pthread_mutex_unlock(&pw->size_mu);
    }
    return NULL;
}

void tr_pw_shape_start(tr_capture_pw_t *pw) {
    pw->shape_thread_started = pthread_create(&pw->shape_thread, NULL, watch_theme, pw) == 0;
}

void tr_pw_shape_stop(tr_capture_pw_t *pw) {
    pthread_mutex_lock(&pw->size_mu);
    pthread_cond_broadcast(&pw->size_cv);
    pthread_mutex_unlock(&pw->size_mu);
    if (pw->shape_thread_started) pthread_join(pw->shape_thread, NULL);
}

#endif
