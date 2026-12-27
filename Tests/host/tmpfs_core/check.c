/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The core of tmpfs against simple models of what it has to keep. */

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tmpfs_core.h"

static unsigned checks;
static unsigned failures;
static int64_t outstanding; /* what the core has taken from its host */
static int refuse_after = -1;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            if (failures++ < 20)                                                                   \
                printf("check.c:%d: failed: %s\n", __LINE__, #condition);                          \
        }                                                                                          \
    } while (0)

/* ---- The host ---- */

static void *host_new(size_t size)
{
    void *p;

    if (refuse_after == 0)
        return NULL;
    if (refuse_after > 0)
        refuse_after--;
    p = calloc(1, size);
    if (p == NULL)
        abort();
    outstanding += (int64_t)size;
    return p;
}

static void host_free(void *p, size_t size)
{
    outstanding -= (int64_t)size;
    free(p);
}

struct tmpfs_chunk *tmpfs_host_chunk_new(void)
{
    return host_new(sizeof(struct tmpfs_chunk));
}

void tmpfs_host_chunk_free(struct tmpfs_chunk *chunk)
{
    host_free(chunk, sizeof(*chunk));
}

struct tmpfs_entry *tmpfs_host_entry_new(void)
{
    return host_new(sizeof(struct tmpfs_entry));
}

void tmpfs_host_entry_free(struct tmpfs_entry *entry)
{
    host_free(entry, sizeof(*entry));
}

void *tmpfs_host_data_new(size_t size)
{
    return host_new(size);
}

void tmpfs_host_data_free(void *data, size_t size)
{
    host_free(data, size);
}

void *tmpfs_host_pageable_new(size_t size)
{
    return host_new(size);
}

void tmpfs_host_pageable_free(void *memory, size_t size)
{
    host_free(memory, size);
}

/* ---- Contents ---- */

static uint64_t state = 0x1234567890abcdefull;

static uint64_t draw(uint64_t below)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state % below;
}

#define PAGE 512u
#define PAGES 400u /* six chunks and a quarter */
#define SPAN (PAGE * PAGES)

static void check_store(const struct tmpfs_store *s, struct tmpfs_store *store,
                        const uint8_t *model, const uint8_t *reserved)
{
    static uint8_t got[SPAN];
    uint64_t pages = 0;
    uint64_t end = 0;

    memset(got, 0xee, sizeof(got));
    tmpfs_store_read(store, 0, got, sizeof(got));
    CHECK(memcmp(got, model, sizeof(got)) == 0);
    for (unsigned i = 0; i < PAGES; i++) {
        pages += reserved[i];
        if (reserved[i])
            end = (i + 1) * PAGE;
    }
    CHECK(tmpfs_store_end(store) == end);
    CHECK(s->pages == pages);
    CHECK(atomic_load(&s->space->bytes) == pages * PAGE);
}

