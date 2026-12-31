#include "tr_agents.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <termios.h>
#include <unistd.h>

#define SCREEN_MAX (512u << 10)
#define INPUT_MAX (64u << 10)
/* tmux refuses a command near 16 KiB. */
#define INPUT_CHUNK (8u << 10)
#define RUN_TIMEOUT_MS 10000

bool tr_agents_run(char *const argv[], const char *input, const char *until, char *out, size_t cap) {
    int fds[2], in[2] = {-1, -1};
    if (pipe2(fds, O_CLOEXEC)) return false;
    /* The input is one short line, so it fits into the pipe at once. */
    if (input && (pipe2(in, O_CLOEXEC) || write(in[1], input, strlen(input)) != (ssize_t)strlen(input))) {
        for (int i = 0; i < 2; ++i) {
            close(fds[i]);
            if (in[i] >= 0) close(in[i]);
        }
        return false;
    }
    pid_t pid = fork();
    if (pid == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        signal(SIGPIPE, SIG_DFL);
        int null = open("/dev/null", O_RDWR);
        dup2(input ? in[0] : null, 0);
        dup2(fds[1], 1);
        dup2(null, 2);
        /* The tmux server lives on and must not hold the sockets of this host. */
        close_range(3, ~0U, 0);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    if (in[0] >= 0) close(in[0]);
    size_t used = 0;
    char rest[4096];
    /* A new tmux server keeps no end of the pipe: its own output goes to /dev/null. */
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    /* The pipe closes when the program ends; a stuck tmux must not hold the caller. */
    while (pid > 0) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        int left = RUN_TIMEOUT_MS - (int)((now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000);
        struct pollfd p = {.fd = fds[0], .events = POLLIN};
        int ready = left > 0 ? poll(&p, 1, left) : 0;
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            kill(pid, SIGKILL);
            break;
        }
        ssize_t n = read(fds[0], used + 1 < cap ? out + used : rest, used + 1 < cap ? cap - 1 - used : sizeof(rest));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        if (used + 1 < cap) used += (size_t)n;
        if (in[1] >= 0 && until && memmem(out, used, until, strlen(until))) {
            close(in[1]);
            in[1] = -1;
        }
    }
    if (in[1] >= 0) close(in[1]);
    close(fds[0]);
    if (out && cap) out[used] = '\0';
    int status = 0;
    while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* `out` gets the standard output. */
static bool run(char *const argv[], char *out, size_t cap) {
    return tr_agents_run(argv, NULL, NULL, out, cap);
}

/* -u: without a UTF-8 locale tmux would print tabs and accented letters as "_". */
#define TMUX "tmux", "-u", "-L", "tailremote", "-f", "/dev/null"

/* "=id:" matches that name only, never a longer one. */
static bool target(const char *id, char out[48]) {
    if (!tr_agents_valid_id(id)) return false;
    snprintf(out, 48, "=%s:", id);
    return true;
}

void tr_agents_term_list(char *out, size_t cap) {
    char *argv[] = {TMUX, "list-sessions", "-F", "#{session_name}\t#{@agent}\t#{session_created}\t#{pane_current_path}", NULL};
    if (!run(argv, out, cap)) out[0] = '\0';
}

bool tr_agents_term_exists(const char *id) {
    char t[48];
    if (!target(id, t)) return false;
    char *argv[] = {TMUX, "has-session", "-t", t, NULL};
    return run(argv, NULL, 0);
}

static bool new_id(char out[37]) {
    int fd = open("/proc/sys/kernel/random/uuid", O_RDONLY | O_CLOEXEC);
    bool ok = fd >= 0 && read(fd, out, 36) == 36;
    if (fd >= 0) close(fd);
    out[36] = '\0';
    return ok;
}

int tr_agents_term_start(const char *home, const char *path, const char *agent, const char *profile, const char *id,
                         const char *cwd, char *out) {
    bool claude_code = !strcmp(agent, "claude"), codex = !strcmp(agent, "codex");
    if (!claude_code && !codex && strcmp(agent, "antigravity")) return 400;
    if ((claude_code && !tr_agents_has_profile(home, profile)) || (id && !tr_agents_valid_id(id))) return 400;
    /* tmux expands "#(command)" in a start folder and splits its arguments at a final ";". */
    size_t len = cwd ? strlen(cwd) : 0;
    struct stat st;
    if (!len || cwd[0] != '/' || strchr(cwd, '#') || cwd[len - 1] == ';') return 400;
    if (stat(cwd, &st) || !S_ISDIR(st.st_mode)) return 410;
    if (id) {
        snprintf(out, 37, "%s", id);
        if (tr_agents_term_exists(id)) return 200;
        /* Two programs writing one conversation would damage it. */
        if (!claude_code) return 404;
        if (tr_agents_live(home, id, NULL)) return 409;
    } else if (!new_id(out)) {
        return 500;
    }
    char claude[PATH_MAX], config[PATH_MAX + 32];
    if (!tr_agents_find_program(claude_code ? "claude" : codex ? "codex" : "agy", path, claude, sizeof(claude))) return 404;
    /* Claude Code treats a set CLAUDE_CONFIG_DIR differently, also when it names the default folder. */
    bool standard = !claude_code || !strcmp(profile, ".claude");
    snprintf(config, sizeof(config), "CLAUDE_CONFIG_DIR=%s/%s", home, profile);
    char *argv[40];
    int n = 0;
    /* A scope of its own: restarting the host service must not end the agent. */
    if (getenv("INVOCATION_ID")) {
        char *scope[] = {"systemd-run", "--user", "--scope", "--quiet", "--collect", "--"};
        for (size_t i = 0; i < sizeof(scope) / sizeof(*scope); ++i) argv[n++] = scope[i];
    }
    char *command[] = {TMUX, "new-session", "-d", "-s", out, "-x", "100", "-y", "30", "-c", (char *)cwd,
                       "env", "-u", "CUDA_VISIBLE_DEVICES", "-u", "INVOCATION_ID", "-u", "CLAUDE_CONFIG_DIR"};
    for (size_t i = 0; i < sizeof(command) / sizeof(*command); ++i) argv[n++] = command[i];
    if (!standard) argv[n++] = config;
    argv[n++] = claude;
    if (claude_code) {
        argv[n++] = id ? "--resume" : "--session-id";
        argv[n++] = out;
    }
    /* The list and the message route need to know which agent runs there. */
    char *mark[] = {";", "set-option", "-t", out, "@agent", (char *)agent};
    for (size_t i = 0; i < sizeof(mark) / sizeof(*mark); ++i) argv[n++] = mark[i];
    argv[n] = NULL;
    return run(argv, NULL, 0) ? 200 : 500;
}

static int input_tmux(const char *id, const char *text) {
    char t[48], arg[INPUT_CHUNK + 2];
    if (!target(id, t)) return 400;
    size_t len = text ? strlen(text) : 0;
    if (!len || len > INPUT_MAX) return 400;
    for (size_t done = 0; done < len;) {
        size_t n = len - done < INPUT_CHUNK ? len - done : INPUT_CHUNK;
        while (n > 1 && done + n < len && ((unsigned char)text[done + n] & 0xc0) == 0x80) --n;
        memcpy(arg, text + done, n);
        arg[n] = '\0';
        if (arg[n - 1] == ';') memcpy(arg + n - 1, "\\;", 3);
        char *argv[] = {TMUX, "send-keys", "-t", t, "-l", "--", arg, NULL};
        if (!run(argv, NULL, 0)) return 404;
        done += n;
    }
    return 200;
}

/* Claude Code ends every question and permission prompt with "Esc to cancel". A narrow screen wraps it, so
 * the match ignores blanks. Only the last lines count: the conversation above may quote the phrase. */
static int asking(const char *id) {
    char t[48];
    if (!target(id, t)) return 400;
    char *argv[] = {TMUX, "capture-pane", "-p", "-t", t, NULL};
    char *screen = malloc(SCREEN_MAX);
    if (!screen) return 500;
    if (!run(argv, screen, SCREEN_MAX)) {
        free(screen);
        return 404;
    }
    size_t end = strlen(screen), start = 0;
    while (end && strchr(" \n", screen[end - 1])) --end;
    for (size_t i = end, lines = 0; i && !start; --i)
        if (screen[i - 1] == '\n' && ++lines == 12) start = i;
    size_t used = 0;
    for (size_t i = start; i < end; ++i)
        if (screen[i] != ' ' && screen[i] != '\n') screen[used++] = screen[i];
    screen[used] = '\0';
    int status = strcasestr(screen, "esctocancel") ? 409 : 200;
    free(screen);
    return status;
}

static pid_t parent_of(pid_t pid) {
    char path[64], buf[512];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC), parent = 0;
    ssize_t n = fd < 0 ? 0 : read(fd, buf, sizeof(buf) - 1);
    if (fd >= 0) close(fd);
    buf[n > 0 ? n : 0] = '\0';
    const char *end = strrchr(buf, ')');
    return end && sscanf(end + 1, " %*c %d", &parent) == 1 ? parent : 0;
}

