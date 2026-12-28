/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/spaceman.h>

#define SM_NONE 0xffffu
#define SM_STRUCT_SIZE 2520u /* sm_struct_size: the arrays start here */
#define SM_CIB_HEADER 40u
#define SM_CHUNK_ENTRY 32u
#define SM_CAB_ENTRY 8u
#define SM_MAX_SM_BYTES 65536u
#define SM_POOL_MULTIPLIER 3u

struct sm_run {
    uint64_t paddr;
    uint64_t count;
};

struct sm_group {
    uint64_t xid;
    struct sm_run *runs;
    uint32_t nruns;
    uint32_t cap;
    uint64_t blocks;
};

struct sm_chunk {
    uint64_t xid;
    uint64_t address;
    uint32_t blocks;
    uint32_t free;
    uint8_t *bitmap;
    uint32_t bitmap_bytes;
    uint64_t bm_paddr;
    int dirty;
};

struct apfs_spaceman {
    struct apfs_host *host;
    struct apfs_sm_geom g;
    uint64_t fixed_end;
    uint64_t ring_start;
    uint64_t pool_start;
    uint64_t content_start;
    uint64_t reserve;
    struct sm_chunk *chunks;
    uint64_t free_blocks;
    struct sm_group *mainq;
    uint32_t nmain;
    uint32_t capmain;
    uint64_t main_blocks;
    uint8_t *pool_bitmap;
    uint32_t pool_bitmap_bytes;
    uint64_t pool_free;
    uint64_t pool_cursor;
    struct sm_group *poolq;
    uint32_t npool;
    uint32_t cappool;
    uint64_t pool_qblocks;
    uint16_t *ring_next; /* ring_slots entries */
    uint64_t *ring_xid;  /* one per block of a pool bitmap */
    uint16_t *ring_hold; /* ring block holding each bitmap block */
    uint16_t *cur_slots; /* ring blocks of the newest bitmap */
    uint32_t ring_slots;
    uint32_t ring_head;
    uint32_t ring_tail;
    uint64_t txn_xid;
    uint64_t last_xid;
    uint64_t cursor;
    int in_txn;
    uint32_t disk_cibs;
    uint64_t *cib_paddr;
    uint32_t disk_cabs;
    uint64_t *cab_paddr;
    int cib_dirty;
    uint16_t pool_node_limit;
    uint16_t main_node_limit;
};

static void zero_bytes(void *p, size_t n)
{
    uint8_t *b = p;
    size_t i;
    for (i = 0; i < n; i++)
        b[i] = 0;
}

static void copy_bytes(void *dst, const void *src, size_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    size_t i;
    for (i = 0; i < n; i++)
        d[i] = s[i];
}

static int bit_get(const uint8_t *b, uint32_t n)
{
    return (b[n >> 3] >> (n & 7u)) & 1;
}

static void bit_set(uint8_t *b, uint32_t n)
{
    b[n >> 3] |= (uint8_t)(1u << (n & 7u));
}

static void bit_clear(uint8_t *b, uint32_t n)
{
    b[n >> 3] = (uint8_t)(b[n >> 3] & ~(1u << (n & 7u)));
}

static uint32_t queue_nodes(uint64_t blocks, uint64_t per_leaf)
{
    uint64_t leaves = (blocks + per_leaf - 1u) / per_leaf;
    if (leaves == 2u)
        return 3u;
    if (leaves > APFS_SM_QUEUE_NODES_MAX)
        return APFS_SM_QUEUE_NODES_MAX;
    return (uint32_t)(leaves == 0u ? 1u : leaves);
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
    uint64_t gib;
    uint64_t records;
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
    gib = (1ull << 30) / block_size;
    if (gib == 0u)
        gib = 1u;
    records = blocks >= 4ull * gib ? 8u : blocks >= gib ? 16u : 32u;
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
    geom->pool_node_limit = queue_nodes(pool, (uint64_t)APFS_SM_LEAF_RECORDS * 8u);
    geom->main_node_limit = queue_nodes(blocks, (uint64_t)APFS_SM_LEAF_RECORDS * records);
    geom->sm_bytes = (uint32_t)sm_bytes;
    return APFS_ERR_OK;
}

static uint8_t *chunk_bitmap_make(struct apfs_spaceman *sm, struct sm_chunk *c)
{
    if (c->bitmap == NULL) {
        uint32_t bytes = (c->blocks + 7u) / 8u;
        uint8_t *b = sm->host->alloc(bytes);
        if (b == NULL)
            return NULL;
        zero_bytes(b, bytes);
        c->bitmap = b;
        c->bitmap_bytes = bytes;
    }
    return c->bitmap;
}

static struct sm_chunk *chunk_of(const struct apfs_spaceman *sm, uint64_t paddr)
{
    return &sm->chunks[paddr / sm->g.blocks_per_chunk];
}

static uint32_t chunk_offset(const struct apfs_spaceman *sm, uint64_t paddr)
{
    return (uint32_t)(paddr % sm->g.blocks_per_chunk);
}

static int block_is_free(const struct apfs_spaceman *sm, uint64_t paddr)
{
    const struct sm_chunk *c = chunk_of(sm, paddr);
    if (c->bitmap == NULL)
        return 1;
    return !bit_get(c->bitmap, chunk_offset(sm, paddr));
}

/* Sets or clears the bitmap bit of one block and adjusts the chunk's count. */
static int block_mark(struct apfs_spaceman *sm, uint64_t paddr, int allocated)
{
    struct sm_chunk *c;
    uint8_t *bm;
    uint32_t off;

    if (paddr >= sm->g.blocks)
        return APFS_ERR_BOUNDS;
    c = chunk_of(sm, paddr);
    off = chunk_offset(sm, paddr);
    bm = chunk_bitmap_make(sm, c);
    if (bm == NULL)
        return APFS_ERR_NOMEM;
    if (allocated) {
        if (bit_get(bm, off))
            return APFS_ERR_CORRUPT;
        bit_set(bm, off);
        c->free--;
    }
    else {
        if (!bit_get(bm, off))
            return APFS_ERR_CORRUPT;
        bit_clear(bm, off);
        c->free++;
    }
    c->xid = sm->txn_xid;
    c->dirty = 1;
    sm->cib_dirty = 1;
    return APFS_ERR_OK;
}

static int pbit_get(const struct apfs_spaceman *sm, uint64_t index)
{
    return bit_get(sm->pool_bitmap, (uint32_t)index);
}

static void pbit_set(struct apfs_spaceman *sm, uint64_t index)
{
    bit_set(sm->pool_bitmap, (uint32_t)index);
}

static void pbit_clear(struct apfs_spaceman *sm, uint64_t index)
{
    bit_clear(sm->pool_bitmap, (uint32_t)index);
}

static int grow_groups(struct apfs_spaceman *sm, struct sm_group **arr, uint32_t *cap,
                       uint32_t need)
{
    uint32_t ncap = *cap == 0u ? 4u : *cap;
    struct sm_group *g;

    while (ncap < need)
        ncap *= 2u;
    if (ncap == *cap)
        return APFS_ERR_OK;
    g = sm->host->alloc((size_t)ncap * sizeof(*g));
    if (g == NULL)
        return APFS_ERR_NOMEM;
    zero_bytes(g, (size_t)ncap * sizeof(*g));
    if (*arr != NULL) {
        copy_bytes(g, *arr, (size_t)*cap * sizeof(*g));
        sm->host->free(*arr, (size_t)*cap * sizeof(**arr));
    }
    *arr = g;
    *cap = ncap;
    return APFS_ERR_OK;
}

static void free_group(struct apfs_spaceman *sm, struct sm_group *grp)
{
    if (grp->runs != NULL) {
        sm->host->free(grp->runs, (size_t)grp->cap * sizeof(*grp->runs));
        grp->runs = NULL;
    }
    grp->nruns = 0;
    grp->cap = 0;
    grp->blocks = 0;
}

