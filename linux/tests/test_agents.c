#undef NDEBUG
#include "tr_agents.h"

#include <assert.h>
#include <sys/socket.h>
#include <stdint.h>
#include <pthread.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define A "aaaaaaaa-0000-4000-8000-000000000001"
#define B "bbbbbbbb-0000-4000-8000-000000000002"
#define L "cccccccc-0000-4000-8000-000000000003"
#define WIDE "eeeeeeee-0000-4000-8000-000000000005"
#define D "ffffffff-0000-4000-8000-000000000006"
#define BIG "dddddddd-0000-4000-8000-000000000004"

static char home[] = "/tmp/tr-agents-XXXXXX";

static char *at(const char *rel) {
    static char path[4][512];
    static int i;
    i = (i + 1) % 4;
    snprintf(path[i], sizeof(path[i]), "%s/%s", home, rel);
    return path[i];
}

static void put(const char *rel, const char *text) {
    FILE *f = fopen(at(rel), "w");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
}

static tr_jv_t *take(tr_jb_t *jb) {
    size_t len = 0;
    char *json = tr_jb_take(jb, &len);
    assert(json);
    tr_jv_t *v = tr_json_parse(json, len);
    assert(v);
    free(json);
    return v;
}

static tr_jv_t *messages(const char *id, uint64_t before) {
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    assert(tr_agents_write_messages(&jb, home, id, "", before, 0, "") == 200);
    return take(&jb);
}

static int status_of(const char *id) {
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    int r = tr_agents_write_messages(&jb, home, id, "", 0, 0, "");
    tr_jb_free(&jb);
    return r;
}

static const tr_jv_t *session(const tr_jv_t *root, const char *id) {
    const tr_jv_t *list = tr_jv_get(root, "sessions"), *hit = NULL;
    for (size_t i = 0; i < tr_jv_len(list); ++i) {
        const tr_jv_t *s = tr_jv_at(list, i);
        if (strcmp(tr_jv_str(tr_jv_get(s, "id"), ""), id)) continue;
        assert(!hit); /* profiles that share a store must not repeat a session */
        hit = s;
    }
    return hit;
}

static const char *field(const tr_jv_t *v, const char *key) { return tr_jv_str(tr_jv_get(v, key), ""); }

/* Says that process `pid` has conversation `id` open. */
static void put_live(const char *rel, pid_t pid, const char *id, const char *status) {
    char path[64], stat[1024] = "", json[512], *save = NULL;
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    assert(f && fgets(stat, sizeof(stat), f) && fclose(f) == 0);
    char *p = strtok_r(strrchr(stat, ')') + 1, " ", &save);
    for (int i = 3; i < 22; ++i) p = strtok_r(NULL, " ", &save);
    snprintf(json, sizeof(json), "{\"pid\":%d,\"procStart\":\"%s\",\"sessionId\":\"%s\",\"status\":\"%s\",\"statusUpdatedAt\":9999999999999}", (int)pid, p, id, status);
    put(rel, json);
}

/* What the program in the window got so far. */
static bool window_got(int window, const char *text) {
    static char got[4096];
    static size_t used;
    if (!text) used = 0;
    for (struct pollfd p = {.fd = window, .events = POLLIN}; poll(&p, 1, 300) > 0;) {
        ssize_t n = read(window, got + used, sizeof(got) - 1 - used);
        if (n <= 0) break;
        used += (size_t)n;
    }
    got[used] = '\0';
    return text && strstr(got, text);
}

/* An agent in a window of its own: messages go there and it keeps running. */
static void test_window(const char *path) {
    int window;
    pid_t pid = forkpty(&window, NULL, NULL, NULL);
    if (!pid) {
        execl("/bin/sh", "sh", "-c", "stty raw -echo; printf ready; exec cat -v", (char *)NULL);
        _exit(127);
    }
    assert(pid > 0 && window_got(window, "ready"));
    char out[37];
    put_live(".claude/sessions/4.json", pid, B, "busy");
    assert(tr_agents_term_start(home, path, "claude", ".claude", B, home, out) == 409 && tr_agents_delete(home, B) == 409);
    assert(tr_agents_term_message(home, B, "two\nlines") == 200 && window_got(window, "^[[200~two") && window_got(window, "lines^[[201~^M"));
    assert(tr_agents_term_message(home, B, "/clear") == 400 && tr_agents_term_message(home, B, "a\x1b[201~") == 400);
    assert(tr_agents_term_message(home, B, "a\x03") == 400 && tr_agents_term_message(home, B, "a\u0085") == 400);
    /* Its screen, with colours, while the window still gets everything; keys go to it. */
    window_got(window, NULL);
    struct winsize size = {.ws_row = 24, .ws_col = 80};
    assert(ioctl(window, TIOCSWINSZ, &size) == 0);
    tr_jb_t look;
    bool drawn = false;
    for (int i = 0; i < 20 && !drawn; ++i) {
        tr_jb_init(&look, 256);
        assert(tr_agents_term_screen(&look, home, B) == 200);
        tr_jv_t *view = take(&look);
        drawn = strstr(field(view, "screen"), "k^[") != NULL && tr_jv_i64(tr_jv_get(view, "cols"), 0) == 80;
        tr_json_free(view);
        if (!drawn) assert(tr_agents_term_input(home, B, "k\x1b") == 200);
        usleep(100000);
    }
    assert(drawn && window_got(window, "k^["));
    usleep(300000);
    assert(ioctl(window, TIOCGWINSZ, &size) == 0 && size.ws_row == 24 && !tr_agents_term_exists(B));
    assert(tr_agents_term_input(home, B, "a\x1a") == 400);
    /* The agent runs on when the mirror is killed, also while the window is one row shorter. */
    size.ws_col = 90;
    assert(ioctl(window, TIOCSWINSZ, &size) == 0);
    tr_jb_init(&look, 256);
    assert(tr_agents_term_screen(&look, home, B) == 200);
    tr_json_free(take(&look));
    for (int i = 0; i < 200 && size.ws_row == 24; ++i) {
        usleep(2000);
        assert(ioctl(window, TIOCGWINSZ, &size) == 0);
    }
    assert(size.ws_row == 23);
    char *const end[] = {"tmux", "-L", "tailremote-mirror", "kill-server", NULL};
    pid_t killer = fork();
    if (!killer) {
        execvp(end[0], end);
        _exit(127);
    }
    assert(waitpid(killer, NULL, 0) == killer);
    usleep(300000);
    assert(ioctl(window, TIOCGWINSZ, &size) == 0 && size.ws_row == 24 && size.ws_col == 90);
    window_got(window, NULL);
    assert(tr_agents_term_input(home, B, "after") == 200 && window_got(window, "after"));
    char *big = malloc(50001);
    memset(big, 'x', 50000);
    big[50000] = '\0';
    window_got(window, NULL);
    pid_t reader = fork();
    if (!reader) {
        for (struct pollfd p = {.fd = window, .events = POLLIN}; poll(&p, 1, 2000) > 0;)
            if (read(window, big, 50000) <= 0) break;
        _exit(0);
    }
    assert(tr_agents_term_message(home, B, big) == 200 && kill(reader, SIGKILL) == 0 && waitpid(reader, NULL, 0) == reader);
    free(big);
    /* It asks something, or a state this version does not know: Enter would answer. */
    for (int i = 0; i < 2; ++i) {
        put_live(".claude/sessions/4.json", pid, B, i ? "new" : "waiting");
        window_got(window, NULL);
        assert(tr_agents_term_message(home, B, "hello") == 409 && !window_got(window, "hello"));
    }
    put_live(".claude/sessions/4.json", pid, B, "idle");
    /* Line mode: a shell would get what the agent leaves. */
    struct termios raw, lines;
    assert(tcgetattr(window, &raw) == 0);
    lines = raw;
    lines.c_lflag |= ICANON;
    assert(tcsetattr(window, TCSANOW, &lines) == 0 && tr_agents_term_message(home, B, "hello") == 500);
    assert(tcsetattr(window, TCSANOW, &raw) == 0 && tr_agents_term_message(home, B, "hello") == 200);
    assert(kill(pid, SIGKILL) == 0 && waitpid(pid, NULL, 0) == pid);
    close(window);
    /* An editor that the agent opened in its window. */
    pid = forkpty(&window, NULL, NULL, NULL);
    if (!pid) {
        execl("/bin/sh", "sh", "-c", "stty raw -echo; printf ready; cat -v; :", (char *)NULL);
        _exit(127);
    }
    window_got(window, NULL);
    usleep(300000);
    put_live(".claude/sessions/4.json", pid, B, "idle");
    assert(pid > 0 && window_got(window, "ready") && tr_agents_term_message(home, B, "hello") == 500 && !window_got(window, "hello"));
    /* Another program in front of the agent, such as a shell, must not get it as a command. */
    assert(kill(pid, SIGKILL) == 0 && waitpid(pid, NULL, 0) == pid);
    close(window);
    pid = forkpty(&window, NULL, NULL, NULL);
    if (!pid) {
        execl("/bin/bash", "bash", "-c", "set -m; stty raw -echo; sleep 20 & echo $!; exec cat -v", (char *)NULL);
        _exit(127);
    }
    char line[64] = "";
    usleep(300000);
    assert(read(window, line, sizeof(line) - 1) > 0 && atoi(line) > 1);
    put_live(".claude/sessions/4.json", atoi(line), B, "idle");
    window_got(window, NULL);
    assert(tr_agents_term_message(home, B, "hello") == 500 && !window_got(window, "hello"));
    assert(kill(atoi(line), SIGKILL) == 0 && kill(pid, SIGKILL) == 0 && waitpid(pid, NULL, 0) == pid);
    close(window);
    for (int i = 0; i < 100 && kill(atoi(line), 0) == 0; ++i) usleep(20000);
    assert(!tr_agents_live(home, B, NULL) && tr_agents_term_message(home, B, "hello") == 404);
}

