/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * How xnu keeps whether a process is busy: the rules of memorystatus_dirty_track, _set, _get,
 * memorystatus_on_terminate and memstat_kill_idle_process (bsd/kern/kern_memorystatus.c) and of
 * proc_dirtycontrol and proc_terminate (bsd/kern/proc_info.c). The caller holds the lock that
 * proc_list_lock is there, and sends the signals.
 */

#ifndef KERNEL_H
#define KERNEL_H

#include <stdbool.h>
#include <stdint.h>

/* <sys/proc_info.h> */
#define PROC_DIRTY_TRACK 0x1u
#define PROC_DIRTY_ALLOW_IDLE_EXIT 0x2u
#define PROC_DIRTY_DEFER 0x4u
#define PROC_DIRTY_LAUNCH_IN_PROGRESS 0x8u
#define PROC_DIRTY_DEFER_ALWAYS 0x10u
#define PROC_DIRTY_SHUTDOWN_ON_CLEAN 0x20u
#define PROC_DIRTY_TRACKED 0x1u
#define PROC_DIRTY_ALLOWS_IDLE_EXIT 0x2u
#define PROC_DIRTY_IS_DIRTY 0x4u
#define PROC_DIRTY_LAUNCH_IS_IN_PROGRESS 0x8u

struct kernel_process {
    uint32_t dirty; /* P_DIRTY_* */
    bool exiting;   /* proc_list_exited */
    bool internal;  /* P_MEMSTAT_INTERNAL */
    bool suspended;
};

/* These two return an errno value. *kill: SIGKILL is sent once the lock is free. */
int kernel_track(struct kernel_process *p, uint32_t control, bool *kill);
int kernel_set(struct kernel_process *p, bool self, bool dirty, bool *kill);
uint32_t kernel_get(const struct kernel_process *p);
/* The signal that proc_terminate sends. */
int kernel_terminate(struct kernel_process *p);
/* Memory is short: whether this process gets SIGKILL for it. */
bool kernel_kill_idle(struct kernel_process *p);
/* A fork and an exec both make a new proc, which forkproc starts at 0 (bsd/kern/kern_fork.c). */
void kernel_new_proc(struct kernel_process *p);

#endif