static int group_add_run(struct apfs_spaceman *sm, struct sm_group *grp, uint64_t paddr,
                         uint64_t count)
{
    uint32_t pos;
    uint32_t i;
    int left;
    int right;

    for (pos = 0; pos < grp->nruns && grp->runs[pos].paddr < paddr; pos++) {
    }
    if (pos > 0 && grp->runs[pos - 1].paddr + grp->runs[pos - 1].count > paddr)
        return APFS_ERR_CORRUPT;
    if (pos < grp->nruns && paddr + count > grp->runs[pos].paddr)
        return APFS_ERR_CORRUPT;
    left = pos > 0 && grp->runs[pos - 1].paddr + grp->runs[pos - 1].count == paddr;
    right = pos < grp->nruns && paddr + count == grp->runs[pos].paddr;
    if (left && right) {
        grp->runs[pos - 1].count += count + grp->runs[pos].count;
        for (i = pos + 1u; i < grp->nruns; i++)
            grp->runs[i - 1u] = grp->runs[i];
        grp->nruns--;
    }
    else if (left) {
        grp->runs[pos - 1].count += count;
    }
    else if (right) {
        grp->runs[pos].paddr = paddr;
        grp->runs[pos].count += count;
    }
    else {
        if (grp->nruns == grp->cap) {
            uint32_t ncap = grp->cap == 0u ? 4u : grp->cap * 2u;
            struct sm_run *r = sm->host->alloc((size_t)ncap * sizeof(*r));
            if (r == NULL)
                return APFS_ERR_NOMEM;
            if (grp->runs != NULL) {
                copy_bytes(r, grp->runs, (size_t)grp->cap * sizeof(*r));
                sm->host->free(grp->runs, (size_t)grp->cap * sizeof(*r));
            }
            grp->runs = r;
            grp->cap = ncap;
        }
        for (i = grp->nruns; i > pos; i--)
            grp->runs[i] = grp->runs[i - 1u];
        grp->runs[pos].paddr = paddr;
        grp->runs[pos].count = count;
        grp->nruns++;
    }
    grp->blocks += count;
    return APFS_ERR_OK;
}

static int queue_add(struct apfs_spaceman *sm, struct sm_group **arr, uint32_t *n, uint32_t *cap,
                     uint64_t paddr, uint64_t count)
{
    struct sm_group *grp;
    int rc;

    if (*n > 0 && (*arr)[*n - 1u].xid == sm->txn_xid) {
        return group_add_run(sm, &(*arr)[*n - 1u], paddr, count);
    }
    rc = grow_groups(sm, arr, cap, *n + 1u);
    if (rc != APFS_ERR_OK)
        return rc;
    grp = &(*arr)[*n];
    zero_bytes(grp, sizeof(*grp));
    grp->xid = sm->txn_xid;
    rc = group_add_run(sm, grp, paddr, count);
    if (rc != APFS_ERR_OK)
        return rc;
    (*n)++;
    return APFS_ERR_OK;
}

static void queue_drop_oldest(struct apfs_spaceman *sm, struct sm_group *arr, uint32_t *n)
{
    uint32_t i;
    free_group(sm, &arr[0]);
    for (i = 1u; i < *n; i++)
        arr[i - 1u] = arr[i];
    (*n)--;
    zero_bytes(&arr[*n], sizeof(arr[*n]));
}

static int queue_overlaps(const struct sm_group *groups, uint32_t ngroups, uint64_t paddr,
                          uint64_t count)
{
    uint32_t g;

    for (g = 0; g < ngroups; g++) {
        const struct sm_group *grp = &groups[g];
        uint32_t lo = 0;
        uint32_t hi = grp->nruns;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2u;
            if (grp->runs[mid].paddr + grp->runs[mid].count <= paddr)
                lo = mid + 1u;
            else
                hi = mid;
        }
        if (lo < grp->nruns && grp->runs[lo].paddr < paddr + count)
            return 1;
    }
    return 0;
}

static void release_main_oldest(struct apfs_spaceman *sm)
{
    struct sm_group *grp = &sm->mainq[0];
    uint32_t r;
    uint64_t i;

    for (r = 0; r < grp->nruns; r++) {
        for (i = 0; i < grp->runs[r].count; i++)
            (void)block_mark(sm, grp->runs[r].paddr + i, 0);
        sm->free_blocks += grp->runs[r].count;
    }
    sm->main_blocks -= grp->blocks;
    queue_drop_oldest(sm, sm->mainq, &sm->nmain);
}

static void release_pool_oldest(struct apfs_spaceman *sm)
{
    struct sm_group *grp = &sm->poolq[0];
    uint32_t r;
    uint64_t i;

    for (r = 0; r < grp->nruns; r++) {
        for (i = 0; i < grp->runs[r].count; i++)
            pbit_clear(sm, grp->runs[r].paddr + i - sm->pool_start);
    }
    sm->pool_free += grp->blocks;
    sm->pool_qblocks -= grp->blocks;
    queue_drop_oldest(sm, sm->poolq, &sm->npool);
}

