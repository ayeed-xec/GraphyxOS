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

#include "jobwire.h"
#include "mach.h"
#include "platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/task_special_ports.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <spawn_private.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/coalition.h>
#include <sys/event.h>
#include <sys/proc_info_private.h>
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
    int client_kq; /* process events of clients; readable in kq while it has one */
    int console_fd;
    int signals[SIG_QUEUE_MAX];
    size_t nsigs;
};

static struct posix_state state = {-1, -1, -1, {0}, 0};

static void channel_event(const struct kevent *ev);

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

static uint64_t posix_clock_monotonic(void *ctx)
{
    (void)ctx;
    return posix_clock(CLOCK_MONOTONIC);
}

static uint64_t posix_clock_realtime(void *ctx)
{
    (void)ctx;
    return posix_clock(CLOCK_REALTIME);
}

static int write_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, buf, len);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

static int posix_console_open(void)
{
    int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_CLOEXEC);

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
    state.console_fd = STDERR_FILENO;
    return 0;
}

static void console_write_bytes(const char *buf, size_t length)
{
    int fd;

    if (state.console_fd < 0 && posix_console_open() != 0) {
        return;
    }
    fd = state.console_fd;
    if (write_all(fd, buf, length) == 0) {
        return;
    }
    if (posix_console_open() != 0) {
        return;
    }
    (void)write_all(state.console_fd, buf, length);
}

static void posix_console_write(void *ctx, const char *line, size_t length)
{
    (void)ctx;
    console_write_bytes(line, length);
    console_write_bytes("\n", 1);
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
    buf[pos++] = '\n';
    console_write_bytes(buf, pos);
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
    (void)close(state.kq);
    state.client_kq = -1;
    state.kq = -1;
    errno = saved;
}

