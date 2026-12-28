/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The real platform: everything in platform.h on top of libSystem and xnu.
 * The core never sees these calls; the host suite replaces this file with
 * Tests/host/launchd/fake_platform.c.
 *
 * Spawn attributes: posix_spawn plus file actions (spawn(3),
 * Kernel/xnu/libsyscall/wrappers/spawn/spawn.h). User, group, groups and
 * process type use the private attributes in spawn_private.h
 * (posix_spawnattr_set_{uid,gid,groups,processtype}_np). Umask, Nice,
 * RootDirectory and the resource limits have no posix_spawn attribute in
 * Kernel/xnu yet (Docs/spec/launchd.md, "Platform interface"); the core
 * parses them and this layer does not apply them.
 */

#include "platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <spawn_private.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef POSIX_SPAWN_SETSIGMASK
#define POSIX_SPAWN_SETSIGMASK 0x0008
#endif
#ifndef POSIX_SPAWN_CLOEXEC_DEFAULT
#define POSIX_SPAWN_CLOEXEC_DEFAULT 0x4000
#endif

/* Kernel/xnu/bsd/sys/spawn_internal.h: POSIX_SPAWN_PROC_TYPE_* values. */
#define LD_SPAWN_PROC_TYPE_DAEMON_STANDARD 0x00000300
#define LD_SPAWN_PROC_TYPE_DAEMON_INTERACTIVE 0x00000400
#define LD_SPAWN_PROC_TYPE_DAEMON_BACKGROUND 0x00000500
#define LD_SPAWN_PROC_TYPE_DAEMON_ADAPTIVE 0x00000600

#define LD_SIG_QUEUE_MAX 64

extern char **environ;

struct posix_state {
    int kq;
    int console_fd;
    int signals[LD_SIG_QUEUE_MAX];
    size_t nsigs;
};

static struct posix_state state = { -1, -1, { 0 }, 0 };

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

static void write_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, buf, len);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }
        buf += n;
        len -= (size_t)n;
    }
}

static void posix_console_write(void *ctx, const char *line, size_t length)
{
    (void)ctx;
    if (state.console_fd < 0) {
        state.console_fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_CLOEXEC);
    }
    if (state.console_fd < 0) {
        write_all(STDERR_FILENO, line, length);
        write_all(STDERR_FILENO, "\n", 1);
        return;
    }
    write_all(state.console_fd, line, length);
    write_all(state.console_fd, "\n", 1);
}

static void posix_log_write(void *ctx, enum ld_log_level level,
    const char *line, size_t length)
{
    static const char *const tags[] = { "I", "N", "E" };
    size_t tag = (unsigned)level < 3 ? (size_t)level : 2;

    (void)ctx;
    write_all(STDERR_FILENO, "[", 1);
    write_all(STDERR_FILENO, tags[tag], 1);
    write_all(STDERR_FILENO, "] ", 2);
    write_all(STDERR_FILENO, line, length);
    write_all(STDERR_FILENO, "\n", 1);
    if (state.console_fd >= 0) {
        write_all(state.console_fd, "[", 1);
        write_all(state.console_fd, tags[tag], 1);
        write_all(state.console_fd, "] ", 2);
        write_all(state.console_fd, line, length);
        write_all(state.console_fd, "\n", 1);
    }
}

static int posix_plist_read(void *ctx, const char *path, size_t cap,
    unsigned char **bytes, size_t *length)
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
    int (*callback)(void *cb_ctx, const struct ld_dir_entry *entry),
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
        struct ld_dir_entry entry;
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
            entry.type = LD_ENTRY_FILE;
        } else if (S_ISLNK(st.st_mode)) {
            entry.type = LD_ENTRY_LINK;
        } else if (S_ISDIR(st.st_mode)) {
            entry.type = LD_ENTRY_DIR;
        } else {
            entry.type = LD_ENTRY_OTHER;
        }
        result = callback(cb_ctx, &entry);
        if (result != 0) {
            break;
        }
    }
    (void)closedir(dir);
    return result;
}

static int posix_user_lookup(void *ctx, const char *name, uid_t *uid,
    gid_t *gid)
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

static void ignore_signal(int sig)
{
    struct sigaction sa;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    (void)sigaction(sig, &sa, NULL);
}

static int posix_init(void)
{
    struct kevent ev[4];
    static const int sigs[4] = { SIGCHLD, SIGTERM, SIGINT, SIGHUP };
    size_t i;

    state.kq = kqueue();
    if (state.kq < 0) {
        return -1;
    }
    for (i = 0; i < 4; i++) {
        ignore_signal(sigs[i]);
        EV_SET(&ev[i], (uintptr_t)sigs[i], EVFILT_SIGNAL, EV_ADD | EV_ENABLE,
            0, 0, NULL);
    }
    if (kevent(state.kq, ev, 4, NULL, 0, NULL) != 0) {
        return -1;
    }
    return 0;
}