/* The agent itself reads the keys: not a shell below it, where a message and Enter would be a command, not an
 * editor it opened, and not line by line, because a shell would get the lines the agent leaves. */
static bool agent_reads(int terminal, pid_t agent) {
    pid_t front = -1;
    struct termios mode;
    char path[300], own[64], link[64];
    if (ioctl(terminal, TIOCGPGRP, &front) || front <= 0 || front != getpgid(agent) || tcgetattr(terminal, &mode) ||
        (mode.c_lflag & ICANON)) return false;
    snprintf(path, sizeof(path), "/proc/%d/fd/0", (int)agent);
    ssize_t len = readlink(path, own, sizeof(own) - 1);
    own[len > 0 ? len : 0] = '\0';
    DIR *d = opendir("/proc");
    bool alone = d != NULL;
    for (struct dirent *e; alone && (e = readdir(d));) {
        if (parent_of(atoi(e->d_name)) != agent) continue;
        snprintf(path, sizeof(path), "/proc/%s/fd/0", e->d_name);
        len = readlink(path, link, sizeof(link) - 1);
        link[len > 0 ? len : 0] = '\0';
        alone = strcmp(link, own) != 0;
    }
    if (d) closedir(d);
    return alone;
}

/* A copy of the keyboard side of the terminal an agent runs in, or -1. The window that shows it is one of
 * the agent's parents. Only a process of the same user gives it, and not where Yama restricts ptrace. */
