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

static size_t chunk_size(const struct tmpfs_store *store)
{
    return (size_t)store->space->page_size * TMPFS_CHUNK_PAGES;
}

static uint64_t least(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

static uint64_t count(uint64_t pages)
{
    return (uint64_t)__builtin_popcountll(pages);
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

/* A chunk without a page. Its maker has paid for it, and gives it a page or frees it. */
static struct tmpfs_chunk *chunk_new(struct tmpfs_store *store, uint64_t index)
{
    struct tmpfs_chunk *chunk = tmpfs_host_chunk_new();

    if (chunk != NULL) {
        chunk->index = index;
        RB_INSERT(tmpfs_chunks, &store->chunks, chunk);
    }
    return chunk;
}

static void chunk_free(struct tmpfs_store *store, struct tmpfs_chunk *chunk)
{
    RB_REMOVE(tmpfs_chunks, &store->chunks, chunk);
    tmpfs_host_chunk_free(chunk);
}

/* The bits of the pages first to last. */
static uint64_t bits(uint32_t first, uint32_t last)
{
    return (~0ull << first) & (~0ull >> (TMPFS_CHUNK_PAGES - 1 - last));
}

/* The bits of the pages of a chunk that lie in the pages first to last of the file. */
static uint64_t bits_within(uint64_t index, uint64_t first, uint64_t last)
{
    return bits(index == first / TMPFS_CHUNK_PAGES ? (uint32_t)(first % TMPFS_CHUNK_PAGES) : 0,
                index == last / TMPFS_CHUNK_PAGES ? (uint32_t)(last % TMPFS_CHUNK_PAGES)
                                                  : TMPFS_CHUNK_PAGES - 1);
}

/*
 * Moves the stored pages of a chunk to a new backing, and frees the old one with the memory of
 * the pages that are not stored any more: a backing gives its memory back only as a whole.
 */
static bool chunk_repack(struct tmpfs_store *store, struct tmpfs_chunk *chunk)
{
    const size_t size = (size_t)store->space->page_size;
    const uint32_t first = (uint32_t)__builtin_ctzll(chunk->stored);
    const uint32_t last = TMPFS_CHUNK_PAGES - 1 - (uint32_t)__builtin_clzll(chunk->stored);
    const size_t length = (size_t)(last - first + 1) * size;
    void *backing = tmpfs_host_backing_new(chunk_size(store));
    uint8_t *from = NULL;
    uint8_t *to = NULL;

    if (backing != NULL)
        from = tmpfs_host_backing_map(chunk->backing, first * size, length);
    if (from != NULL)
        to = tmpfs_host_backing_map(backing, first * size, length);
    if (to != NULL) {
        for (uint32_t i = first; i <= last; i++) {
            if (chunk->stored & (1ull << i))
                memcpy(to + (i - first) * size, from + (i - first) * size, size);
        }
        tmpfs_host_backing_unmap(to, length);
    }
    if (from != NULL)
        tmpfs_host_backing_unmap(from, length);
    if (to == NULL) {
        if (backing != NULL)
            tmpfs_host_backing_free(backing);
        return false;
    }
    tmpfs_host_backing_free(chunk->backing);
    chunk->backing = backing;
    return true;
}

/* Gives up pages of a chunk, and the chunk with its last one. */
static void chunk_drop(struct tmpfs_store *store, struct tmpfs_chunk *chunk, uint64_t pages)
{
    const uint64_t size = store->space->page_size;
    uint64_t gone = chunk->stored & pages;
    uint64_t given = count(chunk->reserved & pages);

    store->pages -= given;
    chunk->reserved &= ~pages;
    chunk->stored &= ~pages;
    if (chunk->stored == 0 && chunk->backing != NULL) {
        tmpfs_host_backing_free(chunk->backing);
        chunk->backing = NULL;
    }
    else if (gone != 0 && !chunk_repack(store, chunk)) {
        /* Their memory is still taken, and so they are still paid for. */
        chunk->spent |= gone;
        given -= count(gone);
        gone = 0;
    }
    if (chunk->stored == 0 || gone != 0) {
        /* The backing that had the spent pages is gone. */
        given += count(chunk->spent);
        chunk->spent = 0;
    }
    given *= size;
    if (chunk->reserved == 0) {
        chunk_free(store, chunk);
        given += TMPFS_CHUNK_COST;
    }
    tmpfs_space_give(store->space, given);
}

bool tmpfs_store_reserve(struct tmpfs_store *store, uint64_t offset, uint64_t length)
{
    const uint64_t size = store->space->page_size;
    const uint64_t first = offset / size;
    const uint64_t last = length == 0 ? first : (offset + length - 1) / size;
    const uint64_t from = first / TMPFS_CHUNK_PAGES;
    const uint64_t to = last / TMPFS_CHUNK_PAGES;
    uint64_t pages = last - first + 1;
    uint64_t chunks = to - from + 1;
    uint64_t charge;
    bool spent = false;
    struct tmpfs_chunk *c;

    if (length == 0)
        return true;
    /* What is missing is counted and charged at once, before anything changes. */
    for (c = chunk_from(store, from); c != NULL && c->index <= to; c = RB_NEXT(tmpfs_chunks, , c)) {
        const uint64_t wanted = bits_within(c->index, first, last);

        pages -= count((c->reserved | c->spent) & wanted);
        spent = spent || (c->spent & wanted) != 0;
        chunks--;
    }
    if (pages == 0 && chunks == 0 && !spent)
        return true;
    if (pages > (UINT64_MAX - chunks * TMPFS_CHUNK_COST) / size)
        return false;
    charge = pages * size + chunks * TMPFS_CHUNK_COST;
    if (!tmpfs_space_take(store->space, charge))
        return false;
    for (uint64_t index = from; chunks != 0 && index <= to; index++) {
        if (chunk_find(store, index) != NULL)
            continue;
        if (chunk_new(store, index) == NULL) {
            /* Those that were made for nothing have no page, and no other chunk is without. */
            for (uint64_t made = from; made < index; made++) {
                c = chunk_find(store, made);
                if (c != NULL && c->reserved == 0)
                    chunk_free(store, c);
            }
            tmpfs_space_give(store->space, charge);
            return false;
        }
        chunks--;
    }
    for (c = chunk_from(store, from); c != NULL && c->index <= to; c = RB_NEXT(tmpfs_chunks, , c)) {
        const uint64_t wanted = bits_within(c->index, first, last) & ~c->reserved;

        /* A spent page is paid for already. */
        c->spent &= ~wanted;
        c->reserved |= wanted;
        store->pages += count(wanted);
    }
    return true;
}

uint64_t tmpfs_store_reserve_some(struct tmpfs_store *store, uint64_t offset, uint64_t length)
{
    const uint64_t size = store->space->page_size;
    const uint64_t end = offset + length;
    const uint64_t chunk = size * TMPFS_CHUNK_PAGES;
    uint64_t at = offset;

    /* Chunk by chunk, and page by page in the one that does not fit. */
    while (at < end) {
        const uint64_t part = least(end - at, chunk - at % chunk);

        if (!tmpfs_store_reserve(store, at, part))
            break;
        at += part;
    }
    while (at < end) {
        const uint64_t part = least(end - at, size - at % size);

        if (!tmpfs_store_reserve(store, at, part))
            break;
        at += part;
    }
    return at - offset;
}

uint64_t tmpfs_store_end(struct tmpfs_store *store)
{
    const struct tmpfs_chunk *last = RB_MAX(tmpfs_chunks, &store->chunks);
    uint64_t pages = 0;

    if (last == NULL)
        return 0;
    /* A count of leading zeros has no answer for no bits at all. */
    if (last->reserved != 0)
        pages = TMPFS_CHUNK_PAGES - (uint64_t)__builtin_clzll(last->reserved);
    return (last->index * TMPFS_CHUNK_PAGES + pages) * store->space->page_size;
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
        if (c->stored & bits_within(c->index, first, last))
            return true;
    }
    return false;
}

void *tmpfs_store_page(struct tmpfs_store *store, uint64_t offset, size_t *where)
{
    const uint64_t page = offset / store->space->page_size;
    const struct tmpfs_chunk *chunk = chunk_find(store, page / TMPFS_CHUNK_PAGES);

    if (chunk == NULL || !(chunk->stored & (1ull << (page % TMPFS_CHUNK_PAGES))))
        return NULL;
    *where = (size_t)((page % TMPFS_CHUNK_PAGES) * store->space->page_size);
    return chunk->backing;
}

/* The part of a range that lies in the chunk of its first byte. */
struct part {
    uint64_t index; /* of the chunk */
    uint32_t first; /* the pages of it in the chunk */
    uint32_t last;
    size_t within; /* where it starts in the first of them */
    size_t length;
};

static struct part part_of(const struct tmpfs_store *store, uint64_t offset, size_t length)
{
    const uint64_t size = store->space->page_size;
    const uint64_t chunk = size * TMPFS_CHUNK_PAGES;
    const uint64_t left = chunk - offset % chunk;
    struct part p;

    p.index = offset / chunk;
    p.length = length < left ? length : (size_t)left;
    p.first = (uint32_t)(offset % chunk / size);
    p.last = (uint32_t)((offset % chunk + p.length - 1) / size);
    p.within = (size_t)(offset % size);
    return p;
}

int tmpfs_store_read(struct tmpfs_store *store, uint64_t offset, void *into, size_t length)
{
    const size_t size = (size_t)store->space->page_size;
    uint8_t *to = into;

    while (length > 0) {
        const struct part p = part_of(store, offset, length);
        const size_t window = (size_t)(p.last - p.first + 1) * size;
        struct tmpfs_chunk *chunk = chunk_find(store, p.index);
        const uint8_t *memory;
        size_t at = p.within;

        if (chunk == NULL || (chunk->stored & bits(p.first, p.last)) == 0) {
            memset(to, 0, p.length);
        }
        else {
            memory = tmpfs_host_backing_map(chunk->backing, p.first * size, window);
            if (memory == NULL)
                return ENOMEM;
            for (size_t done = 0; done < p.length;) {
                const size_t n = (size_t)least(p.length - done, size - at % size);

                if (chunk->stored & (1ull << (p.first + at / size)))
                    memcpy(to + done, memory + at, n);
                else
                    memset(to + done, 0, n);
                done += n;
                at += n;
            }
            tmpfs_host_backing_unmap((void *)(uintptr_t)memory, window);
        }
        offset += p.length;
        to += p.length;
        length -= p.length;
    }
    return 0;
}

int tmpfs_store_write(struct tmpfs_store *store, uint64_t offset, const void *from, size_t length)
{
    const size_t size = (size_t)store->space->page_size;
    const uint8_t *at = from;

    while (length > 0) {
        const struct part p = part_of(store, offset, length);
        const size_t window = (size_t)(p.last - p.first + 1) * size;
        const uint64_t pages = bits(p.first, p.last);
        struct tmpfs_chunk *chunk = chunk_find(store, p.index);
        uint8_t *memory;
        size_t to = p.within;

        if (chunk == NULL || (pages & ~chunk->reserved) != 0) {
            /* Nobody asked for these before they were written, so they are asked for now. */
            if (!tmpfs_store_reserve(store, offset - p.within, window))
                return ENOSPC;
            chunk = chunk_find(store, p.index);
        }
        if (chunk->backing == NULL) {
            chunk->backing = tmpfs_host_backing_new(chunk_size(store));
            if (chunk->backing == NULL)
                return ENOMEM;
        }
        memory = tmpfs_host_backing_map(chunk->backing, p.first * size, window);
        if (memory == NULL) {
            if (chunk->stored == 0) {
                tmpfs_host_backing_free(chunk->backing);
                chunk->backing = NULL;
            }
            return ENOMEM;
        }
        for (size_t done = 0; done < p.length;) {
            const size_t n = (size_t)least(p.length - done, size - to % size);
            const uint64_t bit = 1ull << (p.first + to / size);

            /* The memory may hold what the page was before it was given up. */
            if (!(chunk->stored & bit) && n != size) {
                memset(memory + to - to % size, 0, to % size);
                memset(memory + to + n, 0, size - to % size - n);
            }
            memcpy(memory + to, at + done, n);
            chunk->stored |= bit;
            done += n;
            to += n;
        }
        tmpfs_host_backing_unmap(memory, window);
        offset += p.length;
        at += p.length;
        length -= p.length;
    }
    return 0;
}

int tmpfs_store_zero(struct tmpfs_store *store, uint64_t offset, uint64_t length)
{
    const size_t size = (size_t)store->space->page_size;
    const uint64_t page = offset / size;
    struct tmpfs_chunk *chunk = chunk_find(store, page / TMPFS_CHUNK_PAGES);
    uint8_t *memory;

    if (length == 0 || chunk == NULL || !(chunk->stored & (1ull << (page % TMPFS_CHUNK_PAGES))))
        return 0;
    memory =
        tmpfs_host_backing_map(chunk->backing, (size_t)(page % TMPFS_CHUNK_PAGES) * size, size);
    if (memory == NULL)
        return ENOMEM;
    memset(memory + offset % size, 0, (size_t)length);
    tmpfs_host_backing_unmap(memory, size);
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
        chunk_drop(store, c, bits_within(c->index, first, UINT64_MAX));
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
        chunk_drop(store, c, bits_within(c->index, first, end - 1));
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
