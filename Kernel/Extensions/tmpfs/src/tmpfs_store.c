/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The charge of a volume, and the contents of files that the page cache has let go of. */

#include <stdatomic.h>

#include "tmpfs_core.h"

static bool take(_Atomic uint64_t *used, uint64_t limit, uint64_t amount)
{
    uint64_t now = atomic_load_explicit(used, memory_order_relaxed);

    do {
        if (now > limit || amount > limit - now)
            return false;
    } while (!atomic_compare_exchange_weak_explicit(used, &now, now + amount, memory_order_relaxed,
                                                    memory_order_relaxed));
    return true;
}

bool tmpfs_space_take(struct tmpfs_space *space, uint64_t bytes)
{
    return take(&space->bytes, space->max_bytes, bytes);
}

bool tmpfs_space_take_node(struct tmpfs_space *space)
{
    return take(&space->nodes, space->max_nodes, 1);
}

void tmpfs_space_give(struct tmpfs_space *space, uint64_t bytes)
{
    atomic_fetch_sub_explicit(&space->bytes, bytes, memory_order_relaxed);
}

void tmpfs_space_give_node(struct tmpfs_space *space)
{
    atomic_fetch_sub_explicit(&space->nodes, 1, memory_order_relaxed);
}

static int chunk_order(const struct tmpfs_chunk *a, const struct tmpfs_chunk *b)
{
    return a->index < b->index ? -1 : a->index > b->index;
}

RB_PROTOTYPE_SC(static __attribute__((unused)), tmpfs_chunks, tmpfs_chunk, link, chunk_order);
RB_GENERATE(tmpfs_chunks, tmpfs_chunk, link, chunk_order)

void tmpfs_store_init(struct tmpfs_store *store, struct tmpfs_space *space)
{
    RB_INIT(&store->chunks);
    store->space = space;
    store->pages = 0;
}

static uint64_t chunk_size(const struct tmpfs_store *store)
{
    return store->space->page_size * TMPFS_CHUNK_PAGES;
}

static struct tmpfs_chunk *chunk_find(struct tmpfs_store *store, uint64_t index)
{
    struct tmpfs_chunk key;

    key.index = index;
    return RB_FIND(tmpfs_chunks, &store->chunks, &key);
}

/* The first chunk at or after an index. */
static struct tmpfs_chunk *chunk_from(struct tmpfs_store *store, uint64_t index)
{
    struct tmpfs_chunk *at = RB_ROOT(&store->chunks);
    struct tmpfs_chunk *found = NULL;

    while (at != NULL) {
        if (at->index < index) {
            at = RB_RIGHT(at, link);
        }
        else {
            found = at;
            at = RB_LEFT(at, link);
        }
    }
    return found;
}

static struct tmpfs_chunk *chunk_make(struct tmpfs_store *store, uint64_t index)
{
    struct tmpfs_chunk *chunk = chunk_find(store, index);

    if (chunk == NULL) {
        chunk = tmpfs_host_chunk_new();
        if (chunk != NULL) {
            chunk->index = index;
            RB_INSERT(tmpfs_chunks, &store->chunks, chunk);
        }
    }
    return chunk;
}

static void chunk_free(struct tmpfs_store *store, struct tmpfs_chunk *chunk)
{
    RB_REMOVE(tmpfs_chunks, &store->chunks, chunk);
    if (chunk->memory != NULL)
        tmpfs_host_pageable_free(chunk->memory, (size_t)chunk_size(store));
    tmpfs_host_chunk_free(chunk);
}

/* The bits of the pages first to last. */
static uint64_t bits(uint32_t first, uint32_t last)
{
    return (~0ull << first) & (~0ull >> (TMPFS_CHUNK_PAGES - 1 - last));
}

/* Gives up pages of a chunk, and the chunk with its last one. */
static void chunk_drop(struct tmpfs_store *store, struct tmpfs_chunk *chunk, uint64_t pages)
{
    const uint64_t count = (uint64_t)__builtin_popcountll(chunk->reserved & pages);

    chunk->reserved &= ~pages;
    chunk->stored &= ~pages;
    store->pages -= count;
    tmpfs_space_give(store->space, count * store->space->page_size);
    if (chunk->reserved == 0)
        chunk_free(store, chunk);
}

