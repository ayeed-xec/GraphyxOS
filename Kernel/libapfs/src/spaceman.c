/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/spaceman.h>

#include "mem.h"

#define SM_NONE 0xffffu
#define SM_STRUCT_SIZE 2520u /* sm_struct_size: the arrays start here */
#define SM_CIB_HEADER 40u
#define SM_CHUNK_ENTRY 32u
#define SM_CAB_ENTRY 8u
#define SM_MAX_SM_BYTES 65536u
#define SM_POOL_MULTIPLIER 3u
#define SM_NO_CHUNK 0xffffffffu
#define SM_QUEUE_RECORD 24u /* xid and address; a count */
#define SM_QUEUE_TOC 4u
/* What of a block the node limits of the queues do not count on: every limit that was measured
   (probes B.7 and Q.4) needs more than 100 and at most 120 bytes. */
#define SM_LIMIT_OVERHEAD 112u

struct sm_run {
    uint64_t paddr;
    uint64_t count;
};

/* The runs of one xid, in address order, in leaves of bounded size: a transaction that frees a
   hundred thousand scattered blocks moves at most one leaf and the directory for each. */
#define SM_LEAF_RUNS 127u
struct sm_leaf {
    uint32_t n;
    struct sm_run r[SM_LEAF_RUNS];
};

struct sm_group {
    uint64_t xid;
    struct sm_leaf **leaf;
    uint32_t nleaf;
    uint32_t cap;
    uint64_t runs;
    uint64_t blocks;
};

/* Groups first..n-1 are queued. Those before first were released by the open transaction and
   stay until it ends, for abort. */
struct sm_queue {
    struct sm_group *g;
    uint32_t first;
    uint32_t n;
    uint32_t cap;
    uint64_t blocks;
    uint64_t runs;
};

/* What the open transaction did to a chunk, enough to take it back. */
struct sm_touch {
    struct sm_touch *next;
    uint32_t chunk;
    uint32_t free;
    uint64_t xid;
    int dirty;
    int cib_dirty;
    uint8_t fresh[]; /* a bitmap of the blocks it allocated */
};

struct sm_chunk {
    uint64_t xid;
    uint64_t bm_paddr; /* 0 while no bitmap was ever written */
    uint8_t *bitmap;   /* NULL when it is not in memory */
    struct sm_touch *touch;
    uint32_t free;
    /* With summed set: the free blocks at the start and at the end, and no free run is longer
       than best. They let a search pass a chunk without its bitmap. */
    uint32_t head;
    uint32_t tail;
    uint32_t best;
    uint32_t prev; /* the list of unchanged bitmaps, newest first */
    uint32_t next;
    uint8_t summed;
    uint8_t dirty; /* differs from the block at bm_paddr */
    uint8_t listed;
};

struct sm_saved {
    uint64_t free_blocks;
    uint64_t cursor;
    uint64_t pool_free;
    uint64_t pool_cursor;
    uint64_t main_blocks;
    uint64_t main_runs;
    uint64_t pool_blocks;
    uint64_t pool_runs;
};

struct apfs_spaceman {
    struct apfs_host *host;
    struct apfs_sm_geom g;
    uint64_t ring_start;
    uint64_t pool_start;
    uint64_t content_start;
    uint64_t reserve;
    struct sm_chunk *chunks;
    uint64_t *cib_free;
    uint8_t *cib_dirty;
    uint32_t clean_first;
    uint32_t clean_last;
    uint32_t clean_count;
    uint64_t free_blocks;
    struct sm_queue mainq;
    struct sm_queue poolq;
    /* One bit for each pool block: allocated, and referred to by the space manager itself. Half
       of the buffer; the other half keeps the state before the transaction. */
    uint8_t *pool_bits;
    uint32_t pool_bytes;
    uint8_t *pool_live;
    int pool_saved;
    uint64_t pool_free;
    uint64_t pool_cursor;
    uint16_t *ring_next; /* ring_slots entries */
    uint64_t *ring_xid;  /* one per block of a pool bitmap */
    uint16_t *cur_slots; /* ring blocks of the newest bitmap */
    uint16_t *new_slots;
    uint32_t ring_slots;
    uint32_t ring_head;
    uint32_t ring_tail;
    struct sm_touch *touched;
    struct sm_saved saved;
    uint64_t txn_xid;
    uint64_t last_xid;
    uint64_t cursor;
    int in_txn;
    int broken; /* finish failed partway */
    uint64_t *cib_paddr;
    uint64_t *cab_paddr;
    /* The spaceman_phys object, with every field that is not ours as it was read. */
    uint8_t *obj;
};

/* ---- bits ---- */

static int bit_get(const uint8_t *b, uint64_t n)
{
    return (b[n >> 3] >> (n & 7u)) & 1;
}

/* The bits of byte i that belong to the range from..to-1, which it touches. */
static uint8_t range_mask(uint64_t i, uint64_t from, uint64_t to)
{
    unsigned mask = 0xffu;

    if (i == from >> 3)
        mask &= 0xffu << (from & 7u);
    if (i == (to - 1u) >> 3)
        mask &= 0xffu >> (7u - ((to - 1u) & 7u));
    return (uint8_t)mask;
}

static void bits_set(uint8_t *b, uint64_t from, uint64_t count)
{
    uint64_t i;

    for (i = from >> 3; count != 0 && i <= (from + count - 1u) >> 3; i++)
        b[i] |= range_mask(i, from, from + count);
}

static void bits_clear(uint8_t *b, uint64_t from, uint64_t count)
{
    uint64_t i;

    for (i = from >> 3; count != 0 && i <= (from + count - 1u) >> 3; i++)
        b[i] = (uint8_t)(b[i] & ~range_mask(i, from, from + count));
}

/* Whether every bit of the range equals value. */
static int bits_are(const uint8_t *b, uint64_t from, uint64_t count, int value)
{
    uint64_t i;

    for (i = from >> 3; count != 0 && i <= (from + count - 1u) >> 3; i++) {
        const uint8_t mask = range_mask(i, from, from + count);

        if ((b[i] & mask) != (value ? mask : 0u))
            return 0;
    }
    return 1;
}

/* The first bit that equals value in from..end-1, or end. The buffer holds whole 64-bit words. */
static uint64_t bits_find(const uint8_t *b, uint64_t from, uint64_t end, int value)
{
    uint64_t at = from & ~63ull;
    uint64_t word;

    if (from >= end)
        return end;
    word = apfs_le64(b + (at >> 3)) ^ (value ? 0u : UINT64_MAX);
    word &= UINT64_MAX << (from & 63u);
    while (word == 0) {
        at += 64u;
        if (at >= end)
            return end;
        word = apfs_le64(b + (at >> 3)) ^ (value ? 0u : UINT64_MAX);
    }
    at += (unsigned)__builtin_ctzll(word);
    return at < end ? at : end;
}

static uint64_t bits_count(const uint8_t *b, uint64_t end)
{
    uint64_t at;
    uint64_t n = 0;

    for (at = 0; at < end; at += 64u) {
        uint64_t word = apfs_le64(b + (at >> 3));

        if (end - at < 64u)
            word &= UINT64_MAX >> (64u - (end - at));
        word -= (word >> 1) & 0x5555555555555555ull;
        word = (word & 0x3333333333333333ull) + ((word >> 2) & 0x3333333333333333ull);
        word = (word + (word >> 4)) & 0x0f0f0f0f0f0f0f0full;
        n += (word * 0x0101010101010101ull) >> 56;
    }
    return n;
}

/* ---- geometry ---- */

static uint32_t queue_nodes(uint64_t blocks, uint64_t per_leaf)
{
    uint64_t leaves = (blocks + per_leaf - 1u) / per_leaf;
    if (leaves == 2u)
        return 3u;
    if (leaves > APFS_SM_QUEUE_NODES_MAX)
        return APFS_SM_QUEUE_NODES_MAX;
    return (uint32_t)(leaves == 0u ? 1u : leaves);
}

/* The records that a node of a queue's tree holds in room bytes: a table entry and a place each. */
static uint32_t queue_node_records(uint32_t block_size, uint32_t room)
{
    const uint32_t most = (block_size - 56u) / (SM_QUEUE_TOC + SM_QUEUE_RECORD);
    const uint32_t entries = (most * SM_QUEUE_TOC & ~7u) / SM_QUEUE_TOC;
    const uint32_t fit = (room - entries * SM_QUEUE_TOC) / SM_QUEUE_RECORD;

    return entries < fit ? entries : fit;
}

uint32_t apfs_sm_queue_tree_nodes(uint32_t block_size, uint64_t records)
{
    const uint32_t root = queue_node_records(block_size, block_size - 56u - 40u);
    const uint32_t node = queue_node_records(block_size, block_size - 56u);
    uint64_t nodes = 1;

    while (records > root) {
        records = (records + node - 1u) / node;
        if (records == 1u)
            records = 2; /* a root above a single node is never built */
        nodes += records;
    }
    return nodes > 0xffffffffu ? 0xffffffffu : (uint32_t)nodes;
}

int apfs_sm_geometry(uint32_t block_size, uint64_t blocks, struct apfs_sm_geom *geom)
{
    uint32_t bpc;
    uint32_t cpc;
    uint32_t cpcab;
    uint32_t bits_per_block;
    uint64_t chunks;
    uint32_t cibs;
    uint32_t cabs;
    uint64_t pool;
    uint64_t s;
    uint64_t records;
    uint64_t per_leaf;
    uint64_t bytes;
    uint64_t sm_bytes;

    if (geom == NULL || block_size < 4096u || block_size > 65536u ||
        (block_size & (block_size - 1u)) != 0 || blocks == 0)
        return APFS_ERR_INVAL;
    bpc = 8u * block_size;
    cpc = (block_size - SM_CIB_HEADER) / SM_CHUNK_ENTRY;
    cpcab = (block_size - SM_CIB_HEADER) / SM_CAB_ENTRY;
    chunks = (blocks + bpc - 1u) / bpc;
    if (chunks > 0xffffffffull || cpc == 0u || cpcab == 0u)
        return APFS_ERR_INVAL;
    cibs = (uint32_t)((chunks + cpc - 1u) / cpc);
    cabs = cibs <= cpcab ? 0u : (uint32_t)(((uint64_t)cibs + cpcab - 1u) / cpcab);
    pool = (uint64_t)SM_POOL_MULTIPLIER * (chunks + cibs + cabs);
    bits_per_block = 8u * block_size;
    s = (pool + bits_per_block - 1u) / bits_per_block;
    if (s > SM_NONE / APFS_SM_POOL_BITMAP_SLOTS)
        return APFS_ERR_OVERFLOW;
    /* Records for each block of the container: fewer in a large one, by its blocks and not its
       bytes (probes Q.4). */
    records = blocks >= 1ull << 20 ? 8u : blocks >= 1ull << 18 ? 16u : 32u;
    /* With CABs the address array holds only the CAB addresses; the CIB
     * addresses live inside the CABs (probes.md B.7: 8 TiB is one block). */
    bytes = (uint64_t)SM_STRUCT_SIZE + 8ull * s + ((2ull * s + 7u) & ~7ull) + 32ull * s +
            8ull * (uint64_t)(cabs != 0u ? cabs : cibs);
    sm_bytes = ((bytes + block_size - 1u) / block_size) * block_size;
    if (sm_bytes > SM_MAX_SM_BYTES)
        return APFS_ERR_UNSUPPORTED;
    geom->block_size = block_size;
    geom->blocks = blocks;
    geom->blocks_per_chunk = bpc;
    geom->chunks_per_cib = cpc;
    geom->cibs_per_cab = cpcab;
    geom->chunks = chunks;
    geom->cibs = cibs;
    geom->cabs = cabs;
    geom->pool_blocks = pool;
    geom->pool_bitmap_blocks = (uint32_t)s;
    geom->pool_bitmap_slots = (uint32_t)s * APFS_SM_POOL_BITMAP_SLOTS;
    per_leaf = (block_size - SM_LIMIT_OVERHEAD) / (SM_QUEUE_TOC + SM_QUEUE_RECORD);
    geom->pool_node_limit = queue_nodes(pool, per_leaf * 8u);
    geom->main_node_limit = queue_nodes(blocks, per_leaf * records);
    geom->sm_bytes = (uint32_t)sm_bytes;
    return APFS_ERR_OK;
}

