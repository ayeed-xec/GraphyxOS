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

/* A backing is memory that is in no address space until a part of it is asked for. */
struct backing {
    uint8_t *memory;
    size_t size;
};

static int64_t backings;
static int64_t mapped; /* what is in the address space now */
static int64_t most_mapped;

void *tmpfs_host_backing_new(size_t size)
{
    struct backing *b = host_new(sizeof(*b));

    if (b == NULL)
        return NULL;
    b->memory = calloc(1, size);
    if (b->memory == NULL)
        abort();
    b->size = size;
    backings++;
    return b;
}

void tmpfs_host_backing_free(void *backing)
{
    struct backing *b = backing;

    backings--;
    free(b->memory);
    host_free(b, sizeof(*b));
}

void *tmpfs_host_backing_map(void *backing, size_t offset, size_t length)
{
    struct backing *b = backing;

    if (refuse_after == 0 || length == 0 || offset > b->size || length > b->size - offset)
        return NULL;
    if (refuse_after > 0)
        refuse_after--;
    mapped += (int64_t)length;
    if (mapped > most_mapped)
        most_mapped = mapped;
    return b->memory + offset;
}

void tmpfs_host_backing_unmap(void *address, size_t length)
{
    (void)address;
    mapped -= (int64_t)length;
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
#define LIMIT (PAGE * 300u)

/*
 * What has to hold of a store whatever was done to it: every chunk has a page, a backing goes with
 * a stored page, the volume is charged for all of it, and no memory is taken that is not paid for.
 */
static void check_chunk(const struct tmpfs_store *store, struct tmpfs_chunk *c, uint64_t *pages,
                        uint64_t *charge)
{
    const size_t page = (size_t)store->space->page_size;
    const struct backing *b;

    if (c == NULL)
        return;
    check_chunk(store, RB_LEFT(c, link), pages, charge);
    check_chunk(store, RB_RIGHT(c, link), pages, charge);
    b = c->backing;
    CHECK(c->reserved != 0);
    CHECK((c->stored & ~c->reserved) == 0 && (c->spent & c->reserved) == 0);
    CHECK((c->backing != NULL) == (c->stored != 0));
    CHECK(c->spent == 0 || c->stored != 0);
    *pages += (uint64_t)__builtin_popcountll(c->reserved);
    *charge += TMPFS_CHUNK_COST + (uint64_t)__builtin_popcountll(c->reserved | c->spent) * page;
    for (unsigned i = 0; b != NULL && i < TMPFS_CHUNK_PAGES; i++) {
        bool used = false;

        for (size_t j = 0; j < page && !used; j++)
            used = b->memory[i * page + j] != 0;
        CHECK(!used || ((c->stored | c->spent) & (1ull << i)) != 0);
    }
}

static void check_chunks(struct tmpfs_store *store)
{
    uint64_t charge = 0;
    uint64_t pages = 0;

    check_chunk(store, RB_ROOT(&store->chunks), &pages, &charge);
    CHECK(store->pages == pages);
    CHECK(atomic_load(&store->space->bytes) == charge);
    CHECK(atomic_load(&store->space->bytes) <= store->space->max_bytes);
    CHECK(mapped == 0);
}

static uint64_t model_charge(const uint8_t *reserved)
{
    uint64_t charge = 0;

    for (unsigned i = 0; i < PAGES; i += TMPFS_CHUNK_PAGES) {
        bool any = false;

        for (unsigned j = i; j < PAGES && j < i + TMPFS_CHUNK_PAGES; j++) {
            charge += reserved[j] ? PAGE : 0;
            any = any || reserved[j];
        }
        charge += any ? TMPFS_CHUNK_COST : 0;
    }
    return charge;
}

/* All of the pages, or none of them. */
static bool model_reserve(uint8_t *reserved, uint64_t first, uint64_t last)
{
    static uint8_t with[PAGES];

    memcpy(with, reserved, PAGES);
    memset(with + first, 1, last - first + 1);
    if (model_charge(with) > LIMIT)
        return false;
    memcpy(reserved, with, PAGES);
    return true;
}

static void check_store(struct tmpfs_store *store, const uint8_t *model, const uint8_t *reserved)
{
    static uint8_t got[SPAN];
    uint64_t end = 0;

    memset(got, 0xee, sizeof(got));
    CHECK(tmpfs_store_read(store, 0, got, sizeof(got)) == 0);
    CHECK(memcmp(got, model, sizeof(got)) == 0);
    for (unsigned i = 0; i < PAGES; i++) {
        if (reserved[i])
            end = (i + 1) * PAGE;
    }
    CHECK(tmpfs_store_end(store) == end);
    CHECK(atomic_load(&store->space->bytes) == model_charge(reserved));
    check_chunks(store);
}

static void store_against_a_model(void)
{
    static uint8_t model[SPAN];
    static uint8_t data[SPAN];
    static uint8_t reserved[PAGES];
    struct tmpfs_space space = {.page_size = PAGE, .max_bytes = LIMIT, .max_nodes = 1};
    struct tmpfs_store store;
    unsigned refused = 0;

    tmpfs_store_init(&store, &space);
    for (unsigned round = 0; round < 40000; round++) {
        const uint64_t offset = draw(SPAN);
        const uint64_t length = 1 + draw(draw(4) == 0 ? SPAN - offset : 1 + (SPAN - offset) / 16);
        const uint64_t first = offset / PAGE;
        const uint64_t last = (offset + length - 1) / PAGE;

        switch (draw(8)) {
        case 0: {
            const bool fits = model_reserve(reserved, first, last);

            refused += !fits;
            CHECK(tmpfs_store_reserve(&store, offset, length) == fits);
            break;
        }
        case 1: {
            uint64_t at = first;

            /* Chunk by chunk, then page by page. */
            while (at <= last) {
                const uint64_t to =
                    at / TMPFS_CHUNK_PAGES * TMPFS_CHUNK_PAGES + TMPFS_CHUNK_PAGES - 1;

                if (!model_reserve(reserved, at, to < last ? to : last))
                    break;
                at = to + 1;
            }
            while (at <= last && model_reserve(reserved, at, at))
                at++;
            CHECK(tmpfs_store_reserve_some(&store, offset, length) == (at > last ? length
                                                                       : at * PAGE > offset
                                                                           ? at * PAGE - offset
                                                                           : 0));
            break;
        }
        case 2:
        case 3:
        case 4: {
            uint64_t at = first;
            int expected = 0;

            for (uint64_t i = 0; i < length; i++)
                data[i] = (uint8_t)(1 + draw(255));
            /* A chunk at a time, and nothing of the one that does not fit. */
            while (at <= last && expected == 0) {
                const uint64_t to =
                    at / TMPFS_CHUNK_PAGES * TMPFS_CHUNK_PAGES + TMPFS_CHUNK_PAGES - 1;
                const uint64_t end = to < last ? (to + 1) * PAGE : offset + length;
                const uint64_t from = at == first ? offset : at * PAGE;

                if (!model_reserve(reserved, at, to < last ? to : last)) {
                    expected = ENOSPC;
                    break;
                }
                memcpy(model + from, data + (from - offset), end - from);
                at = to + 1;
            }
            refused += expected != 0;
            CHECK(tmpfs_store_write(&store, offset, data, length) == expected);
            break;
        }
        case 5: {
            uint64_t past = offset / PAGE + (offset % PAGE != 0);

            if (draw(4) != 0)
                break;
            CHECK(tmpfs_store_zero(&store, offset, past * PAGE - offset) == 0);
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
            /* A page is where the store says it is, or it is zeros. */
            for (uint64_t page = offset / PAGE; page * PAGE < offset + length; page++) {
                size_t where = 0;
                const struct backing *b = tmpfs_store_page(&store, page * PAGE, &where);

                bool same = true;

                if (b != NULL)
                    same = where == page % TMPFS_CHUNK_PAGES * PAGE &&
                           memcmp(b->memory + where, model + page * PAGE, PAGE) == 0;
                for (uint64_t i = 0; b == NULL && i < PAGE; i++)
                    same = same && model[page * PAGE + i] == 0;
                CHECK(same);
            }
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
            check_store(&store, model, reserved);
    }
    /* The volume was full often enough to mean something, and a part of a chunk was all that
     * was ever in the address space. */
    CHECK(refused > 100);
    CHECK(most_mapped > 0 && most_mapped <= (int64_t)(2 * PAGE * TMPFS_CHUNK_PAGES));
    tmpfs_store_truncate(&store, 0);
    CHECK(outstanding == 0 && backings == 0);
    CHECK(atomic_load(&space.bytes) == 0);
}

#define COST TMPFS_CHUNK_COST

static void store_at_its_edges(void)
{
    struct tmpfs_space space = {.page_size = 4096, .max_bytes = 4096 * 4 + COST, .max_nodes = 1};
    struct tmpfs_store store;
    const uint64_t far = (uint64_t)INT64_MAX - 4095; /* the last page a file can have */
    uint8_t byte = 7;

    tmpfs_store_init(&store, &space);
    CHECK(tmpfs_store_reserve(&store, far, 4095));
    CHECK(tmpfs_store_write(&store, far + 9, &byte, 1) == 0);
    byte = 0;
    CHECK(tmpfs_store_read(&store, far + 9, &byte, 1) == 0 && byte == 7);
    CHECK(tmpfs_store_seek(&store, 0, INT64_MAX, false) == far);
    CHECK(tmpfs_store_seek(&store, 0, INT64_MAX, true) == 0);
    CHECK(tmpfs_store_seek(&store, far, INT64_MAX, true) == INT64_MAX);
    CHECK(tmpfs_store_seek(&store, 10, 10, true) == 10);
    CHECK(tmpfs_store_end(&store) == (uint64_t)INT64_MAX + 1);
    tmpfs_store_truncate(&store, 0);
    CHECK(tmpfs_store_end(&store) == 0 && atomic_load(&space.bytes) == 0);

    /* A range that does not fit takes nothing, wherever it lies and whatever it has already. */
    CHECK(tmpfs_store_reserve(&store, 4096 * 2, 4096));
    CHECK(!tmpfs_store_reserve(&store, 0, 4096 * 9));
    CHECK(store.pages == 1 && atomic_load(&space.bytes) == 4096 + COST);
    CHECK(tmpfs_store_seek(&store, 0, 4096 * 9, false) == 4096 * 2);
    CHECK(tmpfs_store_reserve_some(&store, 0, 4096 * 9) == 4096 * 4);
    CHECK(tmpfs_store_reserve(&store, 5, 10)); /* it has that page */
    CHECK(!tmpfs_store_reserve(&store, 4096 * 5 + 1, 10));
    /* Nor does a chunk that has no room for itself. */
    CHECK(!tmpfs_store_reserve(&store, 4096ull << 20, 1) && store.pages == 4);
    check_chunks(&store);

    /* A page that nobody reserved is not stored on a full volume. */
    CHECK(tmpfs_store_write(&store, 4096 * 9, &byte, 1) == ENOSPC);
    CHECK(atomic_load(&space.bytes) == space.max_bytes && store.pages == 4);
    /* A write over several pages stores those it has room for. */
    tmpfs_store_punch(&store, 0, 4096);
    {
        static const uint8_t two[4096 * 2] = {3};

        CHECK(tmpfs_store_write(&store, 0, two, sizeof(two)) == 0 && store.pages == 4);
        tmpfs_store_punch(&store, 4096 * 3, 4096);
        CHECK(tmpfs_store_write(&store, 4096 * 3, two, sizeof(two)) == ENOSPC && store.pages == 3);
    }
    check_chunks(&store);

    /* A host without memory changes nothing but the charge of what was asked for. */
    tmpfs_store_truncate(&store, 0);
    for (int turn = 0; turn < 3; turn++) {
        refuse_after = turn;
        CHECK(tmpfs_store_write(&store, 4096ull << 20, &byte, 1) == (turn == 0 ? ENOSPC : ENOMEM));
        refuse_after = -1;
        check_chunks(&store);
        CHECK(backings == 0 && !tmpfs_store_holds(&store, 4096ull << 20, 1));
        tmpfs_store_truncate(&store, 0);
        CHECK(outstanding == 0 && atomic_load(&space.bytes) == 0);
    }
    /* No chunk is left without a page when a range of several can not all be made. */
    space.max_bytes = 1 << 30;
    for (int turn = 0; turn < 3; turn++) {
        refuse_after = turn;
        CHECK(!tmpfs_store_reserve(&store, 0, 4096 * 64 * 3 + 1));
        refuse_after = -1;
        CHECK(RB_EMPTY(&store.chunks) && atomic_load(&space.bytes) == 0 && outstanding == 0);
        CHECK(tmpfs_store_end(&store) == 0);
    }
}

/* A file of many chunks with a page each takes what it is charged, and no more. */
static void store_of_sparse_chunks(void)
{
    enum { chunks = 64 };
    struct tmpfs_space space = {.page_size = 4096, .max_bytes = 4096 * chunks, .max_nodes = 1};
    struct tmpfs_store store;
    uint8_t byte = 1;
    uint64_t stored = 0;

    tmpfs_store_init(&store, &space);
    most_mapped = 0;
    for (uint64_t i = 0; i < chunks; i++) {
        const uint64_t at = i * TMPFS_CHUNK_PAGES * 4096;

        if (tmpfs_store_reserve(&store, at, 1) && tmpfs_store_write(&store, at, &byte, 1) == 0)
            stored++;
    }
    /* The chunks are paid for too, so not all of them fit. */
    CHECK(stored == 4096 * chunks / (4096 + COST) && backings == (int64_t)stored);
    CHECK(atomic_load(&space.bytes) == stored * (4096 + COST));
    CHECK(mapped == 0 && most_mapped == 4096);
    check_chunks(&store);
    tmpfs_store_truncate(&store, 0);
    CHECK(outstanding == 0 && backings == 0 && atomic_load(&space.bytes) == 0);
}

/* A page that is given up gives its memory up, or stays charged until it can. */
static void store_gives_memory_back(void)
{
    static uint8_t data[4096 * 8];
    static uint8_t got[4096 * 8];
    struct tmpfs_space space = {.page_size = 4096, .max_bytes = 4096 * 8 + COST, .max_nodes = 1};
    struct tmpfs_store store;

    tmpfs_store_init(&store, &space);
    for (size_t i = 0; i < sizeof(data); i++)
        data[i] = (uint8_t)(1 + i % 251);
    CHECK(tmpfs_store_write(&store, 0, data, sizeof(data)) == 0);
    tmpfs_store_punch(&store, 4096 * 2, 4096 * 3);
    check_chunks(&store); /* the memory of the three is gone */
    CHECK(atomic_load(&space.bytes) == 4096 * 5 + COST);
    tmpfs_store_truncate(&store, 4096 * 7);
    check_chunks(&store);
    memset(data + 4096 * 2, 0, 4096 * 3);
    CHECK(tmpfs_store_read(&store, 0, got, 4096 * 7) == 0 && memcmp(got, data, 4096 * 7) == 0);

    /* With a host that has no memory to move the rest to, the page is not the file's any more,
     * and is still paid for. The host fails at each of its three steps in turn. */
    for (int turn = 0; turn < 3; turn++) {
        static const uint64_t pages[] = {0, 1, 5};
        static const uint64_t next[] = {1, 5, 6};
        const uint64_t before = atomic_load(&space.bytes);
        const uint64_t had = store.pages;

        refuse_after = turn;
        tmpfs_store_punch(&store, 4096 * pages[turn], 4096);
        refuse_after = -1;
        CHECK(store.pages == had - 1 && atomic_load(&space.bytes) == before);
        CHECK(tmpfs_store_seek(&store, 0, 4096 * 7, false) == 4096 * next[turn]);
        check_chunks(&store);
        memset(data + 4096 * pages[turn], 0, 4096);
        CHECK(tmpfs_store_read(&store, 0, got, 4096 * 7) == 0 && memcmp(got, data, 4096 * 7) == 0);
        if (turn != 0)
            continue;
        /* The file may have it again for nothing, and it is empty then. */
        CHECK(tmpfs_store_reserve(&store, 0, 1) && atomic_load(&space.bytes) == before);
        got[0] = 9;
        CHECK(tmpfs_store_write(&store, 1, got, 1) == 0);
        CHECK(tmpfs_store_read(&store, 0, got, 4096) == 0 && got[0] == 0 && got[1] == 9 &&
              got[2] == 0);
        /* And when the host has memory again, what goes is paid back. */
        tmpfs_store_punch(&store, 0, 4096);
        CHECK(atomic_load(&space.bytes) == before - 4096);
    }
    /* The last page takes the spent ones with it. */
    tmpfs_store_punch(&store, 4096 * 6, 4096);
    CHECK(atomic_load(&space.bytes) == 0 && store.pages == 0 && outstanding == 0 && backings == 0);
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
    store_of_sparse_chunks();
    store_gives_memory_back();
    charge_from_many_threads();
    names();
    directory_against_a_model(~0ull);
    directory_against_a_model(0xff);
    printf("tmpfs_core: %u checks, %u failed\n", checks, failures);
    return failures != 0;
}