static void store_against_a_model(void)
{
    static uint8_t model[SPAN];
    static uint8_t data[SPAN];
    static uint8_t reserved[PAGES];
    struct tmpfs_space space = {.page_size = PAGE, .max_bytes = PAGE * 300, .max_nodes = 1};
    struct tmpfs_store store;

    tmpfs_store_init(&store, &space);
    for (unsigned round = 0; round < 40000; round++) {
        const uint64_t offset = draw(SPAN);
        const uint64_t length = 1 + draw(draw(4) == 0 ? SPAN - offset : 1 + (SPAN - offset) / 16);
        const uint64_t first = offset / PAGE;
        const uint64_t last = (offset + length - 1) / PAGE;

        switch (draw(8)) {
        case 0:
        case 1: {
            uint64_t expected = length;
            uint64_t left = 0;

            for (unsigned i = 0; i < PAGES; i++)
                left += reserved[i];
            left = left < 300 ? 300 - left : 0;
            for (uint64_t i = first; i <= last; i++) {
                if (reserved[i])
                    continue;
                if (left == 0) {
                    expected = i * PAGE > offset ? i * PAGE - offset : 0;
                    break;
                }
                left--;
                reserved[i] = 1;
            }
            CHECK(tmpfs_store_reserve(&store, offset, length) == expected);
            break;
        }
        case 2:
        case 3:
        case 4:
            for (uint64_t i = 0; i < length; i++)
                data[i] = (uint8_t)(1 + draw(255));
            CHECK(tmpfs_store_write(&store, offset, data, length) == 0);
            memcpy(model + offset, data, length);
            memset(reserved + first, 1, last - first + 1);
            break;
        case 5: {
            uint64_t past = offset / PAGE + (offset % PAGE != 0);

            if (draw(4) != 0)
                break;
            tmpfs_store_truncate(&store, offset);
            memset(model + offset, 0, SPAN - offset);
            memset(reserved + past, 0, PAGES - past);
            break;
        }
        case 6: {
            const uint64_t from = offset / PAGE + (offset % PAGE != 0);
            const uint64_t to = (offset + length) / PAGE;

            tmpfs_store_punch(&store, offset, length);
            if (from < to) {
                memset(model + from * PAGE, 0, (to - from) * PAGE);
                memset(reserved + from, 0, to - from);
            }
            break;
        }
        default: {
            const bool hole = draw(2) != 0;
            uint64_t at = offset;

            while (at < SPAN && reserved[at / PAGE] == hole)
                at = (at / PAGE + 1) * PAGE;
            CHECK(tmpfs_store_seek(&store, offset, SPAN, hole) == at);
            if (!tmpfs_store_holds(&store, offset, length)) {
                bool zero = true;

                for (uint64_t i = 0; i < length; i++)
                    zero = zero && model[offset + i] == 0;
                CHECK(zero);
            }
            break;
        }
        }
        if (round % 16 == 0)
            check_store(&store, &store, model, reserved);
    }
    tmpfs_store_truncate(&store, 0);
    CHECK(outstanding == 0);
    CHECK(atomic_load(&space.bytes) == 0);
}

static void store_at_its_edges(void)
{
    struct tmpfs_space space = {.page_size = 4096, .max_bytes = 4096 * 4, .max_nodes = 1};
    struct tmpfs_store store;
    const uint64_t far = (uint64_t)INT64_MAX - 4095; /* the last page a file can have */
    uint8_t byte = 7;

    tmpfs_store_init(&store, &space);
    CHECK(tmpfs_store_reserve(&store, far, 4095) == 4095);
    CHECK(tmpfs_store_write(&store, far + 9, &byte, 1) == 0);
    byte = 0;
    tmpfs_store_read(&store, far + 9, &byte, 1);
    CHECK(byte == 7);
    CHECK(tmpfs_store_seek(&store, 0, INT64_MAX, false) == far);
    CHECK(tmpfs_store_seek(&store, 0, INT64_MAX, true) == 0);
    CHECK(tmpfs_store_seek(&store, far, INT64_MAX, true) == INT64_MAX);
    CHECK(tmpfs_store_seek(&store, 10, 10, true) == 10);
    CHECK(tmpfs_store_reserve(&store, 0, 4096 * 9) == 4096 * 3);
    CHECK(tmpfs_store_reserve(&store, 4096 * 5 + 1, 10) == 0);
    CHECK(tmpfs_store_reserve(&store, 5, 10) == 10); /* it has that page */
    /* The page cache's pages are kept even when there is no space for them. */
    CHECK(tmpfs_store_write(&store, 4096 * 9, &byte, 1) == 0);
    CHECK(atomic_load(&space.bytes) == 4096 * 5);
    CHECK(tmpfs_store_reserve(&store, 4096 * 10, 1) == 0);
    /* A host without memory changes nothing. */
    refuse_after = 0;
    CHECK(tmpfs_store_write(&store, 4096ull << 20, &byte, 1) == ENOMEM);
    refuse_after = 1;
    CHECK(tmpfs_store_write(&store, 4096ull << 20, &byte, 1) == ENOMEM);
    refuse_after = -1;
    CHECK(store.pages == 5);
    tmpfs_store_truncate(&store, 0);
    CHECK(outstanding == 0);
}

