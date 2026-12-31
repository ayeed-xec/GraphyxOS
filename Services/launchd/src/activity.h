/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * XPC activities (Docs/spec/launchd.md, "XPC activities"): launchd keeps their time, the
 * handlers are in libxpc.
 */

#ifndef LAUNCHD_ACTIVITY_H
#define LAUNCHD_ACTIVITY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "launchd.h"

#define ACTIVITY_NAME_MAX 128u
#define OWNER_ACTIVITIES_MAX 64u
#define USER_ACTIVITIES_MAX 256u

/* The numbers of xpc_activity_state_t. */
enum activity_state {
    ACTIVITY_CHECK_IN,
    ACTIVITY_WAIT,
    ACTIVITY_RUN,
    ACTIVITY_DEFER,
    ACTIVITY_CONTINUE,
    ACTIVITY_DONE,
};

struct activity_criteria {
    uint64_t delay_ms;
    uint64_t grace_ms;
    uint64_t interval_ms;
    bool repeating;
};

/* Who asks, from the audit token. A process of a job acts for the job. */
struct activity_caller {
    pid_t pid;
    uint32_t pid_version;
    uid_t uid;
};

/* One request that waits for something to do; called once, and may be freed then. */
struct activity_waiter {
    struct activity_waiter *next;
    struct activity_waiter **link;
    pid_t pid;
    void (*done)(struct activity_waiter *waiter, int error, const char *name,
                 enum activity_state state);
};

/* criteria NULL is XPC_ACTIVITY_CHECK_IN: ENOENT when there is no such activity. */
int activity_set(struct runtime *rt, const struct activity_caller *caller, const char *name,
                 const struct activity_criteria *criteria);
int activity_unset(struct runtime *rt, const struct activity_caller *caller, const char *name);
int activity_report(struct runtime *rt, const struct activity_caller *caller, const char *name,
                    enum activity_state state);
int activity_get(struct runtime *rt, const struct activity_caller *caller, const char *name,
                 struct activity_criteria *criteria, enum activity_state *state);
/* Takes the waiter when it returns 0. EBUSY when the process waits already. */
int activity_wait(struct runtime *rt, const struct activity_caller *caller,
                  struct activity_waiter *waiter);

/* ---- for runtime.c, process.c and demand.c ---- */

/* TIMER_ACTIVITY */
void activity_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms);
/* The time asleep grew. */
void activity_clock_changed(struct runtime *rt);
/* The service has a process now, or none any more; or it is about to be freed. */
void activity_service_changed(struct runtime *rt, struct service *svc);
void activity_service_gone(struct runtime *rt, struct service *svc);
/* A process that is no job's ended. Only process_gone calls it. */
void activity_process_gone(struct runtime *rt, pid_t pid);
/* Whether such a process has activities, so that its end must be watched. */
bool activity_watches(const struct runtime *rt, pid_t pid);
void activity_free(struct runtime *rt);

#endif