static int posix_init(void)
{
    struct kevent ev[5];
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
    if (state.client_kq < 0) {
        close_kqueues();
        return -1;
    }
    for (i = 0; i < 4; i++) {
        EV_SET(&ev[i], (uintptr_t)sigs[i], EVFILT_SIGNAL, EV_ADD | EV_ENABLE, 0, 0, NULL);
    }
    EV_SET(&ev[4], (uintptr_t)state.client_kq, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, NULL);
    if (kevent(state.kq, ev, 5, NULL, 0, NULL) != 0 || mach_init(state.kq) != 0) {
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
        else if (ev[i].filter == EVFILT_READ && (int)ev[i].ident == state.client_kq) {
            *woken |= WAKE_CLIENT;
        }
        else if (ev[i].filter == EVFILT_READ || ev[i].filter == EVFILT_WRITE) {
            channel_event(&ev[i]);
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

#define POSIX_INITIAL_CHANNELS 64
#define POSIX_CHANNEL_BUFFER 128
#define POSIX_PENDING_FAILURES 2048

struct job_channel {
    bool used;
    bool watching_write;
    pid_t pid;
    int fd;
    unsigned char buffer[POSIX_CHANNEL_BUFFER];
    size_t length;
    unsigned char *out;
    size_t out_length;
    size_t out_offset;
};

struct pending_failure {
    pid_t pid;
    enum jobwire_step step;
    int error;
};

static struct job_channel *channels;
static size_t nchannels;
static size_t channels_cap;
static struct pending_failure pending_failures[POSIX_PENDING_FAILURES];
static size_t npending_failures;
static uint64_t jobs_coalition;
static bool jobs_coalition_ready;

static const struct jobwire_alloc wire_mem = {NULL, posix_alloc, posix_realloc, posix_free};

static int ensure_jobs_coalition(void)
{
    uint64_t cid = 0;
    uint32_t flags = 0;
    int r;

    if (jobs_coalition_ready) {
        return 0;
    }
    COALITION_CREATE_FLAGS_SET_TYPE(flags, COALITION_TYPE_RESOURCE);
    r = coalition_create(&cid, flags);
    if (r != 0) {
        return errno != 0 ? errno : EIO;
    }
    jobs_coalition = cid;
    jobs_coalition_ready = true;
    return 0;
}

static void failure_add(pid_t pid, enum jobwire_step step, int error)
{
    if (npending_failures >= POSIX_PENDING_FAILURES) {
        return;
    }
    pending_failures[npending_failures].pid = pid;
    pending_failures[npending_failures].step = step;
    pending_failures[npending_failures].error = error;
    npending_failures++;
}

static int failure_take(pid_t pid, enum jobwire_step *step, int *error)
{
    size_t i;

    for (i = 0; i < npending_failures; i++) {
        if (pending_failures[i].pid == pid) {
            if (step != NULL) {
                *step = pending_failures[i].step;
            }
            if (error != NULL) {
                *error = pending_failures[i].error;
            }
            pending_failures[i] = pending_failures[npending_failures - 1];
            npending_failures--;
            return 1;
        }
    }
    return 0;
}

static void channel_release(struct job_channel *ch)
{
    if (ch->out != NULL) {
        wire_mem.free(NULL, ch->out);
        ch->out = NULL;
    }
    if (ch->fd >= 0) {
        (void)close(ch->fd);
    }
    ch->used = false;
    ch->watching_write = false;
    ch->fd = -1;
    ch->pid = 0;
    ch->length = 0;
    ch->out_length = 0;
    ch->out_offset = 0;
}

static void channel_finish(size_t slot)
{
    struct job_channel *ch = &channels[slot];

    if (ch->length > 0) {
        enum jobwire_step step = JOBWIRE_STEP_REQUEST;
        int error = EPROTO;

        if (jobwire_parse_failure(ch->buffer, ch->length, &step, &error) != 0) {
            step = JOBWIRE_STEP_REQUEST;
            error = EPROTO;
        }
        failure_add(ch->pid, step, error);
    }
    else if (ch->out != NULL) {
        failure_add(ch->pid, JOBWIRE_STEP_REQUEST, EPIPE);
    }
    channel_release(ch);
}

static void channel_read(size_t slot)
{
    struct job_channel *ch = &channels[slot];

    for (;;) {
        ssize_t n;

        if (ch->length >= sizeof(ch->buffer)) {
            channel_finish(slot);
            return;
        }
        n = read(ch->fd, ch->buffer + ch->length, sizeof(ch->buffer) - ch->length);
        if (n > 0) {
            ch->length += (size_t)n;
            continue;
        }
        if (n == 0) {
            channel_finish(slot);
            return;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        }
        channel_finish(slot);
        return;
    }
}

static void channel_write(size_t slot)
{
    struct job_channel *ch = &channels[slot];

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

                EV_SET(&ev, (uintptr_t)ch->fd, EVFILT_WRITE, EV_ADD | EV_ENABLE, 0, 0,
                       (void *)(uintptr_t)slot);
                if (kevent(state.kq, &ev, 1, NULL, 0, NULL) != 0) {
                    failure_add(ch->pid, JOBWIRE_STEP_REQUEST, errno);
                    (void)kill(ch->pid, SIGKILL);
                    channel_release(ch);
                    return;
                }
                ch->watching_write = true;
            }
            return;
        }
        failure_add(ch->pid, JOBWIRE_STEP_REQUEST, n < 0 ? errno : EIO);
        (void)kill(ch->pid, SIGKILL);
        channel_release(ch);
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

static void channel_event(const struct kevent *ev)
{
    size_t slot = (size_t)(uintptr_t)ev->udata;

    if (slot >= nchannels) {
        return;
    }
    if (!channels[slot].used || channels[slot].fd != (int)ev->ident) {
        return;
    }
    if (ev->filter == EVFILT_WRITE) {
        channel_write(slot);
    }
    else {
        channel_read(slot);
    }
}

static int channel_grow(void)
{
    size_t cap = channels_cap == 0 ? POSIX_INITIAL_CHANNELS : channels_cap * 2;
    struct job_channel *grown;
    size_t i;

    if (cap < channels_cap || cap > SIZE_MAX / sizeof(*grown)) {
        return ENOMEM;
    }
    grown = posix_realloc(NULL, channels, cap * sizeof(*grown));
    if (grown == NULL) {
        return ENOMEM;
    }
    for (i = channels_cap; i < cap; i++) {
        memset(&grown[i], 0, sizeof(grown[i]));
        grown[i].fd = -1;
    }
    channels = grown;
    channels_cap = cap;
    return 0;
}

static int channel_slot_take(size_t i, pid_t pid, int fd, unsigned char *out, size_t out_length)
{
    struct kevent ev;

    channels[i].used = true;
    channels[i].watching_write = false;
    channels[i].pid = pid;
    channels[i].fd = fd;
    channels[i].length = 0;
    channels[i].out = out;
    channels[i].out_length = out_length;
    channels[i].out_offset = 0;
    if (i + 1 > nchannels) {
        nchannels = i + 1;
    }
    EV_SET(&ev, (uintptr_t)fd, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, (void *)(uintptr_t)i);
    if (kevent(state.kq, &ev, 1, NULL, 0, NULL) != 0) {
        int saved = errno != 0 ? errno : EIO;

        channels[i].used = false;
        channels[i].fd = -1;
        channels[i].pid = 0;
        channels[i].out = NULL;
        channels[i].out_length = 0;
        channels[i].out_offset = 0;
        errno = saved;
        return -1;
    }
    return (int)i;
}

static int channel_reserve(pid_t pid, int fd, unsigned char *out, size_t out_length)
{
    size_t i;

    for (i = 0; i < channels_cap; i++) {
        if (!channels[i].used) {
            return channel_slot_take(i, pid, fd, out, out_length);
        }
    }
    {
        size_t fresh;
        int error = channel_grow();

        if (error != 0) {
            errno = error;
            return -1;
        }
        fresh = channels_cap / 2;
        if (channels_cap == POSIX_INITIAL_CHANNELS) {
            fresh = 0;
        }
        return channel_slot_take(fresh, pid, fd, out, out_length);
    }
}

static int posix_spawn_job(void *ctx, const struct spawn_request *req, pid_t *pid)
{
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    sigset_t def;
    sigset_t mask;
    short flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_CLOEXEC_DEFAULT;
    static const char *const proxy_argv[] = {"/usr/libexec/xpcproxy", NULL};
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
    size_t slot = (size_t)-1;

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
    }
    spec.stdin_path = req->stdin_path;
    spec.stdout_path = req->stdout_path;
    spec.stderr_path = req->stderr_path;
    for (i = 0; i < JOBWIRE_LIMIT_COUNT; i++) {
        spec.limits[i].have_soft = req->limits[i].have_soft;
        spec.limits[i].soft = req->limits[i].soft;
        spec.limits[i].have_hard = req->limits[i].have_hard;
        spec.limits[i].hard = req->limits[i].hard;
    }
    spec.nice_set = req->nice_set;
    spec.nice_value = req->nice_value;

    r = ensure_jobs_coalition();
    if (r != 0) {
        return r;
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
    if (r == 0) {
        r = posix_spawnattr_setcoalition_np(&attr, jobs_coalition, COALITION_TYPE_RESOURCE,
                                            COALITION_TASKROLE_NONE);
    }
    if (r == 0) {
        r = posix_spawnattr_setflags(&attr, flags);
    }
    if (r == 0) {
        r = channel_reserve(0, sv[0], bytes, length);
        if (r >= 0) {
            slot = (size_t)r;
            bytes = NULL;
            r = 0;
        }
        else {
            r = errno != 0 ? errno : ENOMEM;
        }
    }
    if (r == 0) {
        r = posix_spawn(pid, "/usr/libexec/xpcproxy", &fa, &attr, (char *const *)proxy_argv,
                        req->envp);
    }
    (void)posix_spawnattr_destroy(&attr);
    (void)posix_spawn_file_actions_destroy(&fa);

    close(sv[1]);
    if (r != 0) {
        if (slot != (size_t)-1) {
            channel_release(&channels[slot]);
        }
        else {
            close(sv[0]);
        }
        if (bytes != NULL) {
            wire_mem.free(NULL, bytes);
        }
        return r;
    }
    channels[slot].pid = *pid;
    channel_write(slot);
    return 0;
}

/*
 * The supplementary groups of the process that has the pid now. The kernel puts
 * them in the credential of the process's entry in the process table.
 */
static int read_groups(struct client *client)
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
    int error = read_groups(client);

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

static int posix_spawn_failure(void *ctx, pid_t pid, const char **step, int *error)
{
    enum jobwire_step failed_step = JOBWIRE_STEP_REQUEST;
    int failed_error = 0;
    size_t i;

    (void)ctx;
    if (!failure_take(pid, &failed_step, &failed_error)) {
        for (i = 0; i < nchannels; i++) {
            if (channels[i].used && channels[i].pid == pid) {
                channel_read(i);
                if (channels[i].used) {
                    return 0;
                }
                break;
            }
        }
        if (!failure_take(pid, &failed_step, &failed_error)) {
            return 0;
        }
    }
    if (step != NULL) {
        *step = jobwire_step_name(failed_step);
    }
    if (error != NULL) {
        *error = failed_error;
    }
    return 1;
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

static int posix_reap(void *ctx, pid_t *pid, int *status)
{
    int st;
    pid_t got;

    (void)ctx;
    got = waitpid(-1, &st, WNOHANG);
    if (got > 0) {
        *pid = got;
        *status = st;
        return 1;
    }
    if (got == 0) {
        return 0;
    }
    return errno == ECHILD ? 0 : -1;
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

static struct platform platform = {
    .ctx = NULL,
    .alloc = posix_alloc,
    .realloc = posix_realloc,
    .free = posix_free,
    .clock_monotonic_ms = posix_clock_monotonic,
    .clock_realtime_ms = posix_clock_realtime,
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
    .kill_pid = posix_kill_pid,
    .kill_group = posix_kill_group,
    .reap = posix_reap,
    .set_pgid = posix_set_pgid,
    .sysctl_initproc_spawned = posix_sysctl_initproc_spawned,
    .bootstrap_port_create = mach_port_create,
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
    .bootstrap_set_log = mach_set_log,
    .exit = posix_exit,
    .environ = posix_environ,
};

const struct platform *posix_platform(void)
{
    if (state.kq < 0 && posix_init() != 0) {
        return NULL;
    }
    return &platform;
}