uint64_t tmpfs_store_reserve(struct tmpfs_store *store, uint64_t offset, uint64_t length)
{
    const uint64_t size = store->space->page_size;
    const uint64_t end = offset + length;
    uint64_t page = offset / size;

    while (page * size < end) {
        struct tmpfs_chunk *chunk = chunk_make(store, page / TMPFS_CHUNK_PAGES);
        const uint32_t first = (uint32_t)(page % TMPFS_CHUNK_PAGES);
        const uint64_t left = (end - 1) / size - page;
        const uint32_t last =
            left < TMPFS_CHUNK_PAGES - 1 - first ? first + (uint32_t)left : TMPFS_CHUNK_PAGES - 1;

        if (chunk == NULL)
            break;
        for (uint32_t i = first; i <= last; i++, page++) {
            if (chunk->reserved & (1ull << i))
                continue;
            if (!tmpfs_space_take(store->space, size)) {
                if (chunk->reserved == 0)
                    chunk_free(store, chunk);
                goto full;
            }
            chunk->reserved |= 1ull << i;
            store->pages++;
        }
    }
full:
    if (page * size >= end)
        return length;
    return page * size > offset ? page * size - offset : 0;
}

uint64_t tmpfs_store_end(struct tmpfs_store *store)
{
    const struct tmpfs_chunk *last = RB_MAX(tmpfs_chunks, &store->chunks);

    if (last == NULL)
        return 0;
    return ((last->index + 1) * TMPFS_CHUNK_PAGES - (uint64_t)__builtin_clzll(last->reserved)) *
           store->space->page_size;
}

bool tmpfs_store_holds(struct tmpfs_store *store, uint64_t offset, uint64_t length)
{
    const uint64_t size = store->space->page_size;
    const uint64_t first = offset / size;
    uint64_t last;

    if (length == 0)
        return false;
    last = (offset + length - 1) / size;
    for (struct tmpfs_chunk *c = chunk_from(store, first / TMPFS_CHUNK_PAGES);
         c != NULL && c->index <= last / TMPFS_CHUNK_PAGES; c = RB_NEXT(tmpfs_chunks, , c)) {
        const uint32_t from =
            c->index == first / TMPFS_CHUNK_PAGES ? (uint32_t)(first % TMPFS_CHUNK_PAGES) : 0;
        const uint32_t to = c->index == last / TMPFS_CHUNK_PAGES
                                ? (uint32_t)(last % TMPFS_CHUNK_PAGES)
                                : TMPFS_CHUNK_PAGES - 1;

        if (c->stored & bits(from, to))
            return true;
    }
    return false;
}

void tmpfs_store_read(struct tmpfs_store *store, uint64_t offset, void *into, size_t length)
{
    const uint64_t size = store->space->page_size;
    struct tmpfs_chunk *chunk = NULL;
    uint8_t *to = into;

    while (length > 0) {
        const uint64_t page = offset / size;
        const uint64_t index = page / TMPFS_CHUNK_PAGES;
        const size_t within = (size_t)(offset % size);
        const size_t n = length < size - within ? length : (size_t)size - within;

        if (chunk == NULL || chunk->index != index)
            chunk = chunk_find(store, index);
        if (chunk != NULL && (chunk->stored & (1ull << (page % TMPFS_CHUNK_PAGES))))
            memcpy(to, chunk->memory + offset % chunk_size(store), n);
        else
            memset(to, 0, n);
        offset += n;
        to += n;
        length -= n;
    }
}

int tmpfs_store_write(struct tmpfs_store *store, uint64_t offset, const void *from, size_t length)
{
    const uint64_t size = store->space->page_size;
    const uint8_t *at = from;

    while (length > 0) {
        const uint64_t page = offset / size;
        const uint64_t bit = 1ull << (page % TMPFS_CHUNK_PAGES);
        const size_t within = (size_t)(offset % size);
        const size_t n = length < size - within ? length : (size_t)size - within;
        struct tmpfs_chunk *chunk = chunk_make(store, page / TMPFS_CHUNK_PAGES);
        uint8_t *memory;

        if (chunk == NULL)
            return ENOMEM;
        if (chunk->memory == NULL) {
            chunk->memory = tmpfs_host_pageable_new((size_t)chunk_size(store));
            if (chunk->memory == NULL) {
                if (chunk->reserved == 0)
                    chunk_free(store, chunk);
                return ENOMEM;
            }
        }
        if (!(chunk->reserved & bit)) {
            chunk->reserved |= bit;
            store->pages++;
            atomic_fetch_add_explicit(&store->space->bytes, size, memory_order_relaxed);
        }
        memory = chunk->memory + (page % TMPFS_CHUNK_PAGES) * size;
        /* The memory may hold what the page was before it was given up. */
        if (!(chunk->stored & bit) && n != size) {
            memset(memory, 0, within);
            memset(memory + within + n, 0, (size_t)size - within - n);
        }
        memcpy(memory + within, at, n);
        chunk->stored |= bit;
        offset += n;
        at += n;
        length -= n;
    }
    return 0;
}