static int borrow_terminal(pid_t agent) {
    char path[64], link[64];
    unsigned wanted, number;
    snprintf(path, sizeof(path), "/proc/%d/fd/0", (int)agent);
    ssize_t len = readlink(path, link, sizeof(link) - 1);
    link[len > 0 ? len : 0] = '\0';
    if (sscanf(link, "/dev/pts/%u", &wanted) != 1) return -1;
    int found = -1;
    pid_t pid = agent;
    for (int level = 0; found < 0 && level < 16 && (pid = parent_of(pid)) > 1; ++level) {
        snprintf(path, sizeof(path), "/proc/%d/fd", (int)pid);
        DIR *d = opendir(path);
        int process = d ? (int)syscall(SYS_pidfd_open, pid, 0) : -1;
        for (struct dirent *e; process >= 0 && found < 0 && (e = readdir(d));) {
            len = readlinkat(dirfd(d), e->d_name, link, sizeof(link) - 1);
            link[len > 0 ? len : 0] = '\0';
            if (strcmp(link, "/dev/ptmx") && strcmp(link, "/dev/pts/ptmx")) continue;
            int fd = (int)syscall(SYS_pidfd_getfd, process, atoi(e->d_name), 0);
            if (fd >= 0 && ioctl(fd, TIOCGPTN, &number) == 0 && number == wanted && agent_reads(fd, agent)) found = fd;
            else if (fd >= 0) close(fd);
        }
        if (process >= 0) close(process);
        if (d) closedir(d);
    }
    return found;
}

/* Two texts at once would mix in the agent's input. */
static pthread_mutex_t g_typing = PTHREAD_MUTEX_INITIALIZER;

static bool type(int terminal, const char *text) {
    /* Small pieces, each when there is room: the terminal may be a blocking one and the agent may read nothing. */
    for (size_t len = strlen(text); len;) {
        struct pollfd p = {.fd = terminal, .events = POLLOUT};
        if (poll(&p, 1, 2000) <= 0 || !(p.revents & POLLOUT)) return false;
        ssize_t n = write(terminal, text, len < 256 ? len : 256);
        if (n < 0 && errno != EINTR && errno != EAGAIN) return false;
        if (n <= 0) continue;
        text += n;
        len -= (size_t)n;
    }
    return true;
}

/* An agent in a window of its own keeps running there. The message is typed into that window; while the
 * agent works it queues the message by itself. */
static int message_window(const char *home, const char *id, const char *paste) {
    const char *state;
    pid_t agent = tr_agents_live(home, id, &state);
    if (!agent) return 404;
    if (!strcmp(state, "waiting")) return 409;
    int terminal = borrow_terminal(agent);
    if (terminal < 0) return 500;
    int status = type(terminal, paste) ? 200 : 500;
    /* An open paste would swallow what is typed at the computer next. */
    if (status != 200) type(terminal, "\x1b[201~");
    usleep(200000);
    if (status == 200 && (tr_agents_live(home, id, &state) != agent || !agent_reads(terminal, agent))) status = 500;
    else if (status == 200 && !strcmp(state, "waiting")) status = 409;
    if (status == 200 && !type(terminal, "\r")) status = 500;
    close(terminal);
    return status;
}

/* Ctrl U, for a few lines. Claude Code takes many more at once for a paste. Ctrl Y in the terminal brings the text back. */
#define CLEAR "\x15\x15\x15\x15\x15\x15\x15\x15"
static int clear_input(const char *home, const char *id);
static void stash_input(const char *home, const char *id);

static int send_message(const char *home, const char *id, const char *text, bool command) {
    size_t len = text ? strlen(text) : 0;
    if (!len || len > INPUT_MAX - 16) return 400;
    /* A control character could end the paste early or act as a key. C1 ones are C2 80 to C2 9F in UTF-8. */
    for (const unsigned char *c = (const unsigned char *)text; *c; ++c)
        if ((*c < ' ' && !strchr("\t\r\n", *c)) || *c == 0x7f || (*c == 0xc2 && c[1] < 0xa0)) return 400;
    /* "!" runs a shell command without a permission prompt and "/" a Claude Code command. */
    char first = text[strspn(text, " \t\r\n")];
    if (command ? text[0] != '/' || strpbrk(text, "\r\n") : first == '!' || first == '/') return 400;
    char t[48], agent[32] = "";
    if (!target(id, t)) return 400;
    char *which[] = {TMUX, "display-message", "-p", "-t", t, "#{@agent}", NULL};
    char *paste = malloc(len + 32);
    if (!paste) return 500;
    snprintf(paste, len + 32, "\x1b[200~%s\x1b[201~", text);
    /* display-message also succeeds for a session that tmux does not have. */
    if (!tr_agents_term_exists(id)) {
        const char *state;
        int status = !tr_agents_live(home, id, &state) ? 404 : !strcmp(state, "waiting") ? 409 : 200;
        if (status == 200 && command) status = clear_input(home, id);
        else if (status == 200) stash_input(home, id);
        if (status == 200) status = message_window(home, id, paste);
        free(paste);
        return status;
    }
    /* Only Claude Code's questions are recognised, so Enter could answer one of another agent. */
    int status = !run(which, agent, sizeof(agent)) ? 404 : strcmp(agent, "claude\n") ? 403 : asking(id);
    if (status == 200 && command) status = clear_input(home, id);
    else if (status == 200) stash_input(home, id);
    if (status == 200) status = input_tmux(id, paste);
    free(paste);
    if (status != 200) return status;
    usleep(200000);
    status = asking(id);
    return status == 200 ? input_tmux(id, "\r") : status;
}

