/*
 * The TailRemote window: this computer, the devices it can connect to, and every setting of the host.
 * A program of its own, so the host does not load a GUI toolkit. It talks to the host over loopback.
 */
#include <adwaita.h> /* first, because the panel headers declare cairo by themselves without it */
#include <gdk/wayland/gdkwayland.h>

#include "panel/tr_panel_internal.h"
#include "panel/tr_panel_peer_actions.h"
#include "tr_capture.h"
#include "tr_proc.h"

#define REFRESH_TICKS 3
#define REPLY_MAX (512 * 1024)
#define ACTIVITY_MAX 30
#define SWITCHES_MAX 8

typedef enum { JOB_REFRESH, JOB_POST, JOB_AUTOSTART, JOB_SERVICE } job_kind_t;

typedef struct {
    job_kind_t kind;
    uint64_t gen;
    uint16_t port;
    const char *path;   /* JOB_POST */
    char *body;         /* JOB_POST */
    bool on;            /* JOB_AUTOSTART, JOB_SERVICE */
    bool ok;
    char error[256];
    tr_panel_state_t *state;
    tr_jv_t *settings, *ai, *devices;
} job_t;

typedef struct {
    const char *key, *title, *help;
    GtkWidget *row;
} switch_t;

typedef struct {
    const char *key, *title, *unit;
    int options[9], option_count;
    int values[10], value_count, shown;
    GtkWidget *row;
} limit_t;

typedef struct {
    char *address;
    GtkWidget *row, *switches[SWITCHES_MAX];
    char *names[SWITCHES_MAX];
    size_t count;
} device_t;

typedef struct {
    char id[128];
    GtkWidget *row, *button;
} peer_row_t;

static switch_t switches[] = {
    { "input", "Keyboard and mouse", "Off means connected devices can only watch.", NULL },
    { "sound", "Sound", "Send this computer's sound to connected devices.", NULL },
    { "clipboard", "Clipboard", "Copy and paste between this computer and connected devices.", NULL },
    { "files", "Files", "Send, browse and download files.", NULL },
    { "microphone", "Microphone", "Let a connected device's microphone be used on this computer.", NULL },
    { "camera", "Camera", "Let a connected device's camera be used on this computer.", NULL },
    { "agents", "AI agents", "Viewers can read the AI agent conversations on this computer.", NULL },
};

enum { LIMIT_VIEWERS, LIMIT_SILENT, LIMIT_FPS, LIMIT_BITRATE };
static limit_t limits[] = {
    [LIMIT_VIEWERS] = { .key = "maxViewers", .title = "Devices at the same time", .unit = "",
                        .options = { 1, 2, 3, 4, 5, 6, 7, 8 }, .option_count = 8 },
    [LIMIT_SILENT] = { .key = "kickAfter", .title = "Disconnect a silent device after", .unit = " s",
                       .options = { 10, 20, 30 }, .option_count = 3 },
    [LIMIT_FPS] = { .key = "maxFps", .title = "Frame rate", .unit = " fps",
                    .options = { 0, 30, 60, 90, 120 }, .option_count = 5 },
    [LIMIT_BITRATE] = { .key = "maxBitrateMbps", .title = "Bandwidth", .unit = " Mbps",
                        .options = { 0, 5, 10, 20, 30, 40, 50 }, .option_count = 7 },
};

static const char *const ai_modes[] = { "off", "ask", "on" };

static struct {
    tr_wl_panel_t p; /* the model the older panel uses too */
    GThreadPool *jobs;
    uint64_t gen; /* counts changes: a read that began before a change is out of date */
    bool reading, loaded, syncing;
    unsigned ticks;

    GtkWidget *window, *nav, *toasts;
    GtkWidget *banner[2];
    GtkWidget *name, *status, *url, *url_actions, *qr, *address;
    GtkWidget *connected, *connected_none, *peers, *peers_none;
    GtkWidget *login, *sharing, *sharing_button;
    GtkWidget *host_groups[16];
    size_t host_group_count;
    GtkWidget *devices, *devices_none;
    GtkWidget *tailnet, *direct, *direct_port, *direct_address, *direct_link, *direct_link_actions, *direct_token;
    GtkWidget *ai_mode, *ai_session, *ai_stop, *origins, *activity;
    GtkWidget *version;

    GPtrArray *connected_rows, *activity_rows, *device_rows, *peer_rows;
    char *connected_key, *activity_key, *devices_key, *peers_key;
    char *port_shown, *origins_shown, *addresses_shown;
} w;

/* ---- small helpers ---- */

/* The refresh code lists displays while the host is off. This window does not show them. */
int tr_capture_list_displays(tr_display_t *out, int max) {
    (void)out;
    (void)max;
    return 0;
}

static void toast(const char *text) {
    AdwToast *t = adw_toast_new(text);
    adw_toast_set_use_markup(t, FALSE);
    adw_toast_set_timeout(t, 4);
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(w.toasts), t);
}

void tr_panel_show_toast(tr_wl_panel_t *p, const char *msg, int64_t duration_ms) {
    (void)p;
    (void)duration_ms;
    toast(msg);
}

/* Names and texts come from other computers, so no row may read them as markup. */
static GtkWidget *plain(GtkWidget *row, const char *title) {
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    return row;
}

static GtkWidget *text_row(const char *title, const char *subtitle) {
    GtkWidget *row = plain(adw_action_row_new(), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    return row;
}

static GtkWidget *row_button(GtkWidget *row, const char *label, GCallback clicked, gpointer data) {
    GtkWidget *button = gtk_button_new_with_label(label);
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    g_signal_connect(button, "clicked", clicked, data);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
    return button;
}

static GtkWidget *group(const char *title, const char *description) {
    GtkWidget *g = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(g), title);
    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(g), description);
    return g;
}

static void add(GtkWidget *g, GtkWidget *row) {
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), row);
}

static void set_text(GtkWidget *label, const char *text) {
    if (strcmp(gtk_label_get_text(GTK_LABEL(label)), text) != 0) gtk_label_set_text(GTK_LABEL(label), text);
}

/* True when the list has other rows than before. The old ones are gone then. */
static bool rows_changed(GtkWidget *list, GPtrArray *rows, char **key, char *next) {
    if (*key && strcmp(*key, next) == 0) {
        g_free(next);
        return false;
    }
    g_free(*key);
    *key = next;
    for (guint i = 0; i < rows->len; ++i)
        adw_preferences_group_remove(ADW_PREFERENCES_GROUP(list), GTK_WIDGET(rows->pdata[i]));
    g_ptr_array_set_size(rows, 0);
    return true;
}

