/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The only interface between launchd's core and the system beneath it. The
 * core never calls a system call, library routine or Mach trap directly; the
 * real implementation is posix.c (and mach.c from L2), and the host suite
 * substitutes its own fake platform. See Docs/spec/launchd.md, "Platform
 * interface".
 */

#ifndef LAUNCHD_PLATFORM_H
#define LAUNCHD_PLATFORM_H

#include "launchd.h"

enum wake {
    WAKE_SIGNAL = 1u << 0,
    WAKE_CHILD = 1u << 1,
    WAKE_TIMER = 1u << 2,
    WAKE_SOCKET = 1u << 3,
    WAKE_MESSAGE = 1u << 4,
};

enum dir_entry_type {
    ENTRY_FILE,
    ENTRY_LINK,
    ENTRY_DIR,
    ENTRY_OTHER,
};

struct dir_entry {
    const char *name;
    enum dir_entry_type type;
    uid_t uid;
    gid_t gid;
    uint32_t mode;
    uint64_t size;
};

struct platform {
    void *ctx;

    void *(*alloc)(void *ctx, size_t size);
    void *(*realloc)(void *ctx, void *ptr, size_t size);
    void (*free)(void *ctx, void *ptr);

    uint64_t (*clock_monotonic_ms)(void *ctx);
    uint64_t (*clock_realtime_ms)(void *ctx);

    /* Writes one already-formed line (no trailing newline). */
    void (*console_write)(void *ctx, const char *line, size_t length);
    void (*log_write)(void *ctx, enum log_level level, const char *line, size_t length);

    /*
     * Reads a regular file into *bytes (allocated with alloc, freed by the
     * caller). Fails with EFBIG when size > cap, ELOOP when the path is a
     * symbolic link that leaves the directory the caller opened, EPERM when
     * the file fails the owner/mode check the caller asked for.
     */
    int (*plist_read)(void *ctx, const char *path, size_t cap, unsigned char **bytes,
                      size_t *length);

    /*
     * Calls callback for every entry in path. The callback returns 0 to keep
     * going, or non-zero to stop; that value is returned. The entry is only
     * valid during the callback.
     */
    int (*jobs_read_dir)(void *ctx, int (*callback)(void *cb_ctx, const struct dir_entry *entry),
                         void *cb_ctx, const char *path);

    int (*user_lookup)(void *ctx, const char *name, uid_t *uid, gid_t *gid);
    int (*group_lookup)(void *ctx, const char *name, gid_t *gid);

    /*
     * Non-blocking: returns when at least one event is ready or timeout_ms
     * elapsed; sets *events to the WAKE_* bits (may be 0 on timeout).
     */
    void (*wait_events)(void *ctx, uint32_t events, int timeout_ms, uint32_t *woken);
    /* Returns the next pending signal number, or 0 when none is pending. */
    int (*next_signal)(void *ctx);
    /*
     * Ignores sig so the process survives it; returns 0 or an errno value.
     * SIGCHLD is never passed: it stays SIG_DFL so xnu does not set
     * P_NOCLDWAIT and waitpid keeps reporting child exits.
     */
    int (*ignore_signal)(void *ctx, int sig);

    /* Returns 0 on success and sets *pid; otherwise an errno value. */
    int (*spawn_job)(void *ctx, const struct spawn_request *req, pid_t *pid);

    /*
     * Called for every reaped pid before the exit is delivered. Returns 1
     * when xpcproxy reported a setup failure before exec, with the step name
     * and errno in *step and *error; 0 when the job itself ran (or the pid is
     * unknown). Closes the job's setup channel either way.
     */
    int (*spawn_failure)(void *ctx, pid_t pid, const char **step, int *error);
    int (*kill_pid)(void *ctx, pid_t pid, int signal);
    int (*kill_group)(void *ctx, pid_t pgid, int signal);
    /* WNOHANG: 1 when a child was reaped (its pid and wait status set), 0 none, -1 error. */
    int (*reap)(void *ctx, pid_t *pid, int *status);
    int (*set_pgid)(void *ctx, pid_t pid, pid_t pgid);

    int (*sysctl_initproc_spawned)(void *ctx);
    void (*exit)(void *ctx, int status);

    /*
     * Default environment entries ("NAME=value") the jobs inherit. The first
     * entry with a name is the base; a job's EnvironmentVariables replaces an
     * entry of the same name.
     */
    const char *const *(*environ)(void *ctx);
};

static inline struct alloc platform_alloc(const struct platform *p)
{
    struct alloc mem = {p->ctx, p->alloc, p->realloc, p->free};

    return mem;
}

#endif