/* ---- chunk bitmaps in memory ---- */

static uint32_t chunk_blocks(const struct apfs_spaceman *sm, uint64_t ci)
{
    const uint64_t left = sm->g.blocks - ci * sm->g.blocks_per_chunk;

    return left < sm->g.blocks_per_chunk ? (uint32_t)left : sm->g.blocks_per_chunk;
}

static void clean_remove(struct apfs_spaceman *sm, uint32_t ci)
{
    struct sm_chunk *c = &sm->chunks[ci];

    if (!c->listed)
        return;
    if (c->prev != SM_NO_CHUNK)
        sm->chunks[c->prev].next = c->next;
    else
        sm->clean_first = c->next;
    if (c->next != SM_NO_CHUNK)
        sm->chunks[c->next].prev = c->prev;
    else
        sm->clean_last = c->prev;
    c->listed = 0;
    sm->clean_count--;
}

/* Puts an unchanged bitmap at the front of the list, and lets the last ones go. */
static void clean_add(struct apfs_spaceman *sm, uint32_t ci)
{
    struct sm_chunk *c = &sm->chunks[ci];

    clean_remove(sm, ci);
    c->prev = SM_NO_CHUNK;
    c->next = sm->clean_first;
    if (sm->clean_first != SM_NO_CHUNK)
        sm->chunks[sm->clean_first].prev = ci;
    else
        sm->clean_last = ci;
    sm->clean_first = ci;
    c->listed = 1;
    sm->clean_count++;
    while (sm->clean_count > APFS_SM_CLEAN_BITMAPS) {
        const uint32_t last = sm->clean_last;

        clean_remove(sm, last);
        sm->host->free(sm->chunks[last].bitmap, sm->g.block_size);
        sm->chunks[last].bitmap = NULL;
    }
}

/* A chunk bitmap has no checksum. Its count of free blocks and the blocks that are always in use
   are what there is to check it by. */
static int bitmap_check(const struct apfs_spaceman *sm, uint32_t ci, const uint8_t *bits)
{
    const uint64_t first = (uint64_t)ci * sm->g.blocks_per_chunk;
    const uint32_t blocks = chunk_blocks(sm, ci);

    if (blocks - bits_count(bits, blocks) != sm->chunks[ci].free)
        return APFS_ERR_CORRUPT;
    if (first < sm->content_start) {
        const uint64_t fixed = sm->content_start - first;

        if (!bits_are(bits, 0, fixed < blocks ? fixed : blocks, 1))
            return APFS_ERR_CORRUPT;
    }
    return APFS_ERR_OK;
}

/* Brings the bitmap of a chunk into memory. */
static int chunk_load(struct apfs_spaceman *sm, uint32_t ci)
{
    struct sm_chunk *c = &sm->chunks[ci];
    uint8_t *bits;
    int rc = APFS_ERR_OK;

    if (c->bitmap != NULL) {
        if (c->listed)
            clean_add(sm, ci);
        return APFS_ERR_OK;
    }
    bits = sm->host->alloc(sm->g.block_size);
    if (bits == NULL)
        return APFS_ERR_NOMEM;
    if (c->bm_paddr == 0)
        apfs_zero(bits, sm->g.block_size);
    else if (sm->host->read_blocks(sm->host->dev, c->bm_paddr, 1, bits) != 0)
        rc = APFS_ERR_IO;
    if (rc == APFS_ERR_OK)
        rc = bitmap_check(sm, ci, bits);
    if (rc != APFS_ERR_OK) {
        sm->host->free(bits, sm->g.block_size);
        return rc;
    }
    c->bitmap = bits;
    clean_add(sm, ci);
    return APFS_ERR_OK;
}

/* Prepares a chunk for a change by the open transaction. */
static int chunk_touch(struct apfs_spaceman *sm, uint32_t ci)
{
    struct sm_chunk *c = &sm->chunks[ci];
    const size_t bytes = sizeof(struct sm_touch) + sm->g.block_size;
    struct sm_touch *t;
    int rc;

    if (c->touch != NULL)
        return APFS_ERR_OK;
    rc = chunk_load(sm, ci);
    if (rc != APFS_ERR_OK)
        return rc;
    t = sm->host->alloc(bytes);
    if (t == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(t, bytes);
    t->chunk = ci;
    t->free = c->free;
    t->xid = c->xid;
    t->dirty = c->dirty;
    t->cib_dirty = sm->cib_dirty[ci / sm->g.chunks_per_cib];
    t->next = sm->touched;
    sm->touched = t;
    c->touch = t;
    clean_remove(sm, ci);
    return APFS_ERR_OK;
}

static void chunk_free_add(struct apfs_spaceman *sm, uint32_t ci, uint32_t count)
{
    sm->chunks[ci].free += count;
    sm->cib_free[ci / sm->g.chunks_per_cib] += count;
    sm->free_blocks += count;
}

static void chunk_free_sub(struct apfs_spaceman *sm, uint32_t ci, uint32_t count)
{
    sm->chunks[ci].free -= count;
    sm->cib_free[ci / sm->g.chunks_per_cib] -= count;
    sm->free_blocks -= count;
}

static void chunk_changed(struct apfs_spaceman *sm, uint32_t ci)
{
    sm->chunks[ci].xid = sm->txn_xid;
    sm->chunks[ci].dirty = 1;
    sm->cib_dirty[ci / sm->g.chunks_per_cib] = 1;
}

/* The part of a run that lies in its first chunk. */
static uint32_t run_part(const struct apfs_spaceman *sm, uint64_t paddr, uint64_t count,
                         uint32_t *ci, uint32_t *off)
{
    uint64_t left;

    *ci = (uint32_t)(paddr / sm->g.blocks_per_chunk);
    *off = (uint32_t)(paddr % sm->g.blocks_per_chunk);
    left = sm->g.blocks_per_chunk - *off;
    return (uint32_t)(count < left ? count : left);
}

/* Whether the bits of a run all have this value. An unreadable bitmap is an error. */
static int run_is(struct apfs_spaceman *sm, uint64_t paddr, uint64_t count, int allocated)
{
    while (count != 0) {
        uint32_t ci;
        uint32_t off;
        const uint32_t n = run_part(sm, paddr, count, &ci, &off);
        const uint32_t blocks = chunk_blocks(sm, ci);

        if (sm->chunks[ci].free == (allocated ? blocks : 0u))
            return 0;
        if (sm->chunks[ci].free != (allocated ? 0u : blocks)) {
            const int rc = chunk_load(sm, ci);

            if (rc != APFS_ERR_OK)
                return rc;
            if (!bits_are(sm->chunks[ci].bitmap, off, n, allocated))
                return 0;
        }
        paddr += n;
        count -= n;
    }
    return 1;
}

/* Prepares every chunk of a run, so that changing the run cannot fail afterwards. */
static int run_touch(struct apfs_spaceman *sm, uint64_t paddr, uint64_t count)
{
    while (count != 0) {
        uint32_t ci;
        uint32_t off;
        const uint32_t n = run_part(sm, paddr, count, &ci, &off);
        const int rc = chunk_touch(sm, ci);

        if (rc != APFS_ERR_OK)
            return rc;
        paddr += n;
        count -= n;
    }
    return APFS_ERR_OK;
}

static void run_allocate(struct apfs_spaceman *sm, uint64_t paddr, uint64_t count)
{
    while (count != 0) {
        uint32_t ci;
        uint32_t off;
        const uint32_t n = run_part(sm, paddr, count, &ci, &off);
        struct sm_chunk *c = &sm->chunks[ci];
        const uint32_t end = chunk_blocks(sm, ci) - (off + n);

        bits_set(c->bitmap, off, n);
        bits_set(c->touch->fresh, off, n);
        chunk_free_sub(sm, ci, n);
        chunk_changed(sm, ci);
        /* The run was free, so what the two ends keep is exact; best stays a bound. */
        if (off < c->head)
            c->head = off;
        if (end < c->tail)
            c->tail = end;
        paddr += n;
        count -= n;
    }
}

/* Every block of the run has to be allocated; run_touch came first. */
static void run_release(struct apfs_spaceman *sm, uint64_t paddr, uint64_t count)
{
    while (count != 0) {
        uint32_t ci;
        uint32_t off;
        const uint32_t n = run_part(sm, paddr, count, &ci, &off);

        bits_clear(sm->chunks[ci].bitmap, off, n);
        chunk_free_add(sm, ci, n);
        chunk_changed(sm, ci);
        sm->chunks[ci].summed = 0;
        paddr += n;
        count -= n;
    }
}

/* ---- free queues in memory ---- */

static int grow_groups(struct apfs_spaceman *sm, struct sm_queue *q)
{
    const uint32_t cap = q->cap == 0u ? 8u : q->cap * 2u;
    struct sm_group *g;

    if (q->n < q->cap)
        return APFS_ERR_OK;
    g = sm->host->alloc((size_t)cap * sizeof(*g));
    if (g == NULL)
        return APFS_ERR_NOMEM;
    apfs_copy(g, q->g, (size_t)q->n * sizeof(*g));
    if (q->g != NULL)
        sm->host->free(q->g, (size_t)q->cap * sizeof(*g));
    q->g = g;
    q->cap = cap;
    return APFS_ERR_OK;
}

static void group_free(struct apfs_spaceman *sm, struct sm_group *grp)
{
    uint32_t i;

    for (i = 0; i < grp->nleaf; i++)
        sm->host->free(grp->leaf[i], sizeof(**grp->leaf));
    if (grp->leaf != NULL)
        sm->host->free(grp->leaf, (size_t)grp->cap * sizeof(*grp->leaf));
    apfs_zero(grp, sizeof(*grp));
}

/* The leaf that holds the last run at or below paddr, or the first leaf, and the number of its
   runs that start at or below paddr. */
static void group_find(const struct sm_group *grp, uint64_t paddr, uint32_t *leaf, uint32_t *at)
{
    uint32_t lo = 0;
    uint32_t hi = grp->nleaf;

    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;

        if (grp->leaf[mid]->r[0].paddr <= paddr)
            lo = mid + 1u;
        else
            hi = mid;
    }
    *leaf = lo == 0 ? 0 : lo - 1u;
    *at = 0;
    if (lo == 0)
        return;
    lo = 0;
    hi = grp->leaf[*leaf]->n;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;

        if (grp->leaf[*leaf]->r[mid].paddr <= paddr)
            lo = mid + 1u;
        else
            hi = mid;
    }
    *at = lo;
}

static struct sm_run *group_next(const struct sm_group *grp, uint32_t leaf, uint32_t at)
{
    if (leaf >= grp->nleaf)
        return NULL;
    if (at < grp->leaf[leaf]->n)
        return &grp->leaf[leaf]->r[at];
    return leaf + 1u < grp->nleaf ? &grp->leaf[leaf + 1u]->r[0] : NULL;
}

static int group_overlaps(const struct sm_group *grp, uint64_t paddr, uint64_t count)
{
    const struct sm_run *next;
    uint32_t leaf;
    uint32_t at;

    group_find(grp, paddr, &leaf, &at);
    if (at > 0) {
        const struct sm_run *before = &grp->leaf[leaf]->r[at - 1u];

        if (before->count > paddr - before->paddr)
            return 1;
    }
    next = group_next(grp, leaf, at);
    return next != NULL && next->paddr - paddr < count;
}

