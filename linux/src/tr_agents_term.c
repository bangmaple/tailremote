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

/* Runs argv without a shell. Returns true on exit status 0; `out` gets its standard output. */
static bool run(char *const argv[], char *out, size_t cap) {
    int fds[2];
    if (pipe2(fds, O_CLOEXEC)) return false;
    pid_t pid = fork();
    if (pid == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        signal(SIGPIPE, SIG_DFL);
        int null = open("/dev/null", O_RDWR);
        dup2(null, 0);
        dup2(fds[1], 1);
        dup2(null, 2);
        /* The tmux server lives on and must not hold the sockets of this host. */
        close_range(3, ~0U, 0);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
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
    }
    close(fds[0]);
    if (out && cap) out[used] = '\0';
    int status = 0;
    while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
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
    if (!len || cwd[0] != '/' || strchr(cwd, '#') || cwd[len - 1] == ';' || stat(cwd, &st) || !S_ISDIR(st.st_mode))
        return 400;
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

static int send_message(const char *home, const char *id, const char *text) {
    size_t len = text ? strlen(text) : 0;
    if (!len || len > INPUT_MAX - 16) return 400;
    /* A control character could end the paste early or act as a key. C1 ones are C2 80 to C2 9F in UTF-8. */
    for (const unsigned char *c = (const unsigned char *)text; *c; ++c)
        if ((*c < ' ' && !strchr("\t\r\n", *c)) || *c == 0x7f || (*c == 0xc2 && c[1] < 0xa0)) return 400;
    /* "!" runs a shell command without a permission prompt and "/" a Claude Code command. */
    char first = text[strspn(text, " \t\r\n")];
    if (first == '!' || first == '/') return 400;
    char t[48], agent[32] = "";
    if (!target(id, t)) return 400;
    char *which[] = {TMUX, "display-message", "-p", "-t", t, "#{@agent}", NULL};
    char *paste = malloc(len + 16);
    if (!paste) return 500;
    snprintf(paste, len + 16, "\x1b[200~%s\x1b[201~", text);
    /* display-message also succeeds for a session that tmux does not have. */
    if (!tr_agents_term_exists(id)) {
        int status = message_window(home, id, paste);
        free(paste);
        return status;
    }
    /* Only Claude Code's questions are recognised, so Enter could answer one of another agent. */
    int status = !run(which, agent, sizeof(agent)) ? 404 : strcmp(agent, "claude\n") ? 403 : asking(id);
    if (status == 200) status = input_tmux(id, paste);
    free(paste);
    if (status != 200) return status;
    usleep(200000);
    status = asking(id);
    return status == 200 ? input_tmux(id, "\r") : status;
}

int tr_agents_term_message(const char *home, const char *id, const char *text) {
    pthread_mutex_lock(&g_typing);
    int status = send_message(home, id, text);
    pthread_mutex_unlock(&g_typing);
    return status;
}

int tr_agents_term_input(const char *home, const char *id, const char *text) {
    if (!tr_agents_valid_id(id) || !text || !text[0] || strlen(text) > INPUT_MAX) return 400;
    if (tr_agents_term_exists(id)) return input_tmux(id, text);
    /* Ctrl Z would suspend the agent, and only its own window could wake it. */
    if (strchr(text, '\x1a')) return 400;
    pid_t agent = tr_agents_live(home, id, NULL);
    if (!agent) return 404;
    pthread_mutex_lock(&g_typing);
    int terminal = borrow_terminal(agent);
    int status = terminal >= 0 && type(terminal, text) ? 200 : 500;
    if (terminal >= 0) close(terminal);
    pthread_mutex_unlock(&g_typing);
    return status;
}

/* A server of its own: a mirror is no terminal that can be listed, resumed or stopped. */
#define MIRROR "tmux", "-u", "-L", "tailremote-mirror", "-f", "/dev/null"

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
