/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The real platform: everything in platform.h on top of libSystem and xnu.
 * The core never sees these calls; the host suite replaces this file with
 * Tests/host/launchd/fake_platform.c.
 *
 * Spawn attributes: posix_spawn plus file actions (spawn(3),
 * Kernel/xnu/libsyscall/wrappers/spawn/spawn.h). Every job starts as
 * /usr/libexec/xpcproxy: launchd gives the proxy the job's process group,
 * process type, resource coalition and registered bootstrap port through
 * spawn_private.h attributes, so no attribute is added to xnu. The job
 * itself arrives over the inherited JOBWIRE_FD descriptor (jobwire.h);
 * xpcproxy applies RootDirectory, WorkingDirectory, limits, Nice, Umask,
 * groups, user and stdio and execs in place, reporting a failed step on the
 * same descriptor (Docs/spec/launchd.md, ADR-250).
 */

#include "console.h"
#include "helper.h"
#include "jobwire.h"
#include "mach.h"
#include "map.h"
#include "platform.h"
#include "state_file.h"
#include "state_program.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <libproc.h>
#include <limits.h>
#include <mach/mach.h>
#include <mach/task_special_ports.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <spawn_private.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/coalition.h>
#include <sys/event.h>
#include <sys/mount.h>
#include <sys/proc_info_private.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef POSIX_SPAWN_SETSIGMASK
#define POSIX_SPAWN_SETSIGMASK 0x0008
#endif
#ifndef POSIX_SPAWN_SETSID
#define POSIX_SPAWN_SETSID 0x0400
#endif
#ifndef POSIX_SPAWN_CLOEXEC_DEFAULT
#define POSIX_SPAWN_CLOEXEC_DEFAULT 0x4000
#endif

/* Kernel/xnu/bsd/sys/spawn_internal.h: POSIX_SPAWN_PROC_TYPE_* values. */
#define SPAWN_PROC_TYPE_DAEMON_STANDARD 0x00000300
#define SPAWN_PROC_TYPE_DAEMON_INTERACTIVE 0x00000400
#define SPAWN_PROC_TYPE_DAEMON_BACKGROUND 0x00000500
#define SPAWN_PROC_TYPE_DAEMON_ADAPTIVE 0x00000600

#define SIG_QUEUE_MAX 64

extern char **environ;

struct posix_state {
    int kq;
    int client_kq;    /* process events of clients; readable in kq while it has one */
    int socket_kq;    /* the same for the sockets of jobs */
    int exec_kq;      /* the same for jobs that xpcproxy sets up */
    int log_fd;       /* the console for what launchd says: its own open file, which never waits */
    bool log_watched; /* kq says when it has room */
    bool log_polled;  /* no kq could: looked at in every turn */
    struct console console;
    bool mounted;
    int signals[SIG_QUEUE_MAX];
    size_t nsigs;
    struct log *log;
    pid_t ended;       /* the child that posix_reap gave last, and why it ended */
    pid_t found_ended; /* the child that posix_ended gave and posix_reap takes next */
    pid_t *children;   /* of launchd, while ended ones are looked for behind a stopped one */
    size_t children_room;
    size_t nchildren;
    size_t child_at;
    struct exit_reason ended_reason;
};

static const struct console_ops console_ops;

static struct posix_state state = {.kq = -1,
                                   .client_kq = -1,
                                   .socket_kq = -1,
                                   .exec_kq = -1,
                                   .log_fd = -1,
                                   .console = {.ops = &console_ops}};

#ifndef CONSOLE_DEVICE
#define CONSOLE_DEVICE "/dev/console"
#endif
#define LOG_POLL_MS 50
#define CONSOLE_LAST_MS 500u /* for the last lines, before the machine ends */

static void channel_event(const struct kevent *ev);
static void read_execs(void);

static void *posix_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *posix_realloc(void *ctx, void *ptr, size_t size)
{
    (void)ctx;
    return realloc(ptr, size);
}

static void posix_free(void *ctx, void *ptr)
{
    (void)ctx;
    free(ptr);
}

