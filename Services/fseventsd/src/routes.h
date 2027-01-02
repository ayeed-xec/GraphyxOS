/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Which streams want an event: the paths they watch, as a tree of path components. Finding them
 * costs one step for each component of the event's path, however many streams there are.
 * Kernel-free.
 */

#ifndef FSEVENTSD_ROUTES_H
#define FSEVENTSD_ROUTES_H

#include "map.h"

#include <stdbool.h>
#include <stddef.h>

struct alloc;
struct route_node;

/* One path of one stream; it lives inside the stream. */
struct route {
    struct route *next, *next_root;
    struct route_node *node; /* NULL: not in a table */
    void *stream;
    /* The caller sets these first. */
    bool covered; /* another path of the stream has all of its events: route_find leaves it out */
    bool root;    /* also wants to hear when the path itself changes */
};

/* All zero but mem is an empty table. */
struct routes {
    const struct alloc *mem;
    struct map nodes;
    struct route_node *root;
};

/* What a path costs in the table, at most; 0 for one that cannot be watched. */
size_t route_cost(const char *path);

/*
 * Watches a path and all below it. The path is absolute and resolved: no empty component, no "."
 * and "..", no / at the end, shorter than MAXPATHLEN. Returns 0, EINVAL for another one, or ENOMEM.
 */
int route_add(struct routes *table, struct route *route, const char *path);
/* A route that is in no table is left alone. */
void route_remove(struct routes *table, struct route *route);

/*
 * Calls found for each route at the path or above it, the shortest path first. A stream that
 * watches two of them is found twice. found must not change the table.
 */
void route_find(const struct routes *table, const char *path, size_t length,
                void (*found)(void *context, struct route *route), void *context);

/*
 * Calls found for each route with root at the path or below it. It looks at no part of the tree
 * that has none of them.
 */
void route_below(const struct routes *table, const char *path, size_t length,
                 void (*found)(void *context, struct route *route), void *context);

#endif
