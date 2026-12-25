/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * libcache: the pre-defined callbacks of cache_callbacks(3). The hash is
 * 64-bit FNV-1a; purgeable values use libmalloc's purgeable zone calls.
 */

#include <cache_callbacks.h>

#include <malloc/malloc.h>
#include <stdlib.h>
#include <string.h>

uintptr_t cache_hash_byte_string(const char *data, size_t bytes)
{
    uint64_t hash = 14695981039346656037ULL;
    const unsigned char *p = (const unsigned char *)data;
    size_t i;

    for (i = 0; i < bytes; i++) {
        hash ^= p[i];
        hash *= 1099511628211ULL;
    }
    return (uintptr_t)hash;
}

uintptr_t cache_key_hash_cb_cstring(void *key, void *unused)
{
    (void)unused;
    if (key == NULL)
        return 0;
    return cache_hash_byte_string((const char *)key, strlen((const char *)key));
}

uintptr_t cache_key_hash_cb_integer(void *key, void *unused)
{
    uint64_t value = (uint64_t)(uintptr_t)key;

    (void)unused;
    value ^= value >> 33;
    value *= 0xff51afd7ed558ccdULL;
    value ^= value >> 33;
    return (uintptr_t)value;
}

bool cache_key_is_equal_cb_cstring(void *key1, void *key2, void *unused)
{
    (void)unused;
    if (key1 == NULL || key2 == NULL)
        return key1 == key2;
    return strcmp((const char *)key1, (const char *)key2) == 0;
}

bool cache_key_is_equal_cb_integer(void *key1, void *key2, void *unused)
{
    (void)unused;
    return key1 == key2;
}

void cache_release_cb_free(void *key_or_value, void *unused)
{
    (void)unused;
    free(key_or_value);
}

void cache_value_make_purgeable_cb(void *value, void *unused)
{
    (void)unused;
    if (value != NULL)
        malloc_make_purgeable(value);
}

bool cache_value_make_nonpurgeable_cb(void *value, void *unused)
{
    (void)unused;
    if (value == NULL)
        return false;
    return malloc_make_nonpurgeable(value) == 0;
}
