/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * libcache: an in-memory key/value cache with client reference counts.
 * An entry removed while a client still holds a reference is finalized when
 * the last cache_release_value() arrives (cache_set_and_retain(3)).
 * The cache is thread-safe; callbacks must not call back into this API.
 */

#include <cache.h>

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define CACHE_BUCKETS 64

struct cache_entry {
    void *key;
    void *value;
    size_t cost;
    unsigned int refs;
    bool removed;
    bool counted;
    struct cache_entry *next;
};

struct cache_s {
    pthread_mutex_t lock;
    char *name;
    cache_attributes_t attrs;
    struct cache_entry *buckets[CACHE_BUCKETS];
    struct cache_entry *held;
    size_t total_cost;
    bool destroying;
};

static uintptr_t cache_hash(cache_t *cache, void *key)
{
    if (cache->attrs.key_hash_cb != NULL)
        return cache->attrs.key_hash_cb(key, cache->attrs.user_data);
    return (uintptr_t)key;
}

static bool cache_key_equal(cache_t *cache, void *a, void *b)
{
    if (cache->attrs.key_is_equal_cb != NULL)
        return cache->attrs.key_is_equal_cb(a, b, cache->attrs.user_data);
    return a == b;
}

static void cache_entry_finalize(cache_t *cache, struct cache_entry *entry)
{
    if (cache->attrs.value_release_cb != NULL)
        cache->attrs.value_release_cb(entry->value, cache->attrs.user_data);
    if (cache->attrs.key_release_cb != NULL)
        cache->attrs.key_release_cb(entry->key, cache->attrs.user_data);
    free(entry);
}

static void cache_unlink(cache_t *cache, struct cache_entry *entry)
{
    struct cache_entry **pp = &cache->buckets[cache_hash(cache, entry->key) % CACHE_BUCKETS];

    while (*pp != NULL) {
        if (*pp == entry) {
            *pp = entry->next;
            return;
        }
        pp = &(*pp)->next;
    }
}

static struct cache_entry *cache_find_live(cache_t *cache, void *key)
{
    struct cache_entry *entry = cache->buckets[cache_hash(cache, key) % CACHE_BUCKETS];

    while (entry != NULL) {
        if (!entry->removed && cache_key_equal(cache, entry->key, key))
            return entry;
        entry = entry->next;
    }
    return NULL;
}

static void cache_remove_entry(cache_t *cache, struct cache_entry *entry)
{
    if (entry->removed)
        return;
    entry->removed = true;
    if (entry->counted) {
        entry->counted = false;
        cache->total_cost -= entry->cost;
    }
    cache_unlink(cache, entry);
    if (entry->refs == 0) {
        cache_entry_finalize(cache, entry);
    }
    else {
        entry->next = cache->held;
        cache->held = entry;
    }
}

int cache_create(const char *name, cache_attributes_t *attrs, cache_t **cache_out)
{
    cache_t *cache;

    if (name == NULL || attrs == NULL || cache_out == NULL)
        return EINVAL;
    if (attrs->version != CACHE_ATTRIBUTES_VERSION_2)
        return EINVAL;
    if (attrs->key_hash_cb == NULL || attrs->key_is_equal_cb == NULL)
        return EINVAL;
    cache = calloc(1, sizeof(*cache));
    if (cache == NULL)
        return ENOMEM;
    cache->name = strdup(name);
    if (cache->name == NULL) {
        free(cache);
        return ENOMEM;
    }
    if (pthread_mutex_init(&cache->lock, NULL) != 0) {
        free(cache->name);
        free(cache);
        return ENOMEM;
    }
    cache->attrs = *attrs;
    *cache_out = cache;
    return 0;
}

int cache_set_and_retain(cache_t *cache, void *key, void *value, size_t cost)
{
    struct cache_entry *entry, *old;

    if (cache == NULL || key == NULL || value == NULL)
        return EINVAL;
    pthread_mutex_lock(&cache->lock);
    if (cache->destroying) {
        pthread_mutex_unlock(&cache->lock);
        return EINVAL;
    }
    old = cache_find_live(cache, key);
    if (old != NULL)
        cache_remove_entry(cache, old);
    entry = calloc(1, sizeof(*entry));
    if (entry == NULL) {
        pthread_mutex_unlock(&cache->lock);
        return ENOMEM;
    }
    if (cache->attrs.key_retain_cb != NULL)
        cache->attrs.key_retain_cb(key, cache->attrs.user_data);
    if (cache->attrs.value_retain_cb != NULL)
        cache->attrs.value_retain_cb(value, cache->attrs.user_data);
    entry->key = key;
    entry->value = value;
    entry->cost = cost;
    entry->refs = 1;
    entry->counted = true;
    entry->next = cache->buckets[cache_hash(cache, key) % CACHE_BUCKETS];
    cache->buckets[cache_hash(cache, key) % CACHE_BUCKETS] = entry;
    cache->total_cost += cost;
    pthread_mutex_unlock(&cache->lock);
    return 0;
}

