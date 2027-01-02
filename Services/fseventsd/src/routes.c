/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "routes.h"

#include "alloc.h"
#include "hash.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

/* MAXPATHLEN, with the 0 at the end. */
#define PATH_BYTES 1024

/* A node is there as long as it has a route or a child. */
struct route_node {
    struct map_node in_nodes; /* by the parent and the name */
    struct route_node *parent;
    struct route *routes, *root_routes;
    struct route_node *children, *sibling, **link;
    size_t roots; /* routes with root, here and below */
    char name[];
};

/* The next component of a path, as a string of its own. */
struct walk {
    const char *at;
    const char *end;
    char name[PATH_BYTES];
};

static bool step(struct walk *walk)
{
    const char *slash;
    size_t length;

    while (walk->at < walk->end && *walk->at == '/') {
        walk->at++;
    }
    if (walk->at == walk->end) {
        return false;
    }
    slash = memchr(walk->at, '/', (size_t)(walk->end - walk->at));
    length = (size_t)((slash != NULL ? slash : walk->end) - walk->at);
    if (length >= sizeof(walk->name)) {
        return false;
    }
    memcpy(walk->name, walk->at, length);
    walk->name[length] = 0;
    walk->at += length;
    return true;
}

static uint64_t key_of(const struct route_node *parent, const char *name)
{
    return hash_string((uintptr_t)parent, name);
}

static struct route_node *child(const struct routes *table, const struct route_node *parent,
                                const char *name)
{
    struct map_node *node;

    for (node = map_first(&table->nodes, key_of(parent, name)); node != NULL;
         node = map_next(node)) {
        struct route_node *const found = MAP_ENTRY(node, struct route_node, in_nodes);

        if (found->parent == parent && strcmp(found->name, name) == 0) {
            return found;
        }
    }
    return NULL;
}

static struct route_node *make(struct routes *table, struct route_node *parent, const char *name)
{
    const size_t size = strlen(name) + 1;
    struct route_node *const node = table->mem->alloc(table->mem->ctx, sizeof(*node) + size);

    if (node == NULL) {
        return NULL;
    }
    memset(node, 0, sizeof(*node));
    memcpy(node->name, name, size);
    node->parent = parent;
    if (parent != NULL) {
        node->sibling = parent->children;
        node->link = &parent->children;
        if (node->sibling != NULL) {
            node->sibling->link = &node->sibling;
        }
        parent->children = node;
        map_insert(&table->nodes, table->mem, &node->in_nodes, key_of(parent, name));
    }
    return node;
}

/* Frees the node and those above it that nothing needs any more. */
static void drop(struct routes *table, struct route_node *node)
{
    while (node != NULL && node->routes == NULL && node->root_routes == NULL &&
           node->children == NULL) {
        struct route_node *const parent = node->parent;

        if (parent != NULL) {
            map_remove(&table->nodes, &node->in_nodes);
            *node->link = node->sibling;
            if (node->sibling != NULL) {
                node->sibling->link = node->link;
            }
        }
        else {
            table->root = NULL;
            map_free(&table->nodes, table->mem);
        }
        table->mem->free(table->mem->ctx, node);
        node = parent;
    }
}

static bool resolved(const char *path)
{
    const size_t length = strnlen(path, PATH_BYTES);
    const char *at = path;

    if (length == PATH_BYTES || *path != '/') {
        return false;
    }
    if (length == 1) {
        return true;
    }
    while (*at != 0) {
        const size_t name = strcspn(++at, "/");

        if (name == 0 || (name == 1 && at[0] == '.') ||
            (name == 2 && at[0] == '.' && at[1] == '.')) {
            return false;
        }
        at += name;
    }
    return true;
}

size_t route_cost(const char *path)
{
    size_t cost = 0;

    if (!resolved(path)) {
        return 0;
    }
    for (const char *at = path; *at != 0; at++) {
        cost += *at == '/' ? sizeof(struct route_node) + 2 * sizeof(void *) + 1 : 1;
    }
    return cost;
}

static void count_root(const struct route *route, size_t by)
{
    if (route->root) {
        for (struct route_node *node = route->node; node != NULL; node = node->parent) {
            node->roots += by;
        }
    }
}

int route_add(struct routes *table, struct route *route, const char *path)
{
    struct route_node *node;
    struct walk walk;

    if (!resolved(path)) {
        return EINVAL;
    }
    if (table->root == NULL && (table->root = make(table, NULL, "")) == NULL) {
        return ENOMEM;
    }
    node = table->root;
    walk.at = path;
    walk.end = path + strlen(path);
    while (step(&walk)) {
        struct route_node *next = child(table, node, walk.name);

        if (next == NULL && (next = make(table, node, walk.name)) == NULL) {
            drop(table, node);
            return ENOMEM;
        }
        node = next;
    }
    route->node = node;
    if (!route->covered) {
        route->next = node->routes;
        node->routes = route;
    }
    if (route->root) {
        route->next_root = node->root_routes;
        node->root_routes = route;
    }
    count_root(route, 1);
    return 0;
}

void route_remove(struct routes *table, struct route *route)
{
    struct route **link;

    if (route->node == NULL) {
        return;
    }
    if (!route->covered) {
        for (link = &route->node->routes; *link != route; link = &(*link)->next) {
        }
        *link = route->next;
    }
    if (route->root) {
        for (link = &route->node->root_routes; *link != route; link = &(*link)->next_root) {
        }
        *link = route->next_root;
    }
    count_root(route, (size_t)-1);
    drop(table, route->node);
    route->node = NULL;
    route->next = NULL;
    route->next_root = NULL;
}

void route_find(const struct routes *table, const char *path, size_t length,
                void (*found)(void *context, struct route *route), void *context)
{
    const struct route_node *node = table->root;
    struct walk walk;

    walk.at = path;
    walk.end = path + length;
    while (node != NULL) {
        for (struct route *route = node->routes; route != NULL; route = route->next) {
            found(context, route);
        }
        node = node->children != NULL && step(&walk) ? child(table, node, walk.name) : NULL;
    }
}

void route_below(const struct routes *table, const char *path, size_t length,
                 void (*found)(void *context, struct route *route), void *context)
{
    const struct route_node *top = table->root, *node;
    struct walk walk;

    walk.at = path;
    walk.end = path + length;
    while (top != NULL && top->roots != 0 && step(&walk)) {
        top = child(table, top, walk.name);
    }
    if (top == NULL || top->roots == 0) {
        return;
    }
    for (node = top;;) {
        for (struct route *route = node->root_routes; route != NULL; route = route->next_root) {
            found(context, route);
        }
        if (node->roots != 0 && node->children != NULL) {
            node = node->children;
            continue;
        }
        while (node != top && node->sibling == NULL) {
            node = node->parent;
        }
        if (node == top) {
            return;
        }
        node = node->sibling;
    }
}