/* A stand-in "claude" that echoes what it gets, on a tmux server below the test home. */
static tr_jv_t *tools(const char *agent, const char *from) {
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    assert(tr_agents_write_tools(&jb, home, D, agent, from) == 200);
    return take(&jb);
}

/* What the tools of a step looked at: pictures out of their answers and documents by path. */
static void test_shown(void) {
    static const char call[] = "{\"type\":\"assistant\",\"message\":{\"content\":["
        "{\"type\":\"tool_use\",\"id\":\"t1\",\"name\":\"Read\",\"input\":{\"file_path\":\"/a/b.png\"}},"
        "{\"type\":\"tool_use\",\"id\":\"t2\",\"name\":\"Read\",\"input\":{\"file_path\":\"/a/b.PDF\"}},"
        "{\"type\":\"tool_use\",\"id\":\"t3\",\"name\":\"Read\",\"input\":{\"file_path\":\"b.pdf\"}}]}}\n";
    char text[2048];
    snprintf(text, sizeof(text), "%s"
             "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"tool_use_id\":\"t1\",\"content\":["
             "{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\"image/png\",\"data\":\"aGVsbG8=\"}},"
             "{\"type\":\"text\",\"text\":\"x\"},"
             "{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\"image/svg+xml\",\"data\":\"aGVs\"}},"
             "{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\"image/jpeg\",\"data\":\"a-Vs\"}}]}]}}\n", call);
    put(".claude/projects/p/" D ".jsonl", text);
    tr_jv_t *v = messages(D, 0);
    const tr_jv_t *list = tr_jv_get(v, "messages"), *step = tr_jv_at(list, 0), *pictures = tr_jv_get(step, "pictures");
    assert(tr_jv_len(list) == 1 && tr_jv_len(pictures) == 3 && tr_jv_len(tr_jv_get(step, "documents")) == 1);
    assert(!strcmp(tr_jv_str(tr_jv_at(tr_jv_get(step, "documents"), 0), ""), "/a/b.PDF"));
    for (int i = 0; i < 3; ++i) assert(tr_jv_i64(tr_jv_get(tr_jv_at(pictures, (size_t)i), "n"), -1) == i);
    uint64_t place = (uint64_t)tr_jv_i64(tr_jv_get(tr_jv_at(pictures, 0), "at"), 0);
    tr_json_free(v);
    assert(place == sizeof(call) - 1);
    unsigned char *data = NULL;
    size_t size = 0;
    const char *type = "";
    assert(tr_agents_read_picture(home, D, "", place, 0, &data, &size, &type) == 200);
    assert(size == 5 && !memcmp(data, "hello", 5) && !strcmp(type, "image/png"));
    free(data);
    /* A kind that can hold a script, broken data, one too many, no picture there, the middle of a record, past the end. */
    assert(tr_agents_read_picture(home, D, "", place, 1, &data, &size, &type) == 404);
    assert(tr_agents_read_picture(home, D, "", place, 2, &data, &size, &type) == 404);
    assert(tr_agents_read_picture(home, D, "", place, 3, &data, &size, &type) == 404);
    assert(tr_agents_read_picture(home, D, "", 0, 0, &data, &size, &type) == 404);
    assert(tr_agents_read_picture(home, D, "", place + 1, 0, &data, &size, &type) == 404);
    assert(tr_agents_read_picture(home, D, "", UINT64_MAX, 0, &data, &size, &type) == 404);
    assert(tr_agents_read_picture(home, "../x", "", 0, 0, &data, &size, &type) == 400);
    assert(unlink(at(".claude/projects/p/" D ".jsonl")) == 0);
}

/* A stand-in for the adb server with a plugged in phone, an emulator and its screen recorder. */
static int adb_got[2], adb_more[2];

static void *adb_client(void *arg) {
    int fd = (int)(intptr_t)arg;
    char size[5] = "", request[256] = "";
    bool broken = false; /* an emulator without a picture */
    while (recv(fd, size, 4, MSG_WAITALL) == 4) {
        size_t len = strtoul(size, NULL, 16);
        assert(len < sizeof(request) && recv(fd, request, len, MSG_WAITALL) == (ssize_t)len);
        request[len] = '\0';
        assert(write(fd, "OKAY", 4) == 4);
        if (strncmp(request, "host:transport:", 15)) break;
        broken = !strcmp(request + 15, "emulator-5556");
        assert(broken || !strcmp(request + 15, "emulator-5554"));
    }
    char buf[512];
    ssize_t n;
    if (!strcmp(request, "host:devices")) dprintf(fd, "0046PHONE1\tdevice\nemulator-5554\tdevice\nemulator-5556\toffline\nemulator-1;x\tdevice\n");
    else if (strstr(request, "avd_name")) dprintf(fd, "Pixel_9\n");
    else if (strstr(request, "cur=")) dprintf(fd, "cur=1080x2400\n");
    else if (broken) dprintf(fd, "error\n");
    else if (strstr(request, "exec:screenrecord")) {
        assert(strstr(request, "--size 720x1600 "));
        assert(write(fd, "\0\0\0\1\x67S\0\0\0\1\x68P\0\0\0\1\x65KEY", 20) == 20);
        while ((n = read(adb_more[0], buf, sizeof(buf))) > 0) if (write(fd, buf, (size_t)n) != n) break;
    } else if (!strcmp(request, "exec:sh")) while ((n = read(fd, buf, sizeof(buf))) > 0) assert(write(adb_got[1], buf, (size_t)n) == n);
    close(fd);
    return NULL;
}

