/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/cache.h>

#include "mem.h"

#define RUN_BYTES (1u << 20)
#define SMALL_READ 8u /* longer reads are not kept: they are scans */

struct entry {
    uint64_t paddr;
    struct entry *chain; /* the next one in the same bucket */
    struct entry *newer; /* the list of clean blocks, by their last use */
    struct entry *older;
    uint32_t order; /* the place in the list of dirty ones */
    uint8_t dirty;
    uint8_t verified; /* its checksum was right, or the library wrote it */
    _Alignas(16) uint8_t data[];
};

struct apfs_cache {
    struct apfs_host host;
    struct apfs_host *device;
    uint32_t block_size;
    uint32_t limit;
    uint32_t buckets; /* a power of two */
    uint32_t blocks;
    uint32_t dirty;
    struct entry **bucket;
    struct entry **waiting; /* the dirty blocks, up to the limit */
    struct entry *newest;
    struct entry *oldest;
    uint8_t *run;
    uint32_t run_blocks;
    int failed;
    struct apfs_cache_stats stats;
};

/* ---- finding a block ---- */

static struct entry **bucket_of(const struct apfs_cache *c, uint64_t paddr)
{
    return &c->bucket[((paddr * 0x9e3779b97f4a7c15ull) >> 32) & (c->buckets - 1u)];
}

static struct entry *find(const struct apfs_cache *c, uint64_t paddr)
{
    struct entry *e = *bucket_of(c, paddr);

    while (e != NULL && e->paddr != paddr)
        e = e->chain;
    return e;
}

static void list_remove(struct apfs_cache *c, struct entry *e)
{
    if (e->newer != NULL)
        e->newer->older = e->older;
    else
        c->newest = e->older;
    if (e->older != NULL)
        e->older->newer = e->newer;
    else
        c->oldest = e->newer;
    e->newer = NULL;
    e->older = NULL;
}

static void list_add(struct apfs_cache *c, struct entry *e)
{
    e->newer = NULL;
    e->older = c->newest;
    if (c->newest != NULL)
        c->newest->newer = e;
    else
        c->oldest = e;
    c->newest = e;
}

static void used(struct apfs_cache *c, struct entry *e)
{
    if (e->dirty || c->newest == e)
        return;
    list_remove(c, e);
    list_add(c, e);
}

static void waiting_remove(struct apfs_cache *c, struct entry *e)
{
    struct entry *last = c->waiting[--c->dirty];

    c->waiting[e->order] = last;
    last->order = e->order;
    e->dirty = 0;
}

static size_t entry_bytes(const struct apfs_cache *c)
{
    return sizeof(struct entry) + c->block_size;
}

/* Takes a block out of the table and gives its memory back. */
static void discard(struct apfs_cache *c, struct entry *e)
{
    struct entry **p = bucket_of(c, e->paddr);

    while (*p != e)
        p = &(*p)->chain;
    *p = e->chain;
    if (e->dirty)
        waiting_remove(c, e);
    else
        list_remove(c, e);
    c->blocks--;
    c->device->free(e, entry_bytes(c));
}

/* ---- writing ---- */

/* Sorts by address, in place and without recursion: a heap. */
static void sift(struct entry **e, uint32_t at, uint32_t n)
{
    struct entry *moved = e[at];

    for (;;) {
        uint32_t child = 2u * at + 1u;

        if (child >= n)
            break;
        if (child + 1u < n && e[child + 1u]->paddr > e[child]->paddr)
            child++;
        if (e[child]->paddr <= moved->paddr)
            break;
        e[at] = e[child];
        at = child;
    }
    e[at] = moved;
}

static void sort(struct entry **e, uint32_t n)
{
    uint32_t i;

    for (i = n / 2u; i-- > 0;)
        sift(e, i, n);
    for (i = n; i-- > 1u;) {
        struct entry *last = e[i];

        e[i] = e[0];
        e[0] = last;
        sift(e, 0, i);
    }
}

