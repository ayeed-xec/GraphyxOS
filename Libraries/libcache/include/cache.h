/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * <cache.h> for libcache: the in-memory cache API of Apple's libcache(3),
 * cache_create(3) and cache_set_and_retain(3) manual pages
 * (Docs/spec/libcache.md, ADR-151).
 */

#ifndef _CACHE_H_
#define _CACHE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>

__BEGIN_DECLS

typedef struct cache_s cache_t;

typedef uintptr_t (*cache_key_hash_cb_t)(void *key, void *unused);
typedef bool (*cache_key_is_equal_cb_t)(void *key1, void *key2, void *unused);
typedef void (*cache_key_retain_cb_t)(void *key, void *unused);
typedef void (*cache_release_cb_t)(void *key_or_value, void *unused);
typedef void (*cache_value_retain_cb_t)(void *value, void *unused);
typedef void (*cache_value_make_purgeable_cb_t)(void *value, void *unused);
typedef bool (*cache_value_make_nonpurgeable_cb_t)(void *value, void *unused);

typedef struct cache_attributes_s {
    uint32_t version;
    cache_key_hash_cb_t key_hash_cb;
    cache_key_is_equal_cb_t key_is_equal_cb;
    cache_key_retain_cb_t key_retain_cb;
    cache_release_cb_t key_release_cb;
    cache_release_cb_t value_release_cb;
    cache_value_make_nonpurgeable_cb_t value_make_nonpurgeable_cb;
    cache_value_make_purgeable_cb_t value_make_purgeable_cb;
    void *user_data;
    cache_value_retain_cb_t value_retain_cb;
} cache_attributes_t;

#define CACHE_ATTRIBUTES_VERSION_2 2

int cache_create(const char *name, cache_attributes_t *attrs, cache_t **cache_out);
int cache_destroy(cache_t *cache);
int cache_set_and_retain(cache_t *cache, void *key, void *value, size_t cost);
int cache_get_and_retain(cache_t *cache, void *key, void **value_out);
int cache_release_value(cache_t *cache, void *value);
int cache_remove(cache_t *cache, void *key);

__END_DECLS

#endif /* _CACHE_H_ */