static uint64_t posix_clock(int clock_id)
{
    struct timespec ts;

    if (clock_gettime(clock_id, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

/* CLOCK_MONOTONIC of Libc goes on in sleep and follows the wall clock's adjustments. */
static uint64_t posix_clock_monotonic(void *ctx)
{
    (void)ctx;
    return posix_clock(CLOCK_UPTIME_RAW);
}

static uint64_t posix_clock_continuous(void *ctx)
{
    (void)ctx;
    return posix_clock(CLOCK_MONOTONIC_RAW);
}

static uint64_t posix_clock_realtime(void *ctx)
{
    (void)ctx;
    return posix_clock(CLOCK_REALTIME);
}

/*
 * The console, twice. Descriptors 1 and 2 are for the jobs, which inherit them, and a write
 * there waits as a job expects. What launchd says goes through an open file of its own that
 * never waits: the flag is of the open file, so the jobs' descriptors do not have it.
 */
static int posix_console_open(void)
{
    int fd = open(CONSOLE_DEVICE, O_WRONLY | O_NOCTTY | O_CLOEXEC);
    int own;

    if (fd < 0) {
        return -1;
    }
    if (fd != STDOUT_FILENO && dup2(fd, STDOUT_FILENO) < 0) {
        (void)close(fd);
        return -1;
    }
    if (fd != STDERR_FILENO && dup2(fd, STDERR_FILENO) < 0) {
        (void)close(fd);
        return -1;
    }
    if (fd != STDOUT_FILENO && fd != STDERR_FILENO) {
        (void)close(fd);
    }
    (void)fcntl(STDOUT_FILENO, F_SETFD, 0);
    (void)fcntl(STDERR_FILENO, F_SETFD, 0);
    own = open(CONSOLE_DEVICE, O_WRONLY | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
    if (own < 0) {
        return -1;
    }
    if (state.log_fd >= 0) {
        (void)close(state.log_fd); /* and with it what kq watched */
        state.log_watched = false;
    }
    state.log_fd = own;
    return 0;
}

static ssize_t log_fd_write(void *ctx, const char *bytes, size_t length)
{
    (void)ctx;
    if (state.log_fd < 0) {
        errno = ENXIO;
        return -1;
    }
    return write(state.log_fd, bytes, length);
}

static void log_fd_want_room(void *ctx)
{
    struct kevent ev;

    (void)ctx;
    if (state.log_watched) {
        return;
    }
    if (state.kq >= 0 && state.log_fd >= 0) {
        EV_SET(&ev, (uintptr_t)state.log_fd, EVFILT_WRITE, EV_ADD | EV_ENABLE, 0, 0, NULL);
        if (kevent(state.kq, &ev, 1, NULL, 0, NULL) == 0) {
            state.log_watched = true;
            state.log_polled = false;
            return;
        }
    }
    state.log_polled = true;
}

static int log_fd_renew(void *ctx)
{
    (void)ctx;
    return posix_console_open();
}

static const struct console_ops console_ops = {log_fd_write, log_fd_want_room, log_fd_renew};

/* The console has room, or may have: sends what is kept, and stops watching when none is. */
static void log_fd_ready(void)
{
    struct kevent ev;

    console_ready(&state.console);
    if (state.log_watched && !console_pending(&state.console)) {
        EV_SET(&ev, (uintptr_t)state.log_fd, EVFILT_WRITE, EV_DELETE, 0, 0, NULL);
        (void)kevent(state.kq, &ev, 1, NULL, 0, NULL);
        state.log_watched = false;
    }
}

static void posix_console_write(void *ctx, const char *line, size_t length)
{
    (void)ctx;
    console_line(&state.console, line, length);
}

static void posix_log_write(void *ctx, enum log_level level, const char *line, size_t length)
{
    static const char *const tags[] = {"I", "N", "E"};
    char buf[LOG_LINE_MAX + 8];
    size_t tag = (unsigned)level < 3 ? (size_t)level : 2;
    size_t pos = 0;

    (void)ctx;
    if (length > LOG_LINE_MAX) {
        length = LOG_LINE_MAX;
    }
    buf[pos++] = '[';
    buf[pos++] = tags[tag][0];
    buf[pos++] = ']';
    buf[pos++] = ' ';
    memcpy(buf + pos, line, length);
    pos += length;
    console_line(&state.console, buf, pos);
}

static int posix_plist_read(void *ctx, const char *path, size_t cap, unsigned char **bytes,
                            size_t *length)
{
    struct stat st;
    unsigned char *buf;
    size_t got = 0;
    int fd;

    (void)ctx;
    *bytes = NULL;
    *length = 0;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return errno;
    }
    if (fstat(fd, &st) != 0) {
        int e = errno;

        (void)close(fd);
        return e;
    }
    if (!S_ISREG(st.st_mode)) {
        (void)close(fd);
        return EINVAL;
    }
    if (st.st_size < 0 || (uint64_t)st.st_size > (uint64_t)cap) {
        (void)close(fd);
        return EFBIG;
    }
    buf = posix_alloc(NULL, (size_t)st.st_size + 1);
    if (buf == NULL) {
        (void)close(fd);
        return ENOMEM;
    }
    while (got < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            (void)close(fd);
            return errno;
        }
        if (n == 0) {
            break;
        }
        got += (size_t)n;
    }
    (void)close(fd);
    buf[got] = 0;
    *bytes = buf;
    *length = got;
    return 0;
}

static int posix_state_read(void *ctx, const char *name, size_t cap, unsigned char **bytes,
                            size_t *length)
{
    int directory = open(STATE_DIRECTORY_PATH, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int error;

    (void)ctx;
    *bytes = NULL;
    *length = 0;
    if (directory < 0) {
        return errno;
    }
    error = state_file_read(&state_files_system, directory, name, cap, bytes, length);
    (void)close(directory);
    return error;
}

static int posix_jobs_read_dir(void *ctx,
                               int (*callback)(void *cb_ctx, const struct dir_entry *entry),
                               void *cb_ctx, const char *path)
{
    DIR *dir;
    struct dirent *de;
    int result = 0;

    (void)ctx;
    dir = opendir(path);
    if (dir == NULL) {
        return errno;
    }
    while ((de = readdir(dir)) != NULL) {
        struct stat st;
        struct dir_entry entry;
        char full[1024];
        int n;

        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        n = snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) {
            continue;
        }
        if (lstat(full, &st) != 0) {
            continue;
        }
        memset(&entry, 0, sizeof(entry));
        entry.name = de->d_name;
        entry.uid = st.st_uid;
        entry.gid = st.st_gid;
        entry.mode = (uint32_t)st.st_mode;
        entry.size = st.st_size < 0 ? 0 : (uint64_t)st.st_size;
        if (S_ISREG(st.st_mode)) {
            entry.type = ENTRY_FILE;
        }
        else if (S_ISLNK(st.st_mode)) {
            entry.type = ENTRY_LINK;
        }
        else if (S_ISDIR(st.st_mode)) {
            entry.type = ENTRY_DIR;
        }
        else {
            entry.type = ENTRY_OTHER;
        }
        result = callback(cb_ctx, &entry);
        if (result != 0) {
            break;
        }
    }
    (void)closedir(dir);
    return result;
}

static int posix_user_lookup(void *ctx, const char *name, uid_t *uid, gid_t *gid)
{
    struct passwd pw;
    struct passwd *out = NULL;
    char buf[4096];
    int r;

    (void)ctx;
    r = getpwnam_r(name, &pw, buf, sizeof(buf), &out);
    if (r != 0 || out == NULL) {
        return r != 0 ? r : ENOENT;
    }
    *uid = pw.pw_uid;
    *gid = pw.pw_gid;
    return 0;
}

static int posix_group_lookup(void *ctx, const char *name, gid_t *gid)
{
    struct group gr;
    struct group *out = NULL;
    char buf[4096];
    int r;

    (void)ctx;
    r = getgrnam_r(name, &gr, buf, sizeof(buf), &out);
    if (r != 0 || out == NULL) {
        return r != 0 ? r : ENOENT;
    }
    *gid = gr.gr_gid;
    return 0;
}

static int posix_ignore_signal(void *ctx, int sig)
{
    struct sigaction sa;

    (void)ctx;
    if (sig == SIGCHLD) {
        return EINVAL;
    }
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    if (sigaction(sig, &sa, NULL) != 0) {
        return errno;
    }
    return 0;
}

static int std_fd_install(int fd, int target)
{
    if (fd == target) {
        if (fcntl(target, F_SETFD, 0) < 0) {
            return -1;
        }
        return 0;
    }
    if (dup2(fd, target) < 0) {
        return -1;
    }
    (void)close(fd);
    return 0;
}

static int posix_stdio_init(void)
{
    static const int targets[3] = {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO};
    static const int flags[3] = {O_RDONLY, O_WRONLY, O_WRONLY};
    int i;

    for (i = 0; i < 3; i++) {
        int fd = open("/dev/null", flags[i] | O_CLOEXEC);

        if (fd < 0) {
            return -1;
        }
        if (std_fd_install(fd, targets[i]) != 0) {
            int saved = errno;

            if (fd > STDERR_FILENO) {
                (void)close(fd);
            }
            errno = saved;
            return -1;
        }
    }
    (void)posix_console_open();
    return 0;
}

static void close_kqueues(void)
{
    int saved = errno;

    if (state.client_kq >= 0) {
        (void)close(state.client_kq);
    }
    if (state.socket_kq >= 0) {
        (void)close(state.socket_kq);
    }
    if (state.exec_kq >= 0) {
        (void)close(state.exec_kq);
    }
    (void)close(state.kq);
    state.socket_kq = -1;
    state.client_kq = -1;
    state.exec_kq = -1;
    state.kq = -1;
    errno = saved;
}

static int posix_init(void)
{
    struct kevent ev[7];
    static const int sigs[4] = {SIGCHLD, SIGTERM, SIGINT, SIGHUP};
    size_t i;

    if (posix_stdio_init() != 0) {
        return -1;
    }
    state.kq = kqueue();
    if (state.kq < 0) {
        return -1;
    }
    state.client_kq = kqueue();
    state.socket_kq = kqueue();
    state.exec_kq = kqueue();
    if (state.client_kq < 0 || state.socket_kq < 0 || state.exec_kq < 0) {
        close_kqueues();
        return -1;
    }
    for (i = 0; i < 4; i++) {
        EV_SET(&ev[i], (uintptr_t)sigs[i], EVFILT_SIGNAL, EV_ADD | EV_ENABLE, 0, 0, NULL);
    }
    EV_SET(&ev[4], (uintptr_t)state.client_kq, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, NULL);
    EV_SET(&ev[5], (uintptr_t)state.socket_kq, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, NULL);
    EV_SET(&ev[6], (uintptr_t)state.exec_kq, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, NULL);
    if (kevent(state.kq, ev, 7, NULL, 0, NULL) != 0 || mach_init(state.kq) != 0) {
        close_kqueues();
        return -1;
    }
    return 0;
}

static void posix_wait_events(void *ctx, uint32_t events, int timeout_ms, uint32_t *woken)
{
    struct kevent ev[16];
    struct timespec ts;
    struct timespec *tsp = NULL;
    int n;
    int i;

    (void)ctx;
    (void)events;
    *woken = 0;
    if (state.log_polled && console_pending(&state.console)) {
        /* No kq says when the console has room: asked now, and soon again. */
        log_fd_ready();
        if (console_pending(&state.console) && (timeout_ms < 0 || timeout_ms > LOG_POLL_MS)) {
            timeout_ms = LOG_POLL_MS;
        }
    }
    if (timeout_ms >= 0) {
        ts.tv_sec = timeout_ms / 1000;
        ts.tv_nsec = (long)(timeout_ms % 1000) * 1000000L;
        tsp = &ts;
    }
    n = kevent(state.kq, NULL, 0, ev, 16, tsp);
    if (n <= 0) {
        return;
    }
    for (i = 0; i < n; i++) {
        if (ev[i].filter == EVFILT_SIGNAL) {
            int sig = (int)ev[i].ident;

            if (state.nsigs < SIG_QUEUE_MAX) {
                state.signals[state.nsigs++] = sig;
            }
            *woken |= WAKE_SIGNAL;
            if (sig == SIGCHLD) {
                *woken |= WAKE_CHILD;
            }
        }
        else if (ev[i].filter == EVFILT_WRITE && (int)ev[i].ident == state.log_fd) {
            log_fd_ready();
        }
        else if (ev[i].filter == EVFILT_READ && (int)ev[i].ident == state.client_kq) {
            *woken |= WAKE_CLIENT;
        }
        else if (ev[i].filter == EVFILT_READ && (int)ev[i].ident == state.socket_kq) {
            *woken |= WAKE_DEMAND;
        }
        else if (ev[i].filter == EVFILT_FS) {
            state.mounted = true;
            *woken |= WAKE_DEMAND;
        }
        else if (ev[i].filter == EVFILT_READ && (int)ev[i].ident == state.exec_kq) {
            read_execs();
            *woken |= WAKE_SOCKET;
        }
        else if (ev[i].filter == EVFILT_READ || ev[i].filter == EVFILT_WRITE) {
            if (helper_event(&ev[i])) {
                *woken |= WAKE_HELPER;
                continue;
            }
            if (!state_program_event(&ev[i])) {
                channel_event(&ev[i]);
            }
            *woken |= WAKE_SOCKET;
        }
        else if (ev[i].filter == EVFILT_MACHPORT) {
            (void)mach_kqueue_event(&ev[i], woken);
        }
    }
}

static int posix_next_signal(void *ctx)
{
    int sig;

    (void)ctx;
    if (state.nsigs == 0) {
        return 0;
    }
    sig = state.signals[0];
    memmove(&state.signals[0], &state.signals[1], (state.nsigs - 1) * sizeof(state.signals[0]));
    state.nsigs--;
    return sig;
}

static int spawn_proc_type(enum process_type type)
{
    switch (type) {
    case PROC_BACKGROUND:
        return SPAWN_PROC_TYPE_DAEMON_BACKGROUND;
    case PROC_ADAPTIVE:
        return SPAWN_PROC_TYPE_DAEMON_ADAPTIVE;
    case PROC_INTERACTIVE:
        return SPAWN_PROC_TYPE_DAEMON_INTERACTIVE;
    case PROC_STANDARD:
    default:
        return SPAWN_PROC_TYPE_DAEMON_STANDARD;
    }
}

/*
 * What launchd shares with the process of one job until that process has run its
 * program or ended. A reported failure stays here until the process is reaped,
 * so it cannot be lost, and there are never more of these than children.
 */
struct job_channel {
    struct map_node by_fd; /* while fd is open */
    struct map_node by_pid;
    pid_t pid; /* 0 until it is spawned */
    int fd;    /* -1 once it is closed */
    bool watching_write;
    bool failed;
    bool executed; /* the kernel said that the process runs the program */
    bool set_up;   /* the program runs; in the queue until next_set_up took it */
    struct job_channel *set_up_next;
    struct job_channel **set_up_link;
    struct spawn_failure failure;
    unsigned char buffer[JOBWIRE_FAILURE_MAX];
    size_t length;
    unsigned char *out;
    size_t out_length;
    size_t out_offset;
};

_Static_assert(sizeof(((struct spawn_failure *)0)->reason) == JOBWIRE_REASON_MAX,
               "a reason fits in both");

static struct map channels_by_fd;
static struct map channels_by_pid;
static struct job_channel *set_up_first;
static struct job_channel **set_up_end = &set_up_first;
static uint64_t jobs_coalition;
static bool jobs_coalition_ready;

static const struct jobwire_alloc wire_mem = {NULL, posix_alloc, posix_realloc, posix_free};
static const struct alloc channel_mem = {NULL, posix_alloc, posix_realloc, posix_free};

/*
 * The one for jobs without their own. Never launchd's: that is privileged, and every process in it,
 * of any user, may end the coalitions of others (coalition() of xnu). A launchd that may not
 * make one is not in a privileged one either, and its jobs can be where it is: 0.
 */
static int shared_coalition(uint64_t *id)
{
    uint32_t flags = 0;

    if (!jobs_coalition_ready) {
        COALITION_CREATE_FLAGS_SET_TYPE(flags, COALITION_TYPE_RESOURCE);
        if (coalition_create(&jobs_coalition, flags) != 0) {
            jobs_coalition = 0;
            if (errno != EPERM && errno != ENOSYS && errno != ENOTSUP) {
                return errno;
            }
        }
        jobs_coalition_ready = true;
    }
    *id = jobs_coalition;
    return 0;
}

static struct job_channel *channel_of(pid_t pid)
{
    return MAP_ENTRY(map_first(&channels_by_pid, (uint64_t)pid), struct job_channel, by_pid);
}

static void channel_close(struct job_channel *ch)
{
    posix_free(NULL, ch->out);
    ch->out = NULL;
    if (ch->fd >= 0) {
        map_remove(&channels_by_fd, &ch->by_fd);
        (void)close(ch->fd);
        ch->fd = -1;
    }
}

static void channel_free(struct job_channel *ch)
{
    channel_close(ch);
    if (ch->set_up) {
        *ch->set_up_link = ch->set_up_next;
        if (ch->set_up_next != NULL) {
            ch->set_up_next->set_up_link = ch->set_up_link;
        }
        else {
            set_up_end = ch->set_up_link;
        }
    }
    if (ch->pid != 0) {
        struct kevent ev;

        /*
         * A watch that is left over would be taken for that of the next process with
         * this pid. ENOENT when its event was read.
         */
        EV_SET(&ev, (uintptr_t)ch->pid, EVFILT_PROC, EV_DELETE, 0, 0, NULL);
        (void)kevent(state.exec_kq, &ev, 1, NULL, 0, NULL);
        map_remove(&channels_by_pid, &ch->by_pid);
    }
    posix_free(NULL, ch);
}

static void channel_fail(struct job_channel *ch, enum jobwire_step step, int error,
                         const char *reason)
{
    ch->failed = true;
    ch->failure.step = jobwire_step_name(step);
    ch->failure.error = error;
    (void)strlcpy(ch->failure.reason, reason, sizeof(ch->failure.reason));
    channel_close(ch);
}

/*
 * The end of the channel alone says nothing: it closes when the program starts and also when
 * something ends xpcproxy before that. The two signs come in any order.
 */
static void channel_settle(struct job_channel *ch)
{
    if (ch->fd >= 0 || ch->failed || ch->set_up || !ch->executed) {
        return;
    }
    ch->set_up = true;
    ch->set_up_next = NULL;
    ch->set_up_link = set_up_end;
    *set_up_end = ch;
    set_up_end = &ch->set_up_next;
}

/* The other end is closed. */
static void channel_finish(struct job_channel *ch)
{
    if (ch->length > 0) {
        enum jobwire_step step = JOBWIRE_STEP_REQUEST;
        int error = EPROTO;
        char reason[JOBWIRE_REASON_MAX] = "";

        /* It leaves these alone when it cannot read the record. */
        (void)jobwire_parse_failure(ch->buffer, ch->length, &step, &error, reason);
        channel_fail(ch, step, error, reason);
    }
    else if (ch->out != NULL) {
        channel_fail(ch, JOBWIRE_STEP_REQUEST, EPIPE, "");
    }
    else {
        channel_close(ch);
        channel_settle(ch);
    }
}

static int posix_next_set_up(void *ctx, pid_t *pid)
{
    (void)ctx;
    if (set_up_first == NULL) {
        return 0;
    }
    *pid = set_up_first->pid;
    channel_free(set_up_first);
    return 1;
}

static void channel_read(struct job_channel *ch)
{
    for (;;) {
        ssize_t n;

        if (ch->length >= sizeof(ch->buffer)) {
            channel_finish(ch);
            return;
        }
        n = read(ch->fd, ch->buffer + ch->length, sizeof(ch->buffer) - ch->length);
        if (n > 0) {
            ch->length += (size_t)n;
            continue;
        }
        if (n == 0) {
            channel_finish(ch);
            return;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        }
        channel_finish(ch);
        return;
    }
}

static void channel_write(struct job_channel *ch)
{
    while (ch->out != NULL && ch->out_offset < ch->out_length) {
        ssize_t n = write(ch->fd, ch->out + ch->out_offset, ch->out_length - ch->out_offset);

        if (n > 0) {
            ch->out_offset += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (!ch->watching_write) {
                struct kevent ev;

                EV_SET(&ev, (uintptr_t)ch->fd, EVFILT_WRITE, EV_ADD | EV_ENABLE, 0, 0, NULL);
                if (kevent(state.kq, &ev, 1, NULL, 0, NULL) != 0) {
                    channel_fail(ch, JOBWIRE_STEP_REQUEST, errno, "");
                    (void)kill(ch->pid, SIGKILL);
                    return;
                }
                ch->watching_write = true;
            }
            return;
        }
        channel_fail(ch, JOBWIRE_STEP_REQUEST, n < 0 ? errno : EIO, "");
        (void)kill(ch->pid, SIGKILL);
        return;
    }
    if (ch->out != NULL) {
        wire_mem.free(NULL, ch->out);
        ch->out = NULL;
    }
    ch->out_length = 0;
    ch->out_offset = 0;
    if (ch->watching_write) {
        struct kevent ev;

        EV_SET(&ev, (uintptr_t)ch->fd, EVFILT_WRITE, EV_DELETE, 0, 0, NULL);
        (void)kevent(state.kq, &ev, 1, NULL, 0, NULL);
        ch->watching_write = false;
    }
    (void)shutdown(ch->fd, SHUT_WR);
}

/* An event can be older than what an earlier one of the same batch did. */
static void channel_event(const struct kevent *ev)
{
    struct job_channel *ch =
        MAP_ENTRY(map_first(&channels_by_fd, ev->ident), struct job_channel, by_fd);

    if (ch == NULL) {
        return;
    }
    if (ev->filter == EVFILT_WRITE) {
        channel_write(ch);
    }
    else {
        channel_read(ch);
    }
}

/*
 * Watches for the program of a process that has not got its request yet, so that its start
 * cannot be missed. Only the start: an end without one shows when the process is reaped.
 */
static void watch_exec(struct job_channel *ch)
{
    struct kevent ev;

    EV_SET(&ev, (uintptr_t)ch->pid, EVFILT_PROC, EV_ADD | EV_ENABLE | EV_ONESHOT, NOTE_EXEC, 0,
           NULL);
    /* ESRCH: it has ended already, which is found out in the same way. */
    if (kevent(state.exec_kq, &ev, 1, NULL, 0, NULL) != 0 && errno != ESRCH) {
        channel_fail(ch, JOBWIRE_STEP_REQUEST, errno, "");
        (void)kill(ch->pid, SIGKILL);
    }
}

static void read_execs(void)
{
    static const struct timespec now = {0, 0};
    struct kevent ev[16];
    int n;

    while ((n = kevent(state.exec_kq, NULL, 0, ev, 16, &now)) > 0) {
        for (int i = 0; i < n; i++) {
            struct job_channel *ch = channel_of((pid_t)ev[i].ident);

            if (ch != NULL && (ev[i].fflags & NOTE_EXEC) != 0) {
                ch->executed = true;
                channel_settle(ch);
            }
        }
    }
}

/* Takes over fd and out when it returns 0. */
static int channel_open(int fd, unsigned char *out, size_t out_length, struct job_channel **opened)
{
    struct job_channel *ch = posix_alloc(NULL, sizeof(*ch));
    struct kevent ev;

    if (ch == NULL) {
        return ENOMEM;
    }
    EV_SET(&ev, (uintptr_t)fd, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, NULL);
    if (kevent(state.kq, &ev, 1, NULL, 0, NULL) != 0) {
        int error = errno;

        posix_free(NULL, ch);
        return error;
    }
    memset(ch, 0, sizeof(*ch));
    ch->fd = fd;
    ch->out = out;
    ch->out_length = out_length;
    map_insert(&channels_by_fd, &channel_mem, &ch->by_fd, (uint64_t)fd);
    *opened = ch;
    return 0;
}

/*
 * Each start holds a descriptor of launchd until its program runs, and a user can hold it for
 * ever; the sockets of jobs are open here too. This is room for both for hundreds of users
 * (usage.h), where the kernel's 256 are the starts of 16. A job must not notice: it gets what
 * launchd had.
 */
#define LAUNCHD_DESCRIPTORS 10240

static rlim_t job_descriptors;
static bool descriptors_raised;

static void raise_descriptors(void)
{
    struct rlimit r;

    if (getrlimit(RLIMIT_NOFILE, &r) != 0 || r.rlim_cur >= LAUNCHD_DESCRIPTORS) {
        return;
    }
    job_descriptors = r.rlim_cur;
    r.rlim_cur = r.rlim_max < LAUNCHD_DESCRIPTORS ? r.rlim_max : LAUNCHD_DESCRIPTORS;
    descriptors_raised = setrlimit(RLIMIT_NOFILE, &r) == 0;
}

static int posix_spawn_job(void *ctx, const struct spawn_request *req, pid_t *pid)
{
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    sigset_t def;
    sigset_t mask;
    short flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_CLOEXEC_DEFAULT;
    static const char *const proxy_argv[] = {"/usr/libexec/xpcproxy", NULL};
    /*
     * It runs as root, so what a user set may not be in it: dyld obeys its environment.
     * The job's variables are in the request.
     */
    static char path[] = "PATH=" DEFAULT_PATH;
    static char *const proxy_envp[] = {path, NULL};
    struct jobwire_spec spec;
    unsigned char *bytes = NULL;
    size_t length = 0;
    size_t i;
    int sv[2] = {-1, -1};
    int one = 1;
    int fl;
    int r;
    int sig;
    bool fa_ready;
    struct job_channel *channel = NULL;
    uint64_t coalition = req->coalition;

    (void)ctx;
    memset(&spec, 0, sizeof(spec));
    spec.program = req->program;
    spec.argv = (const char *const *)req->argv;
    spec.envp = (const char *const *)req->envp;
    spec.root_directory = req->root_directory;
    spec.working_directory = req->working_directory;
    spec.umask_set = req->umask_set;
    spec.umask_value = req->umask_value;
    spec.user_set = req->user_set;
    spec.uid = (uint32_t)req->uid;
    spec.for_user = req->for_user;
    spec.group_set = req->group_set;
    spec.gid = (uint32_t)req->gid;
    spec.init_groups = req->init_groups;
    spec.user_name = req->user_name;
    spec.groups_set = req->groups_set;
    spec.groups = req->groups;
    spec.ngroups = req->ngroups;
    spec.bundle_path = req->bundle_path;
    spec.service_name = req->service_name;
    if (req->client_token != NULL) {
        memcpy(spec.client_token, req->client_token, sizeof(spec.client_token));
        spec.client_changed_ids = req->client_changed_ids;
    }
    spec.stdin_path = req->stdin_path;
    spec.stdout_path = req->stdout_path;
    spec.stderr_path = req->stderr_path;
    for (i = 0; i < JOBWIRE_LIMIT_COUNT; i++) {
        spec.limits[i].have_soft = req->limits[i].have_soft;
        spec.limits[i].soft = req->limits[i].soft;
        spec.limits[i].have_hard = req->limits[i].have_hard;
        spec.limits[i].hard = req->limits[i].hard;
        spec.limits[i].hard_lowers = req->limits[i].have_hard && req->limits[i].hard_lowers;
    }
    if (descriptors_raised && !req->limits[LIMIT_NOFILE].have_soft) {
        const struct jobwire_limit *hard = &spec.limits[LIMIT_NOFILE];

        /* What launchd itself has now is not for its jobs. */
        spec.limits[LIMIT_NOFILE].have_soft = true;
        spec.limits[LIMIT_NOFILE].soft = (int64_t)job_descriptors;
        if (hard->have_hard && hard->hard >= 0 && hard->hard < (int64_t)job_descriptors) {
            spec.limits[LIMIT_NOFILE].soft = hard->hard;
        }
    }
    spec.nice_set = req->nice_set;
    spec.nice_value = req->nice_value;
    spec.low_priority_io = req->low_priority_io;
    spec.low_priority_background_io = req->low_priority_background_io;
    spec.track_flags = req->track_flags;
    spec.idle_s = req->idle_s;

    if (coalition == 0) {
        r = shared_coalition(&coalition);
        if (r != 0) {
            return r;
        }
    }
    r = jobwire_encode(&wire_mem, &spec, &bytes, &length);
    if (r != 0) {
        return r;
    }
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        r = errno;
        wire_mem.free(NULL, bytes);
        return r;
    }
    if (fcntl(sv[0], F_SETFD, FD_CLOEXEC) < 0 || fcntl(sv[1], F_SETFD, FD_CLOEXEC) < 0) {
        r = errno;
        close(sv[0]);
        close(sv[1]);
        wire_mem.free(NULL, bytes);
        return r;
    }
    fl = fcntl(sv[0], F_GETFL, 0);
    if (fl < 0 || fcntl(sv[0], F_SETFL, fl | O_NONBLOCK) < 0) {
        r = errno;
        close(sv[0]);
        close(sv[1]);
        wire_mem.free(NULL, bytes);
        return r;
    }
    if (setsockopt(sv[0], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) != 0 ||
        setsockopt(sv[1], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) != 0) {
        r = errno;
        close(sv[0]);
        close(sv[1]);
        wire_mem.free(NULL, bytes);
        return r;
    }
    r = posix_spawn_file_actions_init(&fa);
    fa_ready = (r == 0);
    if (r == 0) {
        r = posix_spawn_file_actions_adddup2(&fa, sv[1], JOBWIRE_FD);
    }
    if (r == 0 && sv[1] != JOBWIRE_FD) {
        r = posix_spawn_file_actions_addclose(&fa, sv[1]);
    }
    if (r == 0) {
        r = posix_spawnattr_init(&attr);
    }
    if (r != 0) {
        if (fa_ready) {
            (void)posix_spawn_file_actions_destroy(&fa);
        }
        close(sv[0]);
        close(sv[1]);
        wire_mem.free(NULL, bytes);
        return r;
    }
    if (req->new_session && req->new_pgroup) {
        if (fa_ready) {
            (void)posix_spawn_file_actions_destroy(&fa);
        }
        (void)posix_spawnattr_destroy(&attr);
        close(sv[0]);
        close(sv[1]);
        wire_mem.free(NULL, bytes);
        return EPERM;
    }
    if (req->new_session) {
        flags |= POSIX_SPAWN_SETSID;
    }
    if (req->new_pgroup) {
        flags |= POSIX_SPAWN_SETPGROUP;
    }
    sigemptyset(&def);
    for (sig = 1; sig < NSIG; sig++) {
        if (sig != SIGKILL && sig != SIGSTOP) {
            sigaddset(&def, sig);
        }
    }
    sigemptyset(&mask);
    r = posix_spawnattr_setsigdefault(&attr, &def);
    if (r == 0) {
        r = posix_spawnattr_setsigmask(&attr, &mask);
    }
    if (r == 0 && req->new_pgroup) {
        r = posix_spawnattr_setpgroup(&attr, 0);
    }
    if (r == 0) {
        r = posix_spawnattr_setprocesstype_np(&attr, spawn_proc_type(req->process_type));
    }
    if (r == 0 && coalition != 0) {
        r = posix_spawnattr_setcoalition_np(&attr, coalition, COALITION_TYPE_RESOURCE,
                                            COALITION_TASKROLE_NONE);
    }
    if (r == 0 && req->bootstrap_port != 0) {
        uint32_t port = mach_domain_port_name(req->bootstrap_port);

        r = port == MACH_PORT_NULL
                ? ESRCH
                : posix_spawnattr_setspecialport_np(&attr, port, TASK_BOOTSTRAP_PORT);
    }
    if (r == 0) {
        r = posix_spawnattr_setflags(&attr, flags);
    }
    if (r == 0) {
        r = channel_open(sv[0], bytes, length, &channel);
    }
    if (r == 0) {
        r = posix_spawn(pid, "/usr/libexec/xpcproxy", &fa, &attr, (char *const *)proxy_argv,
                        proxy_envp);
    }
    (void)posix_spawnattr_destroy(&attr);
    (void)posix_spawn_file_actions_destroy(&fa);

    close(sv[1]);
    if (r != 0) {
        if (channel != NULL) {
            channel_free(channel);
        }
        else {
            close(sv[0]);
            wire_mem.free(NULL, bytes);
        }
        return r;
    }
    channel->pid = *pid;
    map_insert(&channels_by_pid, &channel_mem, &channel->by_pid, (uint64_t)*pid);
    watch_exec(channel);
    if (!channel->failed) {
        channel_write(channel);
    }
    return 0;
}

/*
 * The supplementary groups of the process that has the pid now, and whether it
 * changed its ids since it was executed. The kernel puts the groups in the credential of the
 * process's entry in the process table.
 */
static int read_credential(struct client *client)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, client->pid};
    struct kinfo_proc info;
    size_t size = sizeof(info);
    int count;

    if (sysctl(mib, 4, &info, &size, NULL, 0) != 0) {
        return errno;
    }
    if (size < sizeof(info)) {
        return ESRCH;
    }
    count = info.kp_eproc.e_ucred.cr_ngroups;
    if (count < 0 || count > CLIENT_GROUPS_MAX) {
        return EINVAL;
    }
    memcpy(client->groups, info.kp_eproc.e_ucred.cr_groups, (size_t)count * sizeof(gid_t));
    client->ngroups = (size_t)count;
    client->changed_ids = (info.kp_proc.p_flag & P_SUGID) != 0;
    return 0;
}