void tmpfs_store_truncate(struct tmpfs_store *store, uint64_t size)
{
    const uint64_t page_size = store->space->page_size;
    const uint64_t first = size / page_size + (size % page_size != 0); /* the first to go */
    struct tmpfs_chunk *next;

    for (struct tmpfs_chunk *c = chunk_from(store, first / TMPFS_CHUNK_PAGES); c != NULL;
         c = next) {
        next = RB_NEXT(tmpfs_chunks, , c);
        chunk_drop(store, c,
                   c->index == first / TMPFS_CHUNK_PAGES
                       ? bits((uint32_t)(first % TMPFS_CHUNK_PAGES), TMPFS_CHUNK_PAGES - 1)
                       : ~0ull);
    }
    if (size % page_size != 0) {
        const uint64_t page = size / page_size;
        struct tmpfs_chunk *c = chunk_find(store, page / TMPFS_CHUNK_PAGES);

        if (c != NULL && (c->stored & (1ull << (page % TMPFS_CHUNK_PAGES))))
            memset(c->memory + size % chunk_size(store), 0, (size_t)(page_size - size % page_size));
    }
}

void tmpfs_store_punch(struct tmpfs_store *store, uint64_t offset, uint64_t length)
{
    const uint64_t size = store->space->page_size;
    const uint64_t first = offset / size + (offset % size != 0);
    const uint64_t end = (offset + length) / size;
    struct tmpfs_chunk *next;

    if (first >= end)
        return;
    for (struct tmpfs_chunk *c = chunk_from(store, first / TMPFS_CHUNK_PAGES);
         c != NULL && c->index <= (end - 1) / TMPFS_CHUNK_PAGES; c = next) {
        next = RB_NEXT(tmpfs_chunks, , c);
        chunk_drop(
            store, c,
            bits(c->index == first / TMPFS_CHUNK_PAGES ? (uint32_t)(first % TMPFS_CHUNK_PAGES) : 0,
                 c->index == (end - 1) / TMPFS_CHUNK_PAGES
                     ? (uint32_t)((end - 1) % TMPFS_CHUNK_PAGES)
                     : TMPFS_CHUNK_PAGES - 1));
    }
}

uint64_t tmpfs_store_seek(struct tmpfs_store *store, uint64_t offset, uint64_t size, bool hole)
{
    const uint64_t page_size = store->space->page_size;
    uint64_t page = offset / page_size;
    struct tmpfs_chunk *c = chunk_from(store, page / TMPFS_CHUNK_PAGES);

    if (offset >= size)
        return size;
    for (;;) {
        const uint32_t from = (uint32_t)(page % TMPFS_CHUNK_PAGES);
        uint64_t wanted;

        if (c == NULL || (hole && c->index != page / TMPFS_CHUNK_PAGES)) {
            /* There is nothing more here, which is all hole and no data. */
            if (!hole)
                return size;
            break;
        }
        if (c->index != page / TMPFS_CHUNK_PAGES) {
            page = c->index * TMPFS_CHUNK_PAGES;
            continue;
        }
        wanted = (hole ? ~c->reserved : c->reserved) & (~0ull << from);
        if (wanted != 0) {
            page = c->index * TMPFS_CHUNK_PAGES + (uint64_t)__builtin_ctzll(wanted);
            break;
        }
        page = (c->index + 1) * TMPFS_CHUNK_PAGES;
        c = RB_NEXT(tmpfs_chunks, , c);
    }
    if (page * page_size > offset)
        offset = page * page_size;
    return offset < size ? offset : size;
}