static void *adb_server(void *arg) {
    pthread_t t;
    for (int fd; (fd = accept((int)(intptr_t)arg, NULL, NULL)) >= 0;) if (!pthread_create(&t, NULL, adb_client, (void *)(intptr_t)fd)) pthread_detach(t);
    return NULL;
}

static uint64_t video(uint64_t from, const char *want, size_t len, bool over) {
    uint8_t *data;
    size_t size = 0;
    uint64_t next = 0;
    for (int i = 0; i < 20 && size <= 16; ++i) assert(tr_agents_read_video("emulator-5554", from, 200, &data, &size) == 200 && (size > 16 || (free(data), 1)));
    for (int i = 7; i >= 0; --i) next = next << 8 | data[i];
    assert(size == 16 + len && !memcmp(data + 16, want, len) && data[12] == over);
    assert((data[8] | data[9] << 8) == 1080 && (data[10] | data[11] << 8) == 2400);
    free(data);
    return next;
}

static int device_input(const char *id, const char *json) {
    tr_jv_t *body = tr_json_parse(json, strlen(json));
    int status = tr_agents_device_input(id, body);
    tr_json_free(body);
    return status;
}

static void test_device(void) {
    struct sockaddr_in at_port = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(at_port);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    char text[1024];
    pthread_t t;
    assert(!pipe(adb_got) && !pipe(adb_more) && !bind(fd, (struct sockaddr *)&at_port, len) && !listen(fd, 8) && !getsockname(fd, (struct sockaddr *)&at_port, &len));
    snprintf(text, sizeof(text), "%d", ntohs(at_port.sin_port));
    setenv("ANDROID_ADB_SERVER_PORT", text, 1);
    assert(!pthread_create(&t, NULL, adb_server, (void *)(intptr_t)fd));

    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    tr_agents_write_devices(&jb);
    tr_jv_t *v = take(&jb);
    const tr_jv_t *list = tr_jv_get(v, "devices");
    assert(tr_jv_len(list) == 1 && !strcmp(field(tr_jv_at(list, 0), "id"), "emulator-5554") && !strcmp(field(tr_jv_at(list, 0), "name"), "Pixel 9"));
    tr_json_free(v);

    static const char start[] = "\0\0\0\1\x67S\0\0\0\1\x68P\0\0\0\1\x65KEY", next[] = "\0\0\0\1\x41TWO", key[] = "\0\0\0\1\x65NEW";
    assert(device_input("emulator-5554", "{\"key\":\"back\"}") == 409);
    uint64_t place = video(0, start, 20, true);
    assert(write(adb_more[1], next, 8) == 8);
    uint64_t second = video(place, next, 8, false);
    assert(second == place + 8);
    /* Who comes later starts at the newest whole picture, with what the decoder needs. */
    assert(write(adb_more[1], key, 8) == 8);
    uint64_t third = video(second, key, 8, false);
    memcpy(text, start, 12);
    memcpy(text + 12, key, 8);
    video(0, text, 20, true);
    /* A picture that comes in two halves with a pause: who got the first half starts over. */
    static const char slow[] = "\0\0\0\1\x41HALF";
    assert(write(adb_more[1], slow, 7) == 7);
    uint64_t half = video(third, slow, 7, false);
    assert(write(adb_more[1], slow + 7, 2) == 2);
    memcpy(text + 20, slow, 9);
    uint64_t fourth = video(half, text, 29, true);
    assert(write(adb_more[1], next, 8) == 8);
    video(fourth, next, 8, false);
    uint8_t *data;
    size_t size;
    assert(tr_agents_read_video("PHONE1", 0, 0, &data, &size) == 400);
    /* A second one goes its own way. Without a picture it does not answer at once, and in the end not at all. */
    int looks = 0, status;
    while ((status = tr_agents_read_video("emulator-5556", 0, 200, &data, &size)) == 200 && ++looks < 20) {
        assert(size == 16);
        free(data);
    }
    assert(status == 404 && looks > 2);

    assert(device_input("emulator-5554", "{\"touch\":[[0,0,0],[1,5000,5000],[2,10000,10000]]}") == 200);
    assert(device_input("emulator-5554", "{\"key\":\"home\"}") == 200);
    assert(device_input("emulator-5554", "{\"text\":\"it's $(x) `y` %s\"}") == 200);
    static const char want[] = "cmd input motionevent DOWN 0 0\ncmd input motionevent MOVE 539 1199\ncmd input motionevent UP 1079 2399\n"
                               "cmd input keyevent 3\ncmd input text 'it'\\''s%s$(x)%s`y`%s%s'\n";
    size_t got = 0;
    while (got < sizeof(want) - 1) {
        ssize_t n = read(adb_got[0], text + got, sizeof(want) - 1 - got);
        assert(n > 0);
        got += (size_t)n;
    }
    assert(!memcmp(text, want, got));
    const char *const bad[] = {"{}", "{\"key\":\"4; reboot\"}", "{\"touch\":[[3,0,0]]}", "{\"touch\":[[0,-1,0]]}", "{\"touch\":[[0,0,10001]]}", "{\"touch\":[\"x\"]}",
                               "{\"text\":\"a\\nreboot\"}", "{\"text\":\"\u1ea1\"}"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i) assert(device_input("emulator-5554", bad[i]) == 400);
    assert(device_input("PHONE1", "{\"key\":\"home\"}") == 400);
    unsetenv("ANDROID_ADB_SERVER_PORT");
}