static bool has_version(pid_t pid, uint32_t version)
{
    struct proc_uniqidentifierinfo info;

    return proc_pidinfo(pid, PROC_PIDUNIQIDENTIFIERINFO, 0, &info, sizeof(info)) ==
               (int)sizeof(info) &&
           (uint32_t)info.p_idversion == version;
}

static void posix_client_unwatch(void *ctx, pid_t pid)
{
    struct kevent ev;

    (void)ctx;
    EV_SET(&ev, (uintptr_t)pid, EVFILT_PROC, EV_DELETE, 0, 0, NULL);
    /* ENOENT when the client's end was already taken from the queue. */
    (void)kevent(state.client_kq, &ev, 1, NULL, 0, NULL);
}

/*
 * The version is compared last. The client had it when it sent its request, and
 * no process ever gets the version of another, so when it still has it the
 * groups are its own and its end comes after the watch was set. Adding a watch
 * that is there already keeps it, so nothing that can fail for want of memory
 * takes away the watch of a client that has one.
 */
static int posix_client_watch(void *ctx, struct client *client)
{
    struct kevent ev;
    int error = read_credential(client);

    if (error == 0) {
        EV_SET(&ev, (uintptr_t)client->pid, EVFILT_PROC, EV_ADD | EV_ENABLE | EV_ONESHOT,
               NOTE_EXIT | NOTE_EXEC, 0, NULL);
        if (kevent(state.client_kq, &ev, 1, NULL, 0, NULL) != 0) {
            error = errno;
        }
    }
    if (error == ESRCH || (error == 0 && !has_version(client->pid, client->pid_version))) {
        posix_client_unwatch(ctx, client->pid);
        return ESRCH;
    }
    return error;
}

