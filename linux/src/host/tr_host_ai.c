#include "tr_host_ai.h"
#include "tr_settings.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TR_AI_STEP_MS  5000u
#define TR_AI_YIELD_MS 3000u
#define TR_AI_ASK_MS   120000u
#define TR_AI_LOG_MAX  (1 << 20)
#define TR_AI_LOG_SHOWN 200

enum { ASK_PENDING, ASK_ALLOW, ASK_DENY };

/* input_mu is taken before mu. It is held while the AI's input is injected or released. */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t input_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t step_cv;
static bool step_thread_started;
static atomic_uint_fast64_t clock_skew;

static struct {
    tr_ai_mode_t mode;
    bool session, allowed, held;
    bool paused; /* outlives the session, or an AI could shake off a pause by connecting again */
    char id[40], name[TR_AI_NAME_CAP], address[64];
    tr_input_t *input;
    uint64_t started_ms, person_ms, step_ms, step_until_ms;
    char text[801];
    bool has_x, has_y;
    double x, y;
    char ask_id[33], ask_text[1201];
    uint64_t ask_ms;
    int ask_answer;
} ai;

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u + atomic_load(&clock_skew);
}

void tr_ai_advance_clock(uint64_t ms) {
    atomic_fetch_add(&clock_skew, ms);
}

const char *tr_ai_mode_name(tr_ai_mode_t mode) {
    return mode == TR_AI_ON ? "on" : mode == TR_AI_ASK ? "ask" : "off";
}

bool tr_ai_parse_mode(const char *text, tr_ai_mode_t *out) {
    for (int m = TR_AI_OFF; text && m <= TR_AI_ON; ++m) {
        if (!strcmp(text, tr_ai_mode_name((tr_ai_mode_t)m))) {
            *out = (tr_ai_mode_t)m;
            return true;
        }
    }
    return false;
}

void tr_ai_load(void) {
    tr_ai_mode_t mode = TR_AI_OFF;
    char saved[8] = "";
    tr_settings_load_ai_mode(saved, sizeof(saved));
    (void)tr_ai_parse_mode(saved, &mode);
    pthread_mutex_lock(&mu);
    ai.mode = mode;
    pthread_mutex_unlock(&mu);
}

tr_ai_mode_t tr_ai_mode(void) {
    pthread_mutex_lock(&mu);
    tr_ai_mode_t mode = ai.mode;
    pthread_mutex_unlock(&mu);
    return mode;
}

/* Decodes one code point; returns its length, or 0 when the bytes are not valid UTF-8. */
static size_t utf8_next(const unsigned char *p, uint32_t *cp) {
    size_t n = p[0] < 0x80 ? 1 : (p[0] & 0xE0) == 0xC0 ? 2 : (p[0] & 0xF0) == 0xE0 ? 3
             : (p[0] & 0xF8) == 0xF0 ? 4 : 0;
    if (!n) return 0;
    *cp = n == 1 ? p[0] : p[0] & (0x7Fu >> n);
    for (size_t i = 1; i < n; ++i) {
        if ((p[i] & 0xC0) != 0x80) return 0;
        *cp = (*cp << 6) | (p[i] & 0x3Fu);
    }
    static const uint32_t least[5] = { 0, 0, 0x80, 0x800, 0x10000 };
    if (*cp < least[n] || *cp > 0x10FFFF || (*cp >= 0xD800 && *cp <= 0xDFFF)) return 0;
    return n;
}

/* Controls, line separators and the marks that reorder or hide text. */
static bool is_control(uint32_t cp) {
    return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0xAD || cp == 0x061C || cp == 0x180E ||
           (cp >= 0x200B && cp <= 0x200F && cp != 0x200D) || (cp >= 0x2028 && cp <= 0x202E) ||
           (cp >= 0x2060 && cp <= 0x206F) || cp == 0xFEFF || (cp >= 0xFFF9 && cp <= 0xFFFB) ||
           (cp >= 0xE0000 && cp <= 0xE007F);
}

bool tr_ai_text(const char *in, size_t max_chars, bool printable, char *out, size_t cap) {
    if (!in || !out || cap == 0) return false;
    const unsigned char *p = (const unsigned char *)in;
    size_t used = 0, chars = 0;
    while (*p) {
        uint32_t cp;
        size_t n = utf8_next(p, &cp);
        if (!n || ++chars > max_chars) return false;
        if (is_control(cp)) {
            if (printable) return false;
        } else {
            if (used + n >= cap) return false;
            memcpy(out + used, p, n);
            used += n;
        }
        p += n;
    }
    out[used] = '\0';
    return used > 0;
}