/* The commands behind "Used Bash", the model line, and the agents a running conversation started. */
static void test_details(void) {
    static const char first[] = "{\"type\":\"user\",\"message\":{\"content\":\"go\"}}\n";
    char text[2048], from[64];
    snprintf(text, sizeof(text), "%s"
             "{\"type\":\"assistant\",\"effort\":\"high\",\"message\":{\"model\":\"claude-x\",\"usage\":{\"input_tokens\":3,"
             "\"cache_creation_input_tokens\":40,\"cache_read_input_tokens\":500,\"output_tokens\":9},\"content\":["
             "{\"type\":\"tool_use\",\"name\":\"Bash\",\"input\":{\"command\":\"ls -la\",\"description\":\"List\"}},"
             "{\"type\":\"tool_use\",\"name\":\"Read\",\"input\":{\"file_path\":\"/a\"}}]}}\n", first);
    put(".claude/projects/p/" D ".jsonl", text);
    assert(mkdir(at(".claude/cache"), 0700) == 0 && mkdir(at(".claude/cache/model-catalog"), 0700) == 0);
    put(".claude/cache/model-catalog/x-cc.json", "{\"catalog\":{\"config\":{\"models\":[{\"id\":\"claude-x\",\"name\":\"X 1\","
        "\"runtime\":{\"max_input_tokens\":1000}}]}}}");
    tr_jv_t *v = messages(D, 0);
    assert(!strcmp(field(v, "model"), "X 1") && !strcmp(field(v, "effort"), "high"));
    assert(tr_jv_i64(tr_jv_get(v, "context"), 0) == 543 && tr_jv_i64(tr_jv_get(v, "window"), 0) == 1000);
    int64_t second = tr_jv_i64(tr_jv_get(tr_jv_at(tr_jv_get(v, "messages"), 1), "at"), 0);
    assert(second == (int64_t)sizeof(first) - 1);
    tr_json_free(v);

    /* The second one is a repeat and is left out. */
    snprintf(from, sizeof(from), "%d,%d", (int)second, (int)second);
    v = tools("", from);
    const tr_jv_t *list = tr_jv_get(v, "tools");
    assert(tr_jv_len(list) == 2 && !strcmp(field(tr_jv_at(list, 0), "text"), "ls -la") && !strcmp(field(tr_jv_at(list, 1), "name"), "Read"));
    tr_json_free(v);
    /* Offsets inside a record or past the end give nothing. */
    snprintf(from, sizeof(from), "%d,,999999999,18446744073709551615,99999999999999999999999", (int)second + 5);
    v = tools("", from);
    assert(tr_jv_len(tr_jv_get(v, "tools")) == 0);
    tr_json_free(v);

    assert(mkdir(at(".claude/projects/p/" D), 0700) == 0 && mkdir(at(".claude/projects/p/" D "/subagents"), 0700) == 0);
    const char record[] = "{\"type\":\"user\",\"isSidechain\":true,\"message\":{\"content\":\"work\"}}\n";
    put(".claude/projects/p/" D "/subagents/agent-a1.jsonl", record);
    put(".claude/projects/p/" D "/subagents/agent-a1.meta.json", "{\"agentType\":\"Explore\",\"description\":\"Look\"}");
    put(".claude/projects/p/" D "/subagents/agent-a2.jsonl", record);
    put(".claude/projects/p/" D "/subagents/agent-a2.meta.json", "{\"description\":\"Done\",\"finished\":true}");
    assert(symlink("/etc/passwd", at(".claude/projects/p/" D "/subagents/agent-a3.jsonl")) == 0);
    char stat[1024] = "", json[512], *save = NULL;
    FILE *f = fopen("/proc/self/stat", "r");
    assert(f && fgets(stat, sizeof(stat), f) && fclose(f) == 0);
    char *p = strtok_r(strrchr(stat, ')') + 1, " ", &save);
    for (int i = 3; i < 22; ++i) p = strtok_r(NULL, " ", &save);
    snprintf(json, sizeof(json), "{\"pid\":%d,\"procStart\":\"%s\",\"sessionId\":\"" D "\",\"status\":\"busy\",\"startedAt\":%lld}",
             getpid(), p, (long long)(time(NULL) - 5) * 1000);
    put(".claude/sessions/8.json", json);
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    assert(tr_agents_write_subagents(&jb, home, D) == 200);
    v = take(&jb);
    list = tr_jv_get(v, "agents");
    assert(tr_jv_len(list) == 1 && !strcmp(field(tr_jv_at(list, 0), "id"), "a1") && !strcmp(field(tr_jv_at(list, 0), "title"), "Look"));
    tr_json_free(v);
    assert(unlink(at(".claude/sessions/8.json")) == 0);

    const struct { const char *agent; int status; } reads[] = {{"a1", 200}, {"a3", 404}, {"a9", 404}, {"../a1", 400}, {"a1.jsonl", 400}};
    for (size_t i = 0; i < sizeof(reads) / sizeof(*reads); ++i) {
        tr_jb_init(&jb, 256);
        assert(tr_agents_write_messages(&jb, home, D, reads[i].agent, 0, 0, "") == reads[i].status);
        if (reads[i].status == 200) {
            v = take(&jb);
            assert(!strcmp(field(tr_jv_at(tr_jv_get(v, "messages"), 0), "text"), "work"));
            tr_json_free(v);
        } else tr_jb_free(&jb);
    }
    snprintf(json, sizeof(json), "rm -rf '%s' '%s'", at(".claude/projects/p/" D), at(".claude/projects/p/" D ".jsonl"));
    assert(system(json) == 0);
}

#define N "abababab-0000-4000-8000-000000000007"
#define R "12121212-0000-4000-8000-00000000000"
#define SAID(uuid, parent, text) "{\"type\":\"user\",\"uuid\":\"" R uuid "\",\"parentUuid\":" parent ",\"message\":{\"content\":\"" text "\"}}\n"
#define QUEUE(what, text) "{\"type\":\"queue-operation\",\"operation\":\"" what "\"" text "}\n"

/* Turn ends, retries and errors, waiting messages, and what a rewind took away. */
static void test_notices(void) {
    put(".claude/projects/p/" N ".jsonl",
        SAID("1", "null", "first")
        "{\"type\":\"system\",\"subtype\":\"api_error\",\"uuid\":\"" R "2\",\"parentUuid\":\"" R "1\",\"retryInMs\":566.5,"
        "\"retryAttempt\":1,\"maxRetries\":10,\"error\":{\"formatted\":\"Connection dropped\"}}\n"
        "{\"type\":\"assistant\",\"uuid\":\"" R "3\",\"parentUuid\":\"" R "2\",\"isApiErrorMessage\":true,\"message\":{\"model\":"
        "\"<synthetic>\",\"content\":[{\"type\":\"text\",\"text\":\"API Error: no\"}]}}\n"
        "{\"type\":\"system\",\"subtype\":\"turn_duration\",\"uuid\":\"" R "4\",\"parentUuid\":\"" R "3\",\"durationMs\":91303}\n"
        SAID("5", "\"" R "4\"", "taken away")
        SAID("6", "\"" R "4\"", "kept")
        QUEUE("enqueue", ",\"content\":\"one\"") QUEUE("enqueue", ",\"content\":\"two\"")
        QUEUE("enqueue", "") QUEUE("enqueue", ",\"content\":\"<task-notification>x\"") QUEUE("dequeue", "")
        QUEUE("enqueue", ",\"content\":\"three\"") QUEUE("remove", ",\"content\":\"three\""));
    tr_jv_t *v = messages(N, 0);
    assert(tr_jv_len(tr_jv_get(v, "queue")) == 0); /* It is closed, so nothing waits. */
    const tr_jv_t *list = tr_jv_get(v, "messages");
    assert(tr_jv_len(list) == 5 && !strcmp(field(tr_jv_at(list, 0), "text"), "first") && !strcmp(field(tr_jv_at(list, 4), "text"), "kept"));
    const tr_jv_t *retry = tr_jv_at(list, 1), *end = tr_jv_at(list, 3);
    assert(!strcmp(field(retry, "role"), "retry") && !strcmp(field(retry, "text"), "Connection dropped"));
    assert(tr_jv_i64(tr_jv_get(retry, "attempt"), 0) == 1 && tr_jv_i64(tr_jv_get(retry, "attempts"), 0) == 10);
    assert(tr_jv_bool(tr_jv_get(tr_jv_at(list, 2), "error"), false) && !tr_jv_bool(tr_jv_get(tr_jv_at(list, 0), "error"), false));
    assert(!strcmp(field(end, "role"), "done") && tr_jv_i64(tr_jv_get(end, "ms"), 0) == 91303);
    tr_json_free(v);

    put_live(".claude/sessions/77.json", getpid(), N, "busy");
    v = messages(N, 0);
    const tr_jv_t *queue = tr_jv_get(v, "queue");
    assert(tr_jv_len(queue) == 1 && !strcmp(tr_jv_str(tr_jv_at(queue, 0), ""), "two"));
    assert(!tr_jv_get(v, "rested"));
    tr_json_free(v);

    /* One noted without its text leaves with it, and must not take the place of the next one. */
    put(".claude/projects/p/" N ".jsonl",
        SAID("1", "null", "first") QUEUE("enqueue", "") QUEUE("remove", ",\"content\":\"named late\"")
        QUEUE("enqueue", ",\"content\":\"read\"") QUEUE("dequeue", "")
        QUEUE("enqueue", "") QUEUE("enqueue", ",\"content\":\"read too\"") QUEUE("dequeue", "")
        SAID("2", "\"" R "1\"", "read too") QUEUE("enqueue", ",\"content\":\"read\""));
    v = messages(N, 0);
    queue = tr_jv_get(v, "queue");
    assert(tr_jv_len(queue) == 1 && !strcmp(tr_jv_str(tr_jv_at(queue, 0), ""), "read"));
    tr_json_free(v);
    FILE *more = fopen(at(".claude/projects/p/" N ".jsonl"), "a");
    assert(more && fputs(QUEUE("enqueue", ",\"content\":\"back to the box\"") QUEUE("popAll", ""), more) >= 0 && fclose(more) == 0);
    v = messages(N, 0);
    assert(tr_jv_len(tr_jv_get(v, "queue")) == 0);
    tr_json_free(v);
    put_live(".claude/sessions/77.json", getpid(), N, "idle");
    v = messages(N, 0);
    assert(tr_jv_i64(tr_jv_get(v, "rested"), 0) == 9999999999999 && tr_jv_len(tr_jv_get(v, "queue")) == 0);
    tr_json_free(v);
    assert(tr_agents_set_plugin(home, "/bin", N, "--all", "user", true) == 400);
    assert(tr_agents_set_plugin(home, "/bin", N, "a@b", "all", true) == 400);
    assert(tr_agents_set_plugin(home, "/bin", N, "a;b", "user", true) == 400);
    assert(tr_agents_term_command(home, N, "no command") == 400 && tr_agents_term_command(home, N, "/a\nb") == 400);
    assert(tr_agents_term_switch(home, "/bin", N, "../x") == 400);
    assert(unlink(at(".claude/sessions/77.json")) == 0 && unlink(at(".claude/projects/p/" N ".jsonl")) == 0);
}