int cache_get_and_retain(cache_t *cache, void *key, void **value_out)
{
    struct cache_entry *entry;

    if (cache == NULL || key == NULL || value_out == NULL)
        return EINVAL;
    pthread_mutex_lock(&cache->lock);
    entry = cache_find_live(cache, key);
    if (entry == NULL) {
        pthread_mutex_unlock(&cache->lock);
        return ENOENT;
    }
    if (cache->attrs.value_make_nonpurgeable_cb != NULL &&
        !cache->attrs.value_make_nonpurgeable_cb(entry->value, cache->attrs.user_data)) {
        pthread_mutex_unlock(&cache->lock);
        return EAGAIN;
    }
    entry->refs++;
    *value_out = entry->value;
    pthread_mutex_unlock(&cache->lock);
    return 0;
}

int cache_release_value(cache_t *cache, void *value)
{
    struct cache_entry *entry = NULL;
    struct cache_entry **pp = NULL;
    struct cache_entry *prev_held = NULL;
    bool from_held = false;
    bool free_cache = false;

    if (cache == NULL || value == NULL)
        return EINVAL;
    pthread_mutex_lock(&cache->lock);
    for (size_t i = 0; i < CACHE_BUCKETS && entry == NULL; i++) {
        pp = &cache->buckets[i];
        while (*pp != NULL) {
            if ((*pp)->value == value && (*pp)->refs > 0) {
                entry = *pp;
                break;
            }
            pp = &(*pp)->next;
        }
    }
    if (entry == NULL) {
        for (entry = cache->held; entry != NULL; entry = entry->next) {
            if (entry->value == value && entry->refs > 0) {
                from_held = true;
                break;
            }
            prev_held = entry;
        }
    }
    if (entry == NULL) {
        pthread_mutex_unlock(&cache->lock);
        return ENOENT;
    }
    entry->refs--;
    if (cache->attrs.value_make_purgeable_cb != NULL && entry->refs == 0)
        cache->attrs.value_make_purgeable_cb(entry->value, cache->attrs.user_data);
    if (entry->removed && entry->refs == 0) {
        if (from_held) {
            if (prev_held != NULL)
                prev_held->next = entry->next;
            else
                cache->held = entry->next;
        }
        else {
            *pp = entry->next;
        }
        cache_entry_finalize(cache, entry);
    }
    if (cache->destroying && cache->held == NULL) {
        free_cache = true;
        for (size_t i = 0; i < CACHE_BUCKETS; i++) {
            if (cache->buckets[i] != NULL)
                free_cache = false;
        }
    }
    if (free_cache) {
        pthread_mutex_destroy(&cache->lock);
        free(cache->name);
        free(cache);
    }
    else {
        pthread_mutex_unlock(&cache->lock);
    }
    return 0;
}

int cache_remove(cache_t *cache, void *key)
{
    struct cache_entry *entry;

    if (cache == NULL || key == NULL)
        return EINVAL;
    pthread_mutex_lock(&cache->lock);
    entry = cache_find_live(cache, key);
    if (entry == NULL) {
        pthread_mutex_unlock(&cache->lock);
        return ENOENT;
    }
    cache_remove_entry(cache, entry);
    pthread_mutex_unlock(&cache->lock);
    return 0;
}

int cache_destroy(cache_t *cache)
{
    struct cache_entry *entry, *next;

    if (cache == NULL)
        return EINVAL;
    pthread_mutex_lock(&cache->lock);
    cache->destroying = true;
    for (size_t i = 0; i < CACHE_BUCKETS; i++) {
        entry = cache->buckets[i];
        cache->buckets[i] = NULL;
        while (entry != NULL) {
            next = entry->next;
            entry->removed = true;
            if (entry->counted) {
                entry->counted = false;
                cache->total_cost -= entry->cost;
            }
            if (entry->refs == 0) {
                cache_entry_finalize(cache, entry);
            }
            else {
                entry->next = cache->held;
                cache->held = entry;
            }
            entry = next;
        }
    }
    if (cache->held != NULL) {
        pthread_mutex_unlock(&cache->lock);
        return 0;
    }
    pthread_mutex_unlock(&cache->lock);
    pthread_mutex_destroy(&cache->lock);
    free(cache->name);
    free(cache);
    return 0;
}