static bool log_path(char *out, size_t cap) {
    char settings[PATH_MAX];
    if (!tr_settings_path(settings, sizeof(settings))) return false;
    char *slash = strrchr(settings, '/');
    int n = slash ? snprintf(out, cap, "%.*s/ai-log.jsonl", (int)(slash - settings), settings)
                  : snprintf(out, cap, "ai-log.jsonl");
    return n > 0 && (size_t)n < cap;
}

static void log_locked(const char *event, const char *text) {
    char path[PATH_MAX], old[PATH_MAX + 4];
    if (!log_path(path, sizeof(path))) return;
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size >= TR_AI_LOG_MAX) {
        snprintf(old, sizeof(old), "%s.1", path);
        (void)rename(path, old);
    }
    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_uint(&jb, "time", (uint64_t)time(NULL));
    tr_jb_kv_str(&jb, "name", ai.name);
    tr_jb_kv_str(&jb, "address", ai.address);
    tr_jb_kv_str(&jb, "event", event);
    tr_jb_kv_str(&jb, "text", text ? text : "");
    tr_jb_obj_end(&jb);
    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    int fd = json ? open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600) : -1;
    if (fd >= 0) {
        (void)fchmod(fd, 0600);
        json[len] = '\n'; /* over the terminator */
        if (write(fd, json, len + 1) != (ssize_t)(len + 1)) fprintf(stderr, "ai log: write failed\n");
        close(fd);
    }
    free(json);
}

static tr_ai_state_t state_locked(void) {
    if (!ai.session) return TR_AI_NONE;
    if (!ai.allowed) return TR_AI_WAITING;
    if (ai.paused) return TR_AI_PAUSED;
    if (ai.person_ms && now_ms() - ai.person_ms < TR_AI_YIELD_MS) return TR_AI_YIELDING;
    return TR_AI_ACTIVE;
}

tr_ai_state_t tr_ai_state(void) {
    pthread_mutex_lock(&mu);
    tr_ai_state_t state = state_locked();
    pthread_mutex_unlock(&mu);
    return state;
}

const char *tr_ai_state_name(tr_ai_state_t state) {
    static const char *const names[] = { "waiting", "active", "yielding", "paused", "none" };
    return names[state];
}

/* Call with input_mu held. */
static void release_held(void) {
    pthread_mutex_lock(&mu);
    tr_input_t *in = ai.held ? ai.input : NULL;
    ai.held = false;
    pthread_mutex_unlock(&mu);
    if (in) tr_input_release_all(in);
}

void tr_ai_release(void) {
    pthread_mutex_lock(&mu);
    ai.step_until_ms = 0;
    pthread_mutex_unlock(&mu);
    pthread_mutex_lock(&input_mu);
    release_held();
    pthread_mutex_unlock(&input_mu);
}

/* A button or key the AI holds must not outlive its step. */
static void *step_thread(void *unused) {
    (void)unused;
    pthread_mutex_lock(&mu);
    for (;;) {
        uint64_t now = now_ms();
        if (ai.step_until_ms && now >= ai.step_until_ms) {
            ai.step_until_ms = 0; /* here, so a step opened meanwhile stays open */
            pthread_mutex_unlock(&mu);
            pthread_mutex_lock(&input_mu);
            release_held();
            pthread_mutex_unlock(&input_mu);
            pthread_mutex_lock(&mu);
        } else if (ai.step_until_ms) {
            uint64_t due = ai.step_until_ms - atomic_load(&clock_skew);
            struct timespec ts = { .tv_sec = (time_t)(due / 1000u), .tv_nsec = (long)(due % 1000u) * 1000000L };
            pthread_cond_timedwait(&step_cv, &mu, &ts);
        } else {
            pthread_cond_wait(&step_cv, &mu);
        }
    }
    return NULL;
}

static bool start_step_thread_locked(void) {
    if (step_thread_started) return true;
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&step_cv, &attr);
    pthread_condattr_destroy(&attr);
    pthread_t thread;
    if (pthread_create(&thread, NULL, step_thread, NULL) != 0) return false;
    pthread_detach(thread);
    step_thread_started = true;
    return true;
}