int apfs_spaceman_create(struct apfs_host *host, uint32_t block_size, uint64_t blocks,
                         const struct apfs_spaceman_options *options, struct apfs_spaceman **out)
{
    struct apfs_spaceman *sm;
    struct apfs_sm_geom g;
    uint64_t i;
    uint64_t s;
    int rc;

    if (out == NULL)
        return APFS_ERR_INVAL;
    *out = NULL;
    if (host == NULL || options == NULL || host->alloc == NULL || host->free == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_sm_geometry(block_size, blocks, &g);
    if (rc != APFS_ERR_OK)
        return rc;
    if (options->fixed_end > blocks)
        return APFS_ERR_INVAL;
    sm = host->alloc(sizeof(*sm));
    if (sm == NULL)
        return APFS_ERR_NOMEM;
    zero_bytes(sm, sizeof(*sm));
    sm->host = host;
    sm->g = g;
    {
        uint64_t records = 32;
        uint64_t per_leaf;
        uint64_t leaves;

        if (blocks >= 4ull * 262144ull)
            records = 8;
        else if (blocks >= 262144ull)
            records = 16;
        per_leaf = 142ull * records;
        leaves = (blocks + per_leaf - 1u) / per_leaf;
        sm->main_node_limit = (uint16_t)(leaves > 512u ? 512u : leaves);
        per_leaf = 142ull * 8ull;
        leaves = (g.pool_blocks + per_leaf - 1u) / per_leaf;
        sm->pool_node_limit = (uint16_t)(leaves > 512u ? 512u : leaves);
    }
    sm->fixed_end = options->fixed_end;
    sm->ring_start = options->fixed_end;
    sm->pool_start = sm->ring_start + g.pool_bitmap_slots;
    sm->content_start = sm->pool_start + g.pool_blocks;
    sm->reserve = options->reserve;
    if (sm->content_start >= blocks) {
        host->free(sm, sizeof(*sm));
        return APFS_ERR_INVAL;
    }
    sm->chunks = host->alloc((size_t)g.chunks * sizeof(*sm->chunks));
    sm->pool_bitmap_bytes = (uint32_t)((g.pool_blocks + 7u) / 8u);
    sm->pool_bitmap = host->alloc(sm->pool_bitmap_bytes);
    sm->ring_slots = g.pool_bitmap_slots;
    sm->ring_next = host->alloc((size_t)sm->ring_slots * sizeof(*sm->ring_next));
    sm->ring_xid = host->alloc((size_t)g.pool_bitmap_blocks * sizeof(*sm->ring_xid));
    sm->ring_hold = host->alloc((size_t)g.pool_bitmap_blocks * sizeof(*sm->ring_hold));
    sm->cur_slots = host->alloc((size_t)g.pool_bitmap_blocks * sizeof(*sm->cur_slots));
    rc = grow_groups(sm, &sm->mainq, &sm->capmain, 4u);
    if (rc == APFS_ERR_OK)
        rc = grow_groups(sm, &sm->poolq, &sm->cappool, 4u);
    if (rc != APFS_ERR_OK || sm->chunks == NULL || sm->pool_bitmap == NULL ||
        sm->ring_next == NULL || sm->ring_xid == NULL || sm->ring_hold == NULL ||
        sm->cur_slots == NULL) {
        apfs_spaceman_destroy(sm);
        return APFS_ERR_NOMEM;
    }
    zero_bytes(sm->chunks, (size_t)g.chunks * sizeof(*sm->chunks));
    for (i = 0; i < g.chunks; i++) {
        struct sm_chunk *c = &sm->chunks[i];
        c->address = i * g.blocks_per_chunk;
        c->blocks = (uint32_t)(blocks - c->address < g.blocks_per_chunk ? blocks - c->address
                                                                        : g.blocks_per_chunk);
        c->free = c->blocks;
        c->xid = 0;
    }
    zero_bytes(sm->pool_bitmap, sm->pool_bitmap_bytes);
    /* Block 0, the checkpoint rings, the pool bitmap ring and the pool are
     * allocated from the start. */
    for (i = 0; i < sm->content_start; i++) {
        struct sm_chunk *c = chunk_of(sm, i);
        uint8_t *bm = chunk_bitmap_make(sm, c);
        if (bm == NULL) {
            apfs_spaceman_destroy(sm);
            return APFS_ERR_NOMEM;
        }
        bit_set(bm, chunk_offset(sm, i));
        c->free--;
    }
    sm->free_blocks = blocks - sm->content_start;
    sm->pool_free = g.pool_blocks;
    sm->pool_cursor = 0;
    sm->cursor = sm->content_start;
    s = g.pool_bitmap_blocks;
    for (i = 0; i < s; i++) {
        sm->cur_slots[i] = (uint16_t)i;
        sm->ring_hold[i] = (uint16_t)i;
        sm->ring_xid[i] = 0;
    }
    for (i = 0; i < sm->ring_slots; i++)
        sm->ring_next[i] = i + 1u < sm->ring_slots ? (uint16_t)(i + 1u) : (uint16_t)SM_NONE;
    sm->ring_head = (uint32_t)s;
    sm->ring_tail = sm->ring_slots - 1u;
    *out = sm;
    return APFS_ERR_OK;
}

void apfs_spaceman_destroy(struct apfs_spaceman *sm)
{
    struct apfs_host *host;
    uint32_t i;
    uint64_t c;

    if (sm == NULL)
        return;
    host = sm->host;
    if (sm->chunks != NULL) {
        for (c = 0; c < sm->g.chunks; c++) {
            if (sm->chunks[c].bitmap != NULL)
                host->free(sm->chunks[c].bitmap, sm->chunks[c].bitmap_bytes);
        }
        host->free(sm->chunks, (size_t)sm->g.chunks * sizeof(*sm->chunks));
    }
    for (i = 0; i < sm->nmain; i++)
        free_group(sm, &sm->mainq[i]);
    if (sm->mainq != NULL)
        host->free(sm->mainq, (size_t)sm->capmain * sizeof(*sm->mainq));
    for (i = 0; i < sm->npool; i++)
        free_group(sm, &sm->poolq[i]);
    if (sm->poolq != NULL)
        host->free(sm->poolq, (size_t)sm->cappool * sizeof(*sm->poolq));
    if (sm->pool_bitmap != NULL)
        host->free(sm->pool_bitmap, sm->pool_bitmap_bytes);
    if (sm->ring_next != NULL)
        host->free(sm->ring_next, (size_t)sm->ring_slots * sizeof(*sm->ring_next));
    if (sm->ring_xid != NULL)
        host->free(sm->ring_xid, (size_t)sm->g.pool_bitmap_blocks * sizeof(*sm->ring_xid));
    if (sm->ring_hold != NULL)
        host->free(sm->ring_hold, (size_t)sm->g.pool_bitmap_blocks * sizeof(*sm->ring_hold));
    if (sm->cur_slots != NULL)
        host->free(sm->cur_slots, (size_t)sm->g.pool_bitmap_blocks * sizeof(*sm->cur_slots));
    if (sm->cib_paddr != NULL)
        host->free(sm->cib_paddr, (size_t)sm->disk_cibs * sizeof(*sm->cib_paddr));
    if (sm->cab_paddr != NULL)
        host->free(sm->cab_paddr, (size_t)sm->disk_cabs * sizeof(*sm->cab_paddr));
    host->free(sm, sizeof(*sm));
}

int apfs_spaceman_begin(struct apfs_spaceman *sm, uint64_t xid)
{
    uint64_t queue;

    if (sm == NULL || sm->in_txn || xid == 0 || xid <= sm->last_xid)
        return APFS_ERR_INVAL;
    sm->txn_xid = xid;
    queue = sm->main_blocks;
    if (queue * APFS_SM_TRIGGER_DIV > sm->g.blocks) {
        while (sm->nmain > 0 && sm->main_blocks * APFS_SM_FLOOR_DIV > sm->g.blocks)
            release_main_oldest(sm);
    }
    while (sm->nmain > 0 && sm->mainq[0].xid + APFS_SM_AGE <= xid)
        release_main_oldest(sm);
    sm->in_txn = 1;
    return APFS_ERR_OK;
}

int apfs_spaceman_alloc(struct apfs_spaceman *sm, uint64_t count, int data, uint64_t *paddr)
{
    uint64_t total;
    uint64_t i;
    uint64_t run;
    uint64_t start = 0;
    uint64_t best_start = 0;
    uint64_t best_len = 0;
    uint64_t cursor;

    if (sm == NULL || paddr == NULL || !sm->in_txn || count == 0)
        return APFS_ERR_INVAL;
    total = sm->g.blocks;
    if (count > total - sm->content_start)
        return APFS_ERR_NOSPACE;
    if (count > sm->free_blocks)
        return APFS_ERR_NOSPACE;
    if (data && sm->free_blocks - count < sm->reserve)
        return APFS_ERR_NOSPACE;
    cursor = sm->cursor;
    if (cursor < sm->content_start || cursor >= total)
        cursor = sm->content_start;
    /* The moving position first, then the longest holes. */
    i = cursor;
    while (i + count <= total) {
        if (block_is_free(sm, i)) {
            run = 0;
            while (i + run < total && block_is_free(sm, i + run))
                run++;
            if (run >= count) {
                best_len = count;
                best_start = i;
                break;
            }
            i += run;
        }
        else {
            i++;
        }
    }
    if (best_len != count) {
        best_len = 0;
        i = sm->content_start;
        while (i < total) {
            if (block_is_free(sm, i)) {
                run = 0;
                while (i + run < total && block_is_free(sm, i + run))
                    run++;
                if (run >= count && run > best_len) {
                    best_len = run;
                    best_start = i;
                }
                i += run;
            }
            else {
                i++;
            }
        }
        if (best_len < count)
            return APFS_ERR_NOSPACE;
        start = best_start;
    }
    else {
        start = best_start;
    }
    for (i = 0; i < count; i++) {
        int rc = block_mark(sm, start + i, 1);
        if (rc != APFS_ERR_OK) {
            while (i > 0) {
                i--;
                (void)block_mark(sm, start + i, 0);
            }
            return rc;
        }
    }
    sm->free_blocks -= count;
    sm->cursor = start + count;
    if (sm->cursor >= total)
        sm->cursor = sm->content_start;
    *paddr = start;
    return APFS_ERR_OK;
}

int apfs_spaceman_free(struct apfs_spaceman *sm, uint64_t paddr, uint64_t count)
{
    uint64_t i;
    int rc;

    if (sm == NULL || !sm->in_txn || count == 0)
        return APFS_ERR_INVAL;
    if (paddr < sm->content_start || paddr > sm->g.blocks || count > sm->g.blocks - paddr)
        return APFS_ERR_BOUNDS;
    if (queue_overlaps(sm->mainq, sm->nmain, paddr, count))
        return APFS_ERR_CORRUPT;
    for (i = 0; i < count; i++) {
        if (block_is_free(sm, paddr + i))
            return APFS_ERR_CORRUPT;
    }
    rc = queue_add(sm, &sm->mainq, &sm->nmain, &sm->capmain, paddr, count);
    if (rc != APFS_ERR_OK)
        return rc;
    sm->main_blocks += count;
    return APFS_ERR_OK;
}

int apfs_spaceman_pool_alloc(struct apfs_spaceman *sm, uint32_t count, uint64_t *paddr)
{
    uint64_t total;
    uint64_t i;
    uint64_t idx;
    uint64_t run;
    uint64_t j;

    if (sm == NULL || paddr == NULL || !sm->in_txn || count == 0)
        return APFS_ERR_INVAL;
    total = sm->g.pool_blocks;
    for (;;) {
        if ((uint64_t)count <= sm->pool_free) {
            i = 0;
            while (i < total) {
                idx = (sm->pool_cursor + i) % total;
                if (!pbit_get(sm, idx)) {
                    run = 0;
                    while (idx + run < total && !pbit_get(sm, idx + run))
                        run++;
                    if (run >= count) {
                        for (j = 0; j < count; j++)
                            pbit_set(sm, idx + j);
                        sm->pool_free -= count;
                        sm->pool_cursor = (idx + count) % total;
                        *paddr = sm->pool_start + idx;
                        return APFS_ERR_OK;
                    }
                    i += run;
                }
                else {
                    i++;
                }
            }
        }
        if (sm->npool > 0 && sm->poolq[0].xid + APFS_SM_POOL_HOLD <= sm->txn_xid) {
            release_pool_oldest(sm);
            continue;
        }
        return APFS_ERR_NOSPACE;
    }
}

int apfs_spaceman_pool_free(struct apfs_spaceman *sm, uint64_t paddr, uint32_t count)
{
    uint64_t i;
    int rc;

    if (sm == NULL || !sm->in_txn || count == 0)
        return APFS_ERR_INVAL;
    if (paddr < sm->pool_start || paddr > sm->pool_start + sm->g.pool_blocks ||
        (uint64_t)count > sm->pool_start + sm->g.pool_blocks - paddr)
        return APFS_ERR_BOUNDS;
    if (queue_overlaps(sm->poolq, sm->npool, paddr, count))
        return APFS_ERR_CORRUPT;
    for (i = 0; i < count; i++) {
        if (!pbit_get(sm, paddr + i - sm->pool_start))
            return APFS_ERR_CORRUPT;
    }
    rc = queue_add(sm, &sm->poolq, &sm->npool, &sm->cappool, paddr, count);
    if (rc != APFS_ERR_OK)
        return rc;
    sm->pool_qblocks += count;
    return APFS_ERR_OK;
}

int apfs_spaceman_end(struct apfs_spaceman *sm, uint64_t *bitmap)
{
    uint32_t s;
    uint32_t i;
    uint16_t *news;

    if (sm == NULL || bitmap == NULL || !sm->in_txn)
        return APFS_ERR_INVAL;
    s = sm->g.pool_bitmap_blocks;
    news = sm->host->alloc((size_t)s * sizeof(*news));
    if (news == NULL)
        return APFS_ERR_NOMEM;
    /* Take s free ring blocks from the head. */
    for (i = 0; i < s; i++) {
        uint32_t slot = sm->ring_head;
        if (slot == SM_NONE || slot >= sm->ring_slots) {
            sm->host->free(news, (size_t)s * sizeof(*news));
            return APFS_ERR_CORRUPT;
        }
        news[i] = (uint16_t)slot;
        sm->ring_head = sm->ring_next[slot];
        sm->ring_next[slot] = SM_NONE;
    }
    /* The blocks of the previous bitmap go to the tail. */
    for (i = 0; i < s; i++) {
        uint16_t old = sm->cur_slots[i];
        sm->ring_next[sm->ring_tail] = old;
        sm->ring_next[old] = (uint16_t)SM_NONE;
        sm->ring_tail = old;
    }
    for (i = 0; i < s; i++) {
        sm->cur_slots[i] = news[i];
        sm->ring_hold[i] = news[i];
        sm->ring_xid[i] = sm->txn_xid;
        bitmap[i] = sm->ring_start + (uint64_t)news[i];
    }
    sm->host->free(news, (size_t)s * sizeof(*news));
    sm->last_xid = sm->txn_xid;
    sm->in_txn = 0;
    return APFS_ERR_OK;
}

int apfs_spaceman_counts(const struct apfs_spaceman *sm, struct apfs_sm_counts *out)
{
    if (sm == NULL || out == NULL)
        return APFS_ERR_INVAL;
    zero_bytes(out, sizeof(*out));
    out->blocks = sm->g.blocks;
    out->fixed_blocks = sm->content_start;
    out->content_start = sm->content_start;
    out->content_blocks = sm->g.blocks - sm->content_start;
    out->content_free = sm->free_blocks;
    out->content_allocated = out->content_blocks - sm->free_blocks;
    out->main_queue_blocks = sm->main_blocks;
    out->main_queue_xids = sm->nmain;
    out->oldest_main_xid = sm->nmain > 0 ? sm->mainq[0].xid : 0;
    out->pool_start = sm->pool_start;
    out->pool_blocks = sm->g.pool_blocks;
    out->pool_free = sm->pool_free;
    out->pool_allocated = sm->g.pool_blocks - sm->pool_free;
    out->pool_queue_blocks = sm->pool_qblocks;
    out->pool_queue_xids = sm->npool;
    out->oldest_pool_xid = sm->npool > 0 ? sm->poolq[0].xid : 0;
    out->pool_bitmap_start = sm->ring_start;
    out->pool_bitmap_blocks = sm->g.pool_bitmap_blocks;
    out->pool_bitmap_slots = sm->ring_slots;
    out->pool_bitmap_first_slot = sm->cur_slots[0];
    out->pool_bitmap_xid = sm->ring_xid[0];
    out->reserve = sm->reserve;
    return APFS_ERR_OK;
}

int apfs_spaceman_block_allocated(const struct apfs_spaceman *sm, uint64_t paddr)
{
    if (sm == NULL || paddr >= sm->g.blocks)
        return 0;
    return !block_is_free(sm, paddr);
}

int apfs_spaceman_pool_block_allocated(const struct apfs_spaceman *sm, uint64_t paddr)
{
    if (sm == NULL || paddr < sm->pool_start || paddr >= sm->pool_start + sm->g.pool_blocks)
        return 0;
    return pbit_get(sm, paddr - sm->pool_start);
}

const uint8_t *apfs_spaceman_chunk_bitmap(const struct apfs_spaceman *sm, uint32_t chunk,
                                          uint32_t *bytes_out)
{
    if (bytes_out != NULL)
        *bytes_out = 0;
    if (sm == NULL || chunk >= sm->g.chunks)
        return NULL;
    if (bytes_out != NULL)
        *bytes_out = sm->chunks[chunk].bitmap_bytes;
    return sm->chunks[chunk].bitmap;
}

struct sm_check_run {
    uint64_t paddr;
    uint64_t count;
};

static void sift_down(struct sm_check_run *a, uint32_t n, uint32_t i)
{
    for (;;) {
        uint32_t l = 2u * i + 1u;
        uint32_t r = l + 1u;
        uint32_t big = i;
        struct sm_check_run t;
        if (l < n && a[l].paddr > a[big].paddr)
            big = l;
        if (r < n && a[r].paddr > a[big].paddr)
            big = r;
        if (big == i)
            return;
        t = a[i];
        a[i] = a[big];
        a[big] = t;
        i = big;
    }
}

static void sort_check_runs(struct sm_check_run *a, uint32_t n)
{
    uint32_t i;
    struct sm_check_run t;
    if (n < 2u)
        return;
    for (i = n / 2u; i > 0u; i--)
        sift_down(a, n, i - 1u);
    for (i = n - 1u; i > 0u; i--) {
        t = a[0];
        a[0] = a[i];
        a[i] = t;
        sift_down(a, i, 0);
    }
}

static int check_queue(const struct apfs_spaceman *sm, const struct sm_group *groups, uint32_t n,
                       uint32_t cap, uint64_t low, uint64_t high, uint64_t bitmap_base, int pool,
                       uint64_t expect_blocks)
{
    struct sm_check_run *all;
    uint64_t total = 0;
    uint32_t nruns = 0;
    uint32_t g;
    uint32_t r;
    uint32_t k;

    uint32_t an;

    if (n > cap)
        return APFS_ERR_CORRUPT;
    for (g = 0; g < n; g++)
        nruns += groups[g].nruns;
    an = nruns == 0u ? 1u : nruns;
    all = sm->host->alloc((size_t)an * sizeof(*all));
    if (all == NULL)
        return APFS_ERR_NOMEM;
    k = 0;
    for (g = 0; g < n; g++) {
        const struct sm_group *grp = &groups[g];
        uint64_t sum = 0;
        if (g > 0 && grp->xid <= groups[g - 1u].xid) {
            sm->host->free(all, (size_t)an * sizeof(*all));
            return APFS_ERR_CORRUPT;
        }
        for (r = 0; r < grp->nruns; r++) {
            uint64_t start = grp->runs[r].paddr;
            uint64_t count = grp->runs[r].count;
            if (count == 0 || start < low || start > high || count > high - start) {
                sm->host->free(all, (size_t)an * sizeof(*all));
                return APFS_ERR_CORRUPT;
            }
            all[k].paddr = start;
            all[k].count = count;
            k++;
            sum += count;
        }
        if (sum != grp->blocks) {
            sm->host->free(all, (size_t)an * sizeof(*all));
            return APFS_ERR_CORRUPT;
        }
        total += sum;
    }
    sort_check_runs(all, nruns);
    for (k = 0; k < nruns; k++) {
        uint64_t start = all[k].paddr;
        uint64_t count = all[k].count;
        uint64_t i;
        if (k > 0 && start < all[k - 1u].paddr + all[k - 1u].count) {
            sm->host->free(all, (size_t)an * sizeof(*all));
            return APFS_ERR_CORRUPT;
        }
        for (i = 0; i < count; i++) {
            if (pool) {
                if (!pbit_get(sm, start + i - sm->pool_start)) {
                    sm->host->free(all, (size_t)an * sizeof(*all));
                    return APFS_ERR_CORRUPT;
                }
            }
            else if (block_is_free(sm, start + i - bitmap_base)) {
                sm->host->free(all, (size_t)an * sizeof(*all));
                return APFS_ERR_CORRUPT;
            }
        }
    }
    sm->host->free(all, (size_t)an * sizeof(*all));
    if (total != expect_blocks)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

int apfs_spaceman_check(const struct apfs_spaceman *sm)
{
    uint64_t zeros = 0;
    uint64_t i;
    uint64_t used;
    uint32_t c;
    uint32_t pfree = 0;
    uint32_t steps = 0;
    int rc;

    if (sm == NULL)
        return APFS_ERR_INVAL;
    for (c = 0; c < sm->g.chunks; c++) {
        const struct sm_chunk *ch = &sm->chunks[c];
        uint64_t ones = 0;
        if (ch->bitmap == NULL) {
            if (ch->free != ch->blocks)
                return APFS_ERR_CORRUPT;
            zeros += ch->blocks;
            continue;
        }
        for (i = 0; i < ch->blocks; i++)
            ones += (uint64_t)bit_get(ch->bitmap, (uint32_t)i);
        if (ch->blocks - ones != ch->free)
            return APFS_ERR_CORRUPT;
        zeros += ch->free;
    }
    if (zeros != sm->free_blocks)
        return APFS_ERR_CORRUPT;
    for (i = 0; i < sm->g.blocks && i < sm->content_start; i++) {
        if (block_is_free(sm, i))
            return APFS_ERR_CORRUPT;
    }
    used = sm->g.blocks - sm->content_start - sm->free_blocks;
    if (used < sm->main_blocks)
        return APFS_ERR_CORRUPT;
    rc = check_queue(sm, sm->mainq, sm->nmain, sm->capmain, sm->content_start, sm->g.blocks, 0, 0,
                     sm->main_blocks);
    if (rc != APFS_ERR_OK)
        return rc;
    for (i = 0; i < sm->g.pool_blocks; i++)
        pfree += (uint32_t)(1u - (uint32_t)pbit_get(sm, i));
    if (pfree != sm->pool_free)
        return APFS_ERR_CORRUPT;
    if (sm->g.pool_blocks - sm->pool_free < sm->pool_qblocks)
        return APFS_ERR_CORRUPT;
    rc = check_queue(sm, sm->poolq, sm->npool, sm->cappool, sm->pool_start,
                     sm->pool_start + sm->g.pool_blocks, sm->pool_start, 1, sm->pool_qblocks);
    if (rc != APFS_ERR_OK)
        return rc;
    /* The ring: a path of distinct slots ending at SM_NONE holds every slot
     * except the newest bitmap's, and none of those. */
    for (c = 0; c < sm->g.pool_bitmap_blocks; c++) {
        if (sm->cur_slots[c] >= sm->ring_slots)
            return APFS_ERR_CORRUPT;
    }
    i = sm->ring_head;
    while (i != SM_NONE) {
        const uint16_t *cur = sm->cur_slots;
        uint32_t k;
        if (i >= sm->ring_slots || steps >= sm->ring_slots)
            return APFS_ERR_CORRUPT;
        for (k = 0; k < sm->g.pool_bitmap_blocks; k++) {
            if (cur[k] == i)
                return APFS_ERR_CORRUPT;
        }
        steps++;
        i = sm->ring_next[i];
    }
    if (steps != sm->ring_slots - sm->g.pool_bitmap_blocks)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

/* ---- on-disk space manager ---- */

#define SM_ARRAYS_OFF 2520u
#define SM_CIB_HDR 40u

static void sm_st16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)(v >> 8);
}

static void sm_st32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)(v >> 24);
}

