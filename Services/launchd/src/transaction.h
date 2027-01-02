/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Jobs that say when they are busy (EnableTransactions, EnablePressuredExit). The kernel keeps
 * that for each process; launchd only turns it on, asks, and ends a job by it
 * (Docs/spec/launchd.md, "Transactions").
 */

#ifndef LAUNCHD_TRANSACTION_H
#define LAUNCHD_TRANSACTION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct definition;
struct plist;
struct log;
struct runtime;
struct service;

struct transaction_def {
    bool enabled;    /* EnableTransactions or EnablePressuredExit */
    bool pressured;  /* the kernel may end a clean one when memory is short */
    uint32_t idle_s; /* TimeOut; 0: the job never ends for being idle */
};

/* Reads the three keys. A value of a wrong type is logged and counts as missing. */
void transaction_parse(struct log *log, const char *label, const struct plist *plist,
                       struct transaction_def *def);
/* For the kernel (PROC_DIRTY_*), given to the job request; 0 without transactions. */
uint32_t transaction_track_flags(const struct transaction_def *def);

enum transaction_state {
    TRANSACTION_UNTRACKED, /* the job has none, or the kernel does not know them */
    TRANSACTION_CLEAN,
    TRANSACTION_BUSY,
};
enum transaction_state transaction_state(struct runtime *rt, const struct service *svc);

/*
 * The signal that asks the process of the job to end, after it was sent: SIGKILL when it was
 * clean, else SIGTERM; 0 when there is no such process any more. A process that says it is
 * busy for ever gets SIGTERM, and ExitTimeOut goes on as for any other.
 */
int transaction_end(struct runtime *rt, const struct service *svc);

#endif /* LAUNCHD_TRANSACTION_H */