int tr_agents_term_message(const char *home, const char *id, const char *text) {
    pthread_mutex_lock(&g_typing);
    int status = send_message(home, id, text, false);
    pthread_mutex_unlock(&g_typing);
    return status;
}

int tr_agents_term_command(const char *home, const char *id, const char *text) {
    pthread_mutex_lock(&g_typing);
    int status = send_message(home, id, text, true);
    pthread_mutex_unlock(&g_typing);
    return status;
}

/* The caller holds g_typing. */
static int press(const char *home, const char *id, const char *text) {
    if (!tr_agents_valid_id(id) || !text || !text[0] || strlen(text) > INPUT_MAX) return 400;
    if (tr_agents_term_exists(id)) return input_tmux(id, text);
    /* Ctrl Z would suspend the agent, and only its own window could wake it. */
    if (strchr(text, '\x1a')) return 400;
    pid_t agent = tr_agents_live(home, id, NULL);
    if (!agent) return 404;
    int terminal = borrow_terminal(agent);
    int status = terminal >= 0 && type(terminal, text) ? 200 : 500;
    if (terminal >= 0) close(terminal);
    return status;
}

int tr_agents_term_input(const char *home, const char *id, const char *text) {
    pthread_mutex_lock(&g_typing);
    int status = press(home, id, text);
    pthread_mutex_unlock(&g_typing);
    return status;
}

/* A server of its own: a mirror is no terminal that can be listed, resumed or stopped. */
#define MIRROR "tmux", "-u", "-L", "tailremote-mirror", "-f", "/dev/null"

/* Takes out the addresses of links. The apps know colours only and would show them as text. */
static void drop_links(char *screen) {
    char *to = screen;
    for (const char *p = screen; *p;) {
        if (p[0] != '\x1b' || p[1] != ']') { *to++ = *p++; continue; }
        p += strcspn(p + 1, "\a\x1b\n") + 1;
        if (*p == '\a') ++p;
        else if (p[0] == '\x1b' && p[1] == '\\') p += 2;
    }
    *to = '\0';
}

static bool take_screen(tr_jb_t *jb, const char *socket, char *t) {
    /* The dot tells a mirror that someone looks. */
    bool mirror = strcmp(socket, "tailremote") != 0;
    char size[96];
    char *where[] = {"tmux", "-u", "-L", (char *)socket, "-f", "/dev/null", "display-message", "-p", "-t", t,
                     "#{cursor_x} #{cursor_y} #{pane_width} #{pane_height}", mirror ? ";" : NULL, "send-keys", "-t", t, "-l", ".", NULL};
    char *capture[] = {"tmux", "-u", "-L", (char *)socket, "-f", "/dev/null", "capture-pane", "-p", "-e", "-t", t, NULL};
    int x, y, cols, rows;
    char *screen = malloc(SCREEN_MAX);
    bool ok = screen && run(where, size, sizeof(size)) && sscanf(size, "%d %d %d %d", &x, &y, &cols, &rows) == 4 &&
              run(capture, screen, SCREEN_MAX);
    if (ok) {
        drop_links(screen);
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "screen", screen);
        tr_jb_kv_int(jb, "x", x);
        tr_jb_kv_int(jb, "y", y);
        tr_jb_kv_int(jb, "cols", cols);
        tr_jb_kv_int(jb, "rows", rows);
        tr_jb_obj_end(jb);
    }
    free(screen);
    return ok;
}

int tr_agents_term_screen(tr_jb_t *jb, const char *home, const char *id) {
    char t[64], name[56], program[64], path[64], pid[16], x[16], y[16], now[48];
    if (!target(id, t)) return 400;
    if (take_screen(jb, "tailremote", t)) return 200;
    pid_t agent = tr_agents_live(home, id, NULL);
    if (!agent) return 404;
    snprintf(path, sizeof(path), "/proc/%d/fd/1", (int)agent);
    struct winsize size = {0};
    int window = open(path, O_RDONLY | O_NOCTTY | O_CLOEXEC);
    bool known = window >= 0 && ioctl(window, TIOCGWINSZ, &size) == 0 && size.ws_col && size.ws_row;
    if (window >= 0) close(window);
    if (!known) return 500;
    /* This very program, also after an update has replaced its file. */
    snprintf(program, sizeof(program), "/proc/%d/exe", (int)getpid());
    /* With the pid: the conversation may since have moved to another process. */
    snprintf(name, sizeof(name), "%s-%d", id, (int)agent);
    snprintf(t, sizeof(t), "=%s:", name);
    snprintf(pid, sizeof(pid), "%d", (int)agent);
    snprintf(x, sizeof(x), "%d", size.ws_col);
    snprintf(y, sizeof(y), "%d", size.ws_row);
    /* display-message also succeeds for a session that tmux does not have. */
    char *has[] = {MIRROR, "has-session", "-t", t, NULL};
    char *measure[] = {MIRROR, "display-message", "-p", "-t", t, "#{pane_width} #{pane_height}", NULL};
    int cols = 0, rows = 0;
    if (!run(has, NULL, 0) || !run(measure, now, sizeof(now)) || sscanf(now, "%d %d", &cols, &rows) != 2) {
        char *start[] = {MIRROR, "new-session", "-d", "-s", name, "-x", x, "-y", y, program, TR_AGENTS_MIRROR, pid,
                         ";", "set-option", "-g", "status", "off", NULL};
        run(start, NULL, 0);
        /* The agent draws everything again first. */
        usleep(500000);
    } else if (cols != size.ws_col || (rows != size.ws_row && rows != size.ws_row + 1)) {
        /* One row less is the mirror's own nudge. */
        char *fit[] = {MIRROR, "resize-window", "-t", t, "-x", x, "-y", y, NULL};
        run(fit, NULL, 0);
    }
    return take_screen(jb, "tailremote-mirror", t) ? 200 : 500;
}