static int queue_overlaps(const struct sm_queue *q, uint64_t paddr, uint64_t count)
{
    uint32_t i;

    for (i = q->first; i < q->n; i++) {
        if (group_overlaps(&q->g[i], paddr, count))
            return 1;
    }
    return 0;
}

static void group_remove(struct apfs_spaceman *sm, struct sm_group *grp, uint32_t leaf, uint32_t at)
{
    struct sm_leaf *l = grp->leaf[leaf];
    uint32_t i;

    for (i = at; i + 1u < l->n; i++)
        l->r[i] = l->r[i + 1u];
    l->n--;
    grp->runs--;
    if (l->n != 0)
        return;
    sm->host->free(l, sizeof(*l));
    for (i = leaf; i + 1u < grp->nleaf; i++)
        grp->leaf[i] = grp->leaf[i + 1u];
    grp->nleaf--;
}

/* Puts a new leaf at this place of the directory. */
static struct sm_leaf *group_leaf(struct apfs_spaceman *sm, struct sm_group *grp, uint32_t at)
{
    struct sm_leaf *l;
    uint32_t i;

    if (grp->nleaf == grp->cap) {
        const uint32_t cap = grp->cap == 0u ? 4u : grp->cap * 2u;
        struct sm_leaf **dir = sm->host->alloc((size_t)cap * sizeof(*dir));

        if (dir == NULL)
            return NULL;
        for (i = 0; i < grp->nleaf; i++)
            dir[i] = grp->leaf[i];
        if (grp->leaf != NULL)
            sm->host->free(grp->leaf, (size_t)grp->cap * sizeof(*dir));
        grp->leaf = dir;
        grp->cap = cap;
    }
    l = sm->host->alloc(sizeof(*l));
    if (l == NULL)
        return NULL;
    l->n = 0;
    for (i = grp->nleaf; i > at; i--)
        grp->leaf[i] = grp->leaf[i - 1u];
    grp->leaf[at] = l;
    grp->nleaf++;
    return l;
}

/* Adds a run that overlaps none, and joins it with its neighbours. */
static int group_add(struct apfs_spaceman *sm, struct sm_group *grp, uint64_t paddr, uint64_t count)
{
    struct sm_run *before;
    struct sm_run *after;
    struct sm_leaf *l;
    uint32_t leaf;
    uint32_t at;
    uint32_t i;

    group_find(grp, paddr, &leaf, &at);
    before = at > 0 ? &grp->leaf[leaf]->r[at - 1u] : NULL;
    after = group_next(grp, leaf, at);
    if (before != NULL && before->paddr + before->count != paddr)
        before = NULL;
    if (after != NULL && paddr + count != after->paddr)
        after = NULL;
    if (before != NULL) {
        before->count += count;
        if (after != NULL) {
            before->count += after->count;
            if (at < grp->leaf[leaf]->n)
                group_remove(sm, grp, leaf, at);
            else
                group_remove(sm, grp, leaf + 1u, 0);
        }
    }
    else if (after != NULL) {
        after->paddr = paddr;
        after->count += count;
    }
    else {
        l = leaf < grp->nleaf ? grp->leaf[leaf] : NULL;
        if (l == NULL || l->n == SM_LEAF_RUNS) {
            struct sm_leaf *added = group_leaf(sm, grp, l == NULL ? 0 : leaf + 1u);

            if (added == NULL)
                return APFS_ERR_NOMEM;
            if (l == NULL || (at == l->n && leaf + 2u == grp->nleaf)) {
                l = added; /* in address order the leaves stay full */
                at = 0;
            }
            else {
                const uint32_t half = SM_LEAF_RUNS / 2u;

                for (i = half; i < l->n; i++)
                    added->r[i - half] = l->r[i];
                added->n = l->n - half;
                l->n = half;
                if (at > half) {
                    l = added;
                    at -= half;
                }
            }
        }
        for (i = l->n; i > at; i--)
            l->r[i] = l->r[i - 1u];
        l->r[at].paddr = paddr;
        l->r[at].count = count;
        l->n++;
        grp->runs++;
    }
    grp->blocks += count;
    return APFS_ERR_OK;
}

static int queue_add(struct apfs_spaceman *sm, struct sm_queue *q, uint64_t xid, uint64_t paddr,
                     uint64_t count)
{
    struct sm_group *grp;
    uint64_t runs = 0;
    int rc;

    if (q->n > q->first && q->g[q->n - 1u].xid == xid) {
        grp = &q->g[q->n - 1u];
        runs = grp->runs;
        rc = group_add(sm, grp, paddr, count);
    }
    else {
        rc = grow_groups(sm, q);
        if (rc != APFS_ERR_OK)
            return rc;
        grp = &q->g[q->n];
        apfs_zero(grp, sizeof(*grp));
        grp->xid = xid;
        rc = group_add(sm, grp, paddr, count);
        if (rc == APFS_ERR_OK)
            q->n++;
        else
            group_free(sm, grp);
    }
    if (rc != APFS_ERR_OK)
        return rc;
    q->blocks += count;
    q->runs = q->runs - runs + grp->runs;
    return APFS_ERR_OK;
}

/* Forgets the groups that were released. */
static void queue_compact(struct apfs_spaceman *sm, struct sm_queue *q)
{
    uint32_t i;

    if (q->first == 0)
        return;
    for (i = 0; i < q->first; i++)
        group_free(sm, &q->g[i]);
    for (i = q->first; i < q->n; i++)
        q->g[i - q->first] = q->g[i];
    q->n -= q->first;
    q->first = 0;
}

static void queue_destroy(struct apfs_spaceman *sm, struct sm_queue *q)
{
    uint32_t i;

    for (i = 0; i < q->n; i++)
        group_free(sm, &q->g[i]);
    if (q->g != NULL)
        sm->host->free(q->g, (size_t)q->cap * sizeof(*q->g));
    apfs_zero(q, sizeof(*q));
}

static void queue_dropped(struct sm_queue *q)
{
    q->blocks -= q->g[q->first].blocks;
    q->runs -= q->g[q->first].runs;
    q->first++;
}

/* Gives the oldest group back whole, or changes nothing. */
static int release_main_oldest(struct apfs_spaceman *sm)
{
    const struct sm_group *grp = &sm->mainq.g[sm->mainq.first];
    uint32_t i;
    uint32_t j;

    for (i = 0; i < grp->nleaf; i++) {
        for (j = 0; j < grp->leaf[i]->n; j++) {
            const struct sm_run *r = &grp->leaf[i]->r[j];
            int rc = run_touch(sm, r->paddr, r->count);

            if (rc == APFS_ERR_OK)
                rc = run_is(sm, r->paddr, r->count, 1) == 1 ? APFS_ERR_OK : APFS_ERR_CORRUPT;
            if (rc != APFS_ERR_OK)
                return rc;
        }
    }
    for (i = 0; i < grp->nleaf; i++) {
        for (j = 0; j < grp->leaf[i]->n; j++)
            run_release(sm, grp->leaf[i]->r[j].paddr, grp->leaf[i]->r[j].count);
    }
    queue_dropped(&sm->mainq);
    return APFS_ERR_OK;
}

/* ---- the internal pool ---- */

/* Keeps the pool's bits as they were before the transaction. */
static void pool_save(struct apfs_spaceman *sm)
{
    if (sm->pool_saved)
        return;
    apfs_copy(sm->pool_bits + sm->pool_bytes, sm->pool_bits, sm->pool_bytes);
    apfs_copy(sm->pool_live + sm->pool_bytes, sm->pool_live, sm->pool_bytes);
    sm->pool_saved = 1;
}

static void release_pool_oldest(struct apfs_spaceman *sm)
{
    const struct sm_group *grp = &sm->poolq.g[sm->poolq.first];
    uint32_t i;
    uint32_t j;

    pool_save(sm);
    for (i = 0; i < grp->nleaf; i++) {
        for (j = 0; j < grp->leaf[i]->n; j++)
            bits_clear(sm->pool_bits, grp->leaf[i]->r[j].paddr - sm->pool_start,
                       grp->leaf[i]->r[j].count);
    }
    sm->pool_free += grp->blocks;
    queue_dropped(&sm->poolq);
}

/* The first free run of count pool blocks from the position on, then from the start. */
static int pool_find(const struct apfs_spaceman *sm, uint64_t count, uint64_t *at)
{
    const uint64_t total = sm->g.pool_blocks;
    int turn;

    for (turn = 0; turn < 2; turn++) {
        uint64_t from = turn == 0 ? sm->pool_cursor : 0;

        while (from < total) {
            const uint64_t start = bits_find(sm->pool_bits, from, total, 0);
            const uint64_t end = bits_find(sm->pool_bits, start, total, 1);

            if (end - start >= count) {
                *at = start;
                return 1;
            }
            from = end;
        }
    }
    return 0;
}

int apfs_spaceman_pool_alloc(struct apfs_spaceman *sm, uint32_t count, uint64_t *paddr)
{
    uint64_t at = 0;

    if (sm == NULL || paddr == NULL || !sm->in_txn || count == 0)
        return APFS_ERR_INVAL;
    while (count > sm->pool_free || !pool_find(sm, count, &at)) {
        if (sm->poolq.first == sm->poolq.n ||
            sm->txn_xid - sm->poolq.g[sm->poolq.first].xid < APFS_SM_POOL_HOLD)
            return APFS_ERR_NOSPACE;
        release_pool_oldest(sm);
    }
    pool_save(sm);
    bits_set(sm->pool_bits, at, count);
    bits_set(sm->pool_live, at, count);
    sm->pool_free -= count;
    sm->pool_cursor = (at + count) % sm->g.pool_blocks;
    *paddr = sm->pool_start + at;
    return APFS_ERR_OK;
}

int apfs_spaceman_pool_free(struct apfs_spaceman *sm, uint64_t paddr, uint32_t count)
{
    int rc;

    if (sm == NULL || !sm->in_txn || count == 0)
        return APFS_ERR_INVAL;
    if (paddr < sm->pool_start || paddr - sm->pool_start > sm->g.pool_blocks ||
        count > sm->g.pool_blocks - (paddr - sm->pool_start))
        return APFS_ERR_BOUNDS;
    if (!bits_are(sm->pool_live, paddr - sm->pool_start, count, 1))
        return APFS_ERR_CORRUPT;
    rc = queue_add(sm, &sm->poolq, sm->txn_xid, paddr, count);
    if (rc != APFS_ERR_OK)
        return rc;
    pool_save(sm);
    bits_clear(sm->pool_live, paddr - sm->pool_start, count);
    return APFS_ERR_OK;
}

/* ---- on-disk layout ---- */

/* Offsets of the four trailing arrays of a spaceman_phys object. */
struct sm_offsets {
    uint32_t xid;
    uint32_t slot;
    uint32_t next;
    uint32_t addr;
    uint32_t addrs; /* one for each CAB when there are any, else for each CIB */
};

static void sm_layout(const struct apfs_sm_geom *g, struct sm_offsets *o)
{
    const uint32_t s = g->pool_bitmap_blocks;

    /* apfs_sm_geometry made sm_bytes hold all four. */
    o->xid = SM_STRUCT_SIZE;
    o->slot = o->xid + 8u * s;
    o->next = o->slot + ((2u * s + 7u) & ~7u);
    o->addr = o->next + 2u * g->pool_bitmap_slots;
    o->addrs = g->cabs != 0u ? g->cabs : g->cibs;
}