/* Tools that ran side by side skip each other's records, which is no rewind. An older page goes on the same way. */
static void test_side_by_side(void) {
    put(".claude/projects/p/" N ".jsonl",
        SAID("1", "null", "gone") SAID("2", "null", "go")
        "{\"type\":\"assistant\",\"uuid\":\"" R "3\",\"parentUuid\":\"" R "2\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"both\"}]}}\n"
        "{\"type\":\"assistant\",\"uuid\":\"" R "4\",\"parentUuid\":\"" R "3\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"second\"}]}}\n"
        "{\"type\":\"user\",\"uuid\":\"" R "5\",\"parentUuid\":\"" R "3\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"content\":\"x\"}]}}\n"
        SAID("6", "\"" R "5\"", "next"));
    tr_jv_t *v = messages(N, 0);
    const tr_jv_t *list = tr_jv_get(v, "messages");
    assert(tr_jv_len(list) == 5 && !strcmp(field(tr_jv_at(list, 3), "text"), "second") && !strcmp(field(v, "chain"), "-"));
    uint64_t second = (uint64_t)tr_jv_i64(tr_jv_get(tr_jv_at(list, 4), "at"), 0);
    tr_json_free(v);
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    assert(tr_agents_write_messages(&jb, home, N, "", second, 0, "~x") == 400);
    assert(tr_agents_write_messages(&jb, home, N, "", second, 0, "~" R "3") == 200);
    v = take(&jb);
    assert(tr_jv_len(tr_jv_get(v, "messages")) == 4);
    tr_json_free(v);
    assert(unlink(at(".claude/projects/p/" N ".jsonl")) == 0);
}

/* The choices of an open dialog, not a numbered list in its text. */
static void test_question(void) {
    char path[600], id[37];
    snprintf(path, sizeof(path), "%s:/usr/bin:/bin", at("fake"));
    static const char *const dialogs[] = {
        "Do this?\n 1. Read it\n 2. Delete it\n\n ❯ 1. Yes\n   2. No\n", "Plan\n 1. Read it\n 2. Delete it\n"};
    for (int i = 0; i < 2; ++i) {
        char script[400];
        snprintf(script, sizeof(script), "#!/bin/sh\ncat <<'E'\n▔▔▔▔▔▔▔▔\n%sE\nexec cat\n", dialogs[i]);
        put("fake/claude", script);
        assert(chmod(at("fake/claude"), 0700) == 0);
        assert(tr_agents_term_start(home, path, "claude", ".claude", NULL, home, id) == 200);
        put_live(".claude/sessions/78.json", getpid(), id, "waiting");
        tr_jv_t *v = NULL;
        for (int tries = 0; tries < 50; ++tries) {
            tr_jb_t jb;
            tr_jb_init(&jb, 256);
            assert(tr_agents_term_screen(&jb, home, id) == 200);
            v = take(&jb);
            bool ready = strstr(field(v, "screen"), i ? "Delete" : "No") != NULL;
            tr_json_free(v);
            if (ready) break;
            usleep(50000);
        }
        tr_jb_t jb;
        tr_jb_init(&jb, 256);
        assert(tr_agents_term_working(&jb, home, id) == 200);
        v = take(&jb);
        const tr_jv_t *list = tr_jv_get(v, "choices");
        assert(tr_jv_len(list) == (i ? 0 : 2));
        assert(i || (!strcmp(field(tr_jv_at(list, 0), "label"), "Yes") && strstr(field(v, "question"), "2. Delete it")));
        tr_json_free(v);
        assert(tr_agents_term_stop(id) == 200 && unlink(at(".claude/sessions/78.json")) == 0);
    }
}