/* ---- The charge ---- */

static struct tmpfs_space shared = {.page_size = 1, .max_bytes = 1000, .max_nodes = 5};
static _Atomic uint64_t most;

static void *charge(void *unused)
{
    (void)unused;
    for (unsigned i = 0; i < 200000; i++) {
        if (tmpfs_space_take(&shared, 7)) {
            const uint64_t now = atomic_load(&shared.bytes);
            uint64_t seen = atomic_load(&most);

            while (now > seen && !atomic_compare_exchange_weak(&most, &seen, now))
                continue;
            tmpfs_space_give(&shared, 7);
        }
        if (tmpfs_space_take_node(&shared))
            tmpfs_space_give_node(&shared);
    }
    return NULL;
}

static void charge_from_many_threads(void)
{
    pthread_t threads[4];

    for (unsigned i = 0; i < 4; i++)
        pthread_create(&threads[i], NULL, charge, NULL);
    for (unsigned i = 0; i < 4; i++)
        pthread_join(threads[i], NULL);
    CHECK(atomic_load(&shared.bytes) == 0 && atomic_load(&shared.nodes) == 0);
    CHECK(atomic_load(&most) <= 1000);
    CHECK(tmpfs_space_take(&shared, 1000) && !tmpfs_space_take(&shared, 1));
    CHECK(!tmpfs_space_take(&shared, UINT64_MAX));
}

/* ---- Directories ---- */

static struct tmpfs_entry *find(struct tmpfs_directory *d, const struct tmpfs_naming *n,
                                const char *name)
{
    uint64_t hash;

    if (tmpfs_name_hash(n, name, strlen(name), &hash) != 0)
        return NULL;
    return tmpfs_directory_find(d, n, hash, name, strlen(name));
}

static struct tmpfs_entry *add(struct tmpfs_directory *d, const struct tmpfs_naming *n,
                               struct tmpfs_space *space, const char *name)
{
    struct tmpfs_entry *entry;
    uint64_t hash;

    if (tmpfs_name_hash(n, name, strlen(name), &hash) != 0)
        return NULL;
    entry = tmpfs_entry_new(space, name, strlen(name), hash);
    if (entry != NULL)
        tmpfs_directory_insert(d, entry);
    return entry;
}

static void names(void)
{
    static const struct {
        const char *a, *b;
        bool folded, exact;
    } pairs[] = {
        {"ReadMe", "readme", true, false},
        {"caf\xc3\xa9", "cafe\xcc\x81", true, true}, /* composed, and not */
        {"CAF\xc3\x89", "cafe\xcc\x81", true, false},
        {"stra\xc3\x9f"
         "e",
         "STRASSE", true, false},
        {"a", "b", false, false},
        {"a", "a ", false, false},
        {"\xe0\xa4\x95", "\xe0\xa4\x95", true, true},
    };
    struct tmpfs_space space = {.page_size = 1, .max_bytes = 1 << 20, .max_nodes = 1};
    uint64_t hash;

    for (int exact = 0; exact < 2; exact++) {
        const struct tmpfs_naming naming = {.case_sensitive = exact != 0, .seed = 99};

        for (unsigned i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
            struct tmpfs_directory d;
            struct tmpfs_entry *entry;

            tmpfs_directory_init(&d);
            entry = add(&d, &naming, &space, pairs[i].a);
            CHECK(entry != NULL && find(&d, &naming, pairs[i].a) == entry);
            CHECK((find(&d, &naming, pairs[i].b) == entry) ==
                  (exact ? pairs[i].exact : pairs[i].folded));
            /* The name stays as it was given. */
            CHECK(entry != NULL && strcmp(entry->name, pairs[i].a) == 0);
            tmpfs_directory_remove(&d, entry);
            tmpfs_entry_free(&space, entry);
        }
        CHECK(tmpfs_name_hash(&naming, "\xff\xfe", 2, &hash) == EILSEQ);
        CHECK(tmpfs_name_hash(&naming, "\xc3", 1, &hash) == EILSEQ);
    }
    space.max_bytes = 100;
    CHECK(tmpfs_entry_new(&space, "x", 1, 0) == NULL && atomic_load(&space.bytes) == 0);
    space.max_bytes = 1 << 20;
    for (refuse_after = 0; refuse_after < 2; refuse_after++) {
        const int turn = refuse_after;

        CHECK(tmpfs_entry_new(&space, "x", 1, 0) == NULL && atomic_load(&space.bytes) == 0);
        refuse_after = turn;
    }
    refuse_after = -1;
    CHECK(outstanding == 0);
}