/* The fields that never change after the container was made. */
static void obj_init(struct apfs_spaceman *sm)
{
    const struct apfs_sm_geom *g = &sm->g;
    struct sm_offsets o;
    uint8_t *p = sm->obj;

    sm_layout(g, &o);
    apfs_zero(p, g->sm_bytes);
    apfs_put_le64(p + 8, APFS_OID_SPACEMAN);
    apfs_put_le32(p + 24, APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN);
    apfs_put_le32(p + 32, g->block_size);
    apfs_put_le32(p + 36, g->blocks_per_chunk);
    apfs_put_le32(p + 40, g->chunks_per_cib);
    apfs_put_le32(p + 44, g->cibs_per_cab);
    apfs_put_le64(p + 48, g->blocks);
    apfs_put_le64(p + 56, g->chunks);
    apfs_put_le32(p + 64, g->cibs);
    apfs_put_le32(p + 68, g->cabs);
    apfs_put_le32(p + 80, o.addr);
    apfs_put_le32(p + 144, 1); /* SM_FLAG_VERSIONED */
    apfs_put_le32(p + 148, APFS_SM_POOL_BITMAP_SLOTS);
    apfs_put_le64(p + 152, g->pool_blocks);
    apfs_put_le32(p + 160, g->pool_bitmap_blocks);
    apfs_put_le32(p + 164, g->pool_bitmap_slots);
    apfs_put_le64(p + 168, sm->ring_start);
    apfs_put_le64(p + 176, sm->pool_start);
    apfs_put_le16(p + 224, (uint16_t)g->pool_node_limit);
    apfs_put_le16(p + 264, (uint16_t)g->main_node_limit);
    apfs_put_le32(p + 324, o.xid);
    apfs_put_le32(p + 328, o.slot);
    apfs_put_le32(p + 332, o.next);
    apfs_put_le32(p + 336, 1);
    apfs_put_le32(p + 340, SM_STRUCT_SIZE);
}

/* The fields of this checkpoint. */
static void obj_fill(struct apfs_spaceman *sm, uint64_t xid)
{
    const struct apfs_sm_geom *g = &sm->g;
    struct sm_offsets o;
    uint8_t *p = sm->obj;
    uint32_t k;

    sm_layout(g, &o);
    apfs_put_le64(p + 16, xid);
    apfs_put_le64(p + 72, sm->free_blocks);
    /* sm_dev[1]: no second device. Its empty list starts where that of the first ends. */
    apfs_put_le32(p + 96 + 32, o.addr + 8u * o.addrs);
    apfs_put_le64(p + 200, sm->poolq.blocks);
    apfs_put_le64(p + 216, sm->poolq.n != 0 ? sm->poolq.g[0].xid : 0);
    apfs_put_le64(p + 240, sm->mainq.blocks);
    apfs_put_le64(p + 256, sm->mainq.n != 0 ? sm->mainq.g[0].xid : 0);
    apfs_put_le16(p + 320, (uint16_t)sm->ring_head);
    apfs_put_le16(p + 322, (uint16_t)sm->ring_tail);
    for (k = 0; k < g->pool_bitmap_blocks; k++) {
        apfs_put_le64(p + o.xid + 8u * k, sm->ring_xid[k]);
        apfs_put_le16(p + o.slot + 2u * k, sm->cur_slots[k]);
    }
    for (k = 0; k < sm->ring_slots; k++)
        apfs_put_le16(p + o.next + 2u * k, sm->ring_next[k]);
    for (k = 0; k < o.addrs; k++)
        apfs_put_le64(p + o.addr + 8u * k, g->cabs != 0u ? sm->cab_paddr[k] : sm->cib_paddr[k]);
    apfs_put_le64(p, apfs_fletcher64(p, g->sm_bytes));
}

/* ---- life ---- */

static void *sm_alloc(struct apfs_spaceman *sm, size_t bytes)
{
    void *p = sm->host->alloc(bytes);

    if (p != NULL)
        apfs_zero(p, bytes);
    return p;
}

static void sm_free(struct apfs_spaceman *sm, void *p, size_t bytes)
{
    if (p != NULL)
        sm->host->free(p, bytes);
}

/* The pool's bitmaps end in a whole 64-bit word. */
static uint32_t pool_bytes(const struct apfs_sm_geom *g)
{
    return (uint32_t)((g->pool_blocks + 63u) / 64u * 8u);
}