/* The agent's screen without colours, or NULL. */
static char *plain_screen(const char *home, const char *id) {
    tr_jb_t jb;
    tr_jb_init(&jb, 16384);
    int status = tr_agents_term_screen(&jb, home, id);
    size_t len = 0, used = 0;
    char *json = tr_jb_take(&jb, &len);
    tr_jv_t *v = status == 200 && json ? tr_json_parse(json, len) : NULL;
    const char *s = tr_jv_str(tr_jv_get(v, "screen"), NULL);
    char *out = s ? malloc(strlen(s) + 1) : NULL;
    while (out && *s) {
        if (*s == '\x1b') {
            /* "ESC [ numbers letter", or a two character escape. */
            if (*++s == '[') s += 1 + strspn(s + 1, "0123456789;:?");
            if (*s) ++s;
        } else out[used++] = *s++;
    }
    if (out) out[used] = '\0';
    tr_json_free(v);
    free(json);
    return out;
}

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* The open menu on a screen: what is below the last line of "▔". NULL = none is open. */
static char *menu_of(char *screen) {
    char *menu = NULL;
    for (char *p = screen; p && (p = strstr(p, "▔▔▔▔")); p += strspn(p, "▔")) menu = p;
    return menu;
}

/* Waits until the menu is open and differs from `old` (NULL = until any is open), or with `gone` until none is.
 * Returns the menu to free, or NULL. */
static char *wait_menu(const char *home, const char *id, const char *old, const char *needs, bool gone, int64_t until) {
    do {
        char *screen = plain_screen(home, id), *menu = menu_of(screen);
        bool ok = gone ? screen && !menu : menu && (!old || strcmp(menu, old)) && (!needs || strstr(menu, needs));
        char *copy = ok ? strdup(menu ? menu : "") : NULL;
        free(screen);
        if (ok) return copy;
        usleep(80000);
    } while (now_ms() < until);
    return NULL;
}

/* What is typed in the agent's input: between the last two rules on its screen. A copy to free, or NULL. */
static char *draft_of(const char *screen) {
    const char *top = NULL, *bottom = NULL;
    for (const char *p = screen; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
        if (strncmp(p, "────", strlen("────"))) continue;
        top = bottom;
        bottom = p;
    }
    return top ? strndup(top, (size_t)(bottom - top)) : NULL;
}

/* A command counts only at the start, so what is typed there goes first. 500 when the input does not get empty. */
static int clear_input(const char *home, const char *id) {
    char *old = NULL;
    int status = 200, same = 0;
    bool empty = false;
    for (int i = 0; status == 200 && !empty; ++i) {
        status = i < 40 ? press(home, id, CLEAR) : 500;
        usleep(150000);
        char *screen = plain_screen(home, id), *now = draft_of(screen);
        free(screen);
        const char *text = now ? strstr(now, "❯") : NULL;
        if (text) {
            text += strlen("❯");
            /* The keys take a line at a time, so one line that stays is the hint an empty input shows. */
            const char *end = text + strcspn(text, "\n");
            same = old && !strcmp(now, old) ? same + 1 : 0;
            empty = !text[strspn(text, " \n\u00a0")] || (same >= 5 && !end[strspn(end, " \n")]);
        }
        free(old);
        old = now;
    }
    free(old);
    return status;
}

/* Ctrl S: Claude Code puts what is typed there aside and brings it back after the next message. In an empty input the
   key brings back what was put aside earlier, so another text there goes back again. */
static void stash_input(const char *home, const char *id) {
    char *old = NULL;
    for (int i = 0; i < 4; ++i) {
        char *screen = plain_screen(home, id), *now = draft_of(screen);
        free(screen);
        const char *text = now ? strstr(now, "❯") : NULL;
        if (text) text += strlen("❯");
        /* What the key does not change is the hint of an empty input. A shell command there has another sign. */
        bool done = !now || (text && !text[strspn(text, " \n\u00a0")]) || (old && !strcmp(now, old));
        free(old);
        old = now;
        if (done || press(home, id, "\x13") != 200) break;
        usleep(200000);
    }
    free(old);
}

/* Whether the marked line of the menu is this message. The menu shows its first line, with "…" when there is more. */
static bool marks(const char *menu, const char *text) {
    const char *line = strstr(menu, "❯ ");
    if (!line) return false;
    line += strlen("❯ ");
    size_t len = strcspn(line, "\n");
    while (len && line[len - 1] == ' ') --len;
    bool cut = len >= strlen("…") && !strncmp(line + len - strlen("…"), "…", strlen("…"));
    if (cut) len -= strlen("…");
    size_t same = 0;
    text += strspn(text, " \t\r\n");
    for (size_t i = 0; i < len;) {
        if (line[i] == ' ') {
            /* A line break shows as a blank. */
            size_t blanks = strspn(text, " \t\r\n");
            if (!blanks) return false;
            text += blanks;
            i += strspn(line + i, " ");
        } else {
            if (line[i++] != *text++) return false;
            ++same;
        }
    }
    return same > 0 && (cut || !text[strspn(text, " \t\r\n")]);
}