#define NAMES 3000u

static void directory_against_a_model(uint64_t mask)
{
    static struct tmpfs_entry *held[NAMES];
    const struct tmpfs_naming naming = {.case_sensitive = false, .seed = 5};
    struct tmpfs_space space = {.page_size = 1, .max_bytes = 1 << 24, .max_nodes = 1};
    struct tmpfs_directory d;
    uint64_t count = 0;

    memset(held, 0, sizeof(held));
    tmpfs_directory_init(&d);
    for (unsigned round = 0; round < 60000; round++) {
        const unsigned i = (unsigned)draw(NAMES);
        char name[32];
        uint64_t hash;

        snprintf(name, sizeof(name), "File %u", i);
        CHECK(tmpfs_name_hash(&naming, name, strlen(name), &hash) == 0);
        hash &= mask; /* a small mask makes names of the same hash */
        CHECK(tmpfs_directory_find(&d, &naming, hash, name, strlen(name)) == held[i]);
        if (held[i] == NULL) {
            held[i] = tmpfs_entry_new(&space, name, strlen(name), hash);
            tmpfs_directory_insert(&d, held[i]);
            count++;
        }
        else {
            tmpfs_directory_remove(&d, held[i]);
            tmpfs_entry_free(&space, held[i]);
            held[i] = NULL;
            count--;
        }
        CHECK(d.count == count);
    }
    /* A listing in parts, with every second entry removed as it is passed, misses none. */
    {
        uint64_t at = 0;
        uint64_t seen = 0;
        struct tmpfs_entry *entry;

        while ((entry = tmpfs_directory_at(&d, at)) != NULL) {
            struct tmpfs_entry *next = tmpfs_directory_next(entry);

            CHECK(entry->cookie >= at && entry->cookie >= TMPFS_FIRST_COOKIE);
            CHECK(next == tmpfs_directory_at(&d, entry->cookie + 1));
            at = entry->cookie + 1;
            if (seen++ % 2 == 0) {
                held[strtoul(entry->name + 5, NULL, 10)] = NULL;
                tmpfs_directory_remove(&d, entry);
                tmpfs_entry_free(&space, entry);
            }
        }
        CHECK(seen == count);
    }
    for (unsigned i = 0; i < NAMES; i++) {
        if (held[i] != NULL) {
            tmpfs_directory_remove(&d, held[i]);
            tmpfs_entry_free(&space, held[i]);
        }
    }
    CHECK(d.count == 0 && atomic_load(&space.bytes) == 0 && outstanding == 0);
}

int main(void)
{
    store_against_a_model();
    store_at_its_edges();
    charge_from_many_threads();
    names();
    directory_against_a_model(~0ull);
    directory_against_a_model(0xff);
    printf("tmpfs_core: %u checks, %u failed\n", checks, failures);
    return failures != 0;
}