static void sm_st64(uint8_t *p, uint64_t v)
{
    sm_st32(p, (uint32_t)(v & 0xffffffffu));
    sm_st32(p + 4, (uint32_t)(v >> 32));
}

static uint16_t sm_ld16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static uint32_t sm_ld32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t sm_ld64(const uint8_t *p)
{
    return (uint64_t)sm_ld32(p) | ((uint64_t)sm_ld32(p + 4) << 32);
}

/* Offsets of the four trailing arrays of a spaceman_phys object. */
static int sm_layout_offsets(const struct apfs_sm_geom *g, uint64_t *xid_off, uint64_t *bm_off,
                             uint64_t *next_off, uint64_t *addr_off, uint64_t *total)
{
    uint64_t s = g->pool_bitmap_blocks;
    uint64_t xo = SM_ARRAYS_OFF;
    uint64_t bo = xo + 8u * s;
    uint64_t no = bo + (((2u * s) + 7u) & ~7ull);
    uint64_t ao = no + 32u * s;
    uint64_t naddr = g->cabs != 0u ? g->cabs : g->cibs;

    if (xo + 8u * s > g->sm_bytes || bo > g->sm_bytes || no > g->sm_bytes ||
        ao + 8u * naddr > g->sm_bytes || ao < no + 32u * s)
        return APFS_ERR_CORRUPT;
    *xid_off = xo;
    *bm_off = bo;
    *next_off = no;
    *addr_off = ao;
    *total = ao + 8u * naddr;
    return APFS_ERR_OK;
}