static char *duration(int64_t seconds) {
    if (seconds < 60) return g_strdup_printf("%d s", (int)MAX(seconds, 0));
    if (seconds < 3600) return g_strdup_printf("%d min", (int)(seconds / 60));
    if (seconds < 86400) return g_strdup_printf("%d h %d min", (int)(seconds / 3600), (int)(seconds % 3600 / 60));
    return g_strdup_printf("%d days", (int)(seconds / 86400));
}

/* ---- work for the host, one job at a time and off the main thread ---- */

static tr_jv_t *read_json(uint16_t port, const char *path, char *buf) {
    const char *body = NULL;
    size_t len = 0;
    int status = 0;
    if (!tr_panel_local_http_request(port, "GET", path, NULL, 1500, buf, REPLY_MAX, &body, &len, &status) ||
        status != 200 || !body)
        return NULL;
    tr_jv_t *root = tr_json_parse(body, len);
    if (tr_jv_is_obj(root)) return root;
    tr_json_free(root);
    return NULL;
}

static void free_job(job_t *job) {
    free(job->state);
    tr_json_free(job->settings);
    tr_json_free(job->ai);
    tr_json_free(job->devices);
    g_free(job->body);
    g_free(job);
}

static void finish_job(gpointer data);

static void run_job(gpointer data, gpointer unused) {
    (void)unused;
    job_t *job = data;
    if (job->kind == JOB_REFRESH) {
        job->state = calloc(1, sizeof(*job->state));
        char *buf = malloc(REPLY_MAX);
        if (job->state && buf) {
            tr_panel_refresh_live_state(job->state, job->port, false);
            if (job->state->host_running) {
                uint16_t port = job->state->host_port;
                job->settings = read_json(port, "/api/settings", buf);
                job->ai = read_json(port, "/api/ai?log=1", buf);
                job->devices = read_json(port, "/api/devices", buf);
            }
            job->ok = true;
        }
        free(buf);
    } else if (job->kind == JOB_POST) {
        char buf[16384];
        const char *body = NULL;
        size_t len = 0;
        int status = 0;
        job->ok = tr_panel_local_http_request(job->port, "POST", job->path, job->body, 4000, buf, sizeof(buf),
                                              &body, &len, &status) && status == 200;
        if (!job->ok) {
            tr_jv_t *root = body ? tr_json_parse(body, len) : NULL;
            const char *error = tr_jv_is_obj(root) ? tr_jv_str(tr_jv_get(root, "error"), NULL) : NULL;
            g_strlcpy(job->error, error && *error ? error : "The host did not accept the change.", sizeof(job->error));
            tr_json_free(root);
        }
    } else if (job->kind == JOB_AUTOSTART) {
        job->ok = tr_panel_autostart_set_enabled(job->on);
        if (!job->ok) g_strlcpy(job->error, "Could not change the start at login.", sizeof(job->error));
    } else {
        const char *argv[] = { "systemctl", "--user", job->on ? "start" : "stop", "tailremote-host.service", NULL };
        char *out = NULL;
        int code = -1;
        job->ok = tr_proc_capture(argv, 15000, 4096, true, &out, NULL, &code) == 0 && code == 0;
        if (!job->ok)
            g_strlcpy(job->error, out && *out ? g_strstrip(out) : "Could not reach the TailRemote service.",
                      sizeof(job->error));
        free(out);
    }
    g_idle_add_once(finish_job, job);
}

static void start_job(job_t *job) {
    job->gen = job->kind == JOB_REFRESH ? w.gen : ++w.gen;
    job->port = w.p.state.host_port && job->kind != JOB_REFRESH ? w.p.state.host_port : w.p.cfg.host_port;
    g_thread_pool_push(w.jobs, job, NULL);
}

static void refresh(void) {
    if (w.reading) return;
    w.reading = true;
    job_t *job = g_new0(job_t, 1);
    job->kind = JOB_REFRESH;
    start_job(job);
}

static void post(const char *path, char *body) {
    job_t *job = g_new0(job_t, 1);
    job->kind = JOB_POST;
    job->path = path;
    job->body = body;
    start_job(job);
}

static void post_text(const char *path, const char *key, const char *text) {
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_str(&jb, key, text);
    tr_jb_obj_end(&jb);
    char *body = tr_jb_take(&jb, NULL);
    if (body) post(path, g_strdup(body));
    free(body);
}

static void set_service(bool on) {
    job_t *job = g_new0(job_t, 1);
    job->kind = JOB_SERVICE;
    job->on = on;
    start_job(job);
}

/* ---- showing what the host says ---- */

static void show_limit(limit_t *l, int value) {
    bool known = false;
    for (int i = 0; i < l->value_count; ++i) known |= l->values[i] == value;
    if (!known) {
        /* A value set by hand in the settings file is shown too. */
        const char *names[11] = { 0 };
        l->value_count = 0;
        for (int i = 0; i <= l->option_count; ++i) {
            bool last = i == l->option_count;
            if (value >= 0 && (last || value <= l->options[i]) &&
                (!l->value_count || l->values[l->value_count - 1] < value))
                l->values[l->value_count++] = value;
            if (!last && (!l->value_count || l->values[l->value_count - 1] != l->options[i]))
                l->values[l->value_count++] = l->options[i];
        }
        for (int i = 0; i < l->value_count; ++i)
            names[i] = l->values[i] ? g_strdup_printf("%d%s", l->values[i], l->unit) : g_strdup("No limit");
        GtkStringList *model = gtk_string_list_new(names);
        adw_combo_row_set_model(ADW_COMBO_ROW(l->row), G_LIST_MODEL(model));
        g_object_unref(model);
        for (int i = 0; i < l->value_count; ++i) g_free((char *)names[i]);
    }
    for (int i = 0; i < l->value_count; ++i)
        if (l->values[i] == value) adw_combo_row_set_selected(ADW_COMBO_ROW(l->row), (guint)i);
    l->shown = value;
}

/* Leaves a text alone that the user is changing. */
static void show_entry(GtkWidget *row, char **shown, const char *value) {
    const char *now = gtk_editable_get_text(GTK_EDITABLE(row));
    if (*shown && (strcmp(now, *shown) != 0 || strcmp(value, *shown) == 0)) return;
    g_free(*shown);
    *shown = g_strdup(value);
    gtk_editable_set_text(GTK_EDITABLE(row), value);
}

static const char *device_name(const char *address, const tr_jv_t *devices) {
    for (size_t i = 0; i < tr_jv_len(devices); ++i) {
        const tr_jv_t *d = tr_jv_at(devices, i);
        const char *name = tr_jv_str(tr_jv_get(d, "name"), "");
        if (*name && strcmp(tr_jv_str(tr_jv_get(d, "address"), ""), address) == 0) return name;
    }
    for (size_t i = 0; i < w.p.state.peer_count; ++i) {
        const tr_panel_peer_t *peer = &w.p.state.peers[i];
        if (strcmp(peer->ipv4, address) == 0 || strcmp(peer->ipv6, address) == 0) return peer->hostname;
    }
    return NULL;
}

