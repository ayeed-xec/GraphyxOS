/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the services of one user take from launchd and from the system: memory, Mach
 * names, processes and set-up channels (Docs/spec/launchd.md, "What one user can
 * take"). The jobs of a user's domains count, and the XPC services that run for the
 * user. The jobs of the system's domain never do.
 */

#ifndef LAUNCHD_USAGE_H
#define LAUNCHD_USAGE_H

#include "launchd.h"

#define USER_DEFINITION_BYTES_MAX (16u * 1024u * 1024u)
/* The strings of a start have a limit of their own (environment.h); this holds the rest too. */
#define JOB_DEFINITION_BYTES_MAX (1024u * 1024u)
#define USER_NAMES_MAX 4096u
#define USER_DESCRIPTORS_MAX 256u /* of sockets */
#define USER_PROCESSES_MAX 1024u
/* A user can stop xpcproxy or let it wait for a file. Then it keeps its channel. */
#define USER_SET_UPS_MAX 16u

struct usage {
    struct map_node by_uid;
    uid_t uid;
    size_t services;         /* with those that are still ending; it goes with the last */
    size_t private_services; /* the XPC services among them */
    size_t bytes;
    size_t names;
    size_t processes;
    size_t set_ups;
    size_t watches;             /* counted by watch.c, */
    size_t descriptors;         /* and sockets.c */
    struct start_queue waiting; /* until one of its processes ends or is set up */
    struct service *next;       /* the one of them whose turn it is, in the runtime's queue */
    bool services_logged;
    bool processes_logged;
};

/* The usage of a user, or NULL when nothing runs or is loaded for the user. */
/* The user whose job it is, 0 for the system. */
uid_t usage_owner(const struct service *svc);
struct usage *usage_find(const struct runtime *rt, uid_t uid);
/*
 * Counts a service for the user from now on. 0, ENOMEM, or ENOSPC with *why when the
 * user has too much already; then nothing is counted.
 */
int usage_add(struct runtime *rt, struct service *svc, uid_t uid, const char **why);
/* Before the service is freed; it has left the queue. */
void usage_remove(struct runtime *rt, struct service *svc);
/* The pid or set_up of the service changed. */
void usage_update(struct service *svc);
/* Whether the user may have one more process now. Logs when that becomes false. */
bool usage_may_start(struct runtime *rt, struct usage *usage);
/* The same for one service, which goes behind those that wait already. */
bool usage_turn(struct runtime *rt, const struct service *svc);

#endif