static void clear_session_locked(void) {
    ai.session = ai.allowed = ai.held = false;
    ai.input = NULL;
    ai.person_ms = ai.step_ms = ai.step_until_ms = 0;
    ai.text[0] = ai.ask_id[0] = '\0';
    ai.has_x = ai.has_y = false;
}

void tr_ai_start(const char *session_id, const char *name, const char *address, tr_input_t *input) {
    pthread_mutex_lock(&mu);
    /* A replaced session releases its own keys when its input context is destroyed. */
    if (ai.session) log_locked("end", "");
    clear_session_locked();
    ai.session = true;
    ai.allowed = ai.mode == TR_AI_ON;
    ai.input = input;
    ai.started_ms = now_ms();
    snprintf(ai.id, sizeof(ai.id), "%s", session_id);
    snprintf(ai.name, sizeof(ai.name), "%s", name);
    snprintf(ai.address, sizeof(ai.address), "%s", address);
    log_locked("start", "");
    pthread_mutex_unlock(&mu);
}

void tr_ai_end(const char *session_id) {
    pthread_mutex_lock(&input_mu);
    pthread_mutex_lock(&mu);
    bool mine = ai.session && !strcmp(ai.id, session_id);
    pthread_mutex_unlock(&mu);
    if (mine) {
        release_held();
        pthread_mutex_lock(&mu);
        if (ai.session && !strcmp(ai.id, session_id)) {
            log_locked("end", "");
            clear_session_locked();
        }
        pthread_mutex_unlock(&mu);
    }
    pthread_mutex_unlock(&input_mu);
}

bool tr_ai_session_id(char *out, size_t cap) {
    pthread_mutex_lock(&mu);
    bool has = ai.session;
    snprintf(out, cap, "%s", has ? ai.id : "");
    pthread_mutex_unlock(&mu);
    return has;
}

bool tr_ai_is_owner(const char *session_id, const char *address) {
    pthread_mutex_lock(&mu);
    bool yes = ai.session && session_id && !strcmp(ai.id, session_id) && !strcmp(ai.address, address);
    pthread_mutex_unlock(&mu);
    return yes;
}

bool tr_ai_waiting(const char *session_id) {
    pthread_mutex_lock(&mu);
    /* A session the AI state does not know is not shown anything either. */
    bool waiting = !ai.session || strcmp(ai.id, session_id) || !ai.allowed;
    pthread_mutex_unlock(&mu);
    return waiting;
}

bool tr_ai_input_begin(const char *session_id) {
    pthread_mutex_lock(&input_mu);
    pthread_mutex_lock(&mu);
    bool ok = ai.mode != TR_AI_OFF && state_locked() == TR_AI_ACTIVE && !strcmp(ai.id, session_id) &&
              now_ms() < ai.step_until_ms;
    if (ok) ai.held = true;
    pthread_mutex_unlock(&mu);
    if (!ok) pthread_mutex_unlock(&input_mu);
    return ok;
}

void tr_ai_input_end(void) {
    pthread_mutex_unlock(&input_mu);
}

void tr_ai_person_input(void) {
    pthread_mutex_lock(&mu);
    ai.person_ms = now_ms();
    bool release = ai.held || ai.step_until_ms;
    ai.step_until_ms = 0;
    pthread_mutex_unlock(&mu);
    if (release) tr_ai_release();
}

bool tr_ai_step_open(void) {
    pthread_mutex_lock(&mu);
    bool open = state_locked() == TR_AI_ACTIVE && now_ms() < ai.step_until_ms;
    pthread_mutex_unlock(&mu);
    return open;
}

static bool ask_open_locked(void) {
    return ai.ask_id[0] && ai.ask_answer == ASK_PENDING;
}

static void expire_ask_locked(void) {
    if (!ask_open_locked() || now_ms() - ai.ask_ms < TR_AI_ASK_MS) return;
    ai.ask_answer = ASK_DENY;
    log_locked("deny", ai.ask_text);
}

