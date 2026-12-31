/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The domains of client processes and the XPC services in them
 * (Docs/spec/launchd.md, "The per-process domain", ADR-257). Private to
 * runtime.c, process.c and their tests.
 */

#ifndef LAUNCHD_PROCESS_H
#define LAUNCHD_PROCESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "endpoint.h"
#include "launchd.h"

/* Answers the look-ups in all domains but the system's from now on. */
void process_attach(struct runtime *rt);

/*
 * Closes the domains of clients that ended, a bounded number of them. True when
 * there may be more.
 */
bool process_client_ends(struct runtime *rt, uint64_t now_ms);
/*
 * The process ended or runs another program now: its domain and its activities go,
 * and with them the one watch that both need.
 */
void process_gone(struct runtime *rt, pid_t pid, uint64_t now_ms);
/* Closes every private domain: launchd is stopping. */
void process_close_all(struct runtime *rt, uint64_t now_ms);

static inline bool process_owns(const struct service *svc)
{
    return svc->domain->kind == DOMAIN_PID;
}

/* Fills in who a private service runs for. The request borrows from the service. */
void process_spawn_request(struct runtime *rt, const struct service *svc,
                           struct spawn_request *req);
/* Frees a private service that is in no other index, and its domain with the last one. */
void process_remove_service(struct runtime *rt, struct service *svc);

/*
 * The buckets of a map, for a walk over all of it. Nodes may be removed during
 * the walk, but none may be inserted.
 */
static inline size_t process_map_buckets(const struct map *map)
{
    return map->many != NULL ? map->nmany : MAP_INLINE_BUCKETS;
}

static inline struct map_node *process_map_bucket(const struct map *map, size_t i)
{
    return map->many != NULL ? map->many[i] : map->few[i];
}

#endif