static void posix_wait_events(void *ctx, uint32_t events, int timeout_ms,
    uint32_t *woken)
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

            if (state.nsigs < LD_SIG_QUEUE_MAX) {
                state.signals[state.nsigs++] = sig;
            }
            *woken |= LD_WAKE_SIGNAL;
            if (sig == SIGCHLD) {
                *woken |= LD_WAKE_CHILD;
            }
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
    memmove(&state.signals[0], &state.signals[1],
        (state.nsigs - 1) * sizeof(state.signals[0]));
    state.nsigs--;
    return sig;
}

static int spawn_proc_type(enum ld_process_type type)
{
    switch (type) {
    case LD_PROC_BACKGROUND:
        return LD_SPAWN_PROC_TYPE_DAEMON_BACKGROUND;
    case LD_PROC_ADAPTIVE:
        return LD_SPAWN_PROC_TYPE_DAEMON_ADAPTIVE;
    case LD_PROC_INTERACTIVE:
        return LD_SPAWN_PROC_TYPE_DAEMON_INTERACTIVE;
    case LD_PROC_STANDARD:
    default:
        return LD_SPAWN_PROC_TYPE_DAEMON_STANDARD;
    }
}

static int posix_spawn_job(void *ctx, const struct ld_spawn_request *req,
    pid_t *pid)
{
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    sigset_t def;
    sigset_t mask;
    short flags = POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF
        | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_CLOEXEC_DEFAULT;
    int r;
    int sig;

    (void)ctx;
    r = posix_spawn_file_actions_init(&fa);
    if (r != 0) {
        return r;
    }
    if (req->stdin_path != NULL) {
        r = posix_spawn_file_actions_addopen(&fa, STDIN_FILENO,
            req->stdin_path, O_RDONLY, 0);
    } else {
        r = posix_spawn_file_actions_addopen(&fa, STDIN_FILENO,
            "/dev/null", O_RDONLY, 0);
    }
    if (r == 0 && req->stdout_path != NULL) {
        r = posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO,
            req->stdout_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
    if (r == 0 && req->stderr_path != NULL) {
        r = posix_spawn_file_actions_addopen(&fa, STDERR_FILENO,
            req->stderr_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
    if (r == 0 && req->working_directory != NULL) {
        r = posix_spawn_file_actions_addchdir_np(&fa, req->working_directory);
    }
    if (r != 0) {
        (void)posix_spawn_file_actions_destroy(&fa);
        return r;
    }

    r = posix_spawnattr_init(&attr);
    if (r != 0) {
        (void)posix_spawn_file_actions_destroy(&fa);
        return r;
    }
    sigemptyset(&def);
    for (sig = 1; sig < NSIG; sig++) {
        if (sig != SIGKILL && sig != SIGSTOP) {
            sigaddset(&def, sig);
        }
    }
    sigemptyset(&mask);
    (void)posix_spawnattr_setsigdefault(&attr, &def);
    (void)posix_spawnattr_setsigmask(&attr, &mask);
    (void)posix_spawnattr_setpgroup(&attr, 0);
    (void)posix_spawnattr_setprocesstype_np(&attr,
        spawn_proc_type(req->process_type));
    if (req->user_set) {
        (void)posix_spawnattr_set_uid_np(&attr, req->uid);
    }
    if (req->group_set) {
        (void)posix_spawnattr_set_gid_np(&attr, req->gid);
    }
    if (req->user_set && req->init_groups && req->groups != NULL
        && req->ngroups > 0 && req->ngroups <= NGROUPS) {
        gid_t groups[NGROUPS];
        size_t i;

        for (i = 0; i < req->ngroups; i++) {
            groups[i] = req->groups[i];
        }
        (void)posix_spawnattr_set_groups_np(&attr, (int)req->ngroups, groups,
            req->uid);
    }
    r = posix_spawnattr_setflags(&attr, flags);
    if (r == 0) {
        r = posix_spawn(pid, req->program, &fa, &attr, req->argv, req->envp);
    }
    (void)posix_spawnattr_destroy(&attr);
    (void)posix_spawn_file_actions_destroy(&fa);
    return r;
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
    if (sysctlbyname("kern.initproc_spawned", NULL, NULL, &one,
        sizeof(one)) != 0) {
        return -1;
    }
    return 0;
}

static void posix_exit(void *ctx, int status)
{
    (void)ctx;
    _exit(status);
}

static const char *const *posix_environ(void *ctx)
{
    (void)ctx;
    return (const char *const *)environ;
}

static struct ld_platform platform = {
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
    .spawn_job = posix_spawn_job,
    .kill_pid = posix_kill_pid,
    .kill_group = posix_kill_group,
    .reap = posix_reap,
    .set_pgid = posix_set_pgid,
    .sysctl_initproc_spawned = posix_sysctl_initproc_spawned,
    .exit = posix_exit,
    .environ = posix_environ,
};

const struct ld_platform *ld_posix_platform(void)
{
    if (state.kq < 0) {
        (void)posix_init();
    }
    return &platform;
}