tr_ai_state_t tr_ai_step(const char *text, const double *x, const double *y) {
    pthread_mutex_lock(&mu);
    tr_ai_state_t state = state_locked();
    expire_ask_locked();
    /* No input while a person is asked: the AI could press Allow itself in a viewer on this screen. */
    if (state == TR_AI_ACTIVE && ask_open_locked()) state = TR_AI_WAITING;
    if (state == TR_AI_ACTIVE && start_step_thread_locked()) {
        /* Long typing renews its step often: one line in the log is enough. */
        bool renewed = !x && !y && now_ms() < ai.step_until_ms && !strcmp(ai.text, text);
        ai.step_ms = now_ms();
        ai.step_until_ms = ai.step_ms + TR_AI_STEP_MS;
        snprintf(ai.text, sizeof(ai.text), "%s", text);
        ai.has_x = x != NULL;
        ai.has_y = y != NULL;
        ai.x = x ? *x : 0;
        ai.y = y ? *y : 0;
        if (!renewed) log_locked("step", text);
        pthread_cond_signal(&step_cv);
    }
    pthread_mutex_unlock(&mu);
    return state;
}

bool tr_ai_ask(const char *text, char *id, size_t cap) {
    uint8_t raw[16];
    if (getrandom(raw, sizeof(raw), 0) != (ssize_t)sizeof(raw)) return false;
    pthread_mutex_lock(&mu);
    expire_ask_locked();
    bool ok = ai.session && ai.allowed && !ask_open_locked();
    if (ok) {
        for (size_t i = 0; i < sizeof(raw); ++i) snprintf(ai.ask_id + 2 * i, 3, "%02x", raw[i]);
        snprintf(ai.ask_text, sizeof(ai.ask_text), "%s", text);
        ai.ask_ms = now_ms();
        ai.ask_answer = ASK_PENDING;
        snprintf(id, cap, "%s", ai.ask_id);
        log_locked("ask", text);
    }
    pthread_mutex_unlock(&mu);
    if (ok) tr_ai_release();
    return ok;
}

const char *tr_ai_answer(const char *id) {
    const char *answer = NULL;
    pthread_mutex_lock(&mu);
    expire_ask_locked();
    if (id && ai.ask_id[0] && !strcmp(ai.ask_id, id)) {
        answer = ai.ask_answer == ASK_PENDING ? "pending" : ai.ask_answer == ASK_ALLOW ? "allow" : "deny";
    }
    pthread_mutex_unlock(&mu);
    return answer;
}

int tr_ai_decide(const char *id, bool allow) {
    int result = 0;
    pthread_mutex_lock(&mu);
    expire_ask_locked();
    if (ai.session && !ai.allowed && !strcmp(ai.id, id)) {
        ai.allowed = allow;
        if (allow) ai.paused = false;
        log_locked(allow ? "allow" : "deny", "");
        result = allow ? 1 : 2;
    } else if (ai.ask_id[0] && ai.ask_answer == ASK_PENDING && !strcmp(ai.ask_id, id)) {
        ai.ask_answer = allow ? ASK_ALLOW : ASK_DENY;
        log_locked(allow ? "allow" : "deny", ai.ask_text);
        result = 1;
    }
    pthread_mutex_unlock(&mu);
    return result;
}

bool tr_ai_pause(bool paused) {
    pthread_mutex_lock(&mu);
    bool has = ai.session;
    bool changed = has && ai.paused != paused;
    if (changed) {
        ai.paused = paused;
        log_locked(paused ? "pause" : "resume", "");
    }
    pthread_mutex_unlock(&mu);
    if (changed && paused) tr_ai_release();
    return has;
}

bool tr_ai_set_mode(tr_ai_mode_t mode) {
    /* Off takes effect even when it cannot be saved. */
    pthread_mutex_lock(&mu);
    if (mode == TR_AI_OFF) {
        ai.mode = mode;
        ai.paused = false;
    }
    pthread_mutex_unlock(&mu);
    if (mode == TR_AI_OFF) tr_ai_release();
    bool saved = tr_settings_save_ai_mode(tr_ai_mode_name(mode));
    if (saved) {
        pthread_mutex_lock(&mu);
        bool changed = ai.mode != mode;
        if (changed) ai.paused = false;
        /* Nobody has allowed a session that started while the mode was On. */
        bool ask = changed && mode == TR_AI_ASK;
        if (ask) ai.allowed = false;
        ai.mode = mode;
        pthread_mutex_unlock(&mu);
        if (ask) tr_ai_release();
    }
    return saved;
}

