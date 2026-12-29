#include "tr_agents.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/ptrace.h>
/* After sys/ptrace.h, whose names it would replace. */
#include <linux/ptrace.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define IDLE_MS 10000
#define NUDGE_MS 150
#define WRITE_MS 1000

static volatile sig_atomic_t g_resized = 1, g_end;

static void on_signal(int sig) {
    if (sig == SIGWINCH) g_resized = 1;
    else if (sig != SIGALRM) g_end = 1;
}

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool writes_to(pid_t pid, uint64_t fd, const char *terminal) {
    char path[64], link[64];
    snprintf(path, sizeof(path), "/proc/%d/fd/%d", (int)pid, (int)fd);
    ssize_t n = readlink(path, link, sizeof(link) - 1);
    link[n > 0 ? n : 0] = '\0';
    return !strcmp(link, terminal);
}

/* The agent is stopped meanwhile, so a screen that takes nothing ends the mirror instead of holding it. */
static bool print(const char *text, size_t len) {
    int64_t end = now_ms() + WRITE_MS;
    while (len) {
        ssize_t n = write(STDOUT_FILENO, text, len);
        if (n > 0) {
            text += n;
            len -= (size_t)n;
            continue;
        }
        struct pollfd p = {.fd = STDOUT_FILENO, .events = POLLOUT};
        int64_t left = end - now_ms();
        if (g_end || left <= 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) return false;
        poll(&p, 1, (int)left);
    }
    return true;
}

/* Prints `len` bytes from the memory of the agent. */
static void copy(pid_t pid, uint64_t from, size_t len) {
    static char buf[64u << 10];
    while (len) {
        struct iovec here = {buf, len < sizeof(buf) ? len : sizeof(buf)}, there = {(void *)(uintptr_t)from, here.iov_len};
        ssize_t n = process_vm_readv(pid, &here, 1, &there, 1, 0);
        if (n <= 0) return;
        if (!print(buf, (size_t)n)) {
            g_end = 1;
            return;
        }
        from += (uint64_t)n;
        len -= (size_t)n;
    }
}

static void copy_call(pid_t pid, const uint64_t call[4], size_t written) {
    if (call[0] == SYS_write) {
        copy(pid, call[2], written);
        return;
    }
    struct iovec parts[64];
    size_t count = call[3] < 64 ? call[3] : 64;
    struct iovec here = {parts, count * sizeof(*parts)}, there = {(void *)(uintptr_t)call[2], count * sizeof(*parts)};
    if (process_vm_readv(pid, &here, 1, &there, 1, 0) != (ssize_t)here.iov_len) return;
    for (size_t i = 0; i < count && written; ++i) {
        size_t n = parts[i].iov_len < written ? parts[i].iov_len : written;
        copy(pid, (uint64_t)(uintptr_t)parts[i].iov_base, n);
        written -= n;
    }
}

int tr_agents_mirror(pid_t pid) {
    char path[64], terminal[64];
    snprintf(path, sizeof(path), "/proc/%d/fd/1", (int)pid);
    ssize_t len = readlink(path, terminal, sizeof(terminal) - 1);
    terminal[len > 0 ? len : 0] = '\0';
    int window = strncmp(terminal, "/dev/pts/", 9) ? -1 : open(terminal, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (window < 0) return 1;
    struct termios mode, real_mode;
    if (tcgetattr(STDIN_FILENO, &mode) == 0) {
        cfmakeraw(&mode);
        /* The copy is taken before the window's terminal turns "\n" into "\r\n". */
        if (tcgetattr(window, &real_mode) == 0) mode.c_oflag = real_mode.c_oflag;
        tcsetattr(STDIN_FILENO, TCSANOW, &mode);
    }
    fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK | fcntl(STDIN_FILENO, F_GETFL));
    /* Without SA_RESTART, so that they end the wait below. */
    struct sigaction action = {.sa_handler = on_signal};
    sigaction(SIGALRM, &action, NULL);
    sigaction(SIGWINCH, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    struct itimerval tick = {{0, 50000}, {0, 50000}};
    /* shortcut: only the main thread is followed, because Claude Code draws there; follow every thread if that changes. */
    if (ptrace(PTRACE_SEIZE, pid, 0, PTRACE_O_TRACESYSGOOD) || ptrace(PTRACE_INTERRUPT, pid, 0, 0)) return 1;
    setitimer(ITIMER_REAL, &tick, NULL);
    struct winsize real = {0}, shorter = {0};
    uint64_t call[4] = {0};
    int64_t seen = now_ms(), nudged = 0;
    while (!g_end) {
        int status;
        pid_t got = waitpid(pid, &status, __WALL);
        if (got < 0 && errno != EINTR) break;
        if (got == pid) {
            if (!WIFSTOPPED(status)) break;
            int sig = WSTOPSIG(status), event = status >> 16, give = 0;
            if (sig == (SIGTRAP | 0x80)) {
                struct __ptrace_syscall_info info;
                memset(&info, 0, sizeof(info));
                ptrace(PTRACE_GET_SYSCALL_INFO, pid, sizeof(info), &info);
                if (info.op == PTRACE_SYSCALL_INFO_ENTRY) {
                    call[0] = info.entry.nr;
                    memcpy(call + 1, info.entry.args, 3 * sizeof(*call));
                } else if (info.op == PTRACE_SYSCALL_INFO_EXIT && (call[0] == SYS_write || call[0] == SYS_writev) &&
                           info.exit.rval > 0 && writes_to(pid, call[1], terminal)) {
                    copy_call(pid, call, (size_t)info.exit.rval);
                }
            } else if (event == PTRACE_EVENT_STOP && sig != SIGTRAP) {
                /* Stopped by job control: it must stay stopped. */
                ptrace(PTRACE_LISTEN, pid, 0, 0);
                continue;
            } else if (!event) {
                give = sig;
            }
            ptrace(PTRACE_SYSCALL, pid, 0, give);
        }
        int64_t now = now_ms();
        /* Another size and back makes the agent draw everything. The window may have changed it meanwhile. */
        struct winsize size;
        if (nudged && now - nudged >= NUDGE_MS) {
            if (!ioctl(window, TIOCGWINSZ, &size) && !memcmp(&size, &shorter, sizeof(size))) ioctl(window, TIOCSWINSZ, &real);
            nudged = 0;
        } else if (!nudged && g_resized && !ioctl(window, TIOCGWINSZ, &real) && real.ws_row > 2) {
            g_resized = 0;
            shorter = real;
            --shorter.ws_row;
            ioctl(window, TIOCSWINSZ, &shorter);
            nudged = now;
        }
        /* The host sends a dot with each look. */
        char keys[256];
        ssize_t n = read(STDIN_FILENO, keys, sizeof(keys));
        if (n > 0 && memchr(keys, '.', (size_t)n)) seen = now;
        if (!nudged && now - seen > IDLE_MS) break;
    }
    struct winsize size;
    if (nudged && !ioctl(window, TIOCGWINSZ, &size) && !memcmp(&size, &shorter, sizeof(size))) ioctl(window, TIOCSWINSZ, &real);
    /* The kernel lets the agent run on when this process ends. */
    return 0;
}