static int posix_next_client_end(void *ctx, pid_t *pid)
{
    static const struct timespec now = {0, 0};
    struct kevent ev;

    (void)ctx;
    if (kevent(state.client_kq, NULL, 0, &ev, 1, &now) <= 0) {
        return 0;
    }
    *pid = (pid_t)ev.ident;
    return 1;
}

static int posix_socket_watch(void *ctx, int descriptor, uint64_t id)
{
    struct kevent ev;

    (void)ctx;
    EV_SET(&ev, (uintptr_t)descriptor, EVFILT_READ, EV_ADD | EV_ENABLE | EV_ONESHOT, 0, 0,
           (void *)(uintptr_t)id);
    return kevent(state.socket_kq, &ev, 1, NULL, 0, NULL) == 0 ? 0 : errno;
}

static void posix_socket_unwatch(void *ctx, int descriptor)
{
    struct kevent ev;

    (void)ctx;
    EV_SET(&ev, (uintptr_t)descriptor, EVFILT_READ, EV_DELETE, 0, 0, NULL);
    /* ENOENT when it was reported already. */
    (void)kevent(state.socket_kq, &ev, 1, NULL, 0, NULL);
}

static int posix_next_socket_ready(void *ctx, uint64_t *id)
{
    static const struct timespec now = {0, 0};
    struct kevent ev;

    (void)ctx;
    if (kevent(state.socket_kq, NULL, 0, &ev, 1, &now) <= 0) {
        return 0;
    }
    *id = (uint64_t)(uintptr_t)ev.udata;
    return 1;
}