/* Writes everything that waits. A block that could not be written keeps waiting. */
static int flush(struct apfs_cache *c)
{
    uint32_t from = 0;
    uint32_t i;

    if (c->failed)
        return -1;
    sort(c->waiting, c->dirty);
    for (i = 0; i < c->dirty; i++)
        c->waiting[i]->order = i;
    while (from < c->dirty) {
        struct entry **e = &c->waiting[from];
        const uint8_t *data = e[0]->data;
        uint32_t n = 1;

        while (n < c->run_blocks && from + n < c->dirty && e[n]->paddr == e[0]->paddr + n)
            n++;
        if (n > 1) {
            for (i = 0; i < n; i++)
                apfs_copy(c->run + (size_t)i * c->block_size, e[i]->data, c->block_size);
            data = c->run;
        }
        if (c->device->write_blocks(c->device->dev, e[0]->paddr, n, data) != 0) {
            c->failed = 1;
            break;
        }
        c->stats.written += n;
        c->stats.writes++;
        from += n;
    }
    for (i = 0; i < from; i++) {
        c->waiting[i]->dirty = 0;
        list_add(c, c->waiting[i]);
    }
    for (i = from; i < c->dirty; i++) {
        c->waiting[i - from] = c->waiting[i];
        c->waiting[i - from]->order = i - from;
    }
    c->dirty -= from;
    return c->failed ? -1 : 0;
}

/* ---- keeping a block ---- */

/* An empty place in the table for a block that is not in it, among the clean ones. NULL when there
   is no memory. */
static struct entry *take(struct apfs_cache *c, uint64_t paddr)
{
    struct entry **b = bucket_of(c, paddr);
    struct entry *e = NULL;

    if (c->blocks >= c->limit && c->oldest == NULL)
        (void)flush(c);
    if (c->blocks < c->limit)
        e = c->device->alloc(entry_bytes(c));
    /* The oldest one gives way. */
    if (e == NULL && c->oldest != NULL)
        discard(c, c->oldest);
    if (e == NULL)
        e = c->device->alloc(entry_bytes(c));
    if (e == NULL)
        return NULL;
    e->paddr = paddr;
    e->dirty = 0;
    e->verified = 0;
    e->order = 0;
    e->chain = *b;
    *b = e;
    list_add(c, e);
    c->blocks++;
    return e;
}

/* A block that is read into memory when it is not there. */
static int get(struct apfs_cache *c, uint64_t paddr, struct entry **out)
{
    struct entry *e = find(c, paddr);

    *out = e;
    if (e != NULL) {
        c->stats.hits++;
        used(c, e);
        return APFS_ERR_OK;
    }
    c->stats.misses++;
    e = take(c, paddr);
    if (e == NULL)
        return APFS_ERR_NOMEM;
    if (c->device->read_blocks(c->device->dev, paddr, 1, e->data) != 0) {
        discard(c, e);
        return APFS_ERR_IO;
    }
    *out = e;
    return APFS_ERR_OK;
}

/* ---- the host ---- */

static int cache_borrow(void *dev, uint64_t paddr, const uint8_t **block)
{
    struct apfs_cache *c = dev;
    struct entry *e;
    int rc = get(c, paddr, &e);

    if (rc == APFS_ERR_OK && !e->verified) {
        rc = apfs_obj_verify(e->data, c->block_size);
        e->verified = rc == APFS_ERR_OK;
    }
    *block = rc == APFS_ERR_OK ? e->data : NULL;
    return rc;
}

static int cache_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    struct apfs_cache *c = dev;
    uint8_t *to = buf;
    struct entry *e;
    uint32_t i;

    if (count > SMALL_READ) {
        /* What is in memory is newer than the device. */
        if (c->device->read_blocks(c->device->dev, paddr, count, buf) != 0)
            return -1;
        for (i = 0; i < count; i++) {
            e = find(c, paddr + i);
            if (e != NULL)
                apfs_copy(to + (size_t)i * c->block_size, e->data, c->block_size);
        }
        return 0;
    }
    for (i = 0; i < count; i++) {
        const int rc = get(c, paddr + i, &e);

        if (rc == APFS_ERR_NOMEM) {
            if (c->device->read_blocks(c->device->dev, paddr + i, 1,
                                       to + (size_t)i * c->block_size) != 0)
                return -1;
            continue;
        }
        if (rc != APFS_ERR_OK)
            return -1;
        apfs_copy(to + (size_t)i * c->block_size, e->data, c->block_size);
    }
    return 0;
}

