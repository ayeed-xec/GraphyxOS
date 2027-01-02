/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What starts a job but a request, a message and its own exit (Docs/spec/launchd.md,
 * "Starting on demand"). This turns intervals, calendar times, paths, mounts, sockets and
 * the conditions of KeepAlive into events of the state table, and starts nothing itself.
 */

#ifndef LAUNCHD_DEMAND_H
#define LAUNCHD_DEMAND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "calendar.h"
#include "launchd.h"
#include "sockets.h"
#include "watch.h"

/* One entry of PathState or OtherJobEnabled. */
struct condition_def {
    char *name; /* a path or a label */
    bool value;
};

/* The part of a definition that L4 adds; a definition without any of it has none. */
struct demand_def {
    uint64_t interval_ms; /* StartInterval; 0: none */
    struct calendar_entry *calendar;
    size_t ncalendar;
    char **watch_paths;
    size_t nwatch_paths;
    char **queue_directories;
    size_t nqueue_directories;
    bool start_on_mount;
    struct condition_def *path_states;
    size_t npath_states;
    struct condition_def *other_jobs;
    size_t nother_jobs;
    bool after_initial_demand;
    struct socket_def *sockets;
    size_t nsockets;
};

/*
 * Reads all keys of L4 of a property list and sets def->demand, which stays NULL when it has
 * none of them, and what KeepAlive says about exits. 0, or ENOMEM.
 */
int demand_parse(const struct platform *platform, struct log *log, enum domain_kind kind,
                 const struct plist *plist, struct definition *def);
void demand_def_free(const struct alloc *mem, struct demand_def *def);
/* How much memory it takes, for usage.c. */
size_t demand_def_bytes(const struct demand_def *def);

/*
 * The service was loaded and has its id and names: starts to look at its conditions. 0,
 * ENOMEM, or ENOSPC with *why; then nothing is left behind.
 */
int demand_load(struct runtime *rt, struct service *svc, const char **why);
/* Whether each of its paths was looked at once, so that no later change is missed. */
bool demand_ready(const struct service *svc);
/* The service is about to be freed. Allowed for one that was never loaded. */
void demand_unload(struct runtime *rt, struct service *svc);
/*
 * After each event of the service: its pid, state or enabled flags may be others. No event is
 * sent within the call, to this service or another one: what follows is for demand_turn.
 */
void demand_service_changed(struct runtime *rt, struct service *svc);

/* ---- for runtime.c ---- */

void demand_free(struct runtime *rt);
/*
 * Sends EV_KEEPALIVE to services of which condition_holds is another one now, a bounded
 * number. True when there may be more.
 */
bool demand_turn(struct runtime *rt, uint64_t now_ms);
/* TIMER_DEMAND */
void demand_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms);
/* The wall clock was set, or the machine slept. */
void demand_clock_changed(struct runtime *rt, uint64_t now_ms);
void demand_mounted(struct runtime *rt, uint64_t now_ms);

#endif
