/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A hash table of 64-bit keys whose nodes live inside the objects they index.
 * Insertion never fails: when a larger bucket array cannot be allocated the
 * chains stay longer and the next insertion tries again. Several nodes may have
 * the same key; the caller tells them apart.
 */

#ifndef LAUNCHD_MAP_H
#define LAUNCHD_MAP_H

#include <stddef.h>
#include <stdint.h>

struct alloc;

#define MAP_INLINE_BUCKETS 4

struct map_node {
    struct map_node *next;
    uint64_t key;
};

/* All zero is an empty map. */
struct map {
    struct map_node *few[MAP_INLINE_BUCKETS];
    struct map_node **many; /* replaces few once the map has grown */
    size_t nmany;
    size_t count;
};

#define MAP_ENTRY(node, type, member)                                                              \
    ((node) == NULL ? NULL : (type *)(void *)((char *)(node) - offsetof(type, member)))

void map_insert(struct map *map, const struct alloc *mem, struct map_node *node, uint64_t key);
/* The node must be in the map. */
void map_remove(struct map *map, struct map_node *node);
/* The first node with the key, and the next one with the same key after it. */
struct map_node *map_first(const struct map *map, uint64_t key);
struct map_node *map_next(const struct map_node *node);
/* Any node, for emptying a map; NULL when it is empty. */
struct map_node *map_any(const struct map *map);
/* Frees the bucket array and leaves an empty map; nodes belong to the caller. */
void map_free(struct map *map, const struct alloc *mem);

uint64_t map_hash_string(uint64_t seed, const char *string);

#endif