static void on_kick(GtkButton *button, gpointer unused) {
    (void)unused;
    gtk_widget_set_sensitive(GTK_WIDGET(button), FALSE);
    post_text("/api/settings", "kick", g_object_get_data(G_OBJECT(button), "id"));
}

static void on_ai_stop(void) { post("/api/ai", g_strdup("{\"do\":\"stop\"}")); }

static void show_connected(const tr_jv_t *settings, const tr_jv_t *devices) {
    const tr_jv_t *sessions = tr_jv_get(settings, "sessions");
    size_t n = tr_jv_len(sessions);
    const char *ai = w.p.state.ai_session;
    GString *key = g_string_new(*ai ? "ai" : "");
    for (size_t i = 0; i < n; ++i)
        g_string_append_printf(key, "|%s", tr_jv_str(tr_jv_get(tr_jv_at(sessions, i), "id"), ""));
    bool fresh = rows_changed(w.connected, w.connected_rows, &w.connected_key, g_string_free(key, FALSE));
    for (size_t i = 0; i < n; ++i) {
        const tr_jv_t *s = tr_jv_at(sessions, i);
        const char *address = tr_jv_str(tr_jv_get(s, "address"), "");
        if (fresh) {
            GtkWidget *row = text_row("", "");
            GtkWidget *button = row_button(row, "Disconnect", G_CALLBACK(on_kick), NULL);
            g_object_set_data_full(G_OBJECT(button), "id", g_strdup(tr_jv_str(tr_jv_get(s, "id"), "")), g_free);
            add(w.connected, row);
            g_ptr_array_add(w.connected_rows, row);
        }
        const char *name = device_name(address, devices);
        char *time = duration(tr_jv_i64(tr_jv_get(s, "seconds"), 0));
        char *subtitle = name ? g_strdup_printf("%s, %s", address, time) : g_strdup(time);
        GtkWidget *row = w.connected_rows->pdata[i];
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), name ? name : address);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
        g_free(subtitle);
        g_free(time);
    }
    if (*ai) {
        if (fresh) {
            GtkWidget *row = text_row("AI control", "");
            row_button(row, "Stop", G_CALLBACK(on_ai_stop), NULL);
            add(w.connected, row);
            g_ptr_array_add(w.connected_rows, row);
        }
        adw_action_row_set_subtitle(ADW_ACTION_ROW(w.connected_rows->pdata[n]), ai);
    }
    gtk_widget_set_visible(w.connected_none, w.connected_rows->len == 0);
}

static void on_device_switch(GtkWidget *row, GParamSpec *spec, device_t *d) {
    (void)row;
    (void)spec;
    if (w.syncing) return;
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_str(&jb, "address", d->address);
    tr_jb_kv_arr_begin(&jb, "off");
    for (size_t i = 0; i < d->count; ++i)
        if (!adw_switch_row_get_active(ADW_SWITCH_ROW(d->switches[i]))) tr_jb_str(&jb, d->names[i]);
    tr_jb_arr_end(&jb);
    tr_jb_obj_end(&jb);
    char *body = tr_jb_take(&jb, NULL);
    if (body) post("/api/devices", g_strdup(body));
    free(body);
}

static void free_device(gpointer data) {
    device_t *d = data;
    for (size_t i = 0; i < d->count; ++i) g_free(d->names[i]);
    g_free(d->address);
    g_free(d);
}

static const char *switch_title(const char *key) {
    for (size_t i = 0; i < G_N_ELEMENTS(switches); ++i)
        if (strcmp(switches[i].key, key) == 0) return switches[i].title;
    return key;
}

static void show_devices(const tr_jv_t *root) {
    const tr_jv_t *list = tr_jv_get(root, "devices"), *can = tr_jv_get(root, "can");
    size_t n = tr_jv_len(list), can_count = MIN(tr_jv_len(can), SWITCHES_MAX);
    GString *key = g_string_new(NULL);
    for (size_t i = 0; i < can_count; ++i) g_string_append_printf(key, "%s,", tr_jv_str(tr_jv_at(can, i), ""));
    for (size_t i = 0; i < n; ++i)
        g_string_append_printf(key, "|%s", tr_jv_str(tr_jv_get(tr_jv_at(list, i), "address"), ""));
    bool fresh = rows_changed(w.devices, w.device_rows, &w.devices_key, g_string_free(key, FALSE));
    for (size_t i = 0; i < n; ++i) {
        const tr_jv_t *item = tr_jv_at(list, i), *off = tr_jv_get(item, "off");
        const char *address = tr_jv_str(tr_jv_get(item, "address"), "");
        const char *name = tr_jv_str(tr_jv_get(item, "name"), "");
        bool direct = strcmp(address, "direct") == 0;
        if (fresh) {
            device_t *d = g_new0(device_t, 1);
            d->address = g_strdup(address);
            d->row = plain(adw_expander_row_new(), "");
            for (size_t k = 0; k < can_count; ++k) {
                d->names[k] = g_strdup(tr_jv_str(tr_jv_at(can, k), ""));
                d->switches[k] = plain(adw_switch_row_new(), switch_title(d->names[k]));
                adw_expander_row_add_row(ADW_EXPANDER_ROW(d->row), d->switches[k]);
            }
            d->count = can_count;
            for (size_t k = 0; k < can_count; ++k)
                g_signal_connect(d->switches[k], "notify::active", G_CALLBACK(on_device_switch), d);
            g_object_set_data_full(G_OBJECT(d->row), "device", d, free_device);
            add(w.devices, d->row);
            g_ptr_array_add(w.device_rows, d->row);
        }
        device_t *d = g_object_get_data(G_OBJECT(w.device_rows->pdata[i]), "device");
        char *time = duration(g_get_real_time() / G_USEC_PER_SEC - tr_jv_i64(tr_jv_get(item, "seen"), 0));
        char *subtitle = direct ? g_strdup("Every device that connects without Tailscale")
                                : g_strdup_printf("%s, last connected %s ago", address, time);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(d->row),
                                      direct ? "Direct Network devices" : *name ? name : address);
        adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(d->row), subtitle);
        g_free(subtitle);
        g_free(time);
        for (size_t k = 0; k < d->count; ++k) {
            bool on = true;
            for (size_t o = 0; o < tr_jv_len(off); ++o)
                if (strcmp(tr_jv_str(tr_jv_at(off, o), ""), d->names[k]) == 0) on = false;
            adw_switch_row_set_active(ADW_SWITCH_ROW(d->switches[k]), on);
        }
    }
    gtk_widget_set_visible(w.devices_none, n == 0);
}

