/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "map.h"

#include "launchd.h"

#include <string.h>

/* Spreads keys that count up or share low bits (ids, pids, port tokens). */
static uint64_t mix(uint64_t key)
{
    key ^= key >> 30;
    key *= 0xbf58476d1ce4e5b9ull;
    key ^= key >> 27;
    key *= 0x94d049bb133111ebull;
    return key ^ (key >> 31);
}

static struct map_node **bucket_of(const struct map *map, uint64_t key)
{
    struct map *m = (struct map *)(uintptr_t)map;

    if (m->many != NULL) {
        return &m->many[mix(key) & (m->nmany - 1)];
    }
    return &m->few[mix(key) & (MAP_INLINE_BUCKETS - 1)];
}

static void grow(struct map *map, const struct alloc *mem)
{
    size_t old_count = map->many != NULL ? map->nmany : MAP_INLINE_BUCKETS;
    struct map_node **old = map->many != NULL ? map->many : map->few;
    struct map_node **grown;
    size_t count = old_count * 4;

    if (count > SIZE_MAX / sizeof(*grown)) {
        return;
    }
    grown = mem->alloc(mem->ctx, count * sizeof(*grown));
    if (grown == NULL) {
        return;
    }
    memset(grown, 0, count * sizeof(*grown));
    for (size_t i = 0; i < old_count; i++) {
        struct map_node *node = old[i];

        while (node != NULL) {
            struct map_node *next = node->next;
            struct map_node **bucket = &grown[mix(node->key) & (count - 1)];

            node->next = *bucket;
            *bucket = node;
            node = next;
        }
    }
    if (map->many != NULL) {
        mem->free(mem->ctx, map->many);
    }
    memset(map->few, 0, sizeof(map->few));
    map->many = grown;
    map->nmany = count;
}

void map_insert(struct map *map, const struct alloc *mem, struct map_node *node, uint64_t key)
{
    struct map_node **bucket;

    if (map->count >= (map->many != NULL ? map->nmany : MAP_INLINE_BUCKETS)) {
        grow(map, mem);
    }
    bucket = bucket_of(map, key);
    node->key = key;
    node->next = *bucket;
    *bucket = node;
    map->count++;
}

void map_remove(struct map *map, struct map_node *node)
{
    struct map_node **link = bucket_of(map, node->key);

    while (*link != NULL) {
        if (*link == node) {
            *link = node->next;
            node->next = NULL;
            map->count--;
            return;
        }
        link = &(*link)->next;
    }
}

struct map_node *map_next(const struct map_node *node)
{
    struct map_node *next = node->next;

    while (next != NULL && next->key != node->key) {
        next = next->next;
    }
    return next;
}

struct map_node *map_first(const struct map *map, uint64_t key)
{
    struct map_node *node = *bucket_of(map, key);

    while (node != NULL && node->key != key) {
        node = node->next;
    }
    return node;
}

struct map_node *map_any(const struct map *map)
{
    size_t count = map->many != NULL ? map->nmany : MAP_INLINE_BUCKETS;
    struct map_node *const *buckets = map->many != NULL ? map->many : map->few;

    for (size_t i = 0; map->count != 0 && i < count; i++) {
        if (buckets[i] != NULL) {
            return buckets[i];
        }
    }
    return NULL;
}

void map_free(struct map *map, const struct alloc *mem)
{
    if (map->many != NULL) {
        mem->free(mem->ctx, map->many);
    }
    memset(map, 0, sizeof(*map));
}

/* FNV-1a; the seed separates equal names of different scopes. */
uint64_t map_hash_string(uint64_t seed, const char *string)
{
    uint64_t h = 14695981039346656037ull ^ mix(seed);

    for (const unsigned char *c = (const unsigned char *)string; *c != '\0'; c++) {
        h ^= (uint64_t)*c;
        h *= 1099511628211ull;
    }
    return h;
}