static void posix_descriptor_close(void *ctx, int descriptor)
{
    (void)ctx;
    (void)close(descriptor);
}

static void posix_mounts_watch(void *ctx, bool on)
{
    struct kevent ev;

    (void)ctx;
    EV_SET(&ev, 0, EVFILT_FS, on ? EV_ADD | EV_ENABLE | EV_CLEAR : EV_DELETE, VQ_MOUNT, 0, NULL);
    (void)kevent(state.kq, &ev, 1, NULL, 0, NULL);
    /* What was mounted before the watch is looked at once; so is a watch that failed. */
    state.mounted = false;
}

static bool posix_mounted(void *ctx)
{
    bool mounted = state.mounted;

    (void)ctx;
    state.mounted = false;
    return mounted;
}

static unsigned posix_user_process_limit(void *ctx)
{
    int limit = 0;
    size_t size = sizeof(limit);

    (void)ctx;
    if (sysctlbyname("kern.maxprocperuid", &limit, &size, NULL, 0) != 0 || limit < 0) {
        return 0;
    }
    return (unsigned)limit;
}

static int posix_spawn_failure(void *ctx, pid_t pid, struct spawn_failure *failure)
{
    struct job_channel *ch = channel_of(pid);
    bool failed;

    (void)ctx;
    if (ch == NULL) {
        return 0;
    }
    /* Both signs can still be unread: a short program ends in the same turn. */
    read_execs();
    if (ch->fd >= 0) {
        channel_read(ch);
    }
    if (!ch->failed && !ch->executed) {
        /* EPIPE, as when it ends before it took the request: the start may be tried again. */
        channel_fail(ch, JOBWIRE_STEP_REQUEST, EPIPE, "xpcproxy ended before it ran the program");
    }
    failed = ch->failed;
    if (failed) {
        *failure = ch->failure;
    }
    /* The process has ended: nothing more comes. */
    channel_free(ch);
    return failed ? 1 : 0;
}