int apfs_spaceman_queue_load(struct apfs_spaceman *sm, int pool, uint64_t xid, uint64_t paddr,
                             uint64_t count)
{
    struct sm_group **arr = pool ? &sm->poolq : &sm->mainq;
    uint32_t *n = pool ? &sm->npool : &sm->nmain;
    uint32_t *cap = pool ? &sm->cappool : &sm->capmain;
    uint64_t lo = pool ? sm->pool_start : sm->content_start;
    uint64_t hi = pool ? sm->pool_start + sm->g.pool_blocks : sm->g.blocks;
    struct sm_group *grp;
    uint64_t i;
    int rc;

    if (sm == NULL || xid == 0 || count == 0 || paddr < lo || paddr + count > hi ||
        count > hi - paddr)
        return APFS_ERR_CORRUPT;
    if (queue_overlaps(arr[0], *n, paddr, count))
        return APFS_ERR_CORRUPT;
    for (i = 0; i < count; i++) {
        if (pool) {
            if (!pbit_get(sm, paddr + i - sm->pool_start))
                return APFS_ERR_CORRUPT;
        }
        else {
            if (block_is_free(sm, paddr + i))
                return APFS_ERR_CORRUPT;
        }
    }
    if (*n > 0 && (*arr)[*n - 1u].xid == xid) {
        grp = &(*arr)[*n - 1u];
    }
    else {
        if (*n > 0 && (*arr)[*n - 1u].xid > xid)
            return APFS_ERR_CORRUPT;
        rc = grow_groups(sm, arr, cap, *n + 1u);
        if (rc != APFS_ERR_OK)
            return rc;
        grp = &(*arr)[*n];
        zero_bytes(grp, sizeof(*grp));
        grp->xid = xid;
        (*n)++;
    }
    rc = group_add_run(sm, grp, paddr, count);
    if (rc != APFS_ERR_OK)
        return rc;
    if (pool)
        sm->pool_qblocks += count;
    else
        sm->main_blocks += count;
    return APFS_ERR_OK;
}

int apfs_spaceman_queue_walk(const struct apfs_spaceman *sm, int pool, apfs_sm_run_cb cb, void *arg)
{
    const struct sm_group *arr;
    uint32_t n;
    uint32_t i;
    uint32_t j;

    if (sm == NULL || cb == NULL)
        return APFS_ERR_INVAL;
    arr = pool ? sm->poolq : sm->mainq;
    n = pool ? sm->npool : sm->nmain;
    for (i = 0; i < n; i++) {
        for (j = 0; j < arr[i].nruns; j++) {
            int rc = cb(arg, arr[i].xid, arr[i].runs[j].paddr, arr[i].runs[j].count);
            if (rc != APFS_ERR_OK)
                return rc;
        }
    }
    return APFS_ERR_OK;
}

int apfs_spaceman_queue_blocks(const struct apfs_spaceman *sm, int pool, uint64_t *blocks)
{
    if (sm == NULL || blocks == NULL)
        return APFS_ERR_INVAL;
    *blocks = pool ? sm->pool_qblocks : sm->main_blocks;
    return APFS_ERR_OK;
}