static void show_ai(const tr_jv_t *root) {
    static const char *const states[][2] = {
        { "waiting", "Waiting to be allowed" }, { "active", "Active" },
        { "yielding", "Paused while a person uses the computer" }, { "paused", "Paused" },
    };
    const char *mode = tr_jv_str(tr_jv_get(root, "mode"), "off");
    for (guint i = 0; i < G_N_ELEMENTS(ai_modes); ++i)
        if (strcmp(ai_modes[i], mode) == 0) adw_combo_row_set_selected(ADW_COMBO_ROW(w.ai_mode), i);

    const tr_jv_t *session = tr_jv_get(root, "session");
    bool active = tr_jv_is_obj(session);
    if (active) {
        const char *state = tr_jv_str(tr_jv_get(session, "state"), "");
        for (size_t i = 0; i < G_N_ELEMENTS(states); ++i)
            if (strcmp(states[i][0], state) == 0) state = states[i][1];
        char *time = duration(tr_jv_i64(tr_jv_get(session, "seconds"), 0));
        const char *text = tr_jv_str(tr_jv_get(session, "text"), "");
        char *subtitle = g_strdup_printf("%s, %s%s%s", state, time, *text ? "\n" : "", text);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(w.ai_session),
                                      tr_jv_str(tr_jv_get(session, "name"), "AI"));
        adw_action_row_set_subtitle(ADW_ACTION_ROW(w.ai_session), subtitle);
        g_free(subtitle);
        g_free(time);
    } else {
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(w.ai_session), "No AI is using this computer");
        adw_action_row_set_subtitle(ADW_ACTION_ROW(w.ai_session), "");
    }
    gtk_widget_set_visible(w.ai_stop, active);

    const tr_jv_t *log = tr_jv_get(root, "log");
    size_t n = tr_jv_len(log), first = n > ACTIVITY_MAX ? n - ACTIVITY_MAX : 0;
    const tr_jv_t *last = tr_jv_at(log, n ? n - 1 : 0);
    char *key = g_strdup_printf("%zu %" G_GINT64_FORMAT " %s", n, tr_jv_i64(tr_jv_get(last, "time"), 0),
                                tr_jv_str(tr_jv_get(last, "text"), ""));
    if (!rows_changed(w.activity, w.activity_rows, &w.activity_key, key)) return;
    for (size_t i = n; i-- > first;) {
        const tr_jv_t *entry = tr_jv_at(log, i);
        const char *event = tr_jv_str(tr_jv_get(entry, "event"), "");
        const char *text = tr_jv_str(tr_jv_get(entry, "text"), "");
        GDateTime *time = g_date_time_new_from_unix_local(tr_jv_i64(tr_jv_get(entry, "time"), 0));
        char *when = time ? g_date_time_format(time, "%x %X") : g_strdup("");
        char *subtitle = g_strdup_printf("%s, %s (%s)%s%s", when, tr_jv_str(tr_jv_get(entry, "name"), ""),
                                         tr_jv_str(tr_jv_get(entry, "address"), ""), *text ? ", " : "",
                                         *text ? event : "");
        GtkWidget *row = text_row(*text ? text : event, subtitle);
        add(w.activity, row);
        g_ptr_array_add(w.activity_rows, row);
        g_free(subtitle);
        g_free(when);
        if (time) g_date_time_unref(time);
    }
    if (!n) {
        GtkWidget *row = text_row("Nothing yet", "");
        add(w.activity, row);
        g_ptr_array_add(w.activity_rows, row);
    }
}

static void on_peer(GtkButton *button, gpointer unused);

static int peer_action(const tr_panel_peer_t *peer) {
    return peer->online && peer->url[0] ? 1 : !peer->online && peer->can_wake ? 2 : 0;
}

static void show_peers(void) {
    tr_panel_state_t *st = &w.p.state;
    int64_t now = tr_panel_monotonic_ms();
    GString *key = g_string_new(NULL);
    for (size_t i = 0; i < st->peer_count; ++i)
        g_string_append_printf(key, "|%s %d", st->peers[i].id, peer_action(&st->peers[i]));
    bool fresh = rows_changed(w.peers, w.peer_rows, &w.peers_key, g_string_free(key, FALSE));
    for (size_t i = 0; i < st->peer_count; ++i) {
        tr_panel_peer_t *peer = &st->peers[i];
        int action = peer_action(peer);
        if (fresh) {
            GtkWidget *row = text_row(peer->hostname, "");
            adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("computer-symbolic"));
            if (action) {
                GtkWidget *button = row_button(row, "", G_CALLBACK(on_peer), NULL);
                g_object_set_data_full(G_OBJECT(button), "id", g_strdup(peer->id), g_free);
                g_object_set_data(G_OBJECT(row), "button", button);
            }
            add(w.peers, row);
            g_ptr_array_add(w.peer_rows, row);
        }
        GtkWidget *row = w.peer_rows->pdata[i], *button = g_object_get_data(G_OBJECT(row), "button");
        char *status;
        if (peer->wake_feedback[0] && now < peer->wake_feedback_until_ms) status = g_strdup(peer->wake_feedback);
        else if (peer->incoming) status = g_strdup("Connected to this computer");
        else if (peer->online && peer->latency_ms >= 0) status = g_strdup_printf("Online, %d ms", peer->latency_ms);
        else if (peer->online) status = g_strdup("Online");
        else if (peer->last_seen_epoch > 0) {
            char *time = duration(g_get_real_time() / G_USEC_PER_SEC - peer->last_seen_epoch);
            status = g_strdup_printf("Offline, last seen %s ago", time);
            g_free(time);
        } else status = g_strdup("Offline");
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), status);
        g_free(status);
        if (button) {
            bool busy = now < (action == 1 ? peer->connecting_until_ms : peer->waking_until_ms);
            gtk_button_set_label(GTK_BUTTON(button), action == 1 ? (busy ? "Opening" : "Connect")
                                                                 : (busy ? "Waking" : "Wake"));
            gtk_widget_set_sensitive(button, !busy);
        }
    }
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(w.peers_none),
                                  st->peers_scanning || !w.loaded ? "Looking for devices" : "No other computer with TailRemote is online");
    gtk_widget_set_visible(w.peers_none, st->peer_count == 0);
}

void tr_panel_relayout(tr_wl_panel_t *p) {
    (void)p;
    show_peers();
}