int apfs_spaceman_create(struct apfs_host *host, uint32_t block_size, uint64_t blocks,
                         const struct apfs_spaceman_options *options, struct apfs_spaceman **out)
{
    struct apfs_spaceman *sm;
    struct apfs_sm_geom g;
    uint64_t i;
    int rc;

    if (out == NULL)
        return APFS_ERR_INVAL;
    *out = NULL;
    if (host == NULL || options == NULL || host->alloc == NULL || host->free == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_sm_geometry(block_size, blocks, &g);
    if (rc != APFS_ERR_OK)
        return rc;
    if (options->fixed_end >= blocks || g.pool_bitmap_slots + g.pool_blocks >= blocks ||
        options->fixed_end >= blocks - (g.pool_bitmap_slots + g.pool_blocks))
        return APFS_ERR_INVAL;
    sm = host->alloc(sizeof(*sm));
    if (sm == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(sm, sizeof(*sm));
    sm->host = host;
    sm->g = g;
    sm->ring_start = options->fixed_end;
    sm->pool_start = sm->ring_start + g.pool_bitmap_slots;
    sm->content_start = sm->pool_start + g.pool_blocks;
    sm->reserve = options->reserve;
    sm->ring_slots = g.pool_bitmap_slots;
    sm->pool_bytes = pool_bytes(&g);
    sm->clean_first = SM_NO_CHUNK;
    sm->clean_last = SM_NO_CHUNK;
    sm->chunks = sm_alloc(sm, (size_t)g.chunks * sizeof(*sm->chunks));
    sm->cib_free = sm_alloc(sm, (size_t)g.cibs * sizeof(*sm->cib_free));
    sm->cib_dirty = sm_alloc(sm, g.cibs);
    sm->pool_bits = sm_alloc(sm, 2u * (size_t)sm->pool_bytes);
    sm->pool_live = sm_alloc(sm, 2u * (size_t)sm->pool_bytes);
    sm->ring_next = sm_alloc(sm, (size_t)sm->ring_slots * sizeof(*sm->ring_next));
    sm->ring_xid = sm_alloc(sm, (size_t)g.pool_bitmap_blocks * sizeof(*sm->ring_xid));
    sm->cur_slots = sm_alloc(sm, (size_t)g.pool_bitmap_blocks * sizeof(*sm->cur_slots));
    sm->new_slots = sm_alloc(sm, (size_t)g.pool_bitmap_blocks * sizeof(*sm->new_slots));
    sm->cib_paddr = sm_alloc(sm, (size_t)g.cibs * sizeof(*sm->cib_paddr));
    if (g.cabs != 0u)
        sm->cab_paddr = sm_alloc(sm, (size_t)g.cabs * sizeof(*sm->cab_paddr));
    sm->obj = sm_alloc(sm, g.sm_bytes);
    if (sm->chunks == NULL || sm->cib_free == NULL || sm->cib_dirty == NULL ||
        sm->pool_bits == NULL || sm->pool_live == NULL || sm->ring_next == NULL ||
        sm->ring_xid == NULL || sm->cur_slots == NULL || sm->new_slots == NULL ||
        sm->cib_paddr == NULL || (g.cabs != 0u && sm->cab_paddr == NULL) || sm->obj == NULL) {
        apfs_spaceman_destroy(sm);
        return APFS_ERR_NOMEM;
    }
    obj_init(sm);
    /* Block 0, the checkpoint rings, the pool bitmap ring and the pool are in use from the
       start. Nothing is on disk yet, so the first finish writes every CIB. */
    for (i = 0; i < g.chunks; i++) {
        const uint64_t first = i * g.blocks_per_chunk;
        const uint32_t all = chunk_blocks(sm, i);

        chunk_free_add(sm, (uint32_t)i, all);
        if (first < sm->content_start) {
            const uint64_t fixed = sm->content_start - first;
            const uint32_t n = fixed < all ? (uint32_t)fixed : all;

            sm->chunks[i].bitmap = sm_alloc(sm, block_size);
            if (sm->chunks[i].bitmap == NULL) {
                apfs_spaceman_destroy(sm);
                return APFS_ERR_NOMEM;
            }
            bits_set(sm->chunks[i].bitmap, 0, n);
            sm->chunks[i].dirty = 1;
            chunk_free_sub(sm, (uint32_t)i, n);
        }
    }
    for (i = 0; i < g.cibs; i++)
        sm->cib_dirty[i] = 1;
    sm->pool_free = g.pool_blocks;
    sm->cursor = sm->content_start;
    for (i = 0; i < g.pool_bitmap_blocks; i++)
        sm->cur_slots[i] = (uint16_t)i;
    for (i = 0; i < sm->ring_slots; i++)
        sm->ring_next[i] = i + 1u < sm->ring_slots ? (uint16_t)(i + 1u) : (uint16_t)SM_NONE;
    sm->ring_head = g.pool_bitmap_blocks;
    sm->ring_tail = sm->ring_slots - 1u;
    *out = sm;
    return APFS_ERR_OK;
}

static void touches_free(struct apfs_spaceman *sm)
{
    while (sm->touched != NULL) {
        struct sm_touch *t = sm->touched;

        sm->touched = t->next;
        sm->chunks[t->chunk].touch = NULL;
        if (!sm->chunks[t->chunk].dirty)
            clean_add(sm, t->chunk);
        sm->host->free(t, sizeof(*t) + sm->g.block_size);
    }
}

void apfs_spaceman_destroy(struct apfs_spaceman *sm)
{
    const struct apfs_sm_geom *g;
    uint64_t c;

    if (sm == NULL)
        return;
    g = &sm->g;
    if (sm->chunks != NULL) {
        touches_free(sm);
        for (c = 0; c < g->chunks; c++)
            sm_free(sm, sm->chunks[c].bitmap, g->block_size);
    }
    queue_destroy(sm, &sm->mainq);
    queue_destroy(sm, &sm->poolq);
    sm_free(sm, sm->chunks, (size_t)g->chunks * sizeof(*sm->chunks));
    sm_free(sm, sm->cib_free, (size_t)g->cibs * sizeof(*sm->cib_free));
    sm_free(sm, sm->cib_dirty, g->cibs);
    sm_free(sm, sm->pool_bits, 2u * (size_t)sm->pool_bytes);
    sm_free(sm, sm->pool_live, 2u * (size_t)sm->pool_bytes);
    sm_free(sm, sm->ring_next, (size_t)sm->ring_slots * sizeof(*sm->ring_next));
    sm_free(sm, sm->ring_xid, (size_t)g->pool_bitmap_blocks * sizeof(*sm->ring_xid));
    sm_free(sm, sm->cur_slots, (size_t)g->pool_bitmap_blocks * sizeof(*sm->cur_slots));
    sm_free(sm, sm->new_slots, (size_t)g->pool_bitmap_blocks * sizeof(*sm->new_slots));
    sm_free(sm, sm->cib_paddr, (size_t)g->cibs * sizeof(*sm->cib_paddr));
    sm_free(sm, sm->cab_paddr, (size_t)g->cabs * sizeof(*sm->cab_paddr));
    sm_free(sm, sm->obj, g->sm_bytes);
    sm->host->free(sm, sizeof(*sm));
}

/* ---- transactions ---- */

int apfs_spaceman_begin(struct apfs_spaceman *sm, uint64_t xid)
{
    struct sm_queue *q;
    int rc = APFS_ERR_OK;

    if (sm == NULL || sm->in_txn || sm->broken || xid == 0 || xid <= sm->last_xid)
        return APFS_ERR_INVAL;
    q = &sm->mainq;
    sm->saved.free_blocks = sm->free_blocks;
    sm->saved.cursor = sm->cursor;
    sm->saved.pool_free = sm->pool_free;
    sm->saved.pool_cursor = sm->pool_cursor;
    sm->saved.main_blocks = q->blocks;
    sm->saved.main_runs = q->runs;
    sm->saved.pool_blocks = sm->poolq.blocks;
    sm->saved.pool_runs = sm->poolq.runs;
    sm->pool_saved = 0;
    sm->txn_xid = xid;
    sm->in_txn = 1;
    if (q->blocks * APFS_SM_TRIGGER_DIV > sm->g.blocks) {
        while (rc == APFS_ERR_OK && q->first < q->n && q->blocks * APFS_SM_FLOOR_DIV > sm->g.blocks)
            rc = release_main_oldest(sm);
    }
    while (rc == APFS_ERR_OK && q->first < q->n && xid - q->g[q->first].xid >= APFS_SM_AGE)
        rc = release_main_oldest(sm);
    if (rc != APFS_ERR_OK)
        apfs_spaceman_abort(sm);
    return rc;
}

static void queue_restore(struct apfs_spaceman *sm, struct sm_queue *q, uint64_t blocks,
                          uint64_t runs)
{
    /* What the transaction itself freed is the last group. */
    if (q->n > q->first && q->g[q->n - 1u].xid == sm->txn_xid) {
        q->n--;
        group_free(sm, &q->g[q->n]);
    }
    q->first = 0;
    q->blocks = blocks;
    q->runs = runs;
}

void apfs_spaceman_abort(struct apfs_spaceman *sm)
{
    struct sm_touch *t;
    uint32_t i;
    uint32_t j;
    uint32_t k;

    if (sm == NULL || !sm->in_txn)
        return;
    /* A block that begin released and that was allocated again is in both sets, so the released
       ones come second. */
    for (t = sm->touched; t != NULL; t = t->next) {
        struct sm_chunk *c = &sm->chunks[t->chunk];

        for (i = 0; i < sm->g.block_size; i++)
            c->bitmap[i] = (uint8_t)(c->bitmap[i] & ~t->fresh[i]);
    }
    for (k = 0; k < sm->mainq.first; k++) {
        const struct sm_group *grp = &sm->mainq.g[k];

        for (i = 0; i < grp->nleaf; i++) {
            for (j = 0; j < grp->leaf[i]->n; j++) {
                uint64_t paddr = grp->leaf[i]->r[j].paddr;
                uint64_t count = grp->leaf[i]->r[j].count;

                while (count != 0) {
                    uint32_t ci;
                    uint32_t off;
                    const uint32_t n = run_part(sm, paddr, count, &ci, &off);

                    bits_set(sm->chunks[ci].bitmap, off, n);
                    paddr += n;
                    count -= n;
                }
            }
        }
    }
    /* The newest touch first, so that the oldest one has the last word on its CIB. */
    for (t = sm->touched; t != NULL; t = t->next) {
        struct sm_chunk *c = &sm->chunks[t->chunk];
        const uint32_t cib = t->chunk / sm->g.chunks_per_cib;

        sm->cib_free[cib] = sm->cib_free[cib] - c->free + t->free;
        c->free = t->free;
        c->xid = t->xid;
        c->dirty = (uint8_t)t->dirty;
        c->summed = 0;
        sm->cib_dirty[cib] = (uint8_t)t->cib_dirty;
    }
    touches_free(sm);
    queue_restore(sm, &sm->mainq, sm->saved.main_blocks, sm->saved.main_runs);
    queue_restore(sm, &sm->poolq, sm->saved.pool_blocks, sm->saved.pool_runs);
    if (sm->pool_saved) {
        apfs_copy(sm->pool_bits, sm->pool_bits + sm->pool_bytes, sm->pool_bytes);
        apfs_copy(sm->pool_live, sm->pool_live + sm->pool_bytes, sm->pool_bytes);
        sm->pool_saved = 0;
    }
    sm->free_blocks = sm->saved.free_blocks;
    sm->cursor = sm->saved.cursor;
    sm->pool_free = sm->saved.pool_free;
    sm->pool_cursor = sm->saved.pool_cursor;
    sm->in_txn = 0;
}

/* The first free run of count blocks at or after from. Chunks that are full, wholly free or
   known to hold no such run are passed without their bitmap. */
static int find_first(struct apfs_spaceman *sm, uint64_t from, uint64_t count, uint64_t *paddr)
{
    const uint32_t per_cib = sm->g.chunks_per_cib;
    uint32_t off = (uint32_t)(from % sm->g.blocks_per_chunk);
    uint64_t ci = from / sm->g.blocks_per_chunk;
    uint64_t run = 0; /* free blocks right before this chunk */
    int rc;

    while (ci < sm->g.chunks) {
        const uint64_t first = ci * sm->g.blocks_per_chunk;
        const uint32_t blocks = chunk_blocks(sm, ci);
        struct sm_chunk *c = &sm->chunks[ci];
        uint64_t pos = off;
        uint32_t best = 0;
        uint32_t head = 0;

        if (ci % per_cib == 0 && sm->cib_free[ci / per_cib] == 0) {
            run = 0;
            off = 0;
            ci += per_cib;
            continue;
        }
        off = 0;
        ci++;
        if (c->free == 0) {
            run = 0;
            continue;
        }
        if (c->free == blocks) {
            run += blocks - pos;
            if (run >= count) {
                *paddr = first + blocks - run;
                return APFS_ERR_OK;
            }
            continue;
        }
        if (c->summed && c->best < count && (pos != 0 || run + c->head < count)) {
            run = c->tail < blocks - pos ? c->tail : blocks - pos;
            continue;
        }
        rc = chunk_load(sm, (uint32_t)(ci - 1u));
        if (rc != APFS_ERR_OK)
            return rc;
        from = pos;
        for (;;) {
            const uint64_t start = bits_find(c->bitmap, pos, blocks, 0);
            const uint64_t end = bits_find(c->bitmap, start, blocks, 1);

            if (start != 0)
                run = 0;
            else
                head = (uint32_t)end;
            run += end - start;
            if (run >= count) {
                *paddr = first + end - run;
                return APFS_ERR_OK;
            }
            if (end - start > best)
                best = (uint32_t)(end - start);
            if (end == blocks)
                break;
            pos = end;
        }
        if (from == 0) {
            c->head = head;
            c->tail = (uint32_t)(run < blocks ? run : blocks);
            c->best = best;
            c->summed = 1;
        }
    }
    return APFS_ERR_NOSPACE;
}

/* The longest free run in the chunk with the most free blocks, if it has at least *count of them;
 *count becomes its length. */
static int find_longest(struct apfs_spaceman *sm, uint64_t *count, uint64_t *paddr)
{
    const uint64_t least = *count;
    uint32_t most = 0;
    uint64_t pos = 0;
    uint64_t best = 0;
    uint64_t i;
    uint32_t blocks;
    int rc;

    for (i = 1; i < sm->g.chunks; i++) {
        if (sm->chunks[i].free > sm->chunks[most].free)
            most = (uint32_t)i;
    }
    if (sm->chunks[most].free < least)
        return APFS_ERR_NOSPACE;
    rc = chunk_load(sm, most);
    if (rc != APFS_ERR_OK)
        return rc;
    blocks = chunk_blocks(sm, most);
    while (pos < blocks) {
        const uint64_t start = bits_find(sm->chunks[most].bitmap, pos, blocks, 0);
        const uint64_t end = bits_find(sm->chunks[most].bitmap, start, blocks, 1);

        if (end - start > best) {
            best = end - start;
            *paddr = (uint64_t)most * sm->g.blocks_per_chunk + start;
        }
        pos = end;
    }
    *count = best;
    return best >= least ? APFS_ERR_OK : APFS_ERR_NOSPACE;
}

static int take_run(struct apfs_spaceman *sm, uint64_t start, uint64_t count)
{
    const int rc = run_touch(sm, start, count);

    if (rc != APFS_ERR_OK)
        return rc;
    run_allocate(sm, start, count);
    sm->cursor = start + count < sm->g.blocks ? start + count : sm->content_start;
    return APFS_ERR_OK;
}

int apfs_spaceman_alloc(struct apfs_spaceman *sm, uint64_t count, int data, uint64_t *paddr)
{
    uint64_t start = 0;
    uint64_t longest = count;
    int rc;

    if (sm == NULL || paddr == NULL || !sm->in_txn || count == 0)
        return APFS_ERR_INVAL;
    if (count > sm->free_blocks || (data && sm->free_blocks - count < sm->reserve))
        return APFS_ERR_NOSPACE;
    rc = find_first(sm, sm->cursor, count, &start);
    if (rc == APFS_ERR_NOSPACE)
        rc = find_longest(sm, &longest, &start);
    if (rc == APFS_ERR_NOSPACE)
        rc = find_first(sm, sm->content_start, count, &start);
    if (rc == APFS_ERR_OK)
        rc = take_run(sm, start, count);
    if (rc == APFS_ERR_OK)
        *paddr = start;
    return rc;
}

/* How many blocks are free from here on, up to the most that are wanted and the chunk's end. */
static int free_from(struct apfs_spaceman *sm, uint64_t paddr, uint64_t most, uint64_t *count)
{
    uint32_t ci;
    uint32_t off;
    uint32_t n;
    int rc;

    *count = 0;
    if (paddr < sm->content_start || paddr >= sm->g.blocks)
        return APFS_ERR_OK;
    if (most > sm->g.blocks - paddr)
        most = sm->g.blocks - paddr;
    n = run_part(sm, paddr, most, &ci, &off);
    if (sm->chunks[ci].free == 0)
        return APFS_ERR_OK;
    rc = chunk_load(sm, ci);
    if (rc == APFS_ERR_OK)
        *count = bits_find(sm->chunks[ci].bitmap, off, (uint64_t)off + n, 1) - off;
    return rc;
}

int apfs_spaceman_alloc_some(struct apfs_spaceman *sm, uint64_t most, uint64_t near,
                             uint64_t *paddr, uint64_t *count)
{
    uint64_t start = near;
    uint64_t n = 0;
    int rc = APFS_ERR_OK;

    if (sm == NULL || paddr == NULL || count == NULL || !sm->in_txn || most == 0)
        return APFS_ERR_INVAL;
    if (sm->free_blocks == 0)
        return APFS_ERR_NOSPACE;
    if (near != 0)
        rc = free_from(sm, near, most, &n);
    if (rc == APFS_ERR_OK && n == 0) {
        n = most;
        rc = most > sm->free_blocks ? APFS_ERR_NOSPACE : find_first(sm, sm->cursor, most, &start);
        if (rc == APFS_ERR_NOSPACE && most <= sm->free_blocks)
            rc = find_first(sm, sm->content_start, most, &start);
        if (rc == APFS_ERR_NOSPACE) {
            n = 1;
            rc = find_longest(sm, &n, &start);
            n = n < most ? n : most;
        }
    }
    if (rc == APFS_ERR_OK)
        rc = take_run(sm, start, n);
    if (rc == APFS_ERR_OK) {
        *paddr = start;
        *count = n;
    }
    return rc;
}

int apfs_spaceman_release(struct apfs_spaceman *sm, uint64_t blocks)
{
    int rc = APFS_ERR_OK;

    if (sm == NULL || !sm->in_txn)
        return APFS_ERR_INVAL;
    while (rc == APFS_ERR_OK && sm->free_blocks < blocks && sm->mainq.first < sm->mainq.n &&
           sm->mainq.g[sm->mainq.first].xid + 2u <= sm->txn_xid)
        rc = release_main_oldest(sm);
    return rc;
}

void apfs_spaceman_runs(const struct apfs_spaceman *sm, uint64_t *freed, uint64_t *limit)
{
    const struct sm_queue *q = &sm->mainq;
    const uint32_t nodes = apfs_le16(sm->obj + 264);
    uint64_t lo = 1;
    uint64_t hi = (uint64_t)nodes * sm->g.block_size / SM_QUEUE_RECORD + 1u;

    *freed = 0;
    if (sm->in_txn && q->n > q->first && q->g[q->n - 1u].xid == sm->txn_xid)
        *freed = q->g[q->n - 1u].runs;
    while (hi - lo > 1u) {
        const uint64_t mid = lo + (hi - lo) / 2u;

        if (apfs_sm_queue_tree_nodes(sm->g.block_size, mid) <= nodes)
            lo = mid;
        else
            hi = mid;
    }
    *limit = lo;
}

int apfs_spaceman_free(struct apfs_spaceman *sm, uint64_t paddr, uint64_t count)
{
    int rc;

    if (sm == NULL || !sm->in_txn || count == 0)
        return APFS_ERR_INVAL;
    if (paddr < sm->content_start || paddr > sm->g.blocks || count > sm->g.blocks - paddr)
        return APFS_ERR_BOUNDS;
    if (queue_overlaps(&sm->mainq, paddr, count))
        return APFS_ERR_CORRUPT;
    rc = run_is(sm, paddr, count, 1);
    if (rc <= 0)
        return rc < 0 ? rc : APFS_ERR_CORRUPT;
    return queue_add(sm, &sm->mainq, sm->txn_xid, paddr, count);
}

int apfs_spaceman_owned(const struct apfs_spaceman *sm, uint64_t paddr, uint64_t count)
{
    const struct sm_queue *q;

    if (sm == NULL || !sm->in_txn || count == 0 || paddr < sm->content_start ||
        paddr >= sm->g.blocks || count > sm->g.blocks - paddr)
        return 0;
    q = &sm->mainq;
    if (q->n > q->first && q->g[q->n - 1u].xid == sm->txn_xid &&
        group_overlaps(&q->g[q->n - 1u], paddr, count))
        return 0;
    while (count != 0) {
        uint32_t ci;
        uint32_t off;
        const uint32_t n = run_part(sm, paddr, count, &ci, &off);

        if (sm->chunks[ci].touch == NULL || !bits_are(sm->chunks[ci].touch->fresh, off, n, 1))
            return 0;
        paddr += n;
        count -= n;
    }
    return 1;
}

/* Takes the blocks for the next pool bitmap from the head of the ring's free list and puts those
   of the previous one at its tail. */
static int ring_rotate(struct apfs_spaceman *sm)
{
    const uint32_t s = sm->g.pool_bitmap_blocks;
    uint32_t i;

    for (i = 0; i < s; i++) {
        const uint32_t slot = sm->ring_head;

        if (slot >= sm->ring_slots)
            return APFS_ERR_CORRUPT;
        sm->new_slots[i] = (uint16_t)slot;
        sm->ring_head = sm->ring_next[slot];
        sm->ring_next[slot] = SM_NONE;
    }
    for (i = 0; i < s; i++) {
        const uint16_t old = sm->cur_slots[i];

        sm->ring_next[sm->ring_tail] = old;
        sm->ring_next[old] = SM_NONE;
        sm->ring_tail = old;
        sm->cur_slots[i] = sm->new_slots[i];
        sm->ring_xid[i] = sm->txn_xid;
    }
    return APFS_ERR_OK;
}

int apfs_spaceman_end(struct apfs_spaceman *sm, uint64_t *bitmap)
{
    uint32_t i;
    int rc;

    if (sm == NULL || bitmap == NULL || !sm->in_txn)
        return APFS_ERR_INVAL;
    rc = ring_rotate(sm);
    if (rc != APFS_ERR_OK) {
        sm->broken = 1;
        return rc;
    }
    for (i = 0; i < sm->g.pool_bitmap_blocks; i++)
        bitmap[i] = sm->ring_start + sm->cur_slots[i];
    touches_free(sm);
    queue_compact(sm, &sm->mainq);
    queue_compact(sm, &sm->poolq);
    sm->last_xid = sm->txn_xid;
    sm->in_txn = 0;
    return APFS_ERR_OK;
}

/* ---- queries ---- */

int apfs_spaceman_counts(const struct apfs_spaceman *sm, struct apfs_sm_counts *out)
{
    if (sm == NULL || out == NULL)
        return APFS_ERR_INVAL;
    apfs_zero(out, sizeof(*out));
    out->blocks = sm->g.blocks;
    out->fixed_blocks = sm->content_start;
    out->content_start = sm->content_start;
    out->content_blocks = sm->g.blocks - sm->content_start;
    out->content_free = sm->free_blocks;
    out->content_allocated = out->content_blocks - sm->free_blocks;
    out->main_queue_blocks = sm->mainq.blocks;
    out->main_queue_xids = sm->mainq.n - sm->mainq.first;
    out->oldest_main_xid = out->main_queue_xids > 0 ? sm->mainq.g[sm->mainq.first].xid : 0;
    out->pool_start = sm->pool_start;
    out->pool_blocks = sm->g.pool_blocks;
    out->pool_free = sm->pool_free;
    out->pool_allocated = sm->g.pool_blocks - sm->pool_free;
    out->pool_queue_blocks = sm->poolq.blocks;
    out->pool_queue_xids = sm->poolq.n - sm->poolq.first;
    out->oldest_pool_xid = out->pool_queue_xids > 0 ? sm->poolq.g[sm->poolq.first].xid : 0;
    out->pool_bitmap_start = sm->ring_start;
    out->pool_bitmap_blocks = sm->g.pool_bitmap_blocks;
    out->pool_bitmap_slots = sm->ring_slots;
    out->pool_bitmap_first_slot = sm->cur_slots[0];
    out->pool_bitmap_xid = sm->ring_xid[0];
    out->reserve = sm->reserve;
    return APFS_ERR_OK;
}

int apfs_spaceman_block_allocated(struct apfs_spaceman *sm, uint64_t paddr)
{
    if (sm == NULL || paddr >= sm->g.blocks)
        return 0;
    return run_is(sm, paddr, 1, 1);
}

int apfs_spaceman_pool_block_allocated(const struct apfs_spaceman *sm, uint64_t paddr)
{
    if (sm == NULL || paddr < sm->pool_start || paddr - sm->pool_start >= sm->g.pool_blocks)
        return 0;
    return bit_get(sm->pool_bits, paddr - sm->pool_start);
}

const uint8_t *apfs_spaceman_chunk_bitmap(struct apfs_spaceman *sm, uint32_t chunk,
                                          uint32_t *bytes_out)
{
    const struct sm_chunk *c;

    if (bytes_out != NULL)
        *bytes_out = 0;
    if (sm == NULL || chunk >= sm->g.chunks)
        return NULL;
    c = &sm->chunks[chunk];
    if ((c->bitmap == NULL && c->bm_paddr == 0) || chunk_load(sm, chunk) != APFS_ERR_OK)
        return NULL;
    if (bytes_out != NULL)
        *bytes_out = (chunk_blocks(sm, chunk) + 7u) / 8u;
    return c->bitmap;
}

int apfs_spaceman_queue_walk(const struct apfs_spaceman *sm, int pool, apfs_sm_run_cb cb, void *arg)
{
    const struct sm_queue *q;
    uint32_t i;
    uint32_t j;
    uint32_t k;

    if (sm == NULL || cb == NULL)
        return APFS_ERR_INVAL;
    q = pool ? &sm->poolq : &sm->mainq;
    for (i = q->first; i < q->n; i++) {
        for (j = 0; j < q->g[i].nleaf; j++) {
            for (k = 0; k < q->g[i].leaf[j]->n; k++) {
                const struct sm_run *r = &q->g[i].leaf[j]->r[k];
                const int rc = cb(arg, q->g[i].xid, r->paddr, r->count);

                if (rc != APFS_ERR_OK)
                    return rc;
            }
        }
    }
    return APFS_ERR_OK;
}

int apfs_spaceman_queue_blocks(const struct apfs_spaceman *sm, int pool, uint64_t *blocks)
{
    if (sm == NULL || blocks == NULL)
        return APFS_ERR_INVAL;
    *blocks = pool ? sm->poolq.blocks : sm->mainq.blocks;
    return APFS_ERR_OK;
}

int apfs_spaceman_queue_records(const struct apfs_spaceman *sm, int pool, uint64_t *records)
{
    if (sm == NULL || records == NULL)
        return APFS_ERR_INVAL;
    *records = pool ? sm->poolq.runs : sm->mainq.runs;
    return APFS_ERR_OK;
}

/* ---- the accounting check ---- */

static int check_queue(struct apfs_spaceman *sm, const struct sm_queue *q, int pool)
{
    uint64_t blocks = 0;
    uint64_t runs = 0;
    uint64_t end = 0;
    uint32_t i;
    uint32_t j;
    uint32_t k;

    if (q->first > q->n || q->n > q->cap)
        return APFS_ERR_CORRUPT;
    for (i = q->first; i < q->n; i++) {
        uint64_t sum = 0;
        uint64_t n = 0;

        if (i > q->first && q->g[i].xid <= q->g[i - 1u].xid)
            return APFS_ERR_CORRUPT;
        end = 0;
        for (j = 0; j < q->g[i].nleaf; j++) {
            for (k = 0; k < q->g[i].leaf[j]->n; k++) {
                const struct sm_run *r = &q->g[i].leaf[j]->r[k];
                uint32_t other;
                int rc;

                if (r->count == 0 || r->paddr <= end)
                    return APFS_ERR_CORRUPT; /* out of order, or two that belong together */
                end = r->paddr + r->count - 1u;
                for (other = i + 1u; other < q->n; other++) {
                    if (group_overlaps(&q->g[other], r->paddr, r->count))
                        return APFS_ERR_CORRUPT;
                }
                rc = pool ? bits_are(sm->pool_bits, r->paddr - sm->pool_start, r->count, 1) &&
                                bits_are(sm->pool_live, r->paddr - sm->pool_start, r->count, 0)
                          : run_is(sm, r->paddr, r->count, 1);
                if (rc <= 0)
                    return rc < 0 ? rc : APFS_ERR_CORRUPT;
                sum += r->count;
                n++;
            }
            if (q->g[i].leaf[j]->n == 0)
                return APFS_ERR_CORRUPT;
        }
        if (sum != q->g[i].blocks || n != q->g[i].runs)
            return APFS_ERR_CORRUPT;
        blocks += sum;
        runs += n;
    }
    return blocks == q->blocks && runs == q->runs ? APFS_ERR_OK : APFS_ERR_CORRUPT;
}

/* The ring's free list: a path that ends at SM_NONE through every slot except the newest
   bitmap's, and through none twice. */
static int check_ring(const struct apfs_spaceman *sm)
{
    uint32_t at = sm->ring_head;
    uint32_t steps = 0;
    uint32_t last = SM_NONE;
    uint32_t i;
    uint32_t j;

    for (i = 0; i < sm->g.pool_bitmap_blocks; i++) {
        if (sm->cur_slots[i] >= sm->ring_slots)
            return APFS_ERR_CORRUPT;
        for (j = 0; j < i; j++) {
            if (sm->cur_slots[j] == sm->cur_slots[i])
                return APFS_ERR_CORRUPT;
        }
    }
    /* A path of the right length that ends has no slot twice. */
    while (at != SM_NONE) {
        if (at >= sm->ring_slots || steps >= sm->ring_slots)
            return APFS_ERR_CORRUPT;
        for (i = 0; i < sm->g.pool_bitmap_blocks; i++) {
            if (sm->cur_slots[i] == at)
                return APFS_ERR_CORRUPT;
        }
        steps++;
        last = at;
        at = sm->ring_next[at];
    }
    return steps == sm->ring_slots - sm->g.pool_bitmap_blocks && last == sm->ring_tail
               ? APFS_ERR_OK
               : APFS_ERR_CORRUPT;
}

int apfs_spaceman_check(struct apfs_spaceman *sm)
{
    uint64_t total = 0;
    uint64_t ci;
    int rc;

    if (sm == NULL)
        return APFS_ERR_INVAL;
    for (ci = 0; ci < sm->g.cibs; ci++) {
        const uint64_t first = ci * sm->g.chunks_per_cib;
        uint64_t sum = 0;
        uint64_t i;

        for (i = first; i < sm->g.chunks && i < first + sm->g.chunks_per_cib; i++) {
            if (sm->chunks[i].free > chunk_blocks(sm, i))
                return APFS_ERR_CORRUPT;
            sum += sm->chunks[i].free;
            if (sm->chunks[i].bitmap == NULL && sm->chunks[i].bm_paddr == 0) {
                if (sm->chunks[i].free != chunk_blocks(sm, i))
                    return APFS_ERR_CORRUPT;
                continue;
            }
            rc = chunk_load(sm, (uint32_t)i);
            if (rc == APFS_ERR_OK)
                rc = bitmap_check(sm, (uint32_t)i, sm->chunks[i].bitmap);
            if (rc != APFS_ERR_OK)
                return rc;
        }
        if (sum != sm->cib_free[ci])
            return APFS_ERR_CORRUPT;
        total += sum;
    }
    if (total != sm->free_blocks ||
        sm->g.blocks - sm->content_start - sm->free_blocks < sm->mainq.blocks)
        return APFS_ERR_CORRUPT;
    rc = check_queue(sm, &sm->mainq, 0);
    if (rc != APFS_ERR_OK)
        return rc;
    /* A pool block is free, referred to, or queued. */
    if (sm->g.pool_blocks - bits_count(sm->pool_bits, sm->g.pool_blocks) != sm->pool_free ||
        bits_count(sm->pool_live, sm->g.pool_blocks) + sm->poolq.blocks + sm->pool_free !=
            sm->g.pool_blocks)
        return APFS_ERR_CORRUPT;
    rc = check_queue(sm, &sm->poolq, 1);
    return rc != APFS_ERR_OK ? rc : check_ring(sm);
}

/* ---- writing ---- */

static int sm_write(struct apfs_spaceman *sm, uint64_t paddr, const uint8_t *buf)
{
    return sm->host->write_blocks(sm->host->dev, paddr, 1, buf) != 0 ? APFS_ERR_IO : APFS_ERR_OK;
}

/* Writes a block of the internal pool at a new address and queues the one it replaces. */
static int pool_replace(struct apfs_spaceman *sm, uint64_t *paddr, uint8_t *buf, uint32_t type)
{
    const uint64_t old = *paddr;
    uint64_t at = 0;
    int rc = apfs_spaceman_pool_alloc(sm, 1, &at);

    if (rc != APFS_ERR_OK)
        return rc;
    if (type != 0) {
        apfs_put_le64(buf + 8, at);
        apfs_put_le64(buf + 16, sm->txn_xid);
        apfs_put_le32(buf + 24, APFS_OBJ_PHYSICAL | type);
        apfs_put_le64(buf, apfs_fletcher64(buf, sm->g.block_size));
    }
    rc = sm_write(sm, at, buf);
    if (rc == APFS_ERR_OK && old != 0)
        rc = apfs_spaceman_pool_free(sm, old, 1);
    *paddr = at;
    return rc;
}

/* Writes the chunk bitmaps of a CIB that changed, and the CIB. */
static int write_cib(struct apfs_spaceman *sm, uint32_t index, uint8_t *buf)
{
    const uint64_t first = (uint64_t)index * sm->g.chunks_per_cib;
    const uint64_t left = sm->g.chunks - first;
    const uint32_t count = left < sm->g.chunks_per_cib ? (uint32_t)left : sm->g.chunks_per_cib;
    uint32_t j;
    int rc;

    for (j = 0; j < count; j++) {
        struct sm_chunk *c = &sm->chunks[first + j];

        if (!c->dirty)
            continue;
        rc = pool_replace(sm, &c->bm_paddr, c->bitmap, 0);
        if (rc != APFS_ERR_OK)
            return rc;
        c->dirty = 0;
    }
    apfs_zero(buf, sm->g.block_size);
    apfs_put_le32(buf + 32, index);
    apfs_put_le32(buf + 36, count);
    for (j = 0; j < count; j++) {
        struct sm_chunk *c = &sm->chunks[first + j];
        uint8_t *e = buf + SM_CIB_HEADER + (size_t)j * SM_CHUNK_ENTRY;

        if (c->xid == 0)
            c->xid = sm->txn_xid;
        apfs_put_le64(e, c->xid);
        apfs_put_le64(e + 8, (first + j) * sm->g.blocks_per_chunk);
        apfs_put_le32(e + 16, chunk_blocks(sm, first + j));
        apfs_put_le32(e + 20, c->free);
        apfs_put_le64(e + 24, c->bm_paddr);
    }
    return pool_replace(sm, &sm->cib_paddr[index], buf, APFS_TYPE_SPACEMAN_CIB);
}

static int write_changes(struct apfs_spaceman *sm, uint8_t *buf)
{
    const struct apfs_sm_geom *g = &sm->g;
    const uint32_t per_cab = g->cabs != 0u ? g->cibs_per_cab : g->cibs;
    uint32_t first;
    uint32_t k;
    int rc;

    for (first = 0; first < g->cibs; first += per_cab) {
        const uint32_t n = g->cibs - first < per_cab ? g->cibs - first : per_cab;
        int changed = 0;

        for (k = first; k < first + n; k++) {
            if (!sm->cib_dirty[k])
                continue;
            rc = write_cib(sm, k, buf);
            if (rc != APFS_ERR_OK)
                return rc;
            sm->cib_dirty[k] = 0;
            changed = 1;
        }
        if (!changed || g->cabs == 0u)
            continue;
        apfs_zero(buf, g->block_size);
        apfs_put_le32(buf + 32, first / per_cab);
        apfs_put_le32(buf + 36, n);
        for (k = 0; k < n; k++)
            apfs_put_le64(buf + SM_CIB_HEADER + (size_t)k * SM_CAB_ENTRY, sm->cib_paddr[first + k]);
        rc = pool_replace(sm, &sm->cab_paddr[first / per_cab], buf, APFS_TYPE_SPACEMAN_CAB);
        if (rc != APFS_ERR_OK)
            return rc;
    }
    return APFS_ERR_OK;
}

static int write_pool_bitmap(struct apfs_spaceman *sm, uint8_t *buf)
{
    const uint32_t bs = sm->g.block_size;
    uint32_t k;
    int rc = ring_rotate(sm);

    for (k = 0; rc == APFS_ERR_OK && k < sm->g.pool_bitmap_blocks; k++) {
        const uint32_t from = k * bs;
        const uint32_t left = sm->pool_bytes - from;

        apfs_zero(buf, bs);
        apfs_copy(buf, sm->pool_bits + from, left < bs ? left : bs);
        rc = sm_write(sm, sm->ring_start + sm->cur_slots[k], buf);
    }
    return rc;
}

static int queue_too_long(const struct apfs_spaceman *sm, const struct sm_queue *q, uint32_t limit)
{
    return q->first < q->n && apfs_sm_queue_tree_nodes(sm->g.block_size, q->runs) > limit;
}

/* A queue gets its tree with its first record, as in the fixtures, and keeps it. */
static void name_queue_tree(struct apfs_spaceman *sm, const struct sm_queue *q, uint32_t at,
                            uint64_t *next_oid)
{
    if (apfs_le64(sm->obj + at) == 0 && q->n != 0)
        apfs_put_le64(sm->obj + at, (*next_oid)++);
}

void apfs_spaceman_volume_reserve(const struct apfs_spaceman *sm, uint64_t *blocks, uint64_t *used)
{
    *blocks = apfs_le64(sm->obj + 184);
    *used = apfs_le64(sm->obj + 192);
}

void apfs_spaceman_set_volume_reserve(struct apfs_spaceman *sm, uint64_t blocks, uint64_t used)
{
    apfs_put_le64(sm->obj + 184, blocks);
    apfs_put_le64(sm->obj + 192, used);
}

uint64_t apfs_spaceman_queue_oid(const struct apfs_spaceman *sm, int pool)
{
    return sm == NULL ? 0 : apfs_le64(sm->obj + (pool ? 208 : 248));
}

int apfs_spaceman_finish(struct apfs_spaceman *sm, uint64_t xid, uint64_t *next_oid, uint8_t **obj,
                         uint32_t *bytes)
{
    uint8_t *out = NULL;
    uint8_t *buf = NULL;
    int rc = APFS_ERR_OK;

    if (obj == NULL || bytes == NULL)
        return APFS_ERR_INVAL;
    *obj = NULL;
    *bytes = 0;
    if (sm == NULL || !sm->in_txn || sm->broken || sm->txn_xid != xid || next_oid == NULL ||
        *next_oid == 0 || *next_oid > UINT64_MAX - 2u)
        return APFS_ERR_INVAL;
    buf = sm->host->alloc(sm->g.block_size);
    out = sm->host->alloc(sm->g.sm_bytes);
    if (buf == NULL || out == NULL)
        rc = APFS_ERR_NOMEM;
    /* Nothing allocates after this point, so a block given back here is used by the next
       transaction at the earliest, when this checkpoint is on disk and no longer refers to it. */
    while (rc == APFS_ERR_OK && queue_too_long(sm, &sm->mainq, apfs_le16(sm->obj + 264)))
        rc = release_main_oldest(sm);
    if (rc == APFS_ERR_OK)
        rc = write_changes(sm, buf);
    while (rc == APFS_ERR_OK && queue_too_long(sm, &sm->poolq, apfs_le16(sm->obj + 224)))
        release_pool_oldest(sm);
    if (rc == APFS_ERR_OK)
        rc = write_pool_bitmap(sm, buf);
    if (rc == APFS_ERR_OK) {
        touches_free(sm);
        queue_compact(sm, &sm->mainq);
        queue_compact(sm, &sm->poolq);
        sm->last_xid = xid;
        sm->in_txn = 0;
        name_queue_tree(sm, &sm->poolq, 208, next_oid);
        name_queue_tree(sm, &sm->mainq, 248, next_oid);
        obj_fill(sm, xid);
        apfs_copy(out, sm->obj, sm->g.sm_bytes);
        *obj = out;
        *bytes = sm->g.sm_bytes;
        out = NULL;
    }
    else {
        sm->broken = 1;
    }
    sm_free(sm, buf, sm->g.block_size);
    sm_free(sm, out, sm->g.sm_bytes);
    return rc;
}

/* ---- reading ---- */

/* Notes that the space manager refers to a pool block: allocated, and by nothing else. */
static int pool_claim(struct apfs_spaceman *sm, uint64_t paddr)
{
    const uint64_t at = paddr - sm->pool_start;

    if (paddr < sm->pool_start || at >= sm->g.pool_blocks || !bit_get(sm->pool_bits, at) ||
        bit_get(sm->pool_live, at))
        return APFS_ERR_CORRUPT;
    bits_set(sm->pool_live, at, 1);
    return APFS_ERR_OK;
}

/* Reads a CIB or CAB of the internal pool. */
static int pool_read(struct apfs_spaceman *sm, uint64_t paddr, uint32_t type, uint32_t index,
                     uint32_t count, uint8_t *buf)
{
    const uint32_t bs = sm->g.block_size;
    int rc = pool_claim(sm, paddr);

    if (rc != APFS_ERR_OK)
        return rc;
    if (sm->host->read_blocks(sm->host->dev, paddr, 1, buf) != 0)
        return APFS_ERR_IO;
    rc = apfs_obj_verify(buf, bs);
    if (rc != APFS_ERR_OK)
        return rc;
    if (apfs_le64(buf + 8) != paddr || apfs_le64(buf + 16) > sm->last_xid ||
        (apfs_le32(buf + 24) & (APFS_OBJ_FLAGS_MASK | APFS_OBJ_TYPE_MASK)) !=
            (APFS_OBJ_PHYSICAL | type) ||
        apfs_le32(buf + 32) != index || apfs_le32(buf + 36) != count)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

static int load_cib(struct apfs_spaceman *sm, uint32_t index, uint64_t paddr, uint8_t *buf)
{
    const uint64_t first = (uint64_t)index * sm->g.chunks_per_cib;
    const uint64_t left = sm->g.chunks - first;
    const uint32_t count = left < sm->g.chunks_per_cib ? (uint32_t)left : sm->g.chunks_per_cib;
    uint32_t j;
    int rc = pool_read(sm, paddr, APFS_TYPE_SPACEMAN_CIB, index, count, buf);

    if (rc != APFS_ERR_OK)
        return rc;
    sm->cib_paddr[index] = paddr;
    sm->cib_dirty[index] = 0;
    for (j = 0; j < count; j++) {
        const uint8_t *e = buf + SM_CIB_HEADER + (size_t)j * SM_CHUNK_ENTRY;
        struct sm_chunk *c = &sm->chunks[first + j];
        const uint32_t blocks = chunk_blocks(sm, first + j);

        c->xid = apfs_le64(e);
        c->bm_paddr = apfs_le64(e + 24);
        if (c->xid == 0 || c->xid > sm->last_xid ||
            apfs_le64(e + 8) != (first + j) * sm->g.blocks_per_chunk ||
            apfs_le32(e + 16) != blocks || apfs_le32(e + 20) > blocks)
            return APFS_ERR_CORRUPT;
        chunk_free_add(sm, (uint32_t)(first + j), apfs_le32(e + 20));
        if (c->bm_paddr != 0)
            rc = pool_claim(sm, c->bm_paddr);
        else if (c->free != blocks || (first + j) * sm->g.blocks_per_chunk < sm->content_start)
            rc = APFS_ERR_CORRUPT;
        if (rc != APFS_ERR_OK)
            return rc;
    }
    return APFS_ERR_OK;
}

/* Whether the object describes a container of this size and layout. Another layout can be a
   valid one that was never measured, so it is refused, not called damaged. */
static int obj_check(const struct apfs_spaceman *sm, const uint8_t *obj)
{
    const struct apfs_sm_geom *g = &sm->g;
    struct sm_offsets o;
    int rc = apfs_obj_verify(obj, g->sm_bytes);

    if (rc != APFS_ERR_OK)
        return rc;
    if (apfs_le64(obj + 8) != APFS_OID_SPACEMAN || apfs_le64(obj + 16) == 0 ||
        (apfs_le32(obj + 24) & (APFS_OBJ_FLAGS_MASK | APFS_OBJ_TYPE_MASK)) !=
            (APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN) ||
        apfs_le32(obj + 32) != g->block_size || apfs_le64(obj + 48) != g->blocks)
        return APFS_ERR_CORRUPT;
    sm_layout(g, &o);
    if (apfs_le32(obj + 36) != g->blocks_per_chunk || apfs_le32(obj + 40) != g->chunks_per_cib ||
        apfs_le32(obj + 44) != g->cibs_per_cab || apfs_le64(obj + 56) != g->chunks ||
        apfs_le32(obj + 64) != g->cibs || apfs_le32(obj + 68) != g->cabs ||
        apfs_le32(obj + 80) != o.addr || apfs_le32(obj + 144) != 1 ||
        apfs_le32(obj + 148) != APFS_SM_POOL_BITMAP_SLOTS ||
        apfs_le64(obj + 152) != g->pool_blocks || apfs_le32(obj + 160) != g->pool_bitmap_blocks ||
        apfs_le32(obj + 164) != g->pool_bitmap_slots || apfs_le64(obj + 168) != sm->ring_start ||
        apfs_le64(obj + 176) != sm->pool_start || apfs_le32(obj + 324) != o.xid ||
        apfs_le32(obj + 328) != o.slot || apfs_le32(obj + 332) != o.next ||
        apfs_le32(obj + 336) != 1 || apfs_le32(obj + 340) != SM_STRUCT_SIZE)
        return APFS_ERR_UNSUPPORTED;
    /* A second device, and the queue that belongs to it. */
    if (apfs_le64(obj + 96) != 0 || apfs_le64(obj + 280) != 0 || apfs_le64(obj + 288) != 0)
        return APFS_ERR_UNSUPPORTED;
    /* A queue has no tree until it first gets a record. */
    if (apfs_le16(obj + 224) == 0 || apfs_le16(obj + 264) == 0 ||
        (apfs_le64(obj + 208) == 0 && apfs_le64(obj + 200) != 0) ||
        (apfs_le64(obj + 248) == 0 && apfs_le64(obj + 240) != 0) ||
        (apfs_le64(obj + 208) != 0 && apfs_le64(obj + 208) == apfs_le64(obj + 248)))
        return APFS_ERR_CORRUPT;
    /* How much a transaction may free follows from these limits, so a container whose queues
       are to be shorter than its size asks for is one that nothing here was measured on. */
    if (apfs_le16(obj + 224) < g->pool_node_limit || apfs_le16(obj + 264) < g->main_node_limit)
        return APFS_ERR_UNSUPPORTED;
    return APFS_ERR_OK;
}

static int load_ring(struct apfs_spaceman *sm, const struct sm_offsets *o, uint8_t *buf)
{
    const uint32_t bs = sm->g.block_size;
    uint32_t k;
    int rc;

    for (k = 0; k < sm->g.pool_bitmap_blocks; k++) {
        sm->cur_slots[k] = apfs_le16(sm->obj + o->slot + 2u * k);
        sm->ring_xid[k] = apfs_le64(sm->obj + o->xid + 8u * k);
        if (sm->ring_xid[k] == 0 || sm->ring_xid[k] > sm->last_xid)
            return APFS_ERR_CORRUPT;
    }
    for (k = 0; k < sm->ring_slots; k++)
        sm->ring_next[k] = apfs_le16(sm->obj + o->next + 2u * k);
    sm->ring_head = apfs_le16(sm->obj + 320);
    sm->ring_tail = apfs_le16(sm->obj + 322);
    rc = check_ring(sm);
    for (k = 0; rc == APFS_ERR_OK && k < sm->g.pool_bitmap_blocks; k++) {
        const uint32_t from = k * bs;
        const uint32_t left = sm->pool_bytes - from;

        if (sm->host->read_blocks(sm->host->dev, sm->ring_start + sm->cur_slots[k], 1, buf) != 0)
            return APFS_ERR_IO;
        apfs_copy(sm->pool_bits + from, buf, left < bs ? left : bs);
    }
    sm->pool_free = sm->g.pool_blocks - bits_count(sm->pool_bits, sm->g.pool_blocks);
    return rc;
}

static int load_cibs(struct apfs_spaceman *sm, const struct sm_offsets *o, uint8_t *buf,
                     uint8_t *cab)
{
    const struct apfs_sm_geom *g = &sm->g;
    const uint32_t per_cab = g->cabs != 0u ? g->cibs_per_cab : g->cibs;
    uint32_t i;
    uint32_t k;
    int rc;

    for (i = 0; i * per_cab < g->cibs; i++) {
        const uint32_t first = i * per_cab;
        const uint32_t n = g->cibs - first < per_cab ? g->cibs - first : per_cab;
        const uint8_t *list = sm->obj + o->addr;

        if (g->cabs != 0u) {
            const uint64_t paddr = apfs_le64(sm->obj + o->addr + 8u * i);

            rc = pool_read(sm, paddr, APFS_TYPE_SPACEMAN_CAB, i, n, cab);
            if (rc != APFS_ERR_OK)
                return rc;
            sm->cab_paddr[i] = paddr;
            list = cab + SM_CIB_HEADER;
        }
        for (k = 0; k < n; k++) {
            rc = load_cib(sm, first + k, apfs_le64(list + 8u * k), buf);
            if (rc != APFS_ERR_OK)
                return rc;
        }
    }
    return APFS_ERR_OK;
}

int apfs_spaceman_load(struct apfs_spaceman *sm, const uint8_t *obj, uint32_t bytes)
{
    struct sm_offsets o;
    uint8_t *buf;
    uint8_t *cab;
    uint64_t c;
    int rc;

    if (sm == NULL || obj == NULL || sm->in_txn || sm->broken || sm->last_xid != 0)
        return APFS_ERR_INVAL;
    if (bytes != sm->g.sm_bytes)
        return APFS_ERR_UNSUPPORTED;
    rc = obj_check(sm, obj);
    if (rc != APFS_ERR_OK)
        return rc;
    buf = sm->host->alloc(sm->g.block_size);
    cab = sm->host->alloc(sm->g.block_size);
    if (buf == NULL || cab == NULL)
        rc = APFS_ERR_NOMEM;
    if (rc == APFS_ERR_OK) {
        /* From here on the state that create made is gone, so an error is final. */
        sm->broken = 1;
        apfs_copy(sm->obj, obj, bytes);
        sm->last_xid = apfs_le64(obj + 16);
        for (c = 0; c < sm->g.chunks; c++) {
            sm_free(sm, sm->chunks[c].bitmap, sm->g.block_size);
            apfs_zero(&sm->chunks[c], sizeof(sm->chunks[c]));
        }
        apfs_zero(sm->cib_free, (size_t)sm->g.cibs * sizeof(*sm->cib_free));
        sm->free_blocks = 0;
        sm_layout(&sm->g, &o);
        rc = load_ring(sm, &o, buf);
        if (rc == APFS_ERR_OK)
            rc = load_cibs(sm, &o, buf, cab);
        if (rc == APFS_ERR_OK && apfs_le64(obj + 72) != sm->free_blocks)
            rc = APFS_ERR_CORRUPT;
        if (rc == APFS_ERR_OK)
            sm->broken = 0;
    }
    sm_free(sm, buf, sm->g.block_size);
    sm_free(sm, cab, sm->g.block_size);
    return rc;
}

int apfs_spaceman_queue_load(struct apfs_spaceman *sm, int pool, uint64_t xid, uint64_t paddr,
                             uint64_t count)
{
    struct sm_queue *q;
    uint64_t lo;
    uint64_t hi;

    if (sm == NULL || sm->in_txn || sm->broken)
        return APFS_ERR_INVAL;
    q = pool ? &sm->poolq : &sm->mainq;
    lo = pool ? sm->pool_start : sm->content_start;
    hi = pool ? sm->content_start : sm->g.blocks;
    if (xid == 0 || xid > sm->last_xid || count == 0 || paddr < lo || paddr >= hi ||
        count > hi - paddr)
        return APFS_ERR_CORRUPT;
    if (q->n > 0 && q->g[q->n - 1u].xid > xid)
        return APFS_ERR_CORRUPT;
    if (queue_overlaps(q, paddr, count))
        return APFS_ERR_CORRUPT;
    /* No container came near the node limits, and the records are held in memory. */
    if (apfs_sm_queue_tree_nodes(sm->g.block_size, q->runs) > 2u * APFS_SM_QUEUE_NODES_MAX)
        return APFS_ERR_UNSUPPORTED;
    /* The bits of a main-queue block are checked when it is released. */
    if (pool && (!bits_are(sm->pool_bits, paddr - lo, count, 1) ||
                 !bits_are(sm->pool_live, paddr - lo, count, 0)))
        return APFS_ERR_CORRUPT;
    return queue_add(sm, q, xid, paddr, count);
}

int apfs_spaceman_load_done(const struct apfs_spaceman *sm)
{
    if (sm == NULL || sm->broken)
        return APFS_ERR_INVAL;
    if (apfs_le64(sm->obj + 200) != sm->poolq.blocks ||
        apfs_le64(sm->obj + 240) != sm->mainq.blocks)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}
