/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host tests for the hash map and the timer heap: each against a plain array
 * that does the same by scanning, with random operations and with every
 * allocation refused.
 */

#include "check.h"
#include "fake_platform.h"
#include "launchd.h"
#include "platform.h"

#include <string.h>

#define ITEMS 600

struct item {
    struct map_node node;
    struct timer timer;
    uint64_t key;
    bool present;
};

static uint32_t next_random(uint32_t *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}

static void check_key(const struct map *map, const struct item *items, uint64_t key)
{
    size_t want = 0;
    size_t got = 0;

    for (size_t i = 0; i < ITEMS; i++) {
        want += items[i].present && items[i].key == key;
    }
    for (struct map_node *n = map_first(map, key); n != NULL; n = map_next(n)) {
        const struct item *it = MAP_ENTRY(n, struct item, node);

        CHECK(it->present && it->key == key);
        if (++got > ITEMS) {
            break;
        }
    }
    CHECK_INT(got, want);
}

static void test_map(bool refuse_memory)
{
    static struct item items[ITEMS];
    struct fake_platform f;
    struct alloc mem;
    struct map map;
    uint32_t seed = 0x2545f491u;
    size_t live = 0;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    memset(items, 0, sizeof(items));
    memset(&map, 0, sizeof(map));
    if (refuse_memory) {
        f.fail_at = 1;
        f.fail_sticky = true;
    }
    for (int step = 0; step < 20000; step++) {
        struct item *it = &items[next_random(&seed) % ITEMS];

        if (it->present) {
            map_remove(&map, &it->node);
            it->present = false;
            live--;
        }
        else {
            /* Few enough keys that some are shared by several nodes. */
            it->key = next_random(&seed) % 300;
            map_insert(&map, &mem, &it->node, it->key);
            it->present = true;
            live++;
        }
        CHECK_INT(map.count, live);
        if (step % 16 == 0) {
            check_key(&map, items, next_random(&seed) % 300);
        }
    }
    CHECK(refuse_memory ? map.many == NULL : map.many != NULL);
    for (struct map_node *n; (n = map_any(&map)) != NULL; live--) {
        map_remove(&map, n);
    }
    CHECK_INT(live, 0);
    CHECK(map_any(&map) == NULL);
    map_free(&map, &mem);
    CHECK_INT(f.live, 0);
    CHECK(map_hash_string(1, "a") != map_hash_string(2, "a"));
    fake_platform_free(&f);
}

static void test_timer_heap(void)
{
    static struct item items[ITEMS];
    struct timer_heap heap = {NULL};
    uint32_t seed = 0x9e3779b9u;

    memset(items, 0, sizeof(items));
    for (int step = 0; step < 20000; step++) {
        struct item *it = &items[next_random(&seed) % ITEMS];
        uint64_t best = UINT64_MAX;

        if (next_random(&seed) % 3 == 0) {
            timer_disarm(&heap, &it->timer);
            it->present = false;
        }
        else {
            it->key = next_random(&seed) % 1000;
            timer_arm(&heap, &it->timer, it->key);
            it->present = true;
        }
        if (step % 8 != 0) {
            continue;
        }
        for (size_t i = 0; i < ITEMS; i++) {
            CHECK(items[i].timer.armed == items[i].present);
            if (items[i].present && items[i].key < best) {
                best = items[i].key;
            }
        }
        CHECK(heap.first == NULL ? best == UINT64_MAX : heap.first->deadline_ms == best);
    }
    for (uint64_t last = 0; heap.first != NULL;) {
        struct timer *t = heap.first;

        CHECK(t->deadline_ms >= last);
        last = t->deadline_ms;
        timer_disarm(&heap, t);
        MAP_ENTRY(t, struct item, timer)->present = false;
    }
    for (size_t i = 0; i < ITEMS; i++) {
        CHECK(!items[i].present);
    }
}

void run_map_tests(void)
{
    test_map(false);
    test_map(true);
    test_timer_heap();
}