static void show_state(void) {
    tr_panel_state_t *st = &w.p.state;
    bool off = w.loaded && !st->host_running;
    for (size_t i = 0; i < G_N_ELEMENTS(w.banner); ++i) adw_banner_set_revealed(ADW_BANNER(w.banner[i]), off);
    set_text(w.name, st->hostname);
    set_text(w.status, !w.loaded ? "Checking" : off ? "Off. Other devices cannot connect."
                       : st->network_error[0] ? st->network_error : "Ready. Your devices can connect.");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(w.url), st->url[0] ? st->url : "Tailscale is not connected");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(w.tailnet), st->url[0] ? st->url : "Tailscale is not connected");
    gtk_widget_set_sensitive(w.url_actions, st->url[0] != '\0');
    gtk_widget_set_visible(w.qr, st->qr_valid && !off);
    gtk_widget_queue_draw(w.qr);

    adw_switch_row_set_active(ADW_SWITCH_ROW(w.login), st->launch_at_login);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(w.sharing), off ? "Off" : "On");
    gtk_button_set_label(GTK_BUTTON(w.sharing_button), off ? "Start" : "Stop");
    for (size_t i = 0; i < w.host_group_count; ++i) gtk_widget_set_sensitive(w.host_groups[i], st->host_running);

    adw_switch_row_set_active(ADW_SWITCH_ROW(w.direct), st->direct_enabled);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(w.direct),
                                st->direct_error[0] ? st->direct_error
                                                    : "Devices on this network or a VPN connect with the link below, "
                                                      "without Tailscale. Anyone with the link can connect.");
    char port[8];
    snprintf(port, sizeof(port), "%u", (unsigned)st->direct_port);
    show_entry(w.direct_port, &w.port_shown, port);
    bool link = st->direct_enabled && st->direct_url[0];
    adw_action_row_set_subtitle(ADW_ACTION_ROW(w.direct_link), st->direct_url);
    gtk_widget_set_visible(w.direct_link, link);
    gtk_widget_set_visible(w.direct_token, link);
    gtk_widget_set_visible(w.direct_address, link && st->direct_addr_count > 1);
    const char *addresses[9] = { 0 };
    for (size_t i = 0; i < st->direct_addr_count && i < 8; ++i) addresses[i] = st->direct_addrs[i];
    char *joined = g_strjoinv(" ", (char **)addresses);
    if (g_strcmp0(joined, w.addresses_shown) != 0) {
        GtkStringList *model = gtk_string_list_new(addresses);
        adw_combo_row_set_model(ADW_COMBO_ROW(w.direct_address), G_LIST_MODEL(model));
        g_object_unref(model);
        g_free(w.addresses_shown);
        w.addresses_shown = g_strdup(joined);
    }
    g_free(joined);
    adw_combo_row_set_selected(ADW_COMBO_ROW(w.direct_address), (guint)st->direct_addr_index);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(w.version), st->version);
    show_peers();
}

static void show_settings(const tr_jv_t *settings) {
    for (size_t i = 0; i < G_N_ELEMENTS(switches); ++i)
        adw_switch_row_set_active(ADW_SWITCH_ROW(switches[i].row),
                                  tr_jv_bool(tr_jv_get(settings, switches[i].key), false));
    for (size_t i = 0; i < G_N_ELEMENTS(limits); ++i)
        show_limit(&limits[i], (int)tr_jv_i64(tr_jv_get(settings, limits[i].key), limits[i].shown));
    show_entry(w.origins, &w.origins_shown, tr_jv_str(tr_jv_get(settings, "agentsOrigins"), ""));
}

static void finish_job(gpointer data) {
    job_t *job = data;
    if (job->kind == JOB_REFRESH) {
        w.reading = false;
        if (job->ok && job->gen == w.gen) {
            w.syncing = true;
            w.loaded = true;
            tr_panel_merge_live_state(&w.p.state, job->state);
            if (!job->state->host_running) w.p.state.ai_session[0] = '\0';
            show_state();
            if (job->settings) show_settings(job->settings);
            show_connected(job->settings, tr_jv_get(job->devices, "devices"));
            if (job->devices) show_devices(job->devices);
            if (job->ai) show_ai(job->ai);
            w.syncing = false;
        } else if (job->ok) {
            refresh();
        }
    } else {
        if (!job->ok) toast(job->error);
        /* Also puts a refused switch back. The last change of a quick series is the one that counts. */
        refresh();
    }
    free_job(job);
}

/* ---- actions ---- */

static void on_peer(GtkButton *button, gpointer unused) {
    (void)unused;
    const char *id = g_object_get_data(G_OBJECT(button), "id");
    for (size_t i = 0; i < w.p.state.peer_count; ++i) {
        if (strcmp(w.p.state.peers[i].id, id) != 0) continue;
        tr_panel_action_peer_click(&w.p, (int)i);
        break;
    }
    show_peers();
}

static void on_connect(void) {
    char *text = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(w.address))));
    if (!*text) {
        gtk_widget_grab_focus(w.address);
    } else {
        int peer = -1;
        for (size_t i = 0; i < w.p.state.peer_count; ++i) {
            const tr_panel_peer_t *q = &w.p.state.peers[i];
            if (g_ascii_strcasecmp(q->hostname, text) == 0 || g_ascii_strcasecmp(q->dns, text) == 0 ||
                strcmp(q->ipv4, text) == 0)
                peer = (int)i;
        }
        if (peer >= 0 && peer_action(&w.p.state.peers[peer])) {
            tr_panel_action_peer_click(&w.p, peer);
            show_peers();
        } else if (peer >= 0) {
            toast("This device is offline.");
        } else {
            char *url = strstr(text, "://") ? g_strdup(text)
                                            : g_strdup_printf("https://%s%s", text, strchr(text, ':') ? "" : ":7443");
            if (!tr_panel_launch_peer_url(url)) toast("This is not a valid computer name or link.");
            g_free(url);
        }
    }
    g_free(text);
}

static void on_copy(GtkButton *button, const char *text) {
    if (!*text) return;
    gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(button)), text);
    toast("Copied");
}

static void draw_qr(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer code) {
    (void)area;
    const uint8_t *qr = code;
    int n = miniqr_getSize(qr);
    if (n <= 0) return;
    /* A reader needs a white border of four modules, also in the dark style. */
    double side = MIN(width, height), unit = side / (n + 8);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, (width - side) / 2, (height - side) / 2, side, side);
    cairo_fill(cr);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
    cairo_set_source_rgb(cr, 0, 0, 0);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            if (miniqr_getModule(qr, x, y))
                cairo_rectangle(cr, (width - side) / 2 + (x + 4) * unit, (height - side) / 2 + (y + 4) * unit, unit, unit);
    cairo_fill(cr);
}

static GtkWidget *qr_code(const uint8_t *code, int size) {
    GtkWidget *area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), size);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), size);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw_qr, (gpointer)code, NULL);
    gtk_widget_set_halign(area, GTK_ALIGN_CENTER);
    gtk_accessible_update_property(GTK_ACCESSIBLE(area), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   "QR code of the address", -1);
    return area;
}