static int posix_state_start(void *ctx, const struct state_request *request)
{
    (void)ctx;
    return state_program_start(state.kq, &channel_mem, request);
}

static int posix_next_state_result(void *ctx, struct state_result *result)
{
    (void)ctx;
    return state_program_result(result);
}

static void posix_state_cancel(void *ctx)
{
    (void)ctx;
    state_program_cancel();
}

/* In the order of enum rlimit_key. */
static const int resources[LIMIT_COUNT] = {
    [LIMIT_CORE] = RLIMIT_CORE,   [LIMIT_CPU] = RLIMIT_CPU,         [LIMIT_DATA] = RLIMIT_DATA,
    [LIMIT_FSIZE] = RLIMIT_FSIZE, [LIMIT_MEMLOCK] = RLIMIT_MEMLOCK, [LIMIT_NOFILE] = RLIMIT_NOFILE,
    [LIMIT_NPROC] = RLIMIT_NPROC, [LIMIT_RSS] = RLIMIT_RSS,         [LIMIT_STACK] = RLIMIT_STACK,
};

static int posix_limit_get(void *ctx, enum rlimit_key key, struct limit *limit)
{
    struct rlimit r;

    (void)ctx;
    if (getrlimit(resources[key], &r) != 0) {
        return errno;
    }
    limit->have_soft = true;
    if (key == LIMIT_NOFILE && descriptors_raised) {
        r.rlim_cur = job_descriptors;
    }
    limit->soft = r.rlim_cur == RLIM_INFINITY ? -1 : (int64_t)r.rlim_cur;
    limit->have_hard = true;
    limit->hard = r.rlim_max == RLIM_INFINITY ? -1 : (int64_t)r.rlim_max;
    return 0;
}