static int sm_write_block(struct apfs_spaceman *sm, uint64_t paddr, const uint8_t *buf)
{
    if (sm->host->write_blocks(sm->host->dev, paddr, 1, (void *)(uintptr_t)buf) != 0)
        return APFS_ERR_IO;
    return APFS_ERR_OK;
}

static int sm_write_cib(struct apfs_spaceman *sm, uint32_t index, uint64_t xid, uint64_t *out)
{
    const uint32_t bs = sm->g.block_size;
    const uint32_t per_cib = sm->g.chunks_per_cib;
    uint64_t first = (uint64_t)index * per_cib;
    uint32_t count = (uint32_t)((sm->g.chunks - first < per_cib) ? sm->g.chunks - first : per_cib);
    uint64_t paddr = 0;
    uint8_t *buf;
    uint32_t j;
    int rc;

    rc = apfs_spaceman_pool_alloc(sm, 1, &paddr);
    if (rc != APFS_ERR_OK)
        return rc;
    buf = sm->host->alloc(bs);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    zero_bytes(buf, bs);
    sm_st64(buf + 8, paddr);
    sm_st64(buf + 16, xid);
    sm_st32(buf + 24, APFS_OBJ_PHYSICAL | APFS_TYPE_SPACEMAN_CIB);
    sm_st32(buf + 32, index);
    sm_st32(buf + 36, count);
    for (j = 0; j < count; j++) {
        const struct sm_chunk *c = &sm->chunks[first + j];
        uint8_t *e = buf + SM_CIB_HDR + (size_t)j * SM_CHUNK_ENTRY;

        sm_st64(e, c->xid != 0 ? c->xid : xid);
        sm_st64(e + 8, c->address);
        sm_st32(e + 16, c->blocks);
        sm_st32(e + 20, c->free);
        sm_st64(e + 24, c->bm_paddr);
    }
    sm_st64(buf, apfs_fletcher64(buf, bs));
    rc = sm_write_block(sm, paddr, buf);
    sm->host->free(buf, bs);
    if (rc != APFS_ERR_OK)
        return rc;
    *out = paddr;
    return APFS_ERR_OK;
}

int apfs_spaceman_finish(struct apfs_spaceman *sm, uint64_t xid, uint8_t **obj, uint32_t *bytes)
{
    const struct apfs_sm_geom *g;
    uint32_t bs;
    uint32_t s;
    uint32_t ci;
    uint32_t k;
    uint32_t cab;
    uint64_t off_xid = 0;
    uint64_t off_bm = 0;
    uint64_t off_next = 0;
    uint64_t off_addr = 0;
    uint64_t total = 0;
    uint64_t *ring_blocks = NULL;
    uint64_t *newcab = NULL;
    uint64_t *newcib = NULL;
    uint8_t *out = NULL;
    uint8_t *buf = NULL;
    int rc;

    if (obj == NULL || bytes == NULL)
        return APFS_ERR_INVAL;
    *obj = NULL;
    *bytes = 0;
    if (sm == NULL || !sm->in_txn || sm->txn_xid != xid)
        return APFS_ERR_INVAL;
    g = &sm->g;
    bs = g->block_size;
    s = g->pool_bitmap_blocks;
    rc = sm_layout_offsets(g, &off_xid, &off_bm, &off_next, &off_addr, &total);
    if (rc != APFS_ERR_OK)
        return rc;
    if (total > g->sm_bytes || g->sm_bytes > SM_MAX_SM_BYTES)
        return APFS_ERR_CORRUPT;
    buf = sm->host->alloc(bs);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    /* Copy-on-write the chunk bitmaps that changed. */
    for (ci = 0; ci < g->chunks; ci++) {
        struct sm_chunk *c = &sm->chunks[ci];
        uint64_t np = 0;
        uint64_t old;

        if (c->bitmap == NULL) {
            c->bm_paddr = 0;
            continue;
        }
        if (c->bm_paddr != 0 && !c->dirty && c->xid != 0)
            continue;
        rc = apfs_spaceman_pool_alloc(sm, 1, &np);
        if (rc != APFS_ERR_OK)
            goto out;
        zero_bytes(buf, bs);
        copy_bytes(buf, c->bitmap, c->bitmap_bytes);
        rc = sm_write_block(sm, np, buf);
        if (rc != APFS_ERR_OK)
            goto out;
        old = c->bm_paddr;
        if (old != 0) {
            rc = apfs_spaceman_pool_free(sm, old, 1);
            if (rc != APFS_ERR_OK)
                goto out;
        }
        if (c->xid == 0)
            c->xid = xid;
        c->bm_paddr = np;
        c->dirty = 0;
    }
    /* Copy-on-write the CIBs (and CABs) if any chunk record changed. */
    if (sm->disk_cibs != g->cibs || sm->disk_cabs != g->cabs || sm->cib_dirty ||
        sm->disk_cibs == 0) {
        newcib = sm->host->alloc((size_t)g->cibs * sizeof(*newcib));
        if (newcib == NULL) {
            rc = APFS_ERR_NOMEM;
            goto out;
        }
        zero_bytes(newcib, (size_t)g->cibs * sizeof(*newcib));
        for (ci = 0; ci < g->cibs; ci++) {
            rc = sm_write_cib(sm, ci, xid, &newcib[ci]);
            if (rc != APFS_ERR_OK)
                goto out;
        }
        if (g->cabs != 0) {
            newcab = sm->host->alloc((size_t)g->cabs * sizeof(*newcab));
            if (newcab == NULL) {
                rc = APFS_ERR_NOMEM;
                goto out;
            }
            zero_bytes(newcab, (size_t)g->cabs * sizeof(*newcab));
            for (cab = 0; cab < g->cabs; cab++) {
                uint32_t first = cab * g->cibs_per_cab;
                uint32_t n = (uint32_t)((g->cibs - first < g->cibs_per_cab) ? g->cibs - first
                                                                            : g->cibs_per_cab);
                uint64_t np = 0;

                rc = apfs_spaceman_pool_alloc(sm, 1, &np);
                if (rc != APFS_ERR_OK)
                    goto out;
                zero_bytes(buf, bs);
                sm_st64(buf + 8, np);
                sm_st64(buf + 16, xid);
                sm_st32(buf + 24, APFS_OBJ_PHYSICAL | APFS_TYPE_SPACEMAN_CAB);
                sm_st32(buf + 32, cab);
                sm_st32(buf + 36, n);
                for (k = 0; k < n; k++)
                    sm_st64(buf + SM_CIB_HDR + (size_t)k * SM_CAB_ENTRY, newcib[first + k]);
                sm_st64(buf, apfs_fletcher64(buf, bs));
                rc = sm_write_block(sm, np, buf);
                if (rc != APFS_ERR_OK)
                    goto out;
                newcab[cab] = np;
            }
        }
        /* Free the blocks the previous checkpoint named, once the new ones
         * are on disk. */
        for (ci = 0; ci < sm->disk_cibs && ci < g->cibs; ci++) {
            if (sm->cib_paddr != NULL && sm->cib_paddr[ci] != 0) {
                rc = apfs_spaceman_pool_free(sm, sm->cib_paddr[ci], 1);
                if (rc != APFS_ERR_OK)
                    goto out;
            }
        }
        for (cab = 0; cab < sm->disk_cabs && cab < g->cabs; cab++) {
            if (sm->cab_paddr != NULL && sm->cab_paddr[cab] != 0) {
                rc = apfs_spaceman_pool_free(sm, sm->cab_paddr[cab], 1);
                if (rc != APFS_ERR_OK)
                    goto out;
            }
        }
        if (sm->cib_paddr != NULL)
            sm->host->free(sm->cib_paddr, (size_t)sm->disk_cibs * sizeof(*sm->cib_paddr));
        if (sm->cab_paddr != NULL)
            sm->host->free(sm->cab_paddr, (size_t)sm->disk_cabs * sizeof(*sm->cab_paddr));
        sm->cib_paddr = newcib;
        sm->disk_cibs = g->cibs;
        newcib = NULL;
        sm->cab_paddr = newcab;
        sm->disk_cabs = g->cabs;
        newcab = NULL;
        sm->cib_dirty = 0;
    }
    /* Rotate the pool bitmap ring and write the bitmap into the new slot(s). */
    ring_blocks = sm->host->alloc((size_t)s * sizeof(*ring_blocks));
    if (ring_blocks == NULL) {
        rc = APFS_ERR_NOMEM;
        goto out;
    }
    rc = apfs_spaceman_end(sm, ring_blocks);
    if (rc != APFS_ERR_OK)
        goto out;
    for (k = 0; k < s; k++) {
        uint64_t src = (uint64_t)k * bs;
        uint32_t n = 0;

        zero_bytes(buf, bs);
        if (src < sm->pool_bitmap_bytes) {
            n = (uint32_t)(sm->pool_bitmap_bytes - src < bs ? sm->pool_bitmap_bytes - src : bs);
            copy_bytes(buf, sm->pool_bitmap + src, n);
        }
        rc = sm_write_block(sm, ring_blocks[k], buf);
        if (rc != APFS_ERR_OK)
            goto out;
    }
    out = sm->host->alloc(g->sm_bytes);
    if (out == NULL) {
        rc = APFS_ERR_NOMEM;
        goto out;
    }
    zero_bytes(out, g->sm_bytes);
    sm_st64(out + 8, APFS_OID_SPACEMAN);
    sm_st64(out + 16, xid);
    sm_st32(out + 24, APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN);
    sm_st32(out + 32, bs);
    sm_st32(out + 36, g->blocks_per_chunk);
    sm_st32(out + 40, g->chunks_per_cib);
    sm_st32(out + 44, g->cibs_per_cab);
    /* sm_dev[0] */
    sm_st64(out + 48, g->blocks);
    sm_st64(out + 56, g->chunks);
    sm_st32(out + 64, g->cibs);
    sm_st32(out + 68, g->cabs);
    sm_st64(out + 72, sm->free_blocks);
    sm_st32(out + 80, (uint32_t)off_addr);
    /* sm_dev[1]: no Fusion device; its address offset follows the CIBs. */
    sm_st32(out + 96 + 32, (uint32_t)(off_addr + 8u * g->cibs));
    sm_st32(out + 144, 1); /* SM_FLAG_VERSIONED */
    sm_st32(out + 148, APFS_SM_POOL_BITMAP_SLOTS);
    sm_st64(out + 152, g->pool_blocks);
    sm_st32(out + 160, s);
    sm_st32(out + 164, g->pool_bitmap_slots);
    sm_st64(out + 168, sm->ring_start);
    sm_st64(out + 176, sm->pool_start);
    /* sm_fq: pool queue, main queue, then the unused tier-2 queue. */
    sm_st64(out + 200, sm->pool_qblocks);
    sm_st64(out + 208, APFS_OID_POOL_QUEUE);
    sm_st64(out + 216, sm->npool > 0 ? sm->poolq[0].xid : 0);
    sm_st16(out + 224, sm->pool_node_limit);
    sm_st64(out + 240, sm->main_blocks);
    sm_st64(out + 248, APFS_OID_MAIN_QUEUE);
    sm_st64(out + 256, sm->nmain > 0 ? sm->mainq[0].xid : 0);
    sm_st16(out + 264, sm->main_node_limit);
    sm_st16(out + 320, (uint16_t)sm->ring_head);
    sm_st16(out + 322, (uint16_t)sm->ring_tail);
    sm_st32(out + 324, (uint32_t)off_xid);
    sm_st32(out + 328, (uint32_t)off_bm);
    sm_st32(out + 332, (uint32_t)off_next);
    sm_st32(out + 336, 1);
    sm_st32(out + 340, SM_ARRAYS_OFF);
    for (k = 0; k < s; k++) {
        sm_st64(out + off_xid + 8u * k, sm->ring_xid[k]);
        sm_st16(out + off_bm + 2u * k, sm->cur_slots[k]);
    }
    for (k = 0; k < sm->ring_slots; k++)
        sm_st16(out + off_next + 2u * k, sm->ring_next[k]);
    for (k = 0; k < (g->cabs != 0u ? g->cabs : g->cibs); k++) {
        uint64_t addr = 0;
        if (g->cabs != 0u) {
            if (sm->cab_paddr != NULL)
                addr = sm->cab_paddr[k];
        }
        else if (sm->cib_paddr != NULL) {
            addr = sm->cib_paddr[k];
        }
        sm_st64(out + off_addr + 8u * k, addr);
    }
    sm_st64(out, apfs_fletcher64(out, g->sm_bytes));
    *obj = out;
    *bytes = g->sm_bytes;
    out = NULL;
    rc = APFS_ERR_OK;
out:
    if (buf != NULL)
        sm->host->free(buf, bs);
    if (newcib != NULL)
        sm->host->free(newcib, (size_t)g->cibs * sizeof(*newcib));
    if (newcab != NULL)
        sm->host->free(newcab, (size_t)g->cabs * sizeof(*newcab));
    if (ring_blocks != NULL)
        sm->host->free(ring_blocks, (size_t)s * sizeof(*ring_blocks));
    if (out != NULL)
        sm->host->free(out, g->sm_bytes);
    return rc;
}