/* The number in front of a choice of the open menu, or 0. Adds every way back to jb when it is given. */
static char find_choice(const char *menu, const char *wanted, tr_jb_t *jb) {
    char found = 0;
    for (const char *p = menu; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
        const char *line = p + strspn(p, " ");
        if (!strncmp(line, "❯ ", strlen("❯ "))) line += strlen("❯ ");
        if (line[0] < '1' || line[0] > '9' || strncmp(line + 1, ". Restore", 9)) continue;
        char label[120];
        int len = (int)strcspn(line + 3, "\n");
        while (len && line[2 + len] == ' ') --len;
        snprintf(label, sizeof(label), "%.*s", len, line + 3);
        if (jb) tr_jb_str(jb, label);
        if (!strcmp(label, wanted)) found = line[0];
    }
    return found;
}

static int rewind_menu(tr_jb_t *jb, const char *home, const char *id, const char *text, const tr_jv_t *newer, const char *choice) {
    const char *state;
    int skip = -1;
    if (!tr_agents_live(home, id, &state)) return 404;
    if (strcmp(state, "idle")) return 409;
    int64_t end = now_ms() + 12000;
    int status = send_message(home, id, "/rewind", true);
    if (status != 200) return status;
    char *menu = wait_menu(home, id, NULL, "Rewind", false, now_ms() + 4000);
    if (!menu) return 500;
    status = 500;
    while (now_ms() < end) {
        if (marks(menu, text)) {
            /* Newer messages that look the same in the menu come first. */
            if (skip < 0) {
                skip = 0;
                for (size_t i = 0; i < tr_jv_len(newer); ++i) skip += marks(menu, tr_jv_str(tr_jv_at(newer, i), ""));
            }
            if (!skip--) {
                status = 200;
                break;
            }
        }
        if (press(home, id, "\x1b[A") != 200) break;
        char *next = wait_menu(home, id, menu, "Rewind", false, now_ms() + 1000);
        if (!next) {
            /* The first message is marked. */
            status = 404;
            break;
        }
        free(menu);
        menu = next;
    }
    char number = 0;
    if (status == 200) {
        press(home, id, "\r");
        char *next = wait_menu(home, id, menu, "1. ", false, now_ms() + 3000);
        if (next) {
            free(menu);
            menu = next;
        }
        if (next && !choice[0]) {
            tr_jb_obj_begin(jb);
            tr_jb_kv_arr_begin(jb, "choices");
        }
        number = next ? find_choice(next, choice, choice[0] ? NULL : jb) : 0;
        if (next && !choice[0]) {
            tr_jb_arr_end(jb);
            tr_jb_obj_end(jb);
        }
        if (!next || (choice[0] && !number)) status = 500;
    }
    if (number) {
        press(home, id, (char[]){number, '\0'});
        free(menu);
        menu = wait_menu(home, id, NULL, NULL, true, now_ms() + 5000);
        if (!menu) return 500;
        /* Claude Code puts the message back into its input, but it goes on in the app. */
        usleep(300000);
        clear_input(home, id);
    }
    /* Esc closes one level. One too many would open the menu again. */
    for (int i = 0; i < 3 && !number; ++i) {
        press(home, id, "\x1b");
        char *closed = wait_menu(home, id, NULL, NULL, true, now_ms() + 700);
        if (closed) {
            free(closed);
            break;
        }
    }
    free(menu);
    return status;
}

int tr_agents_term_rewind(tr_jb_t *jb, const char *home, const char *id, const char *text, const tr_jv_t *newer, const char *choice) {
    if (!tr_agents_valid_id(id) || !text[strspn(text, " \t\r\n")] || tr_jv_len(newer) > 1000) return 400;
    pthread_mutex_lock(&g_typing);
    int status = rewind_menu(jb, home, id, text, newer, choice);
    pthread_mutex_unlock(&g_typing);
    return status;
}