bool tr_ai_stop(void) {
    pthread_mutex_lock(&mu);
    if (ai.session) log_locked("stop", "");
    pthread_mutex_unlock(&mu);
    return tr_ai_set_mode(TR_AI_OFF);
}

static char *read_log(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return NULL;
    size_t cap = TR_AI_LOG_MAX + 8192, len = 0;
    char *buf = malloc(cap);
    ssize_t n;
    while (buf && len < cap - 1 && (n = read(fd, buf + len, cap - 1 - len)) > 0) len += (size_t)n;
    close(fd);
    if (buf) buf[len] = '\0';
    return buf;
}

/* Writes the last `want` lines of `text`, oldest first. */
static void write_log_lines(tr_jb_t *jb, const char *text, size_t want) {
    if (!text || !want) return;
    const char *start = text + strlen(text);
    for (size_t lines = 0; start > text; --start) {
        if (start[-1] == '\n' && start[0] && ++lines == want) break;
    }
    while (*start) {
        const char *end = strchr(start, '\n');
        size_t len = end ? (size_t)(end - start) : strlen(start);
        tr_jv_t *row = tr_json_parse(start, len);
        if (tr_jv_is_obj(row)) {
            tr_jb_obj_begin(jb);
            tr_jb_kv_int(jb, "time", tr_jv_i64(tr_jv_get(row, "time"), 0));
            static const char *const keys[] = { "name", "address", "event", "text" };
            for (size_t i = 0; i < 4; ++i) tr_jb_kv_str(jb, keys[i], tr_jv_str(tr_jv_get(row, keys[i]), ""));
            tr_jb_obj_end(jb);
        }
        tr_json_free(row);
        start += len + (end ? 1 : 0);
    }
}

static size_t count_lines(const char *text) {
    size_t n = 0;
    for (; text && *text; ++text) n += *text == '\n';
    return n;
}

static void write_log_locked(tr_jb_t *jb) {
    char path[PATH_MAX], old[PATH_MAX + 4];
    tr_jb_kv_arr_begin(jb, "log");
    if (log_path(path, sizeof(path))) {
        snprintf(old, sizeof(old), "%s.1", path);
        char *now = read_log(path);
        size_t have = count_lines(now);
        if (have < TR_AI_LOG_SHOWN) {
            char *before = read_log(old);
            write_log_lines(jb, before, TR_AI_LOG_SHOWN - have);
            free(before);
        }
        write_log_lines(jb, now, TR_AI_LOG_SHOWN);
        free(now);
    }
    tr_jb_arr_end(jb);
}

void tr_ai_write(tr_jb_t *jb, bool with_log) {
    pthread_mutex_lock(&mu);
    expire_ask_locked();
    uint64_t now = now_ms();
    tr_jb_obj_begin(jb);
    tr_jb_kv_str(jb, "mode", tr_ai_mode_name(ai.mode));
    tr_jb_key(jb, "session");
    if (ai.session) {
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "id", ai.id);
        tr_jb_kv_str(jb, "name", ai.name);
        tr_jb_kv_str(jb, "address", ai.address);
        tr_jb_kv_uint(jb, "seconds", (now - ai.started_ms) / 1000u);
        tr_jb_kv_str(jb, "state", tr_ai_state_name(state_locked()));
        tr_jb_kv_str(jb, "text", ai.text);
        tr_jb_key(jb, "x");
        if (ai.has_x) tr_jb_double(jb, ai.x);
        else tr_jb_null(jb);
        tr_jb_key(jb, "y");
        if (ai.has_y) tr_jb_double(jb, ai.y);
        else tr_jb_null(jb);
        tr_jb_kv_uint(jb, "stepSeconds", ai.step_ms ? (now - ai.step_ms) / 1000u : 0);
        tr_jb_obj_end(jb);
    } else {
        tr_jb_null(jb);
    }
    tr_jb_key(jb, "ask");
    if (ai.session && ai.ask_id[0] && ai.ask_answer == ASK_PENDING) {
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "id", ai.ask_id);
        tr_jb_kv_str(jb, "text", ai.ask_text);
        tr_jb_kv_uint(jb, "seconds", (now - ai.ask_ms) / 1000u);
        tr_jb_obj_end(jb);
    } else {
        tr_jb_null(jb);
    }
    if (with_log) write_log_locked(jb);
    tr_jb_obj_end(jb);
    pthread_mutex_unlock(&mu);
}