static int posix_kill_pid(void *ctx, pid_t pid, int signal)
{
    (void)ctx;
    return kill(pid, signal) == 0 ? 0 : -1;
}

static int posix_kill_group(void *ctx, pid_t pgid, int signal)
{
    (void)ctx;
    if (pgid <= 1) {
        return -1;
    }
    return kill(-pgid, signal) == 0 ? 0 : -1;
}

static void read_exit_reason(pid_t pid)
{
    struct proc_exitreasonbasicinfo info;

    state.ended = pid;
    memset(&state.ended_reason, 0, sizeof(state.ended_reason));
    /* ENOENT when the kernel has none, as for most that just exit. */
    if (proc_pidinfo(pid, PROC_PIDEXITREASONBASICINFO, 0, &info, sizeof(info)) ==
        (int)sizeof(info)) {
        state.ended_reason.space = info.beri_namespace;
        state.ended_reason.code = info.beri_code;
    }
}

#define WAIT_ENDED (WEXITED | WNOHANG | WNOWAIT)

static bool ended_code(int code)
{
    return code == CLD_EXITED || code == CLD_KILLED || code == CLD_DUMPED;
}

/*
 * The list of launchd's children, those that have ended among them. When there is no memory
 * for all of them the old room is used, and a child past its end is found only when the next
 * SIGCHLD comes.
 */
static bool take_children(void)
{
    int bytes = proc_listpids(PROC_PPID_ONLY, (uint32_t)getpid(), NULL, 0);
    size_t room = bytes > 0 ? (size_t)bytes / sizeof(pid_t) : 0;

    state.nchildren = 0;
    state.child_at = 0;
    if (room > state.children_room) {
        pid_t *grown = realloc(state.children, room * sizeof(pid_t));

        if (grown != NULL) {
            state.children = grown;
            state.children_room = room;
        }
    }
    if (state.children_room == 0) {
        return false;
    }
    bytes = proc_listpids(PROC_PPID_ONLY, (uint32_t)getpid(), state.children,
                          (int)(state.children_room * sizeof(pid_t)));
    if (bytes <= 0) {
        return false;
    }
    state.nchildren = (size_t)bytes / sizeof(pid_t);
    return true;
}

/*
 * The children one by one. The list is kept from one call to the next while each finds
 * something, so that many ended children behind a stopped one cost one list and not one each.
 * A kept list may be old: when it is at its end, a new one is taken and gone through before
 * the answer is none.
 */
static pid_t find_ended_behind(void)
{
    bool taken = false;
    siginfo_t info;

    for (;;) {
        if (state.child_at >= state.nchildren) {
            if (taken || !take_children()) {
                break;
            }
            taken = true;
        }
        while (state.child_at < state.nchildren) {
            pid_t child = state.children[state.child_at++];

            memset(&info, 0, sizeof(info));
            if (child > 0 && waitid(P_PID, (id_t)child, &info, WAIT_ENDED) == 0 &&
                info.si_pid == child && ended_code(info.si_code)) {
                return child;
            }
        }
    }
    state.nchildren = 0;
    return 0;
}

/*
 * A child that has ended and is not reaped: its number, 0 for none, -1 for an error.
 *
 * xnu is built without UNIX03, and there WSTOPPED is 0177 (bsd/sys/wait.h): every option has
 * one of its bits, so waitid tells of a child that a signal stopped too, whatever was asked.
 * With WNOWAIT it tells of the same one each time, and those that ended stand behind it. Such a
 * child has not ended. Then each child is asked for alone. Never waitpid(-1): it would reap a
 * leader before its group is ended.
 */
static pid_t find_ended(void)
{
    siginfo_t info;

    memset(&info, 0, sizeof(info));
    if (waitid(P_ALL, 0, &info, WAIT_ENDED) != 0) {
        state.nchildren = 0;
        return errno == ECHILD ? 0 : -1;
    }
    if (info.si_pid != 0 && !ended_code(info.si_code)) {
        return find_ended_behind();
    }
    /* No stopped child is in front: a list that is kept says nothing any more. */
    state.nchildren = 0;
    return info.si_pid;
}

/* A child that has ended, which stays a process entry until posix_reap takes it. */
static int posix_ended(void *ctx, pid_t *pid)
{
    (void)ctx;
    if (state.found_ended == 0) {
        pid_t found = find_ended();

        if (found <= 0) {
            return 0;
        }
        state.found_ended = found;
    }
    *pid = state.found_ended;
    return 1;
}

/*
 * The reason goes with the process entry, so the child is found first and reaped after it was
 * asked for. It stays the same one: nothing else in launchd waits for children, and the kernel
 * keeps an ended child for its parent.
 */
static int posix_reap(void *ctx, pid_t *pid, int *status)
{
    pid_t found;
    int st;

    (void)ctx;
    do {
        found = state.found_ended;
        state.found_ended = 0;
        if (found == 0) {
            found = find_ended();
        }
        if (found <= 0) {
            return (int)found;
        }
        read_exit_reason(found);
        if (waitpid(found, &st, WNOHANG) != found) {
            return -1;
        }
    } while (state_program_reaped(found, st));
    *pid = found;
    *status = st;
    return 1;
}

static int posix_exit_reason(void *ctx, pid_t pid, struct exit_reason *reason)
{
    (void)ctx;
    if (pid != state.ended) {
        return ESRCH;
    }
    *reason = state.ended_reason;
    return 0;
}

static int posix_process_end(void *ctx, pid_t pid, int *sig)
{
    (void)ctx;
    return proc_terminate(pid, sig);
}

static int posix_process_dirty(void *ctx, pid_t pid, uint32_t *flags)
{
    (void)ctx;
    return proc_get_dirty(pid, flags);
}

/* The kernel tells nothing of a zombie unless it is asked for one. */
static bool has_ended(pid_t pid)
{
    struct proc_bsdshortinfo info;

    return proc_pidinfo(pid, PROC_PIDT_SHORTBSDINFO, 0, &info, sizeof(info)) <= 0 && errno == ESRCH;
}

static int posix_process_name(void *ctx, pid_t pid, char *name, size_t size)
{
    (void)ctx;
    name[0] = '\0';
    return proc_name(pid, name, (uint32_t)size) > 0 ? 0 : ESRCH;
}