/* "question" is the text of the open menu, "choices" its numbered lines. */
static void write_question(tr_jb_t *jb, char *menu) {
    char text[4000] = "", *start = NULL;
    size_t used = 0, n = 0;
    bool whole = true, marked = false;
    struct { char key[2], *label; } choices[9];
    if (menu) menu += strspn(menu, "▔ ");
    /* A plan can hold a numbered list too: the choices are the last one, and one of them has the mark. */
    for (char *p = menu; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
        char *line = p + strspn(p, " ");
        if (!strncmp(line, "❯ ", strlen("❯ "))) line += strlen("❯ ");
        if (!strncmp(line, "1. ", 3)) start = p;
    }
    for (char *next = menu, *save = NULL, *p; start && (p = strtok_r(next, "\n", &save)); next = NULL) {
        bool choice = p >= start;
        p += strspn(p, " ");
        bool mark = !strncmp(p, "❯ ", strlen("❯ "));
        if (mark) p += strlen("❯ ");
        size_t len = strlen(p);
        while (len && p[len - 1] == ' ') p[--len] = '\0';
        if (!choice) {
            /* What does not show in full must not be answered here. */
            whole = whole && used + len + 2 < sizeof(text);
            if (whole && len) used += (size_t)snprintf(text + used, sizeof(text) - used, "%s%s", used ? "\n" : "", p);
        } else if (n < 9 && p[0] == (char)('1' + n) && p[1] == '.' && p[2] == ' ') {
            choices[n].key[0] = p[0];
            choices[n].key[1] = '\0';
            choices[n++].label = p + 3;
            marked = marked || mark;
        }
    }
    if (!whole || !marked) n = 0;
    tr_jb_kv_str(jb, "question", n ? text : "");
    tr_jb_kv_arr_begin(jb, "choices");
    for (size_t i = 0; i < n; ++i) {
        tr_jb_obj_begin(jb);
        tr_jb_kv_str(jb, "key", choices[i].key);
        tr_jb_kv_str(jb, "label", choices[i].label);
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
}

int tr_agents_term_working(tr_jb_t *jb, const char *home, const char *id) {
    static const char *const signs[] = {"·", "✢", "✳", "✶", "✻", "✽", "●", "*"};
    if (!tr_agents_valid_id(id)) return 400;
    const char *state;
    if (!tr_agents_live(home, id, &state)) {
        if (!tr_agents_term_exists(id)) return 404;
        state = "waiting";
    }
    char *screen = plain_screen(home, id);
    if (!screen) return 500;
    char line[300] = "", *menu = menu_of(screen);
    if (menu) menu = strdup(menu);
    tr_jb_obj_begin(jb);
    /* What shows of the conversation, and what is typed under it, tell where a rewind went. */
    char *draft = menu || strcmp(state, "idle") ? NULL : draft_of(screen);
    if (draft) {
        char *said = strndup(screen, (size_t)(strstr(screen, draft) - screen));
        const char *typed = strstr(draft, "❯");
        tr_jb_kv_str(jb, "conversation", said ? said : "");
        tr_jb_kv_str(jb, "draft", typed ? typed + strlen("❯") : "");
        free(said);
    }
    free(draft);
    for (char *p = screen, *save = NULL; (p = strtok_r(p, "\n", &save)); p = NULL)
        for (size_t i = 0; i < sizeof(signs) / sizeof(*signs); ++i)
            if (!strncmp(p, signs[i], strlen(signs[i])) && p[strlen(signs[i])] == ' ' && (strstr(p, "…") || strstr(p, "retrying")))
                snprintf(line, sizeof(line), "%s", p + strlen(signs[i]) + 1);
    free(screen);
    tr_jb_kv_str(jb, "line", line);
    write_question(jb, menu);
    tr_jb_obj_end(jb);
    free(menu);
    return 200;
}

bool tr_agents_profile_of(const char *home, pid_t agent, char *out, size_t cap) {
    char path[64], *buf = malloc(256u << 10);
    snprintf(out, cap, ".claude");
    snprintf(path, sizeof(path), "/proc/%d/environ", (int)agent);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    size_t used = 0;
    for (ssize_t n; buf && fd >= 0 && used < (256u << 10) - 1 && (n = read(fd, buf + used, (256u << 10) - 1 - used)) > 0;) used += (size_t)n;
    if (fd >= 0) close(fd);
    if (buf) buf[used] = '\0';
    bool known = used > 0;
    for (char *p = buf; buf && p < buf + used; p += strlen(p) + 1) {
        if (strncmp(p, "CLAUDE_CONFIG_DIR=", 18)) continue;
        while (p[18] && p[strlen(p) - 1] == '/') p[strlen(p) - 1] = '\0';
        size_t len = strlen(home);
        const char *name = p + 18 + len + 1;
        known = !p[18] || (!strncmp(p + 18, home, len) && p[18 + len] == '/' && name[0] && !strchr(name, '/'));
        if (known && p[18]) snprintf(out, cap, "%s", name);
        break;
    }
    free(buf);
    return known;
}

/* A shell that edits its line itself, so that it says when it is ready. */
static bool is_shell(pid_t pid) {
    char path[64], name[32] = "";
    snprintf(path, sizeof(path), "/proc/%d/comm", (int)pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd >= 0 ? read(fd, name, sizeof(name) - 1) : 0;
    if (fd >= 0) close(fd);
    name[n > 0 ? n : 0] = '\0';
    return !strcmp(name, "zsh\n") || !strcmp(name, "bash\n");
}

static bool shell_reads(int terminal, pid_t shell) {
    pid_t front = -1;
    struct termios mode;
    return !ioctl(terminal, TIOCGPGRP, &front) && front > 0 && front == getpgid(shell) && !tcgetattr(terminal, &mode) &&
           !(mode.c_lflag & ICANON);
}

static int switch_profile(const char *home, const char *path, const char *id, const char *profile) {
    const char *state;
    pid_t agent = tr_agents_live(home, id, &state);
    if (!agent) return 404;
    if (strcmp(state, "idle") || tr_agents_has_shell(home, id)) return 409;
    char link[64], cwd[PATH_MAX], command[2 * PATH_MAX], out[37], file[PATH_MAX], there[2 * PATH_MAX], folder[PATH_MAX];
    snprintf(link, sizeof(link), "/proc/%d/cwd", (int)agent);
    ssize_t len = readlink(link, cwd, sizeof(cwd) - 1);
    if (len <= 0) return 500;
    cwd[len] = '\0';
    bool own = tr_agents_term_exists(id);
    pid_t shell = parent_of(agent);
    /* Nothing may end before it is sure that the conversation can go on: "<project>/<id>.jsonl" is there too, */
    if (!tr_agents_file(home, id, file, sizeof(file))) return 400;
    const char *tail = strrchr(file, '/');
    while (tail > file && *--tail != '/') {}
    snprintf(there, sizeof(there), "%s/%s/projects%s", home, profile, tail);
    if (access(there, R_OK)) return 400;
    /* and it starts in the same folder. tr_agents_term_start refuses some names. */
    snprintf(link, sizeof(link), "/proc/%d/cwd", (int)shell);
    len = readlink(link, folder, sizeof(folder) - 1);
    folder[len > 0 ? len : 0] = '\0';
    if (own ? strchr(cwd, '#') || cwd[strlen(cwd) - 1] == ';' : strcmp(folder, cwd)) return 400;
    int terminal = own ? -1 : borrow_terminal(agent), process = (int)syscall(SYS_pidfd_open, agent, 0);
    /* The home folder is typed into a shell. */
    bool ready = process >= 0 && (own || (terminal >= 0 && is_shell(shell) &&
                 strspn(home, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/._-") == strlen(home)));
    int status = ready ? send_message(home, id, "/exit", true) : 400;
    struct pollfd ended = {.fd = process, .events = POLLIN};
    if (status == 200 && poll(&ended, 1, 10000) != 1) status = 500;
    if (process >= 0) close(process);
    int64_t until = now_ms() + 4000;
    if (status == 200 && own) {
        while (tr_agents_term_exists(id) && now_ms() < until) usleep(50000);
        status = tr_agents_term_start(home, path, "claude", profile, id, cwd, out);
    } else if (status == 200) {
        while (!shell_reads(terminal, shell) && now_ms() < until) usleep(50000);
        /* Claude Code treats a set CLAUDE_CONFIG_DIR differently, also when it names the default folder. */
        if (!strcmp(profile, ".claude")) snprintf(command, sizeof(command), CLEAR "env -u CLAUDE_CONFIG_DIR claude --resume %s\r", id);
        else snprintf(command, sizeof(command), CLEAR "CLAUDE_CONFIG_DIR=%s/%s claude --resume %s\r", home, profile, id);
        if (!shell_reads(terminal, shell) || !type(terminal, command)) status = 500;
    }
    if (terminal >= 0) close(terminal);
    until = now_ms() + 10000;
    while (status == 200 && !tr_agents_live(home, id, NULL)) {
        if (now_ms() >= until) status = 500;
        usleep(100000);
    }
    return status;
}

int tr_agents_term_switch(const char *home, const char *path, const char *id, const char *profile) {
    /* find_profiles() gives folder names of the home folder; only plain ones may reach a shell. */
    if (!tr_agents_valid_id(id) || !tr_agents_has_profile(home, profile) ||
        strspn(profile, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != strlen(profile)) return 400;
    pthread_mutex_lock(&g_typing);
    int status = switch_profile(home, path, id, profile);
    pthread_mutex_unlock(&g_typing);
    return status;
}

/* Opens a terminal window on this computer's screen, attached to the same tmux session. */
int tr_agents_term_show(const char *id) {
    char t[48];
    if (!target(id, t)) return 400;
    if (!tr_agents_term_exists(id)) return 404;
    /* Its own scope, so that restarting the host does not close the window; --no-block returns at once. */
    char *argv[] = {"systemd-run", "--user", "--collect", "--quiet", "--no-block", "--",
                    "ptyxis", "--new-window", "--", "tmux", "-u", "-L", "tailremote", "attach", "-t", t, NULL};
    char *other[] = {"systemd-run", "--user", "--collect", "--quiet", "--no-block", "--",
                     "xdg-terminal-exec", "tmux", "-u", "-L", "tailremote", "attach", "-t", t, NULL};
    bool ptyxis = access("/usr/bin/ptyxis", X_OK) == 0;
    return run(ptyxis ? argv : other, NULL, 0) ? 200 : 500;
}

int tr_agents_term_resize(const char *id, int cols, int rows) {
    char t[48], x[16], y[16];
    if (!target(id, t) || cols < 20 || cols > 400 || rows < 5 || rows > 200) return 400;
    snprintf(x, sizeof(x), "%d", cols);
    snprintf(y, sizeof(y), "%d", rows);
    char *argv[] = {TMUX, "resize-window", "-t", t, "-x", x, "-y", y, NULL};
    return run(argv, NULL, 0) ? 200 : 404;
}

int tr_agents_term_stop(const char *id) {
    char t[48];
    if (!target(id, t)) return 400;
    char *argv[] = {TMUX, "kill-session", "-t", t, NULL};
    return run(argv, NULL, 0) ? 200 : 404;
}

int tr_agents_delete(const char *home, const char *id) {
    char file[PATH_MAX];
    if (!tr_agents_valid_id(id)) return 400;
    if (tr_agents_term_exists(id) || tr_agents_live(home, id, NULL)) return 409;
    if (!tr_agents_file(home, id, file, sizeof(file))) return 404;
    char *argv[] = {"gio", "trash", "--", file, NULL};
    if (!run(argv, NULL, 0)) return 500;
    /* The folder with the same name holds its helpers' conversations and long tool results. */
    struct stat st;
    file[strlen(file) - strlen(".jsonl")] = '\0';
    return lstat(file, &st) || run(argv, NULL, 0) ? 200 : 500;
}