static void test_terminal(void) {
    assert(setenv("TMUX_TMPDIR", home, 1) == 0 && unsetenv("INVOCATION_ID") == 0 && unsetenv("TMUX") == 0);
    assert(mkdir(at("fake"), 0700) == 0);
    put("fake/claude", "#!/bin/sh\necho \"args $*\"\necho \"profile ${CLAUDE_CONFIG_DIR#\"$HOME\"}\"\nprintf 'a \\033]8;;https://x.y/z\\033\\\\link\\033]8;;\\033\\\\ b\\n'\nexec cat\n");
    assert(chmod(at("fake/claude"), 0700) == 0);
    char path[600], id[37];
    snprintf(path, sizeof(path), "%s:/usr/bin:/bin", at("fake"));
    assert(tr_agents_term_start(home, path, "claude", ".claude-none", NULL, home, id) == 400);
    assert(tr_agents_term_start(home, path, "claude", ".claude", "x", home, id) == 400);
    assert(tr_agents_term_start(home, path, "claude", ".claude", NULL, "relative", id) == 400);
    assert(tr_agents_term_start(home, path, "claude", ".claude", NULL, "/tmp/#(id)", id) == 400);
    assert(tr_agents_term_start(home, path, "claude", ".claude", NULL, "/no/such/folder", id) == 410);
    assert(tr_agents_term_start(home, path, "claude", ".claude", NULL, home, id) == 200 && tr_agents_valid_id(id));
    assert(tr_agents_term_exists(id));
    assert(tr_agents_term_resize(id, 120, 40) == 200 && tr_agents_term_resize(id, 1, 1) == 400);
    assert(tr_agents_term_input(home, id, "Ti\xe1\xba\xbfng $(id);\r") == 200);
    usleep(500000);
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    assert(tr_agents_term_screen(&jb, home, id) == 200);
    tr_jv_t *v = take(&jb);
    const char *screen = tr_jv_str(tr_jv_get(v, "screen"), "");
    assert(strstr(screen, "--session-id") && strstr(screen, "Ti\xe1\xba\xbfng $(id);"));
    assert(tr_jv_i64(tr_jv_get(v, "cols"), 0) == 120);
    tr_json_free(v);
    static char paste[40001];
    memset(paste, 'a', 40000);
    assert(tr_agents_term_input(home, id, paste) == 200);
    assert(tr_agents_term_message(home, id, "hello\x1b") == 400);
    assert(tr_agents_term_message(home, id, " !id") == 400 && tr_agents_term_message(home, id, "/permissions") == 400);
    assert(tr_agents_term_message(home, id, "chat line") == 200);
    assert(tr_agents_term_input(home, id, "Esc to cancel\r") == 200);
    usleep(300000);
    assert(tr_agents_term_message(home, id, "yes") == 409);
    assert(tr_agents_term_resize(id, 20, 40) == 200);
    assert(tr_agents_term_input(home, id, "\rpadpadpadpadpadEsc to cancel\r") == 200);
    usleep(300000);
    assert(tr_agents_term_message(home, id, "yes") == 409);
    test_window(path);
    char again[37];
    assert(tr_agents_term_start(home, path, "claude", ".claude-work", B, home, again) == 200 && !strcmp(again, B));
    usleep(300000);
    tr_jb_init(&jb, 256);
    assert(tr_agents_term_screen(&jb, home, B) == 200);
    v = take(&jb);
    assert(strstr(tr_jv_str(tr_jv_get(v, "screen"), ""), "args --resume " B));
    assert(strstr(tr_jv_str(tr_jv_get(v, "screen"), ""), "profile " ) && strstr(tr_jv_str(tr_jv_get(v, "screen"), ""), "-work"));
    tr_json_free(v);
    /* Not in its conversation yet: it may ask something first, so it is not closed. */
    tr_jb_init(&jb, 256);
    assert(tr_agents_term_screen(&jb, home, B) == 200);
    v = take(&jb);
    assert(strstr(field(v, "screen"), "a link b") && !strstr(field(v, "screen"), "x.y"));
    tr_json_free(v);
    v = messages(B, 0);
    assert(!strcmp(field(v, "status"), "waiting"));
    tr_json_free(v);
    tr_jb_init(&jb, 256);
    tr_agents_write_sessions(&jb, home);
    v = take(&jb);
    assert(!strcmp(field(session(v, B), "status"), "waiting"));
    tr_json_free(v);
    tr_jb_init(&jb, 256);
    assert(tr_agents_term_working(&jb, home, B) == 200);
    tr_json_free(take(&jb));
    assert(tr_agents_delete(home, B) == 409 && tr_agents_term_stop(B) == 200);
    char other[37];
    put("fake/codex", "#!/bin/sh\nexec cat\n");
    assert(chmod(at("fake/codex"), 0700) == 0);
    assert(tr_agents_term_start(home, path, "shell", "", NULL, home, other) == 400);
    assert(tr_agents_term_start(home, path, "codex", "", NULL, home, other) == 200);
    assert(tr_agents_term_message(home, other, "hello") == 403);
    tr_jb_init(&jb, 256);
    tr_agents_write_sessions(&jb, home);
    tr_jv_t *all = take(&jb);
    const tr_jv_t *rows = tr_jv_get(all, "sessions");
    bool listed = false;
    for (size_t i = 0; i < tr_jv_len(rows); ++i)
        listed |= !strcmp(field(tr_jv_at(rows, i), "id"), other) && !strcmp(field(tr_jv_at(rows, i), "agent"), "codex");
    assert(listed && tr_agents_term_stop(other) == 200);
    tr_json_free(all);
    assert(tr_agents_term_stop(id) == 200 && !tr_agents_term_exists(id) && tr_agents_term_stop(id) == 404);
}

