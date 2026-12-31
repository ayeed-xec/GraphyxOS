/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "kernel.h"

#include <errno.h>
#include <signal.h>
#include <string.h>

/* bsd/sys/proc.h */
enum {
    P_DIRTY_TRACK = 0x1,
    P_DIRTY_ALLOW_IDLE_EXIT = 0x2,
    P_DIRTY_DEFER = 0x4,
    P_DIRTY = 0x8,
    P_DIRTY_SHUTDOWN = 0x10,
    P_DIRTY_TERMINATED = 0x20,
    P_DIRTY_MARKED = 0x80,
    P_DIRTY_LAUNCH_IN_PROGRESS = 0x200,
    P_DIRTY_DEFER_ALWAYS = 0x400,
    P_DIRTY_SHUTDOWN_ON_CLEAN = 0x800,
    P_DIRTY_IM_NEW_HERE = 0x1000,
    P_DIRTY_IS_DIRTY = P_DIRTY | P_DIRTY_SHUTDOWN,
};

static bool is_dirty(const struct kernel_process *p)
{
    return (p->dirty & P_DIRTY_IS_DIRTY) != 0;
}

static bool is_tracked(const struct kernel_process *p)
{
    return (p->dirty & P_DIRTY_TRACK) != 0;
}

/* memorystatus_validate_track_flags */
static int validate(uint32_t control)
{
    const uint32_t defer = PROC_DIRTY_DEFER | PROC_DIRTY_DEFER_ALWAYS;

    if ((control & (PROC_DIRTY_ALLOW_IDLE_EXIT | PROC_DIRTY_LAUNCH_IN_PROGRESS)) != 0 &&
        (control & PROC_DIRTY_TRACK) == 0) {
        return EINVAL;
    }
    if ((control & defer) == defer ||
        ((control & defer) != 0 && (control & PROC_DIRTY_ALLOW_IDLE_EXIT) == 0)) {
        return EINVAL;
    }
    return 0;
}

int kernel_track(struct kernel_process *p, uint32_t control, bool *kill)
{
    int error;

    *kill = false;
    if (p->exiting) {
        return EBUSY;
    }
    if (p->internal) {
        return EPERM;
    }
    if ((p->dirty & P_DIRTY_TERMINATED) != 0) {
        return EBUSY; /* memorystatus_validate_track_flags looks at that first */
    }
    error = validate(control);
    if (error != 0) {
        return error;
    }
    if ((control & PROC_DIRTY_TRACK) != 0) {
        if (!is_tracked(p)) {
            p->dirty |= P_DIRTY_IM_NEW_HERE;
        }
        p->dirty |= P_DIRTY_TRACK;
    }
    p->dirty |= (control & PROC_DIRTY_ALLOW_IDLE_EXIT) != 0 ? P_DIRTY_ALLOW_IDLE_EXIT : 0;
    p->dirty |= (control & PROC_DIRTY_LAUNCH_IN_PROGRESS) != 0 ? P_DIRTY_LAUNCH_IN_PROGRESS : 0;
    p->dirty |= (control & PROC_DIRTY_DEFER) != 0 ? P_DIRTY_DEFER : 0;
    p->dirty |= (control & PROC_DIRTY_DEFER_ALWAYS) != 0 ? P_DIRTY_DEFER_ALWAYS : 0;
    if ((control & PROC_DIRTY_SHUTDOWN_ON_CLEAN) != 0) {
        p->dirty |= P_DIRTY_SHUTDOWN_ON_CLEAN;
        *kill = is_tracked(p) && !is_dirty(p);
    }
    return 0;
}

int kernel_set(struct kernel_process *p, bool self, bool dirty, bool *kill)
{
    uint32_t flag = self ? P_DIRTY : P_DIRTY_SHUTDOWN;
    bool terminated = (p->dirty & P_DIRTY_TERMINATED) != 0;
    bool was_dirty = is_dirty(p);

    *kill = false;
    if (p->exiting) {
        return EBUSY;
    }
    if (p->internal) {
        return EPERM;
    }
    if (!is_tracked(p)) {
        return EINVAL;
    }
    if (dirty && terminated) {
        return EBUSY;
    }
    if (dirty && (p->dirty & flag) == 0) {
        p->dirty |= flag | P_DIRTY_MARKED;
    }
    else if (!dirty && (p->dirty & flag) != 0) {
        if (flag == P_DIRTY_SHUTDOWN && (p->dirty & P_DIRTY) == 0) {
            p->dirty |= P_DIRTY_TERMINATED;
            *kill = true;
        }
        else if (flag == P_DIRTY && terminated) {
            *kill = true;
        }
        p->dirty &= ~flag;
    }
    else {
        return EALREADY;
    }
    if (was_dirty && !is_dirty(p)) {
        *kill = *kill || (p->dirty & P_DIRTY_SHUTDOWN_ON_CLEAN) != 0;
    }
    else if (!was_dirty && is_dirty(p)) {
        p->dirty &= ~(uint32_t)P_DIRTY_IM_NEW_HERE;
    }
    return 0;
}

uint32_t kernel_get(const struct kernel_process *p)
{
    uint32_t flags = 0;

    if (is_tracked(p)) {
        flags |= PROC_DIRTY_TRACKED;
        flags |= (p->dirty & P_DIRTY_ALLOW_IDLE_EXIT) != 0 ? PROC_DIRTY_ALLOWS_IDLE_EXIT : 0;
        flags |= (p->dirty & P_DIRTY) != 0 ? PROC_DIRTY_IS_DIRTY : 0;
        flags |=
            (p->dirty & P_DIRTY_LAUNCH_IN_PROGRESS) != 0 ? PROC_DIRTY_LAUNCH_IS_IN_PROGRESS : 0;
    }
    return flags;
}

int kernel_terminate(struct kernel_process *p)
{
    p->dirty |= P_DIRTY_TERMINATED;
    return (is_tracked(p) && !is_dirty(p)) || p->suspended ? SIGKILL : SIGTERM;
}

bool kernel_kill_idle(struct kernel_process *p)
{
    if ((p->dirty & (P_DIRTY_ALLOW_IDLE_EXIT | P_DIRTY_IS_DIRTY | P_DIRTY_TERMINATED)) !=
        P_DIRTY_ALLOW_IDLE_EXIT) {
        return false;
    }
    p->dirty |= P_DIRTY_TERMINATED;
    return true;
}

void kernel_new_proc(struct kernel_process *p)
{
    memset(p, 0, sizeof(*p));
}