/* An address with a copy button, and a QR code for a phone. */
static GtkWidget *link_row(const char *title, const char *text, const uint8_t *code, GtkWidget **actions) {
    GtkWidget *row = text_row(title, "");
    adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(row), TRUE);
    gtk_widget_add_css_class(row, "property");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *copy = gtk_button_new_from_icon_name("edit-copy-symbolic");
    gtk_widget_set_tooltip_text(copy, "Copy");
    gtk_widget_add_css_class(copy, "flat");
    gtk_widget_set_valign(copy, GTK_ALIGN_CENTER);
    g_signal_connect(copy, "clicked", G_CALLBACK(on_copy), (gpointer)text);
    gtk_box_append(GTK_BOX(box), copy);
    if (code) {
        GtkWidget *menu = gtk_menu_button_new(), *popover = gtk_popover_new();
        gtk_menu_button_set_label(GTK_MENU_BUTTON(menu), "QR code");
        gtk_widget_set_valign(menu, GTK_ALIGN_CENTER);
        gtk_popover_set_child(GTK_POPOVER(popover), qr_code(code, 220));
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(menu), popover);
        gtk_box_append(GTK_BOX(box), menu);
    }
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), box);
    if (actions) *actions = box;
    return row;
}

static void on_switch(GtkWidget *row, GParamSpec *spec, const char *key) {
    (void)spec;
    if (w.syncing) return;
    post("/api/settings", g_strdup_printf("{\"%s\":%s}", key,
                                          adw_switch_row_get_active(ADW_SWITCH_ROW(row)) ? "true" : "false"));
}

static void on_limit(GtkWidget *row, GParamSpec *spec, limit_t *l) {
    (void)spec;
    guint i = adw_combo_row_get_selected(ADW_COMBO_ROW(row));
    if (w.syncing || i >= (guint)l->value_count || l->values[i] == l->shown) return;
    l->shown = l->values[i];
    post("/api/settings", g_strdup_printf("{\"%s\":%d}", l->key, l->shown));
}

static void on_login(GtkWidget *row) {
    if (w.syncing) return;
    job_t *job = g_new0(job_t, 1);
    job->kind = JOB_AUTOSTART;
    job->on = adw_switch_row_get_active(ADW_SWITCH_ROW(row));
    start_job(job);
}

static void on_start(void) { set_service(true); }

static void on_stop_answer(AdwAlertDialog *dialog, const char *answer) {
    (void)dialog;
    if (strcmp(answer, "stop") == 0) set_service(false);
}

static void on_sharing(void) {
    if (!w.p.state.host_running) {
        set_service(true);
        return;
    }
    AdwDialog *dialog = adw_alert_dialog_new("Stop sharing this computer?",
                                             "Connected devices are disconnected. No device can connect until "
                                             "sharing is started again on this computer.");
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", "Cancel", "stop", "Stop sharing", NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "stop", ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    g_signal_connect(dialog, "response", G_CALLBACK(on_stop_answer), NULL);
    adw_dialog_present(dialog, w.window);
}

static void on_direct(GtkWidget *row) {
    if (w.syncing) return;
    post("/api/direct", g_strdup_printf("{\"enabled\":%s}",
                                        adw_switch_row_get_active(ADW_SWITCH_ROW(row)) ? "true" : "false"));
}

static void on_direct_port(GtkWidget *row) {
    char *end = NULL;
    const char *text = gtk_editable_get_text(GTK_EDITABLE(row));
    long port = strtol(text, &end, 10);
    if (!*text || *end || port > 65535 || !tr_settings_is_valid_direct_port((int)port, w.p.state.host_port)) {
        toast("The port must be from 1024 to 65535, and not 7443 or 17581.");
        return;
    }
    g_free(w.port_shown);
    w.port_shown = g_strdup(text);
    post("/api/direct", g_strdup_printf("{\"port\":%ld}", port));
}

static void on_direct_address(GtkWidget *row) {
    guint i = adw_combo_row_get_selected(ADW_COMBO_ROW(row));
    if (w.syncing || i >= w.p.state.direct_addr_count) return;
    w.p.state.direct_addr_index = i;
    tr_panel_update_direct_url_and_qr(&w.p.state);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(w.direct_link), w.p.state.direct_url);
}

static void on_direct_token(void) { post("/api/direct", g_strdup("{\"rotate\":true}")); }

static void on_ai_mode(GtkWidget *row) {
    guint i = adw_combo_row_get_selected(ADW_COMBO_ROW(row));
    if (!w.syncing && i < G_N_ELEMENTS(ai_modes)) post_text("/api/ai", "mode", ai_modes[i]);
}

/* Origins as the host compares them: lower case, one space between, no slash at the end. */
static void on_origins(GtkWidget *row) {
    char *lower = g_ascii_strdown(gtk_editable_get_text(GTK_EDITABLE(row)), -1);
    char **parts = g_strsplit_set(lower, " \t\n,", -1);
    GString *all = g_string_new(NULL);
    for (char **part = parts; *part; ++part) {
        size_t n = strlen(*part);
        while (n && (*part)[n - 1] == '/') (*part)[--n] = '\0';
        if (n) g_string_append_printf(all, "%s%s", all->len ? " " : "", *part);
    }
    g_free(w.origins_shown);
    w.origins_shown = g_strdup(all->str);
    gtk_editable_set_text(GTK_EDITABLE(row), all->str);
    post_text("/api/settings", "agentsOrigins", all->str);
    g_string_free(all, TRUE);
    g_strfreev(parts);
    g_free(lower);
}

static void on_source(void) {
    tr_panel_open_default_browser("https://github.com/bangmaple/tailremote");
}

static void on_settings(void) { adw_navigation_view_push_by_tag(ADW_NAVIGATION_VIEW(w.nav), "settings"); }

/* ---- building the window ---- */

static GtkWidget *host_group(const char *title, const char *description) {
    GtkWidget *g = group(title, description);
    g_assert(w.host_group_count < G_N_ELEMENTS(w.host_groups));
    return w.host_groups[w.host_group_count++] = g;
}

static GtkWidget *limit_row(limit_t *l) {
    l->row = plain(adw_combo_row_new(), l->title);
    l->shown = l->options[0];
    show_limit(l, l->options[0]);
    g_signal_connect(l->row, "notify::selected", G_CALLBACK(on_limit), l);
    return l->row;
}

static void add_page(GtkWidget *stack, const char *name, const char *title, GtkWidget **groups) {
    GtkWidget *page = adw_preferences_page_new();
    for (; *groups; ++groups) adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(*groups));
    gtk_stack_add_titled(GTK_STACK(stack), page, name, title);
}

static GtkWidget *entry_row(const char *title, GCallback apply) {
    GtkWidget *row = plain(adw_entry_row_new(), title);
    adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(row), TRUE);
    g_signal_connect(row, "apply", apply, NULL);
    return row;
}