/* A PermissionRequest hook as Claude Code runs it; its output ends up in the file "said". */
static pid_t hook(const char *program, const char *event) {
    put("event", event);
    pid_t pid = fork();
    if (pid == 0) {
        int in = open(at("event"), O_RDONLY), out = open(at("said"), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (dup2(in, 0) == 0 && dup2(out, 1) == 1) execl(program, program, TR_AGENTS_ASK, home, (char *)NULL);
        _exit(1);
    }
    return pid;
}

static tr_jv_t *asks(size_t want) {
    for (int i = 0;; usleep(50000), ++i) {
        tr_jb_t jb;
        tr_jb_init(&jb, 256);
        assert(tr_agents_write_asks(&jb, ""));
        tr_jv_t *v = take(&jb);
        if (tr_jv_len(tr_jv_get(v, "asks")) == want) return v;
        tr_json_free(v);
        assert(i < 100);
    }
}

static int answer(const char *id, const char *body) {
    tr_jv_t *v = tr_json_parse(body, strlen(body));
    int status = tr_agents_answer(id, v);
    tr_json_free(v);
    return status;
}

static void said(pid_t pid, const char *want) {
    char got[2048] = "";
    int status = -1;
    assert(waitpid(pid, &status, 0) == pid && status == 0);
    FILE *f = fopen(at("said"), "r");
    assert(f);
    got[fread(got, 1, sizeof(got) - 1, f)] = '\0';
    fclose(f);
    if (strcmp(got, want)) fprintf(stderr, "said: %s\nwant: %s\n", got, want);
    assert(!strcmp(got, want));
}

static void test_ask(const char *program) {
    static const char color[] = "{\"session_id\":\"" L "\",\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":["
                                "{\"question\":\"Which?\",\"options\":[{\"label\":\"Red\"}],\"multiSelect\":false}]}}";
    static const char touch[] = "{\"session_id\":\"" L "\",\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"touch x\"}}";
    char id[33];
    assert(setenv("XDG_RUNTIME_DIR", home, 1) == 0);
    put_live(".claude/sessions/9.json", getpid(), L, "waiting");
    tr_json_free(asks(0));

    pid_t pid = hook(program, color);
    tr_jv_t *v = asks(1);
    const tr_jv_t *a = tr_jv_at(tr_jv_get(v, "asks"), 0);
    snprintf(id, sizeof(id), "%s", field(a, "id"));
    assert(!strcmp(field(a, "session"), L) && !strcmp(field(tr_jv_at(tr_jv_get(a, "questions"), 0), "question"), "Which?"));
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    assert(!tr_agents_write_asks(&jb, field(v, "key")));
    tr_jb_free(&jb);
    tr_json_free(v);
    assert(answer("../../etc/passwd", "{\"allow\":true}") == 404 && answer(id, "{}") == 400 && answer(id, "{\"allow\":1}") == 400);
    assert(answer(id, "{\"allow\":true}") == 400 && answer(id, "{\"allow\":true,\"answers\":{\"Other?\":\"Red\"}}") == 400);
    assert(answer(id, "{\"allow\":true,\"answers\":{\"Which?\":[\"Red\"]}}") == 400);
    assert(answer(id, "{\"allow\":true,\"answers\":{\"Which?\":\"Red\"}}") == 200);
    said(pid, "{\"hookSpecificOutput\":{\"hookEventName\":\"PermissionRequest\",\"decision\":{\"behavior\":\"allow\",\"updatedInput\":"
              "{\"questions\":[{\"question\":\"Which?\",\"options\":[{\"label\":\"Red\"}],\"multiSelect\":false}],"
              "\"answers\":{\"Which?\":\"Red\"}}}}}");
    assert(answer(id, "{\"allow\":false}") == 404);

    /* Several choices become one text. */
    pid = hook(program, "{\"session_id\":\"" L "\",\"tool_name\":\"AskUserQuestion\",\"tool_input\":{\"questions\":["
                        "{\"question\":\"Parts?\",\"multiSelect\":true}]}}");
    v = asks(1);
    assert(answer(field(tr_jv_at(tr_jv_get(v, "asks"), 0), "id"), "{\"allow\":true,\"answers\":{\"Parts?\":[\"A\",\"B\"]}}") == 200);
    tr_json_free(v);
    said(pid, "{\"hookSpecificOutput\":{\"hookEventName\":\"PermissionRequest\",\"decision\":{\"behavior\":\"allow\",\"updatedInput\":"
              "{\"questions\":[{\"question\":\"Parts?\",\"multiSelect\":true}],\"answers\":{\"Parts?\":\"A, B\"}}}}}");

    /* An argument that changes what the command may do is never left out. */
    pid = hook(program, "{\"session_id\":\"" L "\",\"tool_name\":\"Bash\",\"tool_input\":{\"command\":\"ls\",\"dangerouslyDisableSandbox\":true}}");
    v = asks(1);
    a = tr_jv_at(tr_jv_get(v, "asks"), 0);
    assert(!strcmp(field(a, "text"), "{\"command\":\"ls\",\"dangerouslyDisableSandbox\":true}"));
    assert(answer(field(a, "id"), "{\"allow\":false}") == 200);
    tr_json_free(v);
    assert(waitpid(pid, NULL, 0) == pid);

    pid = hook(program, touch);
    v = asks(1);
    a = tr_jv_at(tr_jv_get(v, "asks"), 0);
    snprintf(id, sizeof(id), "%s", field(a, "id"));
    assert(!strcmp(field(a, "text"), "touch x") && !tr_jv_bool(tr_jv_get(a, "cut"), true));
    tr_json_free(v);
    /* Only the first answer counts. The hook is stopped, so that both arrive before it looks. */
    assert(kill(pid, SIGSTOP) == 0 && answer(id, "{\"allow\":false}") == 200 && answer(id, "{\"allow\":true}") == 409);
    assert(kill(pid, SIGCONT) == 0);
    said(pid, "{\"hookSpecificOutput\":{\"hookEventName\":\"PermissionRequest\",\"decision\":{\"behavior\":\"deny\","
              "\"message\":\"The user said no on their phone.\"}}}");

    pid = hook(program, touch);
    v = asks(1);
    assert(answer(field(tr_jv_at(tr_jv_get(v, "asks"), 0), "id"), "{\"allow\":true}") == 200);
    tr_json_free(v);
    said(pid, "{\"hookSpecificOutput\":{\"hookEventName\":\"PermissionRequest\",\"decision\":{\"behavior\":\"allow\"}}}");

    /* Answered on the computer: the hook goes without a word. */
    pid = hook(program, touch);
    tr_json_free(asks(1));
    usleep(300000);
    put_live(".claude/sessions/9.json", getpid(), L, "busy");
    said(pid, "");
    put_live(".claude/sessions/9.json", getpid(), L, "waiting");

    /* A killed hook leaves nothing to answer. */
    pid = hook(program, touch);
    tr_json_free(asks(1));
    assert(kill(pid, SIGKILL) == 0 && waitpid(pid, NULL, 0) == pid);
    tr_json_free(asks(0));
    /* Not a running session, or no event at all. */
    said(hook(program, "{\"session_id\":\"" B "\",\"tool_name\":\"Bash\",\"tool_input\":{}}"), "");
    said(hook(program, "nonsense"), "");
    const char *status = NULL;
    put_live(".claude/sessions/9.json", getpid(), L, "shell");
    assert(tr_agents_live(home, L, &status) == getpid() && !strcmp(status, "idle"));
    assert(unlink(at(".claude/sessions/9.json")) == 0);
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], TR_AGENTS_ASK)) return tr_agents_ask(argv[2]);
    /* The mirror runs this program again. */
    if (argc == 3 && !strcmp(argv[1], TR_AGENTS_MIRROR)) return tr_agents_mirror(atoi(argv[2]));
    assert(mkdtemp(home));
    const char *dirs[] = {".claude", ".claude/projects", ".claude/projects/p", ".claude/sessions", ".claude-work",
                          ".claude-mem", ".claude-mem/projects", "bin"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(*dirs); ++i) assert(mkdir(at(dirs[i]), 0700) == 0);
    put(".claude/settings.json", "{}");
    put(".claude/history.jsonl", "");
    put(".claude-work/settings.json", "{}");
    put(".claude-work/.credentials.json", "");
    assert(symlink(at(".claude/projects"), at(".claude-work/projects")) == 0);
    assert(symlink(at(".claude/sessions"), at(".claude-work/sessions")) == 0);
    put(".claude-mem/settings.json", "{}");
    put("bin/claude", "");
    assert(chmod(at("bin/claude"), 0700) == 0);

    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    tr_agents_write_list(&jb, home, at("bin"));
    tr_jv_t *v = take(&jb);
    const tr_jv_t *claude = tr_jv_at(tr_jv_get(v, "agents"), 0), *profiles = tr_jv_get(claude, "profiles");
    assert(tr_jv_bool(tr_jv_get(claude, "installed"), false) && tr_jv_len(profiles) == 2);
    assert(!strcmp(field(tr_jv_at(profiles, 0), "name"), "default"));
    assert(!strcmp(field(tr_jv_at(profiles, 1), "name"), "work"));
    assert(!tr_jv_bool(tr_jv_get(tr_jv_at(tr_jv_get(v, "agents"), 1), "installed"), true));
    tr_json_free(v);

    assert(tr_agents_valid_id(A) && !tr_agents_valid_id("../../x") && !tr_agents_valid_id(NULL));
    assert(!tr_agents_valid_id("AAAAAAAA-0000-4000-8000-000000000001"));

    FILE *f = fopen(at(".claude/projects/p/" A ".jsonl"), "w");
    assert(f);
    for (int i = 0; i < 120; ++i) {
        fprintf(f, "{\"type\":\"user\",\"cwd\":\"/work/app\",\"message\":{\"content\":\"m%d\"},\"timestamp\":\"t\"}\n", i);
        fprintf(f, "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"content\":\"hide\"}]}}\n");
        fprintf(f, "{\"type\":\"assistant\",\"isSidechain\":true,\"message\":{\"content\":\"hide\"}}\n");
        if (i == 60) { /* one line larger than the window */
            fputs("{\"type\":\"attachment\",\"x\":\"", f);
            for (int k = 0; k < 9 << 20; ++k) fputc('x', f);
            fputs("\"}\n", f);
        }
    }
    fputs("{\"type\":\"custom-title\",\"customTitle\":\"Mine\"}\n{\"type\":\"ai-title\",\"aiTitle\":\"Robot\"}\n", f);
    fputs("{\"type\":\"user\",\"message\":{\"content\":\"half", f);
    assert(fclose(f) == 0);

    bool seen[120] = {false};
    uint64_t before = 0;
    int total = 0, pages = 0;
    do {
        v = messages(A, before);
        const tr_jv_t *list = tr_jv_get(v, "messages");
        int last = -1;
        assert(tr_jv_len(list) <= 50 && ++pages < 20);
        for (size_t i = 0; i < tr_jv_len(list); ++i) {
            int n = -1;
            assert(sscanf(field(tr_jv_at(list, i), "text"), "m%d", &n) == 1 && n > last && !seen[n]);
            seen[n] = true;
            last = n;
            ++total;
        }
        before = (uint64_t)tr_jv_i64(tr_jv_get(v, "before"), 0);
        tr_json_free(v);
    } while (before);
    assert(total == 120);

    put(".claude/projects/p/" B ".jsonl",
        "{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"thinking\",\"thinking\":\"hide\"},"
        "{\"type\":\"text\",\"text\":\"one\"},{\"type\":\"text\",\"text\":\"two\"},"
        "{\"type\":\"tool_use\",\"name\":\"Bash\"}]}}\n"
        "{\"type\":\"user\",\"origin\":{\"kind\":\"task-notification\"},\"message\":{\"content\":\"notice\"}}\n"
        "{\"type\":\"attachment\",\"attachment\":{\"type\":\"queued_command\",\"commandMode\":\"prompt\",\"prompt\":\"typed\"}}\n"
        "{\"type\":\"attachment\",\"attachment\":{\"type\":\"queued_command\",\"commandMode\":\"prompt\",\"isMeta\":true,\"prompt\":\"agent\"}}\n"
        "{\"type\":\"attachment\",\"attachment\":{\"type\":\"queued_command\",\"commandMode\":\"task-notification\",\"prompt\":\"done\"}}\n");
    v = messages(B, 0);
    const tr_jv_t *m = tr_jv_at(tr_jv_get(v, "messages"), 0);
    assert(tr_jv_len(tr_jv_get(v, "messages")) == 2 && !strcmp(field(m, "text"), "one\n\ntwo"));
    const tr_jv_t *typed = tr_jv_at(tr_jv_get(v, "messages"), 1);
    assert(!strcmp(field(typed, "text"), "typed") && !strcmp(field(typed, "role"), "user"));
    tr_jb_t same;
    tr_jb_init(&same, 256);
    assert(tr_agents_write_messages(&same, home, B, "", 0, (uint64_t)tr_jv_i64(tr_jv_get(v, "size"), 0), "") == 200);
    tr_jv_t *nothing = take(&same);
    assert(!tr_jv_get(nothing, "messages") && !strcmp(field(nothing, "status"), "closed"));
    tr_json_free(nothing);
    assert(!strcmp(tr_jv_str(tr_jv_at(tr_jv_get(m, "tools"), 0), ""), "Bash"));
    assert(tr_jv_i64(tr_jv_get(m, "at"), -1) == 0 && !tr_jv_get(v, "model"));
    tr_json_free(v);
    test_details();
    test_shown();
    test_device();

    assert(symlink("/etc/passwd", at(".claude/projects/p/" L ".jsonl")) == 0);
    assert(status_of(L) == 404 && status_of("../../x") == 400);

    /* A is run by this process; B names this pid with another start time. */
    char json[512];
    put_live(".claude/sessions/1.json", getpid(), A, "busy");
    snprintf(json, sizeof(json), "{\"pid\":%d,\"procStart\":\"1\",\"sessionId\":\"" B "\",\"status\":\"busy\"}", getpid());
    put(".claude/sessions/2.json", json);
    put(".claude/sessions/3.json", "{broken");

    int fd = open(at(".claude/projects/p/" BIG ".jsonl"), O_CREAT | O_WRONLY, 0600);
    const char tail[] = "\n{\"type\":\"user\",\"message\":{\"content\":\"end\"}}\n";
    assert(fd >= 0 && pwrite(fd, tail, sizeof(tail) - 1, 1 << 30) == (ssize_t)sizeof(tail) - 1 && close(fd) == 0);
    /* A last line longer than the title window, and a folder name whose 200th byte is inside a character. */
    f = fopen(at(".claude/projects/p/" WIDE ".jsonl"), "w");
    assert(f);
    fputs("{\"cwd\":\"/work/a", f);
    for (int i = 0; i < 120; ++i) fputs("\u00e9", f);
    fputs("\"}\n{\"x\":\"", f);
    for (int i = 0; i < 2 << 20; ++i) fputc('x', f);
    assert(fclose(f) == 0);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    tr_json_free(messages(BIG, 0));
    tr_jb_init(&jb, 256);
    tr_agents_write_sessions(&jb, home);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    assert(t1.tv_sec - t0.tv_sec < 2);
    v = take(&jb);
    assert(tr_jv_len(tr_jv_get(v, "sessions")) == 4 && !session(v, L));
    assert(!strcmp(field(session(v, A), "title"), "Mine") && !strcmp(field(session(v, A), "cwd"), "/work/app"));
    assert(!strncmp(field(session(v, WIDE), "cwd"), "/work/a", 7));
    assert(strlen(field(session(v, WIDE), "title")) == 199);
    assert(!strcmp(field(session(v, A), "status"), "busy") && !strcmp(field(session(v, B), "status"), "closed"));
    tr_json_free(v);

    /* Another title, then the trash. The stand-in moves what it is given. */
    assert(tr_agents_rename(home, B, "") == 400 && tr_agents_rename(home, B, "a\nb") == 400 && tr_agents_rename(home, L, "x") == 404);
    char longest[604] = "";
    for (int i = 0; i < 200; ++i) strcat(longest, "\xe1\xba\xbf");
    assert(tr_agents_rename(home, B, longest) == 200);
    tr_jb_init(&jb, 256);
    tr_agents_write_sessions(&jb, home);
    v = take(&jb);
    assert(!strcmp(field(session(v, B), "title"), longest));
    tr_json_free(v);
    assert(tr_agents_rename(home, B, strcat(longest, "x")) == 400);
    assert(tr_agents_rename(home, B, " Ti\xe1\xba\xbfng \"Vi\xe1\xbb\x87t\"") == 200);
    tr_jb_init(&jb, 256);
    tr_agents_write_sessions(&jb, home);
    v = take(&jb);
    assert(!strcmp(field(session(v, B), "title"), "Ti\xe1\xba\xbfng \"Vi\xe1\xbb\x87t\""));
    tr_json_free(v);

    test_notices();
    test_side_by_side();
    test_terminal();
    test_question();
    test_ask(argv[0]);
    put("fake/gio", "#!/bin/sh\n[ \"$1 $2\" = 'trash --' ] && mv \"$3\" \"$HOME/trash/\"\n");
    assert(chmod(at("fake/gio"), 0700) == 0 && mkdir(at("trash"), 0700) == 0 && mkdir(at(".claude/projects/p/" WIDE), 0700) == 0);
    char path[600];
    snprintf(path, sizeof(path), "%s:/usr/bin:/bin", at("fake"));
    assert(setenv("PATH", path, 1) == 0 && setenv("HOME", home, 1) == 0);
    assert(tr_agents_delete(home, WIDE) == 200 && tr_agents_delete(home, WIDE) == 404 && tr_agents_delete(home, L) == 404);
    assert(access(at("trash/" WIDE ".jsonl"), F_OK) == 0 && access(at("trash/" WIDE), F_OK) == 0);
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", home);
    assert(system(cmd) == 0);
    puts("test_agents: PASS");
    return 0;
}
