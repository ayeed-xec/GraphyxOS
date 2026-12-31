/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <signal.h>
#include <string.h>

/* PROC_DIRTY_* of <sys/proc_info.h>: for proc_track_dirty, */
#define TRACK 0x1u
#define ALLOW_IDLE_EXIT 0x2u
/* and from proc_get_dirty. */
#define IS_TRACKED 0x1u
#define IS_DIRTY 0x4u

static bool read_bool(struct log *log, const char *label, const struct plist *plist,
                      const char *key)
{
    const struct plist *value = plist_dict_get(plist, key);

    if (value == NULL) {
        return false;
    }
    if (value->type != PLIST_BOOL) {
        log_message(log, LOG_NOTE, "%s: %s: not a boolean; ignored", label, key);
        return false;
    }
    return value->u.boolean;
}

void transaction_parse(struct log *log, const char *label, const struct plist *plist,
                       struct transaction_def *def)
{
    const struct plist *time_out = plist_dict_get(plist, "TimeOut");

    memset(def, 0, sizeof(*def));
    def->enabled = read_bool(log, label, plist, "EnableTransactions");
    def->pressured = read_bool(log, label, plist, "EnablePressuredExit");
    def->enabled = def->enabled || def->pressured;
    if (time_out == NULL) {
        return;
    }
    if (time_out->type != PLIST_INTEGER || time_out->u.integer < 0 ||
        (uint64_t)time_out->u.integer > MAX_SECONDS) {
        log_message(log, LOG_NOTE, "%s: TimeOut: not a number of seconds; ignored", label);
    }
    else if (!def->enabled) {
        /* Nobody could tell when it is idle. */
        log_message(log, LOG_NOTE, "%s: TimeOut: needs EnableTransactions; ignored", label);
    }
    else {
        def->idle_s = (uint32_t)time_out->u.integer;
    }
}

uint32_t transaction_track_flags(const struct transaction_def *def)
{
    if (!def->enabled) {
        return 0;
    }
    return def->pressured ? TRACK | ALLOW_IDLE_EXIT : TRACK;
}

enum transaction_state transaction_state(struct runtime *rt, const struct service *svc)
{
    const struct platform *p = rt->platform;
    uint32_t flags = 0;

    if (!svc->def.transactions.enabled || svc->pid <= 0 || p->process_dirty == NULL ||
        p->process_dirty(p->ctx, svc->pid, &flags) != 0 || (flags & IS_TRACKED) == 0) {
        return TRANSACTION_UNTRACKED;
    }
    return (flags & IS_DIRTY) != 0 ? TRANSACTION_BUSY : TRANSACTION_CLEAN;
}

int transaction_end(struct runtime *rt, const struct service *svc)
{
    const struct platform *p = rt->platform;
    int error = ENOTSUP;
    int sig = 0;

    if (svc->pid <= 0) {
        return 0;
    }
    if (svc->def.transactions.enabled && p->process_end != NULL) {
        error = p->process_end(p->ctx, svc->pid, &sig);
        if (error == 0) {
            return sig == SIGKILL ? SIGKILL : SIGTERM;
        }
        if (error == ESRCH) {
            return 0;
        }
    }
    /* Whatever the reason was, it still exists: ask it the plain way. */
    error = p->kill_pid != NULL ? p->kill_pid(p->ctx, svc->pid, SIGTERM) : ENOTSUP;
    if (error == ESRCH) {
        return 0;
    }
    if (error != 0) {
        /* Not 0 for the caller: ExitTimeOut has to go on. */
        log_message(&rt->log, LOG_ERROR, "%s: cannot send SIGTERM to pid %d: error %d",
                    svc->def.label, (int)svc->pid, error);
    }
    return SIGTERM;
}