static AdwNavigationPage *framed(int i, const char *title, const char *tag, GtkWidget *content, GtkWidget *end) {
    GtkWidget *view = adw_toolbar_view_new(), *header = adw_header_bar_new();
    if (end) adw_header_bar_pack_end(ADW_HEADER_BAR(header), end);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
    w.banner[i] = adw_banner_new("TailRemote is off, so no device can connect to this computer.");
    adw_banner_set_button_label(ADW_BANNER(w.banner[i]), "Start");
    g_signal_connect(w.banner[i], "button-clicked", G_CALLBACK(on_start), NULL);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), w.banner[i]);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), content);
    return adw_navigation_page_new_with_tag(view, title, tag);
}

static GtkWidget *scrolled(GtkWidget *child, int width) {
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), child);
    gtk_widget_set_hexpand(scroll, width == 0);
    if (width) gtk_widget_set_size_request(scroll, width, -1);
    return scroll;
}

static GtkWidget *column(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 18);
    gtk_widget_set_margin_top(box, 18);
    gtk_widget_set_margin_bottom(box, 18);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 18);
    return box;
}

static AdwNavigationPage *home_page(void) {
    GtkWidget *mine = column(), *head = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    w.name = gtk_label_new("");
    gtk_widget_add_css_class(w.name, "title-2");
    gtk_label_set_ellipsize(GTK_LABEL(w.name), PANGO_ELLIPSIZE_END);
    w.status = gtk_label_new("");
    gtk_widget_add_css_class(w.status, "dim-label");
    gtk_label_set_wrap(GTK_LABEL(w.status), TRUE);
    gtk_label_set_xalign(GTK_LABEL(w.name), 0);
    gtk_label_set_xalign(GTK_LABEL(w.status), 0);
    gtk_box_append(GTK_BOX(head), w.name);
    gtk_box_append(GTK_BOX(head), w.status);
    gtk_box_append(GTK_BOX(mine), head);
    GtkWidget *address = group("", NULL);
    add(address, w.url = link_row("Address", w.p.state.url, NULL, &w.url_actions));
    gtk_box_append(GTK_BOX(mine), address);
    gtk_box_append(GTK_BOX(mine), w.qr = qr_code(w.p.state.qr_buf, 168));
    w.connected = group("Connected now", NULL);
    add(w.connected, w.connected_none = text_row("No device is connected", ""));
    gtk_box_append(GTK_BOX(mine), w.connected);

    GtkWidget *others = column(), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *title = gtk_label_new("Control another computer");
    gtk_widget_add_css_class(title, "title-2");
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_box_append(GTK_BOX(others), title);
    w.address = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(w.address), "Computer name or link");
    gtk_accessible_update_property(GTK_ACCESSIBLE(w.address), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   "Computer name or link", -1);
    gtk_widget_set_hexpand(w.address, TRUE);
    g_signal_connect(w.address, "activate", G_CALLBACK(on_connect), NULL);
    GtkWidget *connect = gtk_button_new_with_label("Connect");
    gtk_widget_add_css_class(connect, "suggested-action");
    g_signal_connect(connect, "clicked", G_CALLBACK(on_connect), NULL);
    gtk_box_append(GTK_BOX(line), w.address);
    gtk_box_append(GTK_BOX(line), connect);
    gtk_box_append(GTK_BOX(others), line);
    w.peers = group("My devices", NULL);
    add(w.peers, w.peers_none = text_row("Looking for devices", ""));
    gtk_box_append(GTK_BOX(others), w.peers);

    GtkWidget *both = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(both), scrolled(mine, 340));
    gtk_box_append(GTK_BOX(both), gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    gtk_box_append(GTK_BOX(both), scrolled(others, 0));
    GtkWidget *gear = gtk_button_new_from_icon_name("emblem-system-symbolic");
    gtk_widget_set_tooltip_text(gear, "Settings");
    g_signal_connect(gear, "clicked", G_CALLBACK(on_settings), NULL);
    return framed(0, "TailRemote", "home", both, gear);
}