static int sm_load_cib(struct apfs_spaceman *sm, uint32_t index, uint64_t paddr)
{
    const uint32_t bs = sm->g.block_size;
    const uint32_t per_cib = sm->g.chunks_per_cib;
    uint64_t first = (uint64_t)index * per_cib;
    uint32_t count = (uint32_t)((sm->g.chunks - first < per_cib) ? sm->g.chunks - first : per_cib);
    uint8_t *buf;
    uint8_t *bmbuf;
    uint32_t j;
    int rc;

    buf = sm->host->alloc(bs);
    bmbuf = sm->host->alloc(bs);
    if (buf == NULL || bmbuf == NULL) {
        if (buf != NULL)
            sm->host->free(buf, bs);
        if (bmbuf != NULL)
            sm->host->free(bmbuf, bs);
        return APFS_ERR_NOMEM;
    }
    if (sm->host->read_blocks(sm->host->dev, paddr, 1, buf) != 0) {
        sm->host->free(buf, bs);
        sm->host->free(bmbuf, bs);
        return APFS_ERR_IO;
    }
    if (apfs_obj_verify(buf, bs) != APFS_ERR_OK || sm_ld64(buf + 8) != paddr ||
        (sm_ld32(buf + 24) & (APFS_OBJ_FLAGS_MASK | APFS_OBJ_TYPE_MASK)) !=
            (APFS_OBJ_PHYSICAL | APFS_TYPE_SPACEMAN_CIB) ||
        sm_ld32(buf + 32) != index || sm_ld32(buf + 36) != count) {
        sm->host->free(buf, bs);
        sm->host->free(bmbuf, bs);
        return APFS_ERR_CORRUPT;
    }
    for (j = 0; j < count; j++) {
        const uint8_t *e = buf + SM_CIB_HDR + (size_t)j * SM_CHUNK_ENTRY;
        struct sm_chunk *c = &sm->chunks[first + j];
        uint64_t xid = sm_ld64(e);
        uint64_t bm = sm_ld64(e + 24);
        uint32_t blocks = sm_ld32(e + 16);
        uint32_t freeb = sm_ld32(e + 20);

        if (xid == 0 || sm_ld64(e + 8) != c->address || blocks != c->blocks || freeb > blocks) {
            sm->host->free(buf, bs);
            sm->host->free(bmbuf, bs);
            return APFS_ERR_CORRUPT;
        }
        c->xid = xid;
        c->free = freeb;
        if (bm != 0) {
            uint8_t *bits = chunk_bitmap_make(sm, c);
            if (bits == NULL) {
                sm->host->free(buf, bs);
                sm->host->free(bmbuf, bs);
                return APFS_ERR_NOMEM;
            }
            if (bm < sm->pool_start || bm >= sm->pool_start + sm->g.pool_blocks ||
                sm->host->read_blocks(sm->host->dev, bm, 1, bmbuf) != 0) {
                sm->host->free(buf, bs);
                sm->host->free(bmbuf, bs);
                return APFS_ERR_CORRUPT;
            }
            copy_bytes(bits, bmbuf, c->bitmap_bytes < bs ? c->bitmap_bytes : bs);
            c->bm_paddr = bm;
        }
        else if (freeb != blocks) {
            sm->host->free(buf, bs);
            sm->host->free(bmbuf, bs);
            return APFS_ERR_CORRUPT;
        }
        c->dirty = 0;
    }
    sm->host->free(buf, bs);
    sm->host->free(bmbuf, bs);
    rc = APFS_ERR_OK;
    return rc;
}