static int cache_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    struct apfs_cache *c = dev;
    const uint8_t *from = buf;
    uint32_t i;

    if (c->failed)
        return -1;
    for (i = 0; i < count; i++) {
        struct entry *e = find(c, paddr + i);

        if (e == NULL) {
            e = take(c, paddr + i);
            if (e != NULL && c->failed) {
                discard(c, e);
                e = NULL;
            }
        }
        if (e == NULL)
            return -1;
        apfs_copy(e->data, from + (size_t)i * c->block_size, c->block_size);
        /* Only an object by itself is ever borrowed, and it was sealed before it came here. */
        e->verified = count == 1;
        if (!e->dirty) {
            list_remove(c, e);
            e->dirty = 1;
            e->order = c->dirty;
            c->waiting[c->dirty++] = e;
        }
    }
    return 0;
}

static int cache_barrier(void *dev)
{
    struct apfs_cache *c = dev;

    if (flush(c) != 0)
        return -1;
    if (c->device->barrier(c->device->dev) != 0)
        c->failed = 1;
    return c->failed ? -1 : 0;
}

static void cache_forget(void *dev, uint64_t paddr, uint64_t count)
{
    struct apfs_cache *c = dev;
    uint64_t i;

    for (i = 0; i < count && c->dirty != 0; i++) {
        struct entry *e = find(c, paddr + i);

        if (e != NULL && e->dirty)
            discard(c, e);
    }
}

int apfs_cache_create(struct apfs_host *device, uint32_t blocks, struct apfs_cache **out)
{
    struct apfs_cache *c;
    int rc;

    if (out == NULL)
        return APFS_ERR_INVAL;
    *out = NULL;
    rc = apfs_host_check(device, 1);
    if (rc != APFS_ERR_OK)
        return rc;
    if (blocks < APFS_CACHE_BLOCKS_MIN || blocks > UINT32_MAX / 2u || device->block_size < 4096u)
        return APFS_ERR_INVAL;
    c = device->alloc(sizeof(*c));
    if (c == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(c, sizeof(*c));
    c->device = device;
    c->block_size = device->block_size;
    c->limit = blocks;
    for (c->buckets = 1; c->buckets < blocks; c->buckets *= 2u)
        ;
    c->run_blocks = RUN_BYTES / c->block_size;
    if (c->run_blocks > blocks / 4u)
        c->run_blocks = blocks / 4u;
    c->bucket = device->alloc(c->buckets * sizeof(*c->bucket));
    c->waiting = device->alloc(c->limit * sizeof(struct entry *));
    c->run = device->alloc((size_t)c->run_blocks * c->block_size);
    if (c->bucket == NULL || c->waiting == NULL || c->run == NULL) {
        apfs_cache_destroy(c);
        return APFS_ERR_NOMEM;
    }
    apfs_zero(c->bucket, c->buckets * sizeof(*c->bucket));
    c->host = *device;
    c->host.dev = c;
    c->host.read_blocks = cache_read;
    if (apfs_host_check(device, 0) == APFS_ERR_OK) {
        c->host.write_blocks = cache_write;
        c->host.barrier = cache_barrier;
    }
    c->host.borrow = cache_borrow;
    c->host.forget = cache_forget;
    *out = c;
    return APFS_ERR_OK;
}

void apfs_cache_destroy(struct apfs_cache *c)
{
    const struct apfs_host *device;

    if (c == NULL)
        return;
    device = c->device;
    while (c->dirty != 0)
        discard(c, c->waiting[0]);
    while (c->oldest != NULL)
        discard(c, c->oldest);
    if (c->bucket != NULL)
        device->free(c->bucket, c->buckets * sizeof(*c->bucket));
    if (c->waiting != NULL)
        device->free(c->waiting, c->limit * sizeof(struct entry *));
    if (c->run != NULL)
        device->free(c->run, (size_t)c->run_blocks * c->block_size);
    device->free(c, sizeof(*c));
}

struct apfs_host *apfs_cache_host(struct apfs_cache *c)
{
    return &c->host;
}

void apfs_cache_stats(const struct apfs_cache *c, struct apfs_cache_stats *out)
{
    *out = c->stats;
    out->blocks = c->blocks;
    out->dirty = c->dirty;
}