static AdwNavigationPage *settings_page(void) {
    GtkWidget *stack = gtk_stack_new();
    gtk_widget_set_hexpand(stack, TRUE);

    GtkWidget *general = group("General", NULL);
    w.login = plain(adw_switch_row_new(), "Start at login");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(w.login), "This computer can be reached as soon as you sign in.");
    g_signal_connect(w.login, "notify::active", G_CALLBACK(on_login), NULL);
    add(general, w.login);
    w.sharing = text_row("Share this computer", "");
    w.sharing_button = row_button(w.sharing, "Stop", G_CALLBACK(on_sharing), NULL);
    add(general, w.sharing);
    add_page(stack, "general", "General", (GtkWidget *[]){ general, NULL });

    GtkWidget *allowed = host_group("Connected devices may use",
                                    "Changes are saved at once and apply to devices that are connected now.");
    for (size_t i = 0; i < G_N_ELEMENTS(switches); ++i) {
        switches[i].row = plain(adw_switch_row_new(), switches[i].title);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(switches[i].row), switches[i].help);
        g_signal_connect(switches[i].row, "notify::active", G_CALLBACK(on_switch), (gpointer)switches[i].key);
        add(allowed, switches[i].row);
    }
    GtkWidget *connections = host_group("Connections", "A new device past the limit disconnects the oldest one.");
    add(connections, limit_row(&limits[LIMIT_VIEWERS]));
    add(connections, limit_row(&limits[LIMIT_SILENT]));
    add_page(stack, "security", "Security", (GtkWidget *[]){ allowed, connections, NULL });

    w.devices = host_group("Limits for one device",
                           "Open a device to choose what it may use. What is off under Security stays off for every device.");
    add(w.devices, w.devices_none = text_row("No device has connected yet", ""));
    add_page(stack, "devices", "Devices", (GtkWidget *[]){ w.devices, NULL });

    GtkWidget *tailscale = host_group("Tailscale", "Only devices in your tailnet can open this address.");
    add(tailscale, w.tailnet = link_row("Address", w.p.state.url, w.p.state.qr_buf, NULL));
    GtkWidget *direct = host_group("Direct Network", NULL);
    w.direct = plain(adw_switch_row_new(), "Direct Network");
    g_signal_connect(w.direct, "notify::active", G_CALLBACK(on_direct), NULL);
    add(direct, w.direct);
    add(direct, w.direct_port = entry_row("Port", G_CALLBACK(on_direct_port)));
    gtk_editable_set_max_width_chars(GTK_EDITABLE(w.direct_port), 5);
    w.direct_address = plain(adw_combo_row_new(), "Network address of this computer");
    g_signal_connect(w.direct_address, "notify::selected", G_CALLBACK(on_direct_address), NULL);
    add(direct, w.direct_address);
    add(direct, w.direct_link = link_row("Link", w.p.state.direct_url, w.p.state.direct_qr_buf, NULL));
    w.direct_token = text_row("New link", "The old link stops working.");
    row_button(w.direct_token, "Make a new link", G_CALLBACK(on_direct_token), NULL);
    add(direct, w.direct_token);
    add_page(stack, "network", "Network", (GtkWidget *[]){ tailscale, direct, NULL });

    GtkWidget *picture = host_group("Picture limits", "The most a device can ask for. Applies the next time a "
                                                      "device connects or changes its quality.");
    add(picture, limit_row(&limits[LIMIT_FPS]));
    add(picture, limit_row(&limits[LIMIT_BITRATE]));
    add_page(stack, "display", "Display", (GtkWidget *[]){ picture, NULL });

    GtkWidget *ai = host_group("AI control", "Lets an AI see and use this computer.");
    w.ai_mode = plain(adw_combo_row_new(), "AI control");
    GtkStringList *modes = gtk_string_list_new((const char *[]){ "Off", "Ask", "On", NULL });
    adw_combo_row_set_model(ADW_COMBO_ROW(w.ai_mode), G_LIST_MODEL(modes));
    g_object_unref(modes);
    g_signal_connect(w.ai_mode, "notify::selected", G_CALLBACK(on_ai_mode), NULL);
    add(ai, w.ai_mode);
    w.ai_session = text_row("No AI is using this computer", "");
    w.ai_stop = row_button(w.ai_session, "Stop", G_CALLBACK(on_ai_stop), NULL);
    add(ai, w.ai_session);
    GtkWidget *agents = host_group("AI agents on other computers",
                                   "Addresses of TailRemote pages that may read, start and type into agents here, "
                                   "separated by spaces. Example: https://laptop.example.ts.net:7443");
    add(agents, w.origins = entry_row("Allowed page addresses", G_CALLBACK(on_origins)));
    w.activity = host_group("Activity", NULL);
    add_page(stack, "ai", "AI", (GtkWidget *[]){ ai, agents, w.activity, NULL });

    GtkWidget *about = group("About", NULL);
    add(about, w.version = text_row("Version", ""));
    GtkWidget *source = text_row("Source code", "GNU Affero General Public License 3.0");
    row_button(source, "Open", G_CALLBACK(on_source), NULL);
    add(about, source);
    add_page(stack, "about", "About", (GtkWidget *[]){ about, NULL });

    GtkWidget *sidebar = gtk_stack_sidebar_new(), *both = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_stack_sidebar_set_stack(GTK_STACK_SIDEBAR(sidebar), GTK_STACK(stack));
    gtk_widget_set_size_request(sidebar, 170, -1);
#if GTK_CHECK_VERSION(4, 18, 0)
    /* By default Tab walks down the names and changes the page, so the keyboard never gets into one. */
    GtkWidget *names = gtk_widget_get_first_child(sidebar);
    while (names && !GTK_IS_LIST_BOX(names)) names = gtk_widget_get_first_child(names);
    if (names) gtk_list_box_set_tab_behavior(GTK_LIST_BOX(names), GTK_LIST_TAB_ITEM);
#endif
    gtk_box_append(GTK_BOX(both), sidebar);
    gtk_box_append(GTK_BOX(both), stack);
    return framed(1, "Settings", "settings", both, NULL);
}

static gboolean on_tick(gpointer unused) {
    (void)unused;
    int64_t now = tr_panel_monotonic_ms();
    tr_panel_poll_wake_result(&w.p, now);
    tr_panel_poll_peer_probe_result(&w.p);
    show_peers();
    if (gtk_window_is_suspended(GTK_WINDOW(w.window))) return G_SOURCE_CONTINUE;
    if (now >= w.p.next_probe_ms) tr_panel_start_peer_probe_async(&w.p);
    if (++w.ticks % REFRESH_TICKS == 0) refresh();
    return G_SOURCE_CONTINUE;
}

/* The desktop finds the icon and the name through StartupWMClass in tailremote.desktop.
 * GTK sets the application's own id while it shows the window, so this comes after that. */
static void on_map(GtkWidget *window) {
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    if (GDK_IS_WAYLAND_TOPLEVEL(surface))
        gdk_wayland_toplevel_set_application_id(GDK_WAYLAND_TOPLEVEL(surface), "tailremote");
}

static void on_activate(GtkApplication *app) {
    if (w.window) {
        gtk_window_present(GTK_WINDOW(w.window));
        return;
    }
    w.connected_rows = g_ptr_array_new();
    w.activity_rows = g_ptr_array_new();
    w.device_rows = g_ptr_array_new();
    w.peer_rows = g_ptr_array_new();
    w.jobs = g_thread_pool_new(run_job, NULL, 1, FALSE, NULL);

    w.syncing = true;
    w.window = adw_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(w.window), "TailRemote");
    gtk_window_set_icon_name(GTK_WINDOW(w.window), "tailremote");
    gtk_window_set_default_size(GTK_WINDOW(w.window), 900, 640);
    gtk_widget_set_size_request(w.window, 720, 420);
    w.nav = adw_navigation_view_new();
    adw_navigation_view_add(ADW_NAVIGATION_VIEW(w.nav), home_page());
    adw_navigation_view_add(ADW_NAVIGATION_VIEW(w.nav), settings_page());
    w.toasts = adw_toast_overlay_new();
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(w.toasts), w.nav);
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(w.window), w.toasts);
    g_signal_connect_after(w.window, "map", G_CALLBACK(on_map), NULL);
    show_state();
    gtk_widget_set_visible(w.ai_stop, FALSE);
    w.syncing = false;

    refresh();
    g_timeout_add_seconds(1, on_tick, NULL);
    gtk_window_present(GTK_WINDOW(w.window));
}

int main(int argc, char **argv) {
    w.p.cfg.host_port = 7442;
    if (argc == 3 && strcmp(argv[1], "--port") == 0) w.p.cfg.host_port = (uint16_t)atoi(argv[2]);
    w.p.wake_evfd = -1;
    w.p.probe_mu_init = pthread_mutex_init(&w.p.probe_mu, NULL) == 0;
    w.p.wake_mu_init = pthread_mutex_init(&w.p.wake_mu, NULL) == 0;
    tr_panel_init_state_defaults(&w.p.state);

    AdwApplication *app = adw_application_new("com.tailremote.TailRemote", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    int status = g_application_run(G_APPLICATION(app), 1, argv);
    /* A change made right before closing still reaches the host. */
    if (w.jobs) g_thread_pool_free(w.jobs, FALSE, TRUE);
    atomic_store(&w.p.probe_stop, true);
    return status;
}
