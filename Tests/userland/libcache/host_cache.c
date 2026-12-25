/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Host test for libcache: compiles src/cache.c and src/cache_callbacks.c
 * with the host compiler and checks Behavior 1-8 of Docs/spec/libcache.md.
 */

#include <cache.h>
#include <cache_callbacks.h>

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The host has no purgeable malloc zone; the callbacks link against these. */
int malloc_make_purgeable(void *ptr)
{
    (void)ptr;
    return 0;
}

int malloc_make_nonpurgeable(void *ptr)
{
    (void)ptr;
    return 0;
}

static int failures;
static int value_releases;
static int key_releases;

#define CHECK(cond, what)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL: %s\n", what);                                                   \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static void count_value_release(void *value, void *unused)
{
    (void)value;
    (void)unused;
    value_releases++;
}

static void count_key_release(void *key, void *unused)
{
    (void)unused;
    free(key);
    key_releases++;
}

struct thread_arg {
    cache_t *cache;
    uintptr_t base;
};

static void *thread_set(void *arg)
{
    struct thread_arg *ta = arg;
    cache_t *cache = ta->cache;

    for (uintptr_t i = 0; i < 500; i++) {
        void *key = (void *)(ta->base + i);
        void *value = (void *)(i + 1);
        void *got = NULL;
        if (cache_set_and_retain(cache, key, value, 1) != 0)
            return (void *)1;
        if (cache_get_and_retain(cache, key, &got) != 0)
            return (void *)2;
        if (got != value)
            return (void *)3;
        if (cache_release_value(cache, got) != 0)
            return (void *)4;
        if (cache_release_value(cache, value) != 0)
            return (void *)5;
    }
    return NULL;
}

int main(void)
{
    cache_t *cache = NULL;
    cache_attributes_t attrs;
    char *key;
    char *key2;
    int *v1;
    int *v2;
    void *got = NULL;
    void *thread_fail = NULL;
    struct thread_arg ta1, ta2;
    pthread_t t1, t2;

    memset(&attrs, 0, sizeof(attrs));
    attrs.version = CACHE_ATTRIBUTES_VERSION_2;
    attrs.key_hash_cb = cache_key_hash_cb_cstring;
    attrs.key_is_equal_cb = cache_key_is_equal_cb_cstring;
    attrs.key_release_cb = count_key_release;
    attrs.value_release_cb = count_value_release;

    CHECK(cache_create("bad", &attrs, &cache) == 0, "cache_create");
    CHECK(cache_destroy(cache) == 0, "cache_destroy");

    attrs.version = 99;
    CHECK(cache_create("bad", &attrs, &cache) == EINVAL, "bad version EINVAL");
    attrs.version = CACHE_ATTRIBUTES_VERSION_2;

    CHECK(cache_create("test", &attrs, &cache) == 0, "cache_create 2");

    key = strdup("a");
    v1 = malloc(sizeof(int));
    *v1 = 11;
    CHECK(cache_set_and_retain(cache, key, v1, 1) == 0, "set a");
    CHECK(cache_get_and_retain(cache, key, &got) == 0 && got == v1, "get a");
    CHECK(cache_release_value(cache, got) == 0, "release get ref");
    CHECK(cache_release_value(cache, v1) == 0, "release set ref");
    CHECK(value_releases == 0, "value still held by cache");
    CHECK(cache_remove(cache, key) == 0, "remove a");
    CHECK(value_releases == 1 && key_releases == 1, "remove finalizes");
    CHECK(cache_remove(cache, key) == ENOENT, "remove missing ENOENT");
    CHECK(cache_get_and_retain(cache, "missing", &got) == ENOENT, "get missing ENOENT");
    CHECK(cache_release_value(cache, v1) == ENOENT, "release unknown ENOENT");

    key2 = strdup("b");
    v2 = malloc(sizeof(int));
    *v2 = 22;
    CHECK(cache_set_and_retain(cache, key2, v2, 2) == 0, "set b");
    CHECK(cache_get_and_retain(cache, key2, &got) == 0 && got == v2, "get b");
    CHECK(cache_remove(cache, key2) == 0, "remove b while referenced");
    CHECK(value_releases == 1, "referenced remove waits");
    CHECK(cache_release_value(cache, got) == 0, "release get ref b");
    CHECK(cache_release_value(cache, v2) == 0, "release set ref b");
    CHECK(value_releases == 2 && key_releases == 2, "last release finalizes b");
    free(v1);
    free(v2);

    CHECK(cache_hash_byte_string("abc", 3) == cache_hash_byte_string("abc", 3),
          "hash deterministic");
    CHECK(cache_key_is_equal_cb_cstring("x", "x", NULL), "cstring equal");
    CHECK(!cache_key_is_equal_cb_cstring("x", "y", NULL), "cstring unequal");
    CHECK(cache_key_is_equal_cb_integer((void *)7, (void *)7, NULL), "integer equal");
    CHECK(cache_destroy(cache) == 0, "destroy cache");

    memset(&attrs, 0, sizeof(attrs));
    attrs.version = CACHE_ATTRIBUTES_VERSION_2;
    attrs.key_hash_cb = cache_key_hash_cb_integer;
    attrs.key_is_equal_cb = cache_key_is_equal_cb_integer;
    CHECK(cache_create("threads", &attrs, &cache) == 0, "cache_create threads");
    ta1.cache = cache;
    ta1.base = 1000;
    ta2.cache = cache;
    ta2.base = 2000;
    pthread_create(&t1, NULL, thread_set, &ta1);
    pthread_create(&t2, NULL, thread_set, &ta2);
    pthread_join(t1, &thread_fail);
    if (thread_fail != NULL) {
        fprintf(stderr, "FAIL: thread 1\n");
        failures++;
    }
    pthread_join(t2, &thread_fail);
    if (thread_fail != NULL) {
        fprintf(stderr, "FAIL: thread 2\n");
        failures++;
    }
    CHECK(cache_destroy(cache) == 0, "destroy cache threads");

    if (failures != 0) {
        fprintf(stderr, "libcache host: %d failures\n", failures);
        return 1;
    }
    printf("libcache host: ok\n");
    return 0;
}
