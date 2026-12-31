/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the services of one user take from launchd: XPC services, and set-up channels, each
 * of which is a descriptor of launchd (Docs/spec/launchd.md, "What one user can take").
 */

#ifndef LAUNCHD_USAGE_H
#define LAUNCHD_USAGE_H

#include "launchd.h"

/* A user can stop xpcproxy or let it wait for a file. Then it keeps its channel. */
#define USER_SET_UPS_MAX 16u

struct usage {
    struct map_node by_uid;
    uid_t uid;
    unsigned services; /* with those that are still ending; it goes with the last */
    size_t set_ups;
    struct start_queue waiting; /* until one of its processes ends or is set up */
    struct service *next;       /* the one of them whose turn it is, in the runtime's queue */
    bool services_logged;
};

/* The usage of a user, or NULL when nothing runs or is loaded for the user. */
struct usage *usage_find(const struct runtime *rt, uid_t uid);
/* Counts a service from now on. A usage without services is one that was just allocated. */
void usage_add(struct runtime *rt, struct usage *usage, struct service *svc, uid_t uid);
/* Before the service is freed; it has left the queue. */
void usage_remove(struct runtime *rt, struct service *svc);
/* The pid or set_up of the service changed. */
void usage_update(struct service *svc);
/* Whether the user may have one more process in its set-up now. */
bool usage_may_start(const struct usage *usage);
/* The same for one service, which goes behind those that wait already. */
bool usage_turn(const struct service *svc);

#endif