int apfs_spaceman_load(struct apfs_spaceman *sm, const uint8_t *obj, uint32_t bytes)
{
    const struct apfs_sm_geom *g;
    uint32_t bs;
    uint32_t s;
    uint32_t ci;
    uint32_t cab;
    uint32_t k;
    uint64_t off_xid = 0;
    uint64_t off_bm = 0;
    uint64_t off_next = 0;
    uint64_t off_addr = 0;
    uint64_t total = 0;
    uint64_t freeb = 0;
    uint64_t pool_free = 0;
    uint8_t *buf = NULL;
    int rc;

    if (sm == NULL || obj == NULL)
        return APFS_ERR_INVAL;
    g = &sm->g;
    bs = g->block_size;
    s = g->pool_bitmap_blocks;
    if (bytes != g->sm_bytes || bytes > SM_MAX_SM_BYTES)
        return APFS_ERR_INVAL;
    if (apfs_obj_verify(obj, bytes) != APFS_ERR_OK || sm_ld64(obj + 8) != APFS_OID_SPACEMAN ||
        (sm_ld32(obj + 24) & (APFS_OBJ_FLAGS_MASK | APFS_OBJ_TYPE_MASK)) !=
            (APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN) ||
        sm_ld32(obj + 32) != bs || sm_ld32(obj + 36) != g->blocks_per_chunk ||
        sm_ld32(obj + 40) != g->chunks_per_cib || sm_ld32(obj + 44) != g->cibs_per_cab ||
        sm_ld64(obj + 48) != g->blocks || sm_ld64(obj + 56) != g->chunks ||
        sm_ld32(obj + 64) != g->cibs || sm_ld32(obj + 68) != g->cabs)
        return APFS_ERR_CORRUPT;
    rc = sm_layout_offsets(g, &off_xid, &off_bm, &off_next, &off_addr, &total);
    if (rc != APFS_ERR_OK)
        return rc;
    if (total > g->sm_bytes || sm_ld32(obj + 324) != (uint32_t)off_xid ||
        sm_ld32(obj + 328) != (uint32_t)off_bm || sm_ld32(obj + 332) != (uint32_t)off_next ||
        sm_ld32(obj + 80) != (uint32_t)off_addr || sm_ld32(obj + 336) != 1 ||
        sm_ld32(obj + 340) != SM_ARRAYS_OFF || sm_ld32(obj + 144) != 1 ||
        sm_ld32(obj + 148) != APFS_SM_POOL_BITMAP_SLOTS || sm_ld64(obj + 152) != g->pool_blocks ||
        sm_ld32(obj + 160) != s || sm_ld32(obj + 164) != g->pool_bitmap_slots ||
        sm_ld64(obj + 168) != sm->ring_start || sm_ld64(obj + 176) != sm->pool_start)
        return APFS_ERR_CORRUPT;
    /* Ring bookkeeping and newest bitmap slot(s). */
    for (k = 0; k < s; k++) {
        uint16_t slot = sm_ld16(obj + off_bm + 2u * k);
        if (slot >= sm->ring_slots)
            return APFS_ERR_CORRUPT;
        sm->cur_slots[k] = slot;
        sm->ring_hold[k] = slot;
        sm->ring_xid[k] = sm_ld64(obj + off_xid + 8u * k);
    }
    if (sm->ring_xid[0] == 0)
        return APFS_ERR_CORRUPT;
    sm->last_xid = sm->ring_xid[0];
    for (k = 0; k < sm->ring_slots; k++) {
        uint16_t nx = sm_ld16(obj + off_next + 2u * k);
        if (nx != (uint16_t)SM_NONE && nx >= sm->ring_slots)
            return APFS_ERR_CORRUPT;
        sm->ring_next[k] = nx;
    }
    sm->ring_head = sm_ld16(obj + 320);
    sm->ring_tail = sm_ld16(obj + 322);
    if (sm->ring_head >= sm->ring_slots || sm->ring_tail >= sm->ring_slots)
        return APFS_ERR_CORRUPT;
    /* The pool bitmap in the newest slot(s). */
    buf = sm->host->alloc(bs);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    zero_bytes(sm->pool_bitmap, sm->pool_bitmap_bytes);
    for (k = 0; k < s; k++) {
        uint64_t src = (uint64_t)k * bs;
        uint32_t n = 0;

        if (sm->host->read_blocks(sm->host->dev, sm->ring_start + sm->cur_slots[k], 1, buf) != 0) {
            rc = APFS_ERR_IO;
            goto out;
        }
        if (src < sm->pool_bitmap_bytes) {
            n = (uint32_t)(sm->pool_bitmap_bytes - src < bs ? sm->pool_bitmap_bytes - src : bs);
            copy_bytes(sm->pool_bitmap + src, buf, n);
        }
    }
    for (k = 0; k < g->pool_blocks; k++) {
        if (!pbit_get(sm, k))
            pool_free++;
    }
    sm->pool_free = pool_free;
    sm->pool_cursor = 0;
    sm->pool_qblocks = 0;
    /* CIBs, directly or through CABs. */
    if (sm->cib_paddr == NULL) {
        sm->cib_paddr = sm->host->alloc((size_t)g->cibs * sizeof(*sm->cib_paddr));
        if (sm->cib_paddr == NULL) {
            rc = APFS_ERR_NOMEM;
            goto out;
        }
    }
    if (sm->cab_paddr == NULL && g->cabs != 0u) {
        sm->cab_paddr = sm->host->alloc((size_t)g->cabs * sizeof(*sm->cab_paddr));
        if (sm->cab_paddr == NULL) {
            rc = APFS_ERR_NOMEM;
            goto out;
        }
    }
    sm->disk_cibs = g->cibs;
    sm->disk_cabs = g->cabs;
    if (g->cabs == 0u) {
        for (ci = 0; ci < g->cibs; ci++) {
            sm->cib_paddr[ci] = sm_ld64(obj + off_addr + 8u * ci);
            rc = sm_load_cib(sm, ci, sm->cib_paddr[ci]);
            if (rc != APFS_ERR_OK)
                goto out;
        }
    }
    else {
        for (cab = 0; cab < g->cabs; cab++) {
            uint64_t cp = sm_ld64(obj + off_addr + 8u * cab);
            uint32_t first = cab * g->cibs_per_cab;
            uint32_t n =
                (uint32_t)((g->cibs - first < g->cibs_per_cab) ? g->cibs - first : g->cibs_per_cab);

            sm->cab_paddr[cab] = cp;
            if (cp < sm->pool_start || cp >= sm->pool_start + g->pool_blocks ||
                sm->host->read_blocks(sm->host->dev, cp, 1, buf) != 0) {
                rc = APFS_ERR_CORRUPT;
                goto out;
            }
            if (apfs_obj_verify(buf, bs) != APFS_ERR_OK || sm_ld64(buf + 8) != cp ||
                (sm_ld32(buf + 24) & (APFS_OBJ_FLAGS_MASK | APFS_OBJ_TYPE_MASK)) !=
                    (APFS_OBJ_PHYSICAL | APFS_TYPE_SPACEMAN_CAB) ||
                sm_ld32(buf + 32) != cab || sm_ld32(buf + 36) != n) {
                rc = APFS_ERR_CORRUPT;
                goto out;
            }
            for (k = 0; k < n; k++) {
                uint64_t cip = sm_ld64(buf + SM_CIB_HDR + (size_t)k * SM_CAB_ENTRY);
                sm->cib_paddr[first + k] = cip;
                rc = sm_load_cib(sm, first + k, cip);
                if (rc != APFS_ERR_OK) {
                    /* buf holds the CAB; reload it for the next CAB. */
                    if (sm->host->read_blocks(sm->host->dev, cp, 1, buf) != 0)
                        rc = APFS_ERR_IO;
                    goto out;
                }
            }
        }
    }
    for (ci = 0; ci < g->chunks; ci++)
        freeb += sm->chunks[ci].free;
    if (sm_ld64(obj + 72) != freeb) {
        rc = APFS_ERR_CORRUPT;
        goto out;
    }
    sm->free_blocks = freeb;
    sm->main_blocks = 0;
    sm->nmain = 0;
    sm->npool = 0;
    sm->pool_qblocks = 0;
    sm->cib_dirty = 0;
    sm->pool_node_limit = sm_ld16(obj + 224);
    sm->main_node_limit = sm_ld16(obj + 264);
    if (sm->pool_node_limit == 0 || sm->main_node_limit == 0) {
        rc = APFS_ERR_CORRUPT;
        goto out;
    }
    sm->cursor = 0;
    rc = APFS_ERR_OK;
out:
    if (buf != NULL)
        sm->host->free(buf, bs);
    return rc;
}