/* The kernel lists itself and launchd too. Room for one more shows whether there are more. */
static int posix_process_list(void *ctx, pid_t *pids, size_t cap, size_t *count)
{
    const size_t max = INT_MAX / sizeof(pid_t) - 3;
    size_t room = (cap < max ? cap : max) + 3;
    size_t kept = 0;
    size_t got;
    const pid_t self = getpid();
    pid_t *all = malloc(room * sizeof(*all));
    int bytes;

    (void)ctx;
    if (all == NULL) {
        return ENOMEM;
    }
    bytes = proc_listpids(PROC_ALL_PIDS, 0, all, (int)(room * sizeof(*all)));
    if (bytes <= 0) {
        int error = errno;

        free(all);
        return error == ENOSYS ? ENOTSUP : error;
    }
    got = (size_t)bytes / sizeof(*all);
    for (size_t i = 0; i < got; i++) {
        if (all[i] > 0 && all[i] != self && !has_ended(all[i])) {
            if (kept < cap) {
                pids[kept] = all[i];
            }
            kept++;
        }
    }
    free(all);
    if (got == room) {
        /* This is a little more than there are. */
        bytes = proc_listpids(PROC_ALL_PIDS, 0, NULL, 0);
        if (bytes > 0 && (size_t)bytes / sizeof(*all) > kept) {
            kept = (size_t)bytes / sizeof(*all);
        }
        if (kept <= cap) {
            kept = cap + 1;
        }
    }
    *count = kept;
    return 0;
}

static int posix_coalition_create(void *ctx, uint64_t *id)
{
    uint32_t flags = 0;

    (void)ctx;
    COALITION_CREATE_FLAGS_SET_TYPE(flags, COALITION_TYPE_RESOURCE);
    return coalition_create(id, flags) == 0 ? 0 : errno;
}

static int posix_coalition_close(void *ctx, uint64_t id)
{
    (void)ctx;
    return coalition_terminate(id, 0) == 0 ? 0 : errno;
}

static int posix_coalition_reap(void *ctx, uint64_t id)
{
    (void)ctx;
    return coalition_reap(id, 0) == 0 ? 0 : errno;
}

/*
 * The last lines before the machine ends: the console gets a short time to take what is
 * kept, and not more. Nothing else is left to do in that time, and a console that takes
 * nothing does not hold the end up.
 */
static void console_last(void)
{
    uint64_t until = posix_clock(CLOCK_MONOTONIC_RAW) + CONSOLE_LAST_MS;

    log_fd_ready();
    while (console_pending(&state.console)) {
        uint64_t now = posix_clock(CLOCK_MONOTONIC_RAW);
        struct pollfd room = {state.log_fd, POLLOUT, 0};

        if (now >= until || state.log_fd < 0 || poll(&room, 1, (int)(until - now)) <= 0) {
            return;
        }
        log_fd_ready();
    }
}

static int posix_machine_end(void *ctx, bool halt, bool quick)
{
    int how = halt ? RB_HALT : RB_AUTOBOOT;

    (void)ctx;
    console_last();
    if (quick) {
        how |= RB_QUICK | RB_NOSYNC;
    }
    return reboot(how) == 0 ? 0 : errno;
}

static void posix_set_log(void *ctx, struct log *log)
{
    state.log = log;
    mach_set_log(ctx, log);
}

static int posix_set_pgid(void *ctx, pid_t pid, pid_t pgid)
{
    (void)ctx;
    return setpgid(pid, pgid) == 0 ? 0 : -1;
}

static int posix_sysctl_initproc_spawned(void *ctx)
{
    int one = 1;

    (void)ctx;
    if (sysctlbyname("kern.initproc_spawned", NULL, NULL, &one, sizeof(one)) != 0) {
        return -1;
    }
    return 0;
}

static void posix_exit(void *ctx, int status)
{
    (void)ctx;
    if (getpid() != 1) {
        _exit(status);
    }
    for (;;) {
        pause();
    }
}

static const char *const *posix_environ(void *ctx)
{
    (void)ctx;
    return (const char *const *)environ;
}

static int posix_helper_start(void *ctx, const char *name, uid_t uid, int *channel, pid_t *pid)
{
    (void)ctx;
    return helper_start(state.kq, &channel_mem, name, uid, channel, pid);
}

static struct platform platform = {
    .ctx = NULL,
    .alloc = posix_alloc,
    .realloc = posix_realloc,
    .free = posix_free,
    .clock_monotonic_ms = posix_clock_monotonic,
    .clock_continuous_ms = posix_clock_continuous,
    .clock_realtime_ms = posix_clock_realtime,
    .helper_start = posix_helper_start,
    .helper_send = helper_send,
    .helper_receive = helper_receive,
    .helper_close = helper_close,
    .next_helper_ready = helper_next_ready,
    .socket_watch = posix_socket_watch,
    .socket_unwatch = posix_socket_unwatch,
    .next_socket_ready = posix_next_socket_ready,
    .socket_port = mach_descriptor_port,
    .descriptor_close = posix_descriptor_close,
    .clock_changed = mach_clock_changed,
    .mounts_watch = posix_mounts_watch,
    .mounted = posix_mounted,
    .console_write = posix_console_write,
    .log_write = posix_log_write,
    .plist_read = posix_plist_read,
    .jobs_read_dir = posix_jobs_read_dir,
    .user_lookup = posix_user_lookup,
    .group_lookup = posix_group_lookup,
    .wait_events = posix_wait_events,
    .next_signal = posix_next_signal,
    .ignore_signal = posix_ignore_signal,
    .spawn_job = posix_spawn_job,
    .spawn_failure = posix_spawn_failure,
    .next_set_up = posix_next_set_up,
    .state_read = posix_state_read,
    .state_start = posix_state_start,
    .next_state_result = posix_next_state_result,
    .state_cancel = posix_state_cancel,
    .limit_get = posix_limit_get,
    .kill_pid = posix_kill_pid,
    .kill_group = posix_kill_group,
    .ended = posix_ended,
    .reap = posix_reap,
    .set_pgid = posix_set_pgid,
    .process_end = posix_process_end,
    .process_dirty = posix_process_dirty,
    .exit_reason = posix_exit_reason,
    .process_list = posix_process_list,
    .process_name = posix_process_name,
    .coalition_create = posix_coalition_create,
    .coalition_close = posix_coalition_close,
    .coalition_reap = posix_coalition_reap,
    .machine_end = posix_machine_end,
    .sysctl_initproc_spawned = posix_sysctl_initproc_spawned,
    .bootstrap_port_create = mach_port_create,
    .domain_port_create = mach_domain_port_create,
    .control_attach = mach_control_attach,
    .control_reply = mach_control_reply,
    .bootstrap_port_notify_create = mach_port_notify_create,
    .bootstrap_port_arm_check_in = mach_port_arm_check_in,
    .bootstrap_port_arm_dead_name = mach_port_arm_dead_name,
    .bootstrap_port_copy_send = mach_port_copy_send,
    .bootstrap_port_release_send = mach_port_release_send,
    .bootstrap_port_release = mach_port_release,
    .bootstrap_port_notify_release = mach_port_notify_release,
    .bootstrap_port_has_messages = mach_port_has_messages,
    .bootstrap_port_send_count = mach_port_send_count,
    .bootstrap_port_service_name = mach_port_service_name,
    .next_bootstrap_event = mach_next_bootstrap_event,
    .bootstrap_attach = mach_set_domain,
    .client_watch = posix_client_watch,
    .client_unwatch = posix_client_unwatch,
    .next_client_end = posix_next_client_end,
    .user_process_limit = posix_user_process_limit,
    .bootstrap_set_log = posix_set_log,
    .exit = posix_exit,
    .environ = posix_environ,
};

const struct platform *posix_platform(void)
{
    if (state.kq < 0) {
        if (posix_init() != 0) {
            return NULL;
        }
        raise_descriptors();
    }
    return &platform;
}
