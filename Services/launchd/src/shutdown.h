/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * How the machine goes down: one state after the other, each with a deadline, all of them
 * within one (Docs/spec/launchd.md, "Shutdown"). It knows no kernel: all it does goes through
 * struct platform and the four functions of the runtime below.
 */

#ifndef LAUNCHD_SHUTDOWN_H
#define LAUNCHD_SHUTDOWN_H

#include "timer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct runtime;

enum shutdown_state {
    SHUTDOWN_NONE,
    SHUTDOWN_USERS,    /* jobs of every domain but system's have been asked to end */
    SHUTDOWN_SERVICES, /* those of system */
    SHUTDOWN_REST,     /* processes that are no job's */
    SHUTDOWN_DISKS,    /* launchd_unmount writes and unmounts */
    SHUTDOWN_KERNEL,   /* reboot(2) was called; still here only when it failed */
    SHUTDOWN_STAYED,   /* the kernel refused for good, or nobody asked for reboot(2) */
};

enum shutdown_mode {
    SHUTDOWN_RESTART,
    SHUTDOWN_HALT,
    SHUTDOWN_JOBS_ONLY, /* SIGTERM to process 1: the kernel is going down already */
};

#define SHUTDOWN_TOTAL_MS 90000u
#define SHUTDOWN_USERS_MS 25000u
#define SHUTDOWN_SERVICES_MS 35000u
#define SHUTDOWN_REST_TERM_MS 3000u
#define SHUTDOWN_REST_KILL_MS 4000u
#define SHUTDOWN_DISKS_MS 20000u
#define SHUTDOWN_KERNEL_RETRY_MS 1000u
#define SHUTDOWN_KERNEL_BUSY_MS 60000u /* for a reboot(2) of somebody else */

struct shutdown {
    enum shutdown_state state;
    enum shutdown_mode mode;
    uint64_t begin_ms;
    uint64_t deadline_ms; /* of the state */
    struct timer timer;
    bool asked;      /* in SHUTDOWN_REST: SIGTERM was sent, */
    bool killed;     /* and SIGKILL */
    bool disks_hang; /* the kernel must not wait for them either */
    unsigned kernel_tries;
    uint64_t busy_until_ms; /* 0: the kernel was not busy */
    pid_t helper;           /* launchd_unmount, 0: none */
    int channel;            /* -1: none */
    unsigned char input[4 + 4 + 256];
    size_t ninput;
};

/*
 * What launchd_unmount says about each thing that did not work, in a record of this size:
 * int32 what (UNMOUNT_*), int32 errno, and a path that ends in NUL. Its exit status 0 says
 * that everything was written, and unmounted or made read-only. UNMOUNT_AT comes before each
 * call that may never come back, with the path or, for sync(2), an empty one.
 */
#define UNMOUNT_PATH_BYTES 256u
#define UNMOUNT_RECORD_BYTES (8u + UNMOUNT_PATH_BYTES)
enum { UNMOUNT_FAILED = 1, UNMOUNT_FORCED = 2, UNMOUNT_LIST = 3, UNMOUNT_AT = 4 };

/*
 * 0 and it has begun; EALREADY when it had, whatever the first one asked for: that one goes on.
 * The caller has checked who asks. Never waits.
 */
int shutdown_begin(struct runtime *rt, enum shutdown_mode mode, uint64_t now_ms);
/* Goes on as far as it can. Once in each turn of the loop, after the children were reaped. */
void shutdown_turn(struct runtime *rt, uint64_t now_ms);
void shutdown_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms);
/* True when it was the process or the channel of launchd_unmount. */
bool shutdown_reaped(struct runtime *rt, pid_t pid, int status, uint64_t now_ms);
bool shutdown_helper_ready(struct runtime *rt, int channel, uint64_t now_ms);
/* For the log and `launchctl print`; a static name. */
const char *shutdown_state_name(enum shutdown_state state);

/* ---- what the runtime does for it ---- */

enum stop_scope { STOP_USERS, STOP_SYSTEM };
/*
 * Asks every job in the scope to end, and starts none there again. ExitTimeOut of each is cut
 * to end a little before `deadline_ms`, also where the property list has none: so the end of
 * one that had to be killed is still seen in time.
 */
void runtime_stop_jobs(struct runtime *rt, enum stop_scope scope, uint64_t deadline_ms,
                       uint64_t now_ms);
/* How many jobs in the scope have a process, or a set-up that is not over. Constant time. */
size_t runtime_running_jobs(const struct runtime *rt, enum stop_scope scope);
/* SIGKILL to every job in the scope that still has a process, by name in the log. */
void runtime_kill_jobs(struct runtime *rt, enum stop_scope scope, uint64_t now_ms);
/* Watchers, sockets, the state file, XPC clients: all that could still start something. */
void runtime_stop_helpers(struct runtime *rt, uint64_t now_ms);

#endif /* LAUNCHD_SHUTDOWN_H */
