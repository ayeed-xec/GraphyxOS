/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Space manager core against its model: geometry from probes.md B.7, bitmap
 * bit order, free queue release by age and by amount, on-demand pool release, the
 * reserve on a full volume, the pool bitmap ring, and a random model that
 * checks the full block accounting after every transaction.
 */

#include <apfs/apfs.h>
#include <apfs/spaceman.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BLOCK 4096u
#define HEAP_MAGIC 0x68656170u

static uint64_t g_next_oid = 1027;
static int g_pass;
static int g_fail;
static uint64_t g_heap_live;
static uint64_t g_heap_bad;

#define CHECK(cond, ...)                                                                           \
    do {                                                                                           \
        if (cond) {                                                                                \
            g_pass++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            g_fail++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                   \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fprintf(stderr, "\n");                                                                 \
        }                                                                                          \
    } while (0)

struct heap_hdr {
    size_t size;
    uint32_t magic;
    uint32_t pad;
};

/* The number of allocations left before one fails; negative: none fails. */
static long g_heap_fail = -1;

static void *host_alloc(size_t n)
{
    struct heap_hdr *h;

    if (g_heap_fail >= 0 && g_heap_fail-- == 0)
        return NULL;
    h = malloc(sizeof(*h) + (n == 0 ? 1 : n));
    if (h == NULL)
        return NULL;
    h->size = n;
    h->magic = HEAP_MAGIC;
    h->pad = 0;
    g_heap_live++;
    return h + 1;
}

static void host_free(void *p, size_t n)
{
    struct heap_hdr *h;
    if (p == NULL) {
        g_heap_bad++;
        fprintf(stderr, "FAIL host_free(NULL, %zu)\n", n);
        return;
    }
    h = (struct heap_hdr *)p - 1;
    if (h->magic != HEAP_MAGIC || h->size != n) {
        g_heap_bad++;
        fprintf(stderr, "FAIL host_free size %zu expected %zu magic %08x\n", n, h->size, h->magic);
    }
    h->magic = 0;
    g_heap_live--;
    free(h);
}

static void host_free_if(uint8_t **p, uint32_t n)
{
    if (*p != NULL)
        host_free(*p, n);
    *p = NULL;
}

static int host_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    (void)dev;
    (void)paddr;
    (void)count;
    (void)buf;
    return APFS_ERR_IO;
}

static int host_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    (void)dev;
    (void)paddr;
    (void)count;
    (void)buf;
    return APFS_ERR_IO;
}

static struct apfs_host g_host = {
    .read_blocks = host_read,
    .write_blocks = host_write,
    .alloc = host_alloc,
    .free = host_free,
};

static uint64_t g_rng;

static uint32_t rnd(uint32_t n)
{
    uint64_t z = (g_rng += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    z = z ^ (z >> 31);
    return (uint32_t)(z % n);
}

struct geom_row {
    const char *name;
    uint32_t block_size;
    uint64_t blocks;
    uint64_t chunks;
    uint32_t cibs;
    uint32_t cabs;
    uint64_t pool;
    uint32_t bitmap;
    uint32_t pool_nodes;
    uint32_t main_nodes;
    uint32_t sm_bytes;
};

/* probes.md B.7, macOS 26.3. */
static const struct geom_row g_rows[] = {
    {"4MiB", 4096, 1024ull, 1, 1, 0, 6, 1, 1, 1, 4096},
    {"128MiB", 4096, 32768ull, 1, 1, 0, 6, 1, 1, 8, 4096},
    {"2GiB", 4096, 524288ull, 16, 1, 0, 51, 1, 1, 231, 4096},
    {"16GiB", 4096, 4194304ull, 128, 2, 0, 390, 1, 1, 512, 4096},
    {"64GiB", 4096, 16777216ull, 512, 5, 0, 1551, 1, 3, 512, 4096},
    {"512GiB", 4096, 134217728ull, 4096, 33, 0, 12387, 1, 11, 512, 4096},
    {"2TiB", 4096, 536870912ull, 16384, 131, 0, 49545, 2, 44, 512, 4096},
    {"3000GiB", 4096, 786432000ull, 24000, 191, 0, 72573, 3, 64, 512, 8192},
    {"4TiB", 4096, 1073741824ull, 32768, 261, 0, 99087, 4, 88, 512, 8192},
    {"7TiB", 4096, 1879048192ull, 57344, 456, 0, 173400, 6, 153, 512, 8192},
    {"8TiB", 4096, 2147483648ull, 65536, 521, 2, 198177, 7, 175, 512, 4096},
    {"16TiB", 4096, 4294967296ull, 131072, 1041, 3, 396348, 13, 349, 512, 4096},
    /* Other block sizes, from probes Q.1. A larger node has more records of a queue. */
    {"64MiB/8K", 8192, 8192ull, 1, 1, 0, 6, 1, 1, 1, 8192},
    {"64MiB/16K", 16384, 4096ull, 1, 1, 0, 6, 1, 1, 1, 16384},
    {"64MiB/64K", 65536, 1024ull, 1, 1, 0, 6, 1, 1, 1, 65536},
};

/* The nodes that the queues may have, from probes Q.4. */
static const struct limit_row {
    uint32_t block_size;
    uint64_t mebibytes;
    uint32_t pool_nodes;
    uint32_t main_nodes;
} g_limits[] = {
    {8192, 128, 1, 3},   {8192, 512, 1, 8},   {8192, 2048, 1, 57},  {8192, 5120, 1, 143},
    {16384, 256, 1, 1},  {16384, 2048, 1, 8}, {16384, 5120, 1, 36}, {65536, 512, 1, 1},
    {65536, 2048, 1, 1}, {65536, 5120, 1, 3}, {65536, 20480, 1, 9},
};

static void test_geometry(void)
{
    size_t r;
    struct apfs_sm_geom g;

    for (r = 0; r < sizeof(g_rows) / sizeof(g_rows[0]); r++) {
        const struct geom_row *row = &g_rows[r];
        int rc = apfs_sm_geometry(row->block_size, row->blocks, &g);
        CHECK(rc == APFS_ERR_OK, "%s: rc %d", row->name, rc);
        if (rc != APFS_ERR_OK)
            continue;
        CHECK(g.blocks_per_chunk == 8u * row->block_size, "%s: bpc %u", row->name,
              g.blocks_per_chunk);
        CHECK(g.chunks == row->chunks, "%s: chunks %llu expected %llu", row->name,
              (unsigned long long)g.chunks, (unsigned long long)row->chunks);
        CHECK(g.cibs == row->cibs, "%s: cibs %u expected %u", row->name, g.cibs, row->cibs);
        CHECK(g.cabs == row->cabs, "%s: cabs %u expected %u", row->name, g.cabs, row->cabs);
        CHECK(g.pool_blocks == row->pool, "%s: pool %llu expected %llu", row->name,
              (unsigned long long)g.pool_blocks, (unsigned long long)row->pool);
        CHECK(g.pool_blocks == 3ull * (g.chunks + g.cibs + g.cabs), "%s: pool formula", row->name);
        CHECK(g.pool_bitmap_blocks == row->bitmap, "%s: bitmap %u expected %u", row->name,
              g.pool_bitmap_blocks, row->bitmap);
        CHECK(g.pool_bitmap_slots == 16u * g.pool_bitmap_blocks, "%s: slots", row->name);
        CHECK(g.pool_node_limit == row->pool_nodes, "%s: pool nodes %u expected %u", row->name,
              g.pool_node_limit, row->pool_nodes);
        CHECK(g.main_node_limit == row->main_nodes, "%s: main nodes %u expected %u", row->name,
              g.main_node_limit, row->main_nodes);
        CHECK(g.sm_bytes == row->sm_bytes, "%s: sm_bytes %u expected %u", row->name, g.sm_bytes,
              row->sm_bytes);
    }
    for (r = 0; r < sizeof(g_limits) / sizeof(g_limits[0]); r++) {
        const struct limit_row *row = &g_limits[r];

        CHECK(apfs_sm_geometry(row->block_size, (row->mebibytes << 20) / row->block_size, &g) ==
                  APFS_ERR_OK,
              "%llu MiB", (unsigned long long)row->mebibytes);
        CHECK(g.pool_node_limit == row->pool_nodes && g.main_node_limit == row->main_nodes,
              "%llu MiB, blocks of %u: %u and %u nodes, not %u and %u",
              (unsigned long long)row->mebibytes, row->block_size, g.pool_node_limit,
              g.main_node_limit, row->pool_nodes, row->main_nodes);
    }
    CHECK(apfs_sm_geometry(2048u, 1024, &g) == APFS_ERR_INVAL, "block size 2048 refused");
    CHECK(apfs_sm_geometry(131072u, 1024, &g) == APFS_ERR_INVAL, "block size 131072 refused");
    CHECK(apfs_sm_geometry(4097u, 1024, &g) == APFS_ERR_INVAL, "odd block size refused");
    CHECK(apfs_sm_geometry(4096u, 0, &g) == APFS_ERR_INVAL, "zero blocks refused");
    CHECK(apfs_sm_geometry(4096u, 1024, NULL) == APFS_ERR_INVAL, "null geom refused");
}

static void test_layout_and_bits(void)
{
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman_options opt = {8, 0};
    struct apfs_sm_counts c;
    const uint8_t *bm;
    uint32_t bytes = 0;
    uint64_t p = 0;
    uint64_t bmb[4];
    size_t i;
    int rc;

    rc = apfs_spaceman_create(&g_host, BLOCK, 1024, &opt, &sm);
    CHECK(rc == APFS_ERR_OK && sm != NULL, "create rc %d", rc);
    if (sm == NULL)
        return;
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.blocks == 1024 && c.fixed_blocks == 30 && c.content_start == 30, "layout %llu",
          (unsigned long long)c.content_start);
    CHECK(c.content_blocks == 994 && c.content_free == 994 && c.content_allocated == 0,
          "content %llu free %llu", (unsigned long long)c.content_blocks,
          (unsigned long long)c.content_free);
    CHECK(c.main_queue_blocks == 0 && c.main_queue_xids == 0 && c.oldest_main_xid == 0,
          "main queue empty");
    CHECK(c.pool_start == 24 && c.pool_blocks == 6, "pool at %llu",
          (unsigned long long)c.pool_start);
    CHECK(c.pool_free == 6 && c.pool_allocated == 0 && c.pool_queue_blocks == 0, "pool free");
    CHECK(c.pool_bitmap_start == 8 && c.pool_bitmap_blocks == 1 && c.pool_bitmap_slots == 16,
          "bitmap ring");
    CHECK(c.pool_bitmap_first_slot == 0 && c.pool_bitmap_xid == 0, "first slot %llu",
          (unsigned long long)c.pool_bitmap_first_slot);
    CHECK(c.reserve == 0, "reserve");

    /* Bit n mod 8, least significant first: blocks 24..29 are bits 0..5 of byte 3. */
    bm = apfs_spaceman_chunk_bitmap(sm, 0, &bytes);
    CHECK(bm != NULL && bytes == 128, "bitmap %p bytes %u", (const void *)bm, bytes);
    if (bm != NULL) {
        CHECK(bm[0] == 0xff && bm[1] == 0xff && bm[2] == 0xff, "fixed bytes %02x %02x %02x", bm[0],
              bm[1], bm[2]);
        CHECK(bm[3] == 0x3f, "byte 3 is %02x expected 3f", bm[3]);
        CHECK(bm[4] == 0 && bm[127] == 0, "free bytes");
    }
    CHECK(apfs_spaceman_chunk_bitmap(sm, 1, &bytes) == NULL && bytes == 0, "chunk 1 absent");
    CHECK(apfs_spaceman_block_allocated(sm, 0) == 1, "block 0 allocated");
    CHECK(apfs_spaceman_block_allocated(sm, 29) == 1, "block 29 allocated");
    CHECK(apfs_spaceman_block_allocated(sm, 30) == 0, "block 30 free");
    CHECK(apfs_spaceman_block_allocated(sm, 1023) == 0, "block 1023 free");
    CHECK(apfs_spaceman_block_allocated(sm, 1024) == 0, "block out of range");
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check after create");

    CHECK(apfs_spaceman_alloc(sm, 1, 0, &p) == APFS_ERR_INVAL, "alloc outside txn");
    CHECK(apfs_spaceman_free(sm, 30, 1) == APFS_ERR_INVAL, "free outside txn");
    CHECK(apfs_spaceman_pool_alloc(sm, 1, &p) == APFS_ERR_INVAL, "pool alloc outside txn");
    CHECK(apfs_spaceman_pool_free(sm, 24, 1) == APFS_ERR_INVAL, "pool free outside txn");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_INVAL, "end outside txn");
    CHECK(apfs_spaceman_begin(sm, 0) == APFS_ERR_INVAL, "xid 0 refused");

    CHECK(apfs_spaceman_begin(sm, 1) == APFS_ERR_OK, "begin 1");
    CHECK(apfs_spaceman_begin(sm, 2) == APFS_ERR_INVAL, "nested begin refused");
    rc = apfs_spaceman_alloc(sm, 1, 0, &p);
    CHECK(rc == APFS_ERR_OK && p == 30, "alloc rc %d p %llu", rc, (unsigned long long)p);
    bm = apfs_spaceman_chunk_bitmap(sm, 0, &bytes);
    CHECK(bm != NULL && bm[3] == 0x7f, "byte 3 after alloc %02x", bm != NULL ? bm[3] : 0);
    CHECK(apfs_spaceman_block_allocated(sm, 30) == 1, "block 30 allocated");
    CHECK(apfs_spaceman_block_allocated(sm, 31) == 0, "block 31 free");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 1");
    CHECK(bmb[0] == 9, "first end takes slot 1: %llu", (unsigned long long)bmb[0]);
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.pool_bitmap_first_slot == 1 && c.pool_bitmap_xid == 1, "slot 1 xid 1");
    CHECK(c.main_queue_blocks == 0 && c.content_allocated == 1, "allocated 1");

    /* Ring order: slots 1..15, then 0, then 1 again. */
    for (i = 0; i < 20; i++) {
        uint64_t xid = 2u + (uint64_t)i;
        uint64_t exp = (2u + (uint64_t)i) % 16u;
        uint64_t pp = 0;
        CHECK(apfs_spaceman_begin(sm, xid) == APFS_ERR_OK, "begin %llu", (unsigned long long)xid);
        CHECK(apfs_spaceman_alloc(sm, 1, 0, &pp) == APFS_ERR_OK, "alloc %llu",
              (unsigned long long)xid);
        CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end %llu", (unsigned long long)xid);
        CHECK(bmb[0] == 8u + exp, "xid %llu slot %llu expected %llu", (unsigned long long)xid,
              (unsigned long long)bmb[0], (unsigned long long)(8u + exp));
        CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
        CHECK(c.pool_bitmap_first_slot == exp && c.pool_bitmap_xid == xid, "slot/xid");
    }
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_INVAL, "end outside txn");
    CHECK(apfs_spaceman_begin(sm, 21) == APFS_ERR_INVAL, "xid must increase");
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check after ring");
    apfs_spaceman_destroy(sm);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu bad %llu",
          (unsigned long long)g_heap_live, (unsigned long long)g_heap_bad);
}

static void test_age_rule(void)
{
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman_options opt = {8, 0};
    struct apfs_sm_counts c;
    uint64_t bmb[4];
    uint64_t p = 0;
    uint64_t xid;
    int rc;

    rc = apfs_spaceman_create(&g_host, BLOCK, 1024, &opt, &sm);
    CHECK(rc == APFS_ERR_OK && sm != NULL, "create rc %d", rc);
    if (sm == NULL)
        return;
    /* Freed in transaction 10: still queued at the start of 42, released at 43. */
    CHECK(apfs_spaceman_begin(sm, 10) == APFS_ERR_OK, "begin 10");
    CHECK(apfs_spaceman_alloc(sm, 2, 0, &p) == APFS_ERR_OK && p == 30, "alloc 2 at %llu",
          (unsigned long long)p);
    CHECK(apfs_spaceman_free(sm, 30, 2) == APFS_ERR_OK, "free 2");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 10");
    /* Transaction 11: the queued blocks cannot be handed out again. */
    CHECK(apfs_spaceman_begin(sm, 11) == APFS_ERR_OK, "begin 11");
    CHECK(apfs_spaceman_alloc(sm, 1, 0, &p) == APFS_ERR_OK && p == 32,
          "queued blocks not reused: got %llu", (unsigned long long)p);
    CHECK(apfs_spaceman_free(sm, 32, 1) == APFS_ERR_OK, "free 1");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 11");
    for (xid = 12; xid <= 42; xid++) {
        CHECK(apfs_spaceman_begin(sm, xid) == APFS_ERR_OK, "begin %llu", (unsigned long long)xid);
        CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
        CHECK(c.main_queue_blocks == 3 && c.oldest_main_xid == 10 && c.content_free == 991,
              "xid %llu still queued: %llu free %llu", (unsigned long long)xid,
              (unsigned long long)c.main_queue_blocks, (unsigned long long)c.content_free);
        CHECK(apfs_spaceman_block_allocated(sm, 30) == 1 &&
                  apfs_spaceman_block_allocated(sm, 31) == 1 &&
                  apfs_spaceman_block_allocated(sm, 32) == 1,
              "queued bits stay set at xid %llu", (unsigned long long)xid);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check at %llu", (unsigned long long)xid);
        CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end %llu", (unsigned long long)xid);
    }
    CHECK(apfs_spaceman_begin(sm, 43) == APFS_ERR_OK, "begin 43");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.main_queue_blocks == 1 && c.oldest_main_xid == 11 && c.content_free == 993,
          "10 released at 43: queue %llu oldest %llu free %llu",
          (unsigned long long)c.main_queue_blocks, (unsigned long long)c.oldest_main_xid,
          (unsigned long long)c.content_free);
    CHECK(apfs_spaceman_block_allocated(sm, 30) == 0 && apfs_spaceman_block_allocated(sm, 31) == 0,
          "freed bits clear at 43");
    CHECK(apfs_spaceman_block_allocated(sm, 32) == 1, "xid 11 still queued at 43");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 43");
    CHECK(apfs_spaceman_begin(sm, 44) == APFS_ERR_OK, "begin 44");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.main_queue_blocks == 0 && c.oldest_main_xid == 0 && c.content_free == 994,
          "11 released at 44: queue %llu free %llu", (unsigned long long)c.main_queue_blocks,
          (unsigned long long)c.content_free);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check at 44");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 44");
    apfs_spaceman_destroy(sm);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu bad %llu",
          (unsigned long long)g_heap_live, (unsigned long long)g_heap_bad);
}

static void test_amount_rule(void)
{
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman_options opt = {8, 0};
    struct apfs_sm_counts c;
    uint64_t bmb[4];
    uint64_t p = 0;
    uint64_t xid;
    int rc;

    rc = apfs_spaceman_create(&g_host, BLOCK, 1024, &opt, &sm);
    CHECK(rc == APFS_ERR_OK && sm != NULL, "create rc %d", rc);
    if (sm == NULL)
        return;
    /* Exactly 1/32 of the container queued (32 of 1024 blocks) does not trigger. */
    for (xid = 1; xid <= 4; xid++) {
        CHECK(apfs_spaceman_begin(sm, xid) == APFS_ERR_OK, "begin %llu", (unsigned long long)xid);
        CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
        CHECK(c.main_queue_blocks == 8u * (xid - 1u), "pre-queue at %llu: %llu",
              (unsigned long long)xid, (unsigned long long)c.main_queue_blocks);
        CHECK(apfs_spaceman_alloc(sm, 8, 0, &p) == APFS_ERR_OK && p == 30u + 8u * (xid - 1u),
              "alloc 8 at %llu: %llu", (unsigned long long)xid, (unsigned long long)p);
        CHECK(apfs_spaceman_free(sm, p, 8) == APFS_ERR_OK, "free 8");
        CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end %llu", (unsigned long long)xid);
    }
    CHECK(apfs_spaceman_begin(sm, 5) == APFS_ERR_OK, "begin 5");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.main_queue_blocks == 32 && c.main_queue_xids == 4 && c.oldest_main_xid == 1 &&
              c.content_free == 962,
          "no trigger at 1/32: queue %llu xids %llu free %llu",
          (unsigned long long)c.main_queue_blocks, (unsigned long long)c.main_queue_xids,
          (unsigned long long)c.content_free);
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 5");

    /* 33 blocks queued at the start of transaction 7: release whole xids, oldest
     * first, until at most 1/64 (16 blocks) is left. */
    CHECK(apfs_spaceman_begin(sm, 6) == APFS_ERR_OK, "begin 6");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK && c.main_queue_blocks == 32, "queue 32");
    CHECK(apfs_spaceman_alloc(sm, 1, 0, &p) == APFS_ERR_OK && p == 62, "alloc 1 at %llu",
          (unsigned long long)p);
    CHECK(apfs_spaceman_free(sm, 62, 1) == APFS_ERR_OK, "free 1");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 6");
    CHECK(apfs_spaceman_begin(sm, 7) == APFS_ERR_OK, "begin 7");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.main_queue_blocks == 9 && c.main_queue_xids == 2 && c.oldest_main_xid == 4 &&
              c.content_free == 985,
          "trigger at 33: queue %llu xids %llu oldest %llu free %llu",
          (unsigned long long)c.main_queue_blocks, (unsigned long long)c.main_queue_xids,
          (unsigned long long)c.oldest_main_xid, (unsigned long long)c.content_free);
    CHECK(apfs_spaceman_block_allocated(sm, 53) == 0, "xid 3 freed");
    CHECK(apfs_spaceman_block_allocated(sm, 54) == 1, "xid 4 kept");
    CHECK(apfs_spaceman_block_allocated(sm, 61) == 1, "xid 4 kept last");
    CHECK(apfs_spaceman_block_allocated(sm, 62) == 1, "xid 6 kept");
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check at 7");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 7");

    for (xid = 8; xid <= 36; xid++) {
        CHECK(apfs_spaceman_begin(sm, xid) == APFS_ERR_OK, "begin %llu", (unsigned long long)xid);
        CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
        CHECK(c.main_queue_blocks == 9 && c.oldest_main_xid == 4, "held at %llu",
              (unsigned long long)xid);
        CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end %llu", (unsigned long long)xid);
    }
    CHECK(apfs_spaceman_begin(sm, 37) == APFS_ERR_OK, "begin 37");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.main_queue_blocks == 1 && c.oldest_main_xid == 6 && c.content_free == 993,
          "xid 4 released at 37");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 37");
    CHECK(apfs_spaceman_begin(sm, 38) == APFS_ERR_OK, "begin 38");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK && c.main_queue_blocks == 1, "xid 6 held");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 38");
    CHECK(apfs_spaceman_begin(sm, 39) == APFS_ERR_OK, "begin 39");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.main_queue_blocks == 0 && c.oldest_main_xid == 0 && c.content_free == 994,
          "xid 6 released at 39");
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check at 39");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 39");
    apfs_spaceman_destroy(sm);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu bad %llu",
          (unsigned long long)g_heap_live, (unsigned long long)g_heap_bad);
}

static void test_pool_hold(void)
{
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman_options opt = {8, 0};
    struct apfs_sm_counts c;
    uint64_t bmb[4];
    uint64_t p = 0;
    int rc;

    rc = apfs_spaceman_create(&g_host, BLOCK, 1024, &opt, &sm);
    CHECK(rc == APFS_ERR_OK && sm != NULL, "create rc %d", rc);
    if (sm == NULL)
        return;
    CHECK(apfs_spaceman_begin(sm, 1) == APFS_ERR_OK, "begin 1");
    CHECK(apfs_spaceman_pool_alloc(sm, 3, &p) == APFS_ERR_OK && p == 24, "pool alloc 3 at %llu",
          (unsigned long long)p);
    CHECK(apfs_spaceman_pool_block_allocated(sm, 24) == 1, "pool 24 taken");
    CHECK(apfs_spaceman_pool_free(sm, 24, 3) == APFS_ERR_OK, "pool free 3");
    CHECK(apfs_spaceman_pool_block_allocated(sm, 24) == 1, "queued pool block stays set");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 1");
    CHECK(apfs_spaceman_begin(sm, 2) == APFS_ERR_OK, "begin 2");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.pool_queue_blocks == 3 && c.pool_queue_xids == 1 && c.oldest_pool_xid == 1 &&
              c.pool_free == 3 && c.pool_allocated == 3,
          "pool held at 2: q %llu free %llu", (unsigned long long)c.pool_queue_blocks,
          (unsigned long long)c.pool_free);
    CHECK(apfs_spaceman_pool_alloc(sm, 1, &p) == APFS_ERR_OK && p == 27,
          "pool alloc skips queued: %llu", (unsigned long long)p);
    CHECK(apfs_spaceman_pool_alloc(sm, 3, &p) == APFS_ERR_NOSPACE, "no run of 3 free");
    CHECK(apfs_spaceman_pool_alloc(sm, 2, &p) == APFS_ERR_OK && p == 28, "pool alloc 2 at %llu",
          (unsigned long long)p);
    CHECK(apfs_spaceman_pool_alloc(sm, 1, &p) == APFS_ERR_NOSPACE, "pool full");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 2");
    CHECK(apfs_spaceman_begin(sm, 3) == APFS_ERR_OK, "begin 3");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.pool_free == 0 && c.pool_allocated == 6 && c.pool_queue_blocks == 3 &&
              c.oldest_pool_xid == 1,
          "pool kept until needed: free %llu queue %llu", (unsigned long long)c.pool_free,
          (unsigned long long)c.pool_queue_blocks);
    CHECK(apfs_spaceman_pool_block_allocated(sm, 24) == 1, "pool 24 still queued at 3");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 3");
    CHECK(apfs_spaceman_begin(sm, 4) == APFS_ERR_OK, "begin 4");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.pool_free == 0 && c.pool_queue_blocks == 3 && c.oldest_pool_xid == 1,
          "pool still queued at 4: free %llu", (unsigned long long)c.pool_free);
    CHECK(apfs_spaceman_pool_block_allocated(sm, 24) == 1, "pool 24 queued at 4");
    CHECK(apfs_spaceman_pool_block_allocated(sm, 27) == 1, "pool 27 live");
    CHECK(apfs_spaceman_pool_alloc(sm, 2, &p) == APFS_ERR_OK && p == 24,
          "needed alloc releases oldest at F+2: p %llu", (unsigned long long)p);
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.pool_free == 1 && c.pool_queue_blocks == 0 && c.oldest_pool_xid == 0,
          "release on need: free %llu queue %llu", (unsigned long long)c.pool_free,
          (unsigned long long)c.pool_queue_blocks);
    CHECK(apfs_spaceman_pool_free(sm, 24, 1) == APFS_ERR_OK, "pool free 1");
    CHECK(apfs_spaceman_pool_free(sm, 24, 1) == APFS_ERR_CORRUPT, "pool double free");
    CHECK(apfs_spaceman_pool_alloc(sm, 1, &p) == APFS_ERR_OK && p == 26,
          "pool alloc fills last free: %llu", (unsigned long long)p);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check at 4");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 4");
    CHECK(apfs_spaceman_begin(sm, 5) == APFS_ERR_OK, "begin 5");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.pool_free == 0 && c.pool_queue_blocks == 1 && c.oldest_pool_xid == 4,
          "xid 4 queued: free %llu oldest %llu", (unsigned long long)c.pool_free,
          (unsigned long long)c.oldest_pool_xid);
    CHECK(apfs_spaceman_pool_alloc(sm, 1, &p) == APFS_ERR_NOSPACE,
          "pool block freed at F not released at F+1");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK && c.pool_queue_blocks == 1 &&
              c.oldest_pool_xid == 4,
          "refused alloc kept xid 4 queued");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 5");
    CHECK(apfs_spaceman_begin(sm, 6) == APFS_ERR_OK, "begin 6");
    CHECK(apfs_spaceman_pool_alloc(sm, 1, &p) == APFS_ERR_OK && p == 24,
          "needed alloc releases xid 4 at F+2: p %llu", (unsigned long long)p);
    CHECK(apfs_spaceman_pool_free(sm, 24, 1) == APFS_ERR_OK, "pool free at 6");
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check at 6");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 6");
    apfs_spaceman_destroy(sm);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu bad %llu",
          (unsigned long long)g_heap_live, (unsigned long long)g_heap_bad);
}

static void test_reserve_and_full(void)
{
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman_options opt = {8, 64};
    struct apfs_sm_counts c;
    uint64_t bmb[4];
    uint64_t p = 0;
    uint64_t expect_p = 30;
    int data_ok = 0;
    int meta_ok = 0;
    int rc;

    rc = apfs_spaceman_create(&g_host, BLOCK, 1024, &opt, &sm);
    CHECK(rc == APFS_ERR_OK && sm != NULL, "create rc %d", rc);
    if (sm == NULL)
        return;
    CHECK(apfs_spaceman_begin(sm, 1) == APFS_ERR_OK, "begin 1");
    for (;;) {
        rc = apfs_spaceman_alloc(sm, 1, 1, &p);
        if (rc != APFS_ERR_OK)
            break;
        CHECK(p == expect_p, "data alloc %d at %llu expected %llu", data_ok, (unsigned long long)p,
              (unsigned long long)expect_p);
        expect_p++;
        data_ok++;
    }
    CHECK(rc == APFS_ERR_NOSPACE, "data stops with NOSPACE: rc %d", rc);
    CHECK(data_ok == 994 - 64, "data took %d blocks (content minus reserve)", data_ok);
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.content_free == 64 && c.content_allocated == 930 && c.reserve == 64,
          "free %llu allocated %llu", (unsigned long long)c.content_free,
          (unsigned long long)c.content_allocated);
    CHECK(apfs_spaceman_alloc(sm, 3, 1, &p) == APFS_ERR_NOSPACE, "multi-block data refused");
    CHECK(apfs_spaceman_alloc(sm, 65, 1, &p) == APFS_ERR_NOSPACE, "large data refused");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK && c.content_free == 64,
          "refused data took nothing");
    /* Metadata may dip into the reserve. */
    for (;;) {
        rc = apfs_spaceman_alloc(sm, 1, 0, &p);
        if (rc != APFS_ERR_OK)
            break;
        CHECK(p == expect_p, "meta alloc %d at %llu expected %llu", meta_ok, (unsigned long long)p,
              (unsigned long long)expect_p);
        expect_p++;
        meta_ok++;
    }
    CHECK(rc == APFS_ERR_NOSPACE && meta_ok == 64, "meta took %d blocks rc %d", meta_ok, rc);
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.content_free == 0 && c.content_allocated == 994, "full: free %llu allocated %llu",
          (unsigned long long)c.content_free, (unsigned long long)c.content_allocated);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check when full");

    /* Deleting on a full volume: free works, the freed block is queued. */
    CHECK(apfs_spaceman_free(sm, 30, 1) == APFS_ERR_OK, "free on full volume");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.content_free == 0 && c.main_queue_blocks == 1 && c.oldest_main_xid == 1,
          "queued on full: free %llu queue %llu", (unsigned long long)c.content_free,
          (unsigned long long)c.main_queue_blocks);
    CHECK(apfs_spaceman_alloc(sm, 1, 0, &p) == APFS_ERR_NOSPACE, "queued block not reusable");
    CHECK(apfs_spaceman_free(sm, 30, 1) == APFS_ERR_CORRUPT, "double free is CORRUPT");
    CHECK(apfs_spaceman_free(sm, 31, 40) == APFS_ERR_OK, "free 40 more");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK && c.main_queue_blocks == 41, "queue 41");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 1");
    CHECK(apfs_spaceman_begin(sm, 2) == APFS_ERR_OK, "begin 2");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.main_queue_blocks == 0 && c.content_free == 41 && c.oldest_main_xid == 0,
          "amount rule releases 41 at full volume: free %llu", (unsigned long long)c.content_free);
    CHECK(apfs_spaceman_alloc(sm, 1, 1, &p) == APFS_ERR_NOSPACE, "data still respects reserve");
    rc = apfs_spaceman_alloc(sm, 1, 0, &p);
    CHECK(rc == APFS_ERR_OK && p == 30, "meta reuses released block: rc %d p %llu", rc,
          (unsigned long long)p);
    CHECK(apfs_spaceman_free(sm, 30, 1) == APFS_ERR_OK, "free 30");
    CHECK(apfs_spaceman_free(sm, 71, 953) == APFS_ERR_OK, "free rest live");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.content_free == 40 && c.content_allocated == 954 && c.main_queue_blocks == 954,
          "queued accounting: free %llu allocated %llu queue %llu",
          (unsigned long long)c.content_free, (unsigned long long)c.content_allocated,
          (unsigned long long)c.main_queue_blocks);
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 2");
    CHECK(apfs_spaceman_begin(sm, 3) == APFS_ERR_OK, "begin 3");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.content_free == 994 && c.content_allocated == 0 && c.main_queue_blocks == 0,
          "drained: free %llu allocated %llu", (unsigned long long)c.content_free,
          (unsigned long long)c.content_allocated);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check drained");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 3");
    apfs_spaceman_destroy(sm);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu bad %llu",
          (unsigned long long)g_heap_live, (unsigned long long)g_heap_bad);
}

static void test_multi_chunk(void)
{
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman_options opt = {100, 0};
    struct apfs_sm_counts c;
    struct apfs_sm_geom g;
    const uint8_t *bm;
    uint32_t bytes = 0;
    uint64_t bmb[4];
    uint64_t p = 0;
    uint64_t expect;
    int rc;

    rc = apfs_sm_geometry(BLOCK, 65636, &g);
    CHECK(rc == APFS_ERR_OK && g.chunks == 3 && g.cibs == 1 && g.cabs == 0 && g.pool_blocks == 12 &&
              g.pool_bitmap_blocks == 1 && g.main_node_limit == 15 && g.pool_node_limit == 1 &&
              g.sm_bytes == 4096,
          "3-chunk geometry rc %d chunks %llu", rc, (unsigned long long)g.chunks);
    rc = apfs_spaceman_create(&g_host, BLOCK, 65636, &opt, &sm);
    CHECK(rc == APFS_ERR_OK && sm != NULL, "create rc %d", rc);
    if (sm == NULL)
        return;
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.content_start == 128 && c.content_blocks == 65508 && c.content_free == 65508,
          "layout start %llu blocks %llu", (unsigned long long)c.content_start,
          (unsigned long long)c.content_blocks);
    CHECK(apfs_spaceman_chunk_bitmap(sm, 1, &bytes) == NULL &&
              apfs_spaceman_chunk_bitmap(sm, 2, &bytes) == NULL,
          "unused chunks have no bitmap yet");
    CHECK(apfs_spaceman_begin(sm, 1) == APFS_ERR_OK, "begin 1");
    expect = 128;
    while (expect <= 65540) {
        rc = apfs_spaceman_alloc(sm, 1, 0, &p);
        CHECK(rc == APFS_ERR_OK && p == expect, "alloc at %llu: rc %d p %llu",
              (unsigned long long)expect, rc, (unsigned long long)p);
        if (rc != APFS_ERR_OK)
            break;
        expect++;
    }
    bm = apfs_spaceman_chunk_bitmap(sm, 0, &bytes);
    CHECK(bm != NULL && bytes == 4096, "chunk 0 bitmap %u bytes", bytes);
    bm = apfs_spaceman_chunk_bitmap(sm, 1, &bytes);
    CHECK(bm != NULL && bytes == 4096, "chunk 1 bitmap %u bytes", bytes);
    bm = apfs_spaceman_chunk_bitmap(sm, 2, &bytes);
    CHECK(bm != NULL && bytes == 13, "chunk 2 bitmap %u bytes", bytes);
    if (bm != NULL) {
        /* Chunk 2 holds 100 blocks: offsets 0..4 are set, the four tail bits stay clear. */
        CHECK(bm[0] == 0x1f && bm[1] == 0x00 && bm[12] == 0x00, "chunk 2 bits %02x %02x %02x",
              bm[0], bm[1], bm[12]);
    }
    CHECK(apfs_spaceman_block_allocated(sm, 65540) == 1, "block 65540 allocated");
    CHECK(apfs_spaceman_block_allocated(sm, 65541) == 0, "block 65541 free");
    CHECK(apfs_spaceman_block_allocated(sm, 65635) == 0, "last block free");
    CHECK(apfs_spaceman_block_allocated(sm, 65636) == 0, "out of range");
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check across chunks");
    CHECK(apfs_spaceman_free(sm, 128, 65413) == APFS_ERR_OK, "free all back");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 1");
    CHECK(apfs_spaceman_begin(sm, 2) == APFS_ERR_OK, "begin 2");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.content_free == 65508 && c.main_queue_blocks == 0, "released 65413: free %llu",
          (unsigned long long)c.content_free);
    CHECK(apfs_spaceman_block_allocated(sm, 65540) == 0, "chunk 2 bits clear");
    rc = apfs_spaceman_alloc(sm, 1, 0, &p);
    /* The cursor stopped at 65541 and the free run from there fits, so the
     * moving-cursor rule hands out 65541 before 128. */
    CHECK(rc == APFS_ERR_OK && p == 65541, "reuse at cursor: rc %d p %llu", rc,
          (unsigned long long)p);
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end 2");
    apfs_spaceman_destroy(sm);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu bad %llu",
          (unsigned long long)g_heap_live, (unsigned long long)g_heap_bad);
}

static void test_errors(void)
{
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman_options opt = {8, 0};
    struct apfs_spaceman_options bad = {2000, 0};
    struct apfs_sm_counts c;
    uint64_t p = 0;
    int rc;

    CHECK(apfs_spaceman_create(NULL, BLOCK, 1024, &opt, &sm) == APFS_ERR_INVAL, "null host");
    CHECK(apfs_spaceman_create(&g_host, BLOCK, 1024, NULL, &sm) == APFS_ERR_INVAL, "null options");
    CHECK(apfs_spaceman_create(&g_host, BLOCK, 1024, &opt, NULL) == APFS_ERR_INVAL, "null out");
    CHECK(apfs_spaceman_create(&g_host, 2048, 1024, &opt, &sm) == APFS_ERR_INVAL, "bad block size");
    CHECK(apfs_spaceman_create(&g_host, BLOCK, 0, &opt, &sm) == APFS_ERR_INVAL, "zero blocks");
    CHECK(apfs_spaceman_create(&g_host, BLOCK, 1024, &bad, &sm) == APFS_ERR_INVAL,
          "fixed end past container");
    bad.fixed_end = 8;
    CHECK(apfs_spaceman_create(&g_host, BLOCK, 16, &bad, &sm) == APFS_ERR_INVAL,
          "container too small for layout");

    rc = apfs_spaceman_create(&g_host, BLOCK, 1024, &opt, &sm);
    CHECK(rc == APFS_ERR_OK && sm != NULL, "create rc %d", rc);
    if (sm == NULL)
        return;
    CHECK(apfs_spaceman_begin(sm, 1) == APFS_ERR_OK, "begin 1");
    CHECK(apfs_spaceman_alloc(sm, 0, 0, &p) == APFS_ERR_INVAL, "alloc 0");
    CHECK(apfs_spaceman_alloc(sm, 1, 0, NULL) == APFS_ERR_INVAL, "alloc null out");
    CHECK(apfs_spaceman_alloc(sm, 2000, 0, &p) == APFS_ERR_NOSPACE, "alloc too large");
    CHECK(apfs_spaceman_free(sm, 10, 1) == APFS_ERR_BOUNDS, "free fixed block");
    CHECK(apfs_spaceman_free(sm, 1024, 1) == APFS_ERR_BOUNDS, "free past end");
    CHECK(apfs_spaceman_free(sm, 1023, 2) == APFS_ERR_BOUNDS, "free run past end");
    CHECK(apfs_spaceman_free(sm, 30, 0) == APFS_ERR_INVAL, "free 0");
    CHECK(apfs_spaceman_free(sm, 30, 1) == APFS_ERR_CORRUPT, "free unallocated");
    CHECK(apfs_spaceman_pool_alloc(sm, 0, &p) == APFS_ERR_INVAL, "pool alloc 0");
    CHECK(apfs_spaceman_pool_alloc(sm, 7, &p) == APFS_ERR_NOSPACE, "pool alloc too large");
    CHECK(apfs_spaceman_pool_free(sm, 0, 1) == APFS_ERR_BOUNDS, "pool free fixed");
    CHECK(apfs_spaceman_pool_free(sm, 24, 7) == APFS_ERR_BOUNDS, "pool free run past end");
    CHECK(apfs_spaceman_pool_free(sm, 30, 1) == APFS_ERR_BOUNDS, "pool free past pool");
    CHECK(apfs_spaceman_pool_free(sm, 24, 0) == APFS_ERR_INVAL, "pool free 0");
    CHECK(apfs_spaceman_pool_free(sm, 24, 1) == APFS_ERR_CORRUPT, "pool free unallocated");

    CHECK(apfs_spaceman_alloc(sm, 4, 0, &p) == APFS_ERR_OK && p == 30, "alloc 4 at %llu",
          (unsigned long long)p);
    CHECK(apfs_spaceman_free(sm, 32, 1) == APFS_ERR_OK, "free 32");
    CHECK(apfs_spaceman_free(sm, 31, 2) == APFS_ERR_CORRUPT, "overlap queued 32 from below");
    CHECK(apfs_spaceman_free(sm, 32, 2) == APFS_ERR_CORRUPT, "overlap queued 32 going above");
    CHECK(apfs_spaceman_free(sm, 30, 3) == APFS_ERR_CORRUPT, "overlap queued 32 spanning it");
    CHECK(apfs_spaceman_free(sm, 34, 1) == APFS_ERR_CORRUPT, "free never allocated");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    CHECK(c.main_queue_blocks == 1 && c.content_free == 990 && c.content_allocated == 4,
          "failed frees changed nothing: queue %llu free %llu",
          (unsigned long long)c.main_queue_blocks, (unsigned long long)c.content_free);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check after errors");
    apfs_spaceman_destroy(sm);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu bad %llu",
          (unsigned long long)g_heap_live, (unsigned long long)g_heap_bad);
}

struct mrun {
    uint64_t paddr;
    uint64_t count;
};

struct mgroup {
    uint64_t xid;
    uint64_t blocks;
    uint32_t nruns;
    uint32_t cap;
    struct mrun *runs;
};

struct mqueue {
    struct mgroup *groups;
    uint32_t n;
    uint32_t cap;
    uint64_t blocks;
};

#define MODEL_BLOCKS 1024u
#define MODEL_POOL_MAX 64u

struct model {
    uint64_t blocks;
    uint64_t content_start;
    uint64_t pool_start;
    uint32_t pool_blocks;
    uint64_t reserve;
    uint8_t cstate[MODEL_BLOCKS];   /* 0 free, 1 live, 2 queued */
    uint8_t pstate[MODEL_POOL_MAX]; /* 0 free, 1 live, 2 queued */
    struct mqueue mainq;
    struct mqueue poolq;
};

struct ring_model {
    uint32_t slots;
    uint32_t s;
    uint32_t head;
    uint32_t tail;
    uint16_t next[64];
    uint16_t cur[8];
};

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n);
    if (q == NULL) {
        fprintf(stderr, "test out of memory\n");
        exit(2);
    }
    return q;
}

static void mq_push(struct mqueue *q, uint64_t xid, uint64_t paddr, uint64_t count)
{
    struct mgroup *g;
    if (q->n > 0 && q->groups[q->n - 1u].xid == xid) {
        g = &q->groups[q->n - 1u];
    }
    else {
        if (q->n == q->cap) {
            uint32_t ncap = q->cap == 0 ? 4u : q->cap * 2u;
            q->groups = xrealloc(q->groups, (size_t)ncap * sizeof(*q->groups));
            q->cap = ncap;
        }
        g = &q->groups[q->n];
        q->n++;
        memset(g, 0, sizeof(*g));
        g->xid = xid;
    }
    if (g->nruns == g->cap) {
        uint32_t ncap = g->cap == 0 ? 4u : g->cap * 2u;
        g->runs = xrealloc(g->runs, (size_t)ncap * sizeof(*g->runs));
        g->cap = ncap;
    }
    g->runs[g->nruns].paddr = paddr;
    g->runs[g->nruns].count = count;
    g->nruns++;
    g->blocks += count;
    q->blocks += count;
}

static void mq_release_oldest(struct mqueue *q, uint8_t *state, uint64_t base)
{
    struct mgroup *g = &q->groups[0];
    uint32_t r;
    for (r = 0; r < g->nruns; r++) {
        uint64_t i;
        for (i = 0; i < g->runs[r].count; i++)
            state[g->runs[r].paddr + i - base] = 0;
    }
    q->blocks -= g->blocks;
    free(g->runs);
    if (q->n > 1)
        memmove(&q->groups[0], &q->groups[1], (size_t)(q->n - 1u) * sizeof(*q->groups));
    q->n--;
}

static void mq_clear(struct mqueue *q)
{
    uint32_t i;
    for (i = 0; i < q->n; i++)
        free(q->groups[i].runs);
    free(q->groups);
    memset(q, 0, sizeof(*q));
}

static void mq_copy(struct mqueue *to, const struct mqueue *from)
{
    uint32_t i;
    uint32_t r;

    memset(to, 0, sizeof(*to));
    for (i = 0; i < from->n; i++) {
        for (r = 0; r < from->groups[i].nruns; r++)
            mq_push(to, from->groups[i].xid, from->groups[i].runs[r].paddr,
                    from->groups[i].runs[r].count);
    }
}

static void model_copy(struct model *to, const struct model *from)
{
    *to = *from;
    mq_copy(&to->mainq, &from->mainq);
    mq_copy(&to->poolq, &from->poolq);
}

static void model_begin(struct model *m, uint64_t xid)
{
    if (m->mainq.blocks * 32u > m->blocks) {
        while (m->mainq.n > 0 && m->mainq.blocks * 64u > m->blocks)
            mq_release_oldest(&m->mainq, m->cstate, 0);
    }
    while (m->mainq.n > 0 && m->mainq.groups[0].xid + 33u <= xid)
        mq_release_oldest(&m->mainq, m->cstate, 0);
}

static uint64_t model_content_free(const struct model *m)
{
    uint64_t i;
    uint64_t free = 0;
    for (i = m->content_start; i < m->blocks; i++) {
        if (m->cstate[i] == 0)
            free++;
    }
    return free;
}

static int model_has_content_run(const struct model *m, uint64_t count)
{
    uint64_t i;
    uint64_t run = 0;
    for (i = m->content_start; i < m->blocks; i++) {
        if (m->cstate[i] == 0) {
            run++;
            if (run >= count)
                return 1;
        }
        else {
            run = 0;
        }
    }
    return 0;
}

static int model_can_alloc(const struct model *m, uint64_t count, int data)
{
    uint64_t free = model_content_free(m);
    if (count > free)
        return 0;
    if (data && free - count < m->reserve)
        return 0;
    return model_has_content_run(m, count);
}

static int model_can_pool(const struct model *m, uint32_t count)
{
    uint32_t i;
    uint32_t free = 0;
    uint32_t run = 0;
    for (i = 0; i < m->pool_blocks; i++) {
        if (m->pstate[i] == 0) {
            free++;
            run++;
            if (run >= count)
                run = count;
        }
        else {
            run = 0;
        }
    }
    if (free < count)
        return 0;
    run = 0;
    for (i = 0; i < m->pool_blocks; i++) {
        if (m->pstate[i] == 0) {
            run++;
            if (run >= count)
                return 1;
        }
        else {
            run = 0;
        }
    }
    return 0;
}

static void model_verify(struct model *m, struct apfs_spaceman *sm, uint64_t xid)
{
    struct apfs_sm_counts c;
    uint64_t cfree = 0;
    uint64_t clive = 0;
    uint64_t cqueue = 0;
    uint64_t plive = 0;
    uint64_t pqueue = 0;
    uint64_t pfree = 0;
    uint64_t i;
    uint32_t bytes = 0;
    const uint8_t *bm;
    int ok = 1;
    int rc;

    rc = apfs_spaceman_counts(sm, &c);
    CHECK(rc == APFS_ERR_OK, "counts rc %d at xid %llu", rc, (unsigned long long)xid);
    for (i = m->content_start; i < m->blocks; i++) {
        if (m->cstate[i] == 0)
            cfree++;
        else if (m->cstate[i] == 1)
            clive++;
        else
            cqueue++;
    }
    for (i = 0; i < m->pool_blocks; i++) {
        if (m->pstate[i] == 0)
            pfree++;
        else if (m->pstate[i] == 1)
            plive++;
        else
            pqueue++;
    }
    CHECK(c.content_start == m->content_start && c.content_blocks == m->blocks - m->content_start,
          "layout at xid %llu", (unsigned long long)xid);
    CHECK(c.content_free == cfree, "free %llu model %llu at xid %llu",
          (unsigned long long)c.content_free, (unsigned long long)cfree, (unsigned long long)xid);
    CHECK(c.content_allocated == clive + cqueue, "allocated %llu model %llu at xid %llu",
          (unsigned long long)c.content_allocated, (unsigned long long)(clive + cqueue),
          (unsigned long long)xid);
    CHECK(c.content_free + c.content_allocated == c.content_blocks, "content sum at xid %llu",
          (unsigned long long)xid);
    CHECK(c.main_queue_blocks == cqueue && c.main_queue_blocks == m->mainq.blocks,
          "queue %llu model %llu at xid %llu", (unsigned long long)c.main_queue_blocks,
          (unsigned long long)m->mainq.blocks, (unsigned long long)xid);
    CHECK(c.main_queue_xids == m->mainq.n, "queue xids %llu model %u at xid %llu",
          (unsigned long long)c.main_queue_xids, m->mainq.n, (unsigned long long)xid);
    CHECK(c.oldest_main_xid == (m->mainq.n > 0 ? m->mainq.groups[0].xid : 0u),
          "oldest %llu at xid %llu", (unsigned long long)c.oldest_main_xid,
          (unsigned long long)xid);
    CHECK(c.pool_blocks == m->pool_blocks && c.pool_free == pfree &&
              c.pool_allocated == plive + pqueue,
          "pool free %llu allocated %llu at xid %llu", (unsigned long long)c.pool_free,
          (unsigned long long)c.pool_allocated, (unsigned long long)xid);
    CHECK(c.pool_free + c.pool_allocated == c.pool_blocks, "pool sum at xid %llu",
          (unsigned long long)xid);
    CHECK(c.pool_queue_blocks == pqueue && c.pool_queue_blocks == m->poolq.blocks,
          "pool queue %llu model %llu at xid %llu", (unsigned long long)c.pool_queue_blocks,
          (unsigned long long)m->poolq.blocks, (unsigned long long)xid);
    CHECK(c.pool_queue_xids == m->poolq.n, "pool queue xids at xid %llu", (unsigned long long)xid);
    CHECK(c.oldest_pool_xid == (m->poolq.n > 0 ? m->poolq.groups[0].xid : 0u),
          "pool oldest at xid %llu", (unsigned long long)xid);

    for (i = 0; i < m->blocks; i++) {
        int want = (i < m->content_start) || m->cstate[i] != 0;
        if (apfs_spaceman_block_allocated(sm, i) != want) {
            ok = 0;
            break;
        }
    }
    CHECK(ok, "block bit mismatch at %llu xid %llu", (unsigned long long)i,
          (unsigned long long)xid);
    bm = apfs_spaceman_chunk_bitmap(sm, 0, &bytes);
    CHECK(bm != NULL && bytes == 128 && bytes == (uint32_t)((m->blocks + 7u) / 8u),
          "chunk bitmap %p %u bytes", (const void *)bm, bytes);
    ok = (bm != NULL);
    if (bm != NULL) {
        for (i = 0; i < m->blocks; i++) {
            int want = (i < m->content_start) || m->cstate[i] != 0;
            int got = (bm[i >> 3] >> (i & 7u)) & 1;
            if (want != got) {
                ok = 0;
                break;
            }
        }
        for (i = m->blocks; i < (uint64_t)bytes * 8u; i++) {
            if ((bm[i >> 3] >> (i & 7u)) & 1)
                ok = 0;
        }
    }
    CHECK(ok, "chunk bitmap mismatch at xid %llu", (unsigned long long)xid);
    ok = 1;
    for (i = 0; i < m->pool_blocks; i++) {
        if (apfs_spaceman_pool_block_allocated(sm, m->pool_start + i) != (m->pstate[i] != 0)) {
            ok = 0;
            break;
        }
    }
    CHECK(ok, "pool bit mismatch at xid %llu", (unsigned long long)xid);
    rc = apfs_spaceman_check(sm);
    CHECK(rc == APFS_ERR_OK, "check rc %d at xid %llu", rc, (unsigned long long)xid);
}

static void ring_init(struct ring_model *r, uint32_t slots, uint32_t s)
{
    uint32_t i;
    memset(r, 0, sizeof(*r));
    r->slots = slots;
    r->s = s;
    r->head = s;
    r->tail = slots - 1u;
    for (i = 0; i < slots; i++)
        r->next[i] = (uint16_t)(i + 1u < slots ? i + 1u : 0xffffu);
    for (i = 0; i < s; i++)
        r->cur[i] = (uint16_t)i;
}

static void ring_step(struct ring_model *r, uint64_t ring_start, uint64_t *out)
{
    uint16_t news[8];
    uint32_t i;
    for (i = 0; i < r->s; i++) {
        uint32_t slot = r->head;
        news[i] = (uint16_t)slot;
        r->head = r->next[slot];
        r->next[slot] = 0xffffu;
    }
    for (i = 0; i < r->s; i++) {
        uint16_t old = r->cur[i];
        r->next[r->tail] = old;
        r->next[old] = 0xffffu;
        r->tail = old;
    }
    for (i = 0; i < r->s; i++) {
        r->cur[i] = news[i];
        out[i] = ring_start + news[i];
    }
}

static void test_random(uint64_t ops)
{
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman_options opt = {8, 32};
    struct model m;
    struct ring_model ring;
    struct apfs_sm_counts c;
    uint64_t bmb[4];
    uint64_t expbm[4];
    uint64_t ring_start;
    uint64_t xid = 0;
    uint64_t done = 0;
    uint64_t aborts = 0;
    uint64_t i;
    uint32_t j;
    int rc;

    memset(&m, 0, sizeof(m));
    rc = apfs_spaceman_create(&g_host, BLOCK, MODEL_BLOCKS, &opt, &sm);
    CHECK(rc == APFS_ERR_OK && sm != NULL, "create rc %d", rc);
    if (sm == NULL)
        return;
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    m.blocks = MODEL_BLOCKS;
    m.content_start = c.content_start;
    m.pool_start = c.pool_start;
    m.pool_blocks = (uint32_t)c.pool_blocks;
    m.reserve = 32;
    ring_start = c.pool_bitmap_start;
    ring_init(&ring, (uint32_t)c.pool_bitmap_slots, (uint32_t)c.pool_bitmap_blocks);
    if (ring.slots > 64u || ring.s > 8u) {
        CHECK(0, "ring model too small");
        apfs_spaceman_destroy(sm);
        return;
    }
    g_rng = 0x51ed270b2f41ull;
    while (done < ops) {
        struct model before;
        struct apfs_sm_counts was;
        uint32_t acts;
        uint32_t a;
        const int give_up = rnd(4u) == 0;
        xid++;
        model_copy(&before, &m);
        CHECK(apfs_spaceman_counts(sm, &was) == APFS_ERR_OK, "counts before");
        model_begin(&m, xid);
        rc = apfs_spaceman_begin(sm, xid);
        CHECK(rc == APFS_ERR_OK, "begin %llu rc %d", (unsigned long long)xid, rc);
        if (rc != APFS_ERR_OK)
            break;
        acts = 1u + rnd(6u);
        for (a = 0; a < acts; a++) {
            uint32_t pick = rnd(100u);
            if (pick < 55u) {
                uint64_t count = 1u + rnd(8u);
                int data = rnd(4u) != 0;
                uint64_t p = 0;
                int expect;
                if (rnd(16u) == 0)
                    count = 1u + rnd(48u);
                expect = model_can_alloc(&m, count, data);
                rc = apfs_spaceman_alloc(sm, count, data, &p);
                if (expect) {
                    CHECK(rc == APFS_ERR_OK, "alloc %llu data %d rc %d xid %llu",
                          (unsigned long long)count, data, rc, (unsigned long long)xid);
                    if (rc == APFS_ERR_OK) {
                        int valid = p >= m.content_start && p < m.blocks && count <= m.blocks - p;
                        for (i = 0; valid && i < count; i++) {
                            if (m.cstate[p + i] != 0)
                                valid = 0;
                        }
                        CHECK(valid, "alloc returned bad range %llu+%llu", (unsigned long long)p,
                              (unsigned long long)count);
                        for (i = 0; i < count; i++)
                            m.cstate[p + i] = 1;
                    }
                }
                else {
                    CHECK(rc == APFS_ERR_NOSPACE, "alloc %llu data %d expected NOSPACE rc %d",
                          (unsigned long long)count, data, rc);
                }
            }
            else if (pick < 80u) {
                uint64_t span = m.blocks - m.content_start;
                uint64_t r0 = (uint64_t)rnd((uint32_t)span);
                uint64_t idx = 0;
                int found = 0;
                for (i = 0; i < span; i++) {
                    idx = (r0 + i) % span + m.content_start;
                    if (m.cstate[idx] == 1) {
                        found = 1;
                        break;
                    }
                }
                if (found) {
                    uint64_t lo = idx;
                    uint64_t hi = idx;
                    uint64_t runlen;
                    uint64_t len;
                    uint64_t start;
                    while (lo > m.content_start && m.cstate[lo - 1] == 1)
                        lo--;
                    while (hi + 1 < m.blocks && m.cstate[hi + 1] == 1)
                        hi++;
                    runlen = hi - lo + 1;
                    len = 1u + rnd(runlen > 8u ? 8u : (uint32_t)runlen);
                    start = lo + rnd((uint32_t)(runlen - len + 1u));
                    rc = apfs_spaceman_free(sm, start, len);
                    CHECK(rc == APFS_ERR_OK, "free %llu+%llu rc %d xid %llu",
                          (unsigned long long)start, (unsigned long long)len, rc,
                          (unsigned long long)xid);
                    if (rc == APFS_ERR_OK) {
                        for (i = 0; i < len; i++)
                            m.cstate[start + i] = 2;
                        mq_push(&m.mainq, xid, start, len);
                    }
                }
            }
            else if (pick < 88u) {
                uint32_t count = 1u + rnd(2u);
                uint64_t p = 0;
                int expect;
                while (!model_can_pool(&m, count) && m.poolq.n > 0 &&
                       m.poolq.groups[0].xid + APFS_SM_POOL_HOLD <= xid)
                    mq_release_oldest(&m.poolq, m.pstate, m.pool_start);
                expect = model_can_pool(&m, count);
                rc = apfs_spaceman_pool_alloc(sm, count, &p);
                if (expect) {
                    CHECK(rc == APFS_ERR_OK, "pool alloc %u rc %d", count, rc);
                    if (rc == APFS_ERR_OK) {
                        int valid = p >= m.pool_start && p <= m.pool_start + m.pool_blocks &&
                                    count <= m.pool_start + m.pool_blocks - p;
                        for (j = 0; valid && j < count; j++) {
                            if (m.pstate[p + j - m.pool_start] != 0)
                                valid = 0;
                        }
                        CHECK(valid, "pool alloc bad %llu", (unsigned long long)p);
                        for (j = 0; j < count; j++)
                            m.pstate[p + j - m.pool_start] = 1;
                    }
                }
                else {
                    CHECK(rc == APFS_ERR_NOSPACE, "pool alloc %u expected NOSPACE rc %d", count,
                          rc);
                }
            }
            else if (pick < 94u) {
                uint32_t r0 = rnd(m.pool_blocks);
                uint32_t idx = 0;
                int found = 0;
                for (j = 0; j < m.pool_blocks; j++) {
                    idx = (r0 + j) % m.pool_blocks;
                    if (m.pstate[idx] == 1) {
                        found = 1;
                        break;
                    }
                }
                if (found) {
                    uint32_t lo = idx;
                    uint32_t hi = idx;
                    uint32_t runlen;
                    uint32_t len;
                    uint32_t start;
                    while (lo > 0 && m.pstate[lo - 1] == 1)
                        lo--;
                    while (hi + 1 < m.pool_blocks && m.pstate[hi + 1] == 1)
                        hi++;
                    runlen = hi - lo + 1u;
                    len = 1u + rnd(runlen);
                    start = lo + rnd(runlen - len + 1u);
                    rc = apfs_spaceman_pool_free(sm, m.pool_start + start, len);
                    CHECK(rc == APFS_ERR_OK, "pool free %u+%u rc %d", start, len, rc);
                    if (rc == APFS_ERR_OK) {
                        for (j = 0; j < len; j++)
                            m.pstate[start + j] = 2;
                        mq_push(&m.poolq, xid, m.pool_start + start, len);
                    }
                }
            }
            else {
                if (rnd(2u) == 0) {
                    uint64_t span = m.blocks - m.content_start;
                    uint64_t idx = m.content_start + rnd((uint32_t)span);
                    if (m.cstate[idx] == 0 || m.cstate[idx] == 2) {
                        rc = apfs_spaceman_free(sm, idx, 1);
                        CHECK(rc == APFS_ERR_CORRUPT, "bad free state %u rc %d",
                              (unsigned)m.cstate[idx], rc);
                    }
                }
                else {
                    uint32_t idx = rnd(m.pool_blocks);
                    if (m.pstate[idx] == 0 || m.pstate[idx] == 2) {
                        rc = apfs_spaceman_pool_free(sm, m.pool_start + idx, 1);
                        CHECK(rc == APFS_ERR_CORRUPT, "bad pool free state %u rc %d",
                              (unsigned)m.pstate[idx], rc);
                    }
                }
            }
        }
        done += (uint64_t)acts + 2u;
        if (give_up) {
            /* An abort leaves what was there before begin, and the xid can be used again. */
            apfs_spaceman_abort(sm);
            mq_clear(&m.mainq);
            mq_clear(&m.poolq);
            m = before;
            CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK && memcmp(&c, &was, sizeof(c)) == 0,
                  "abort of xid %llu restores the counts", (unsigned long long)xid);
            model_verify(&m, sm, xid);
            xid--;
            aborts++;
            continue;
        }
        mq_clear(&before.mainq);
        mq_clear(&before.poolq);
        ring_step(&ring, ring_start, expbm);
        rc = apfs_spaceman_end(sm, bmb);
        CHECK(rc == APFS_ERR_OK, "end xid %llu rc %d", (unsigned long long)xid, rc);
        for (j = 0; j < ring.s; j++) {
            CHECK(bmb[j] == expbm[j], "ring slot %u got %llu expected %llu", j,
                  (unsigned long long)bmb[j], (unsigned long long)expbm[j]);
        }
        CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
        CHECK(c.pool_bitmap_first_slot == ring.cur[0], "first slot %llu expected %u at xid %llu",
              (unsigned long long)c.pool_bitmap_first_slot, ring.cur[0], (unsigned long long)xid);
        CHECK(c.pool_bitmap_xid == xid, "bitmap xid %llu at xid %llu",
              (unsigned long long)c.pool_bitmap_xid, (unsigned long long)xid);
        model_verify(&m, sm, xid);
    }
    CHECK(ops < 1000 || aborts > 100, "only %llu aborts", (unsigned long long)aborts);

    /* Drain: free everything live in one transaction, then let the queues release. */
    xid++;
    model_begin(&m, xid);
    CHECK(apfs_spaceman_begin(sm, xid) == APFS_ERR_OK, "drain begin");
    for (i = m.content_start; i < m.blocks; i++) {
        if (m.cstate[i] == 1) {
            uint64_t hi = i;
            uint64_t k;
            while (hi < m.blocks && m.cstate[hi] == 1)
                hi++;
            rc = apfs_spaceman_free(sm, i, hi - i);
            CHECK(rc == APFS_ERR_OK, "drain free %llu+%llu rc %d", (unsigned long long)i,
                  (unsigned long long)(hi - i), rc);
            if (rc == APFS_ERR_OK) {
                for (k = i; k < hi; k++)
                    m.cstate[k] = 2;
                mq_push(&m.mainq, xid, i, hi - i);
            }
            i = hi - 1u;
        }
    }
    for (j = 0; j < m.pool_blocks; j++) {
        if (m.pstate[j] == 1) {
            rc = apfs_spaceman_pool_free(sm, m.pool_start + j, 1);
            CHECK(rc == APFS_ERR_OK, "drain pool free %u rc %d", j, rc);
            if (rc == APFS_ERR_OK) {
                m.pstate[j] = 2;
                mq_push(&m.poolq, xid, m.pool_start + j, 1);
            }
        }
    }
    ring_step(&ring, ring_start, expbm);
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "drain end");
    for (j = 0; j < ring.s; j++)
        CHECK(bmb[j] == expbm[j], "drain ring slot %u", j);
    model_verify(&m, sm, xid);
    {
        uint32_t kept_pool = m.poolq.n;
        for (j = 0; j < 40u && m.mainq.n > 0; j++) {
            xid++;
            model_begin(&m, xid);
            CHECK(apfs_spaceman_begin(sm, xid) == APFS_ERR_OK, "drain release begin");
            ring_step(&ring, ring_start, expbm);
            CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "drain release end");
            for (i = 0; i < ring.s; i++)
                CHECK(bmb[i] == expbm[i], "drain release ring slot %llu", (unsigned long long)i);
            model_verify(&m, sm, xid);
        }
        CHECK(m.mainq.n == 0, "main queue drained: %u left", m.mainq.n);
        CHECK(m.poolq.n == kept_pool && kept_pool > 0, "pool queue kept until needed: %u/%u",
              m.poolq.n, kept_pool);
    }
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "final counts");
    CHECK(c.content_free == c.content_blocks && c.content_allocated == 0 &&
              c.pool_free == c.pool_blocks - c.pool_queue_blocks &&
              c.pool_allocated == c.pool_queue_blocks,
          "final free %llu/%llu pool %llu/%llu queue %llu", (unsigned long long)c.content_free,
          (unsigned long long)c.content_blocks, (unsigned long long)c.pool_free,
          (unsigned long long)c.pool_blocks, (unsigned long long)c.pool_queue_blocks);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "final check");

    mq_clear(&m.mainq);
    mq_clear(&m.poolq);
    apfs_spaceman_destroy(sm);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu bad %llu",
          (unsigned long long)g_heap_live, (unsigned long long)g_heap_bad);
}

struct disk_blk {
    uint64_t paddr;
    uint8_t data[BLOCK];
};

struct mem_disk {
    struct disk_blk *b;
    size_t n;
    size_t cap;
};

static int disk_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    struct mem_disk *d = dev;
    uint32_t i;

    for (i = 0; i < count; i++) {
        size_t j;
        int found = 0;

        for (j = d->n; j > 0; j--) {
            if (d->b[j - 1].paddr == paddr + i) {
                memcpy((uint8_t *)buf + (size_t)i * BLOCK, d->b[j - 1].data, BLOCK);
                found = 1;
                break;
            }
        }
        if (!found)
            return 1;
    }
    return 0;
}

static int disk_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    struct mem_disk *d = dev;
    uint32_t i;

    for (i = 0; i < count; i++) {
        if (d->n == d->cap) {
            size_t cap = d->cap == 0 ? 64 : d->cap * 2;
            struct disk_blk *g = realloc(d->b, cap * sizeof(*g));

            if (g == NULL)
                return APFS_ERR_NOMEM;
            d->b = g;
            d->cap = cap;
        }
        d->b[d->n].paddr = paddr + i;
        memcpy(d->b[d->n].data, (const uint8_t *)buf + (size_t)i * BLOCK, BLOCK);
        d->n++;
    }
    return 0;
}

struct cab_q_ent {
    uint64_t xid, paddr, count;
};

struct cab_q {
    struct cab_q_ent e[1024];
    uint32_t n;
};

static int cab_q_cb(void *arg, uint64_t xid, uint64_t paddr, uint64_t count)
{
    struct cab_q *q = arg;

    if (q->n < 1024) {
        q->e[q->n].xid = xid;
        q->e[q->n].paddr = paddr;
        q->e[q->n].count = count;
        q->n++;
    }
    return APFS_ERR_OK;
}

/* An 8 TiB container (2^31 blocks, 65536 chunks, 521 CIBs, 2 CABs): finish,
 * reopen through load and empty transactions keep the CABs and pool queue. */
static void test_cab_container(void)
{
    static const uint64_t blocks = 2147483648ull;
    struct apfs_sm_geom g;
    struct apfs_spaceman_options opt = {8, 0};
    struct mem_disk disk;
    struct apfs_host host;
    struct apfs_spaceman *sm1 = NULL;
    struct apfs_spaceman *sm2 = NULL;
    struct apfs_spaceman *sm3 = NULL;
    struct apfs_spaceman *sm4 = NULL;
    struct apfs_sm_counts c0, c1, c2, c3, c4;
    uint8_t *obj = NULL;
    uint32_t bytes = 0;
    uint64_t p = 0;
    uint64_t xid;
    struct cab_q cq;
    uint32_t qi;
    int rc;

    memset(&cq, 0, sizeof(cq));
    memset(&disk, 0, sizeof(disk));
    memset(&host, 0, sizeof(host));
    host.dev = &disk;
    host.block_size = BLOCK;
    host.read_blocks = disk_read;
    host.write_blocks = disk_write;
    host.alloc = host_alloc;
    host.free = host_free;
    rc = apfs_sm_geometry(BLOCK, blocks, &g);
    CHECK(rc == APFS_ERR_OK, "8TiB geometry rc %d", rc);
    CHECK(g.chunks == 65536 && g.cibs == 521 && g.cabs == 2 && g.pool_blocks == 198177,
          "8TiB geometry chunks %llu cibs %u cabs %u pool %llu", (unsigned long long)g.chunks,
          g.cibs, g.cabs, (unsigned long long)g.pool_blocks);

    CHECK(apfs_spaceman_create(&host, BLOCK, blocks, &opt, &sm1) == APFS_ERR_OK, "create 8TiB");
    if (sm1 == NULL)
        goto out;
    CHECK(apfs_spaceman_begin(sm1, 1) == APFS_ERR_OK, "begin 1");
    CHECK(apfs_spaceman_alloc(sm1, 1, 0, &p) == APFS_ERR_OK, "content alloc");
    CHECK(apfs_spaceman_finish(sm1, 1, &g_next_oid, &obj, &bytes) == APFS_ERR_OK, "finish 1");
    CHECK(bytes == g.sm_bytes, "sm bytes %u expected %u", bytes, g.sm_bytes);
    CHECK(apfs_spaceman_counts(sm1, &c0) == APFS_ERR_OK, "counts 1");
    CHECK(c0.pool_blocks == g.pool_blocks, "pool blocks");
    CHECK(c0.pool_queue_blocks == 0 && c0.oldest_pool_xid == 0, "first queue empty");
    /* 7 chunk bitmaps (the fixed blocks cross 7 chunks), 521 CIBs and 2 CABs. */
    CHECK(c0.pool_free == g.pool_blocks - 530, "first pool free %llu",
          (unsigned long long)c0.pool_free);

    CHECK(apfs_spaceman_create(&host, BLOCK, blocks, &opt, &sm2) == APFS_ERR_OK,
          "create 8TiB reopen");
    if (sm2 != NULL) {
        rc = apfs_spaceman_load(sm2, obj, bytes);
        CHECK(rc == APFS_ERR_OK, "load CAB checkpoint rc %d", rc);
        if (rc == APFS_ERR_OK) {
            CHECK(apfs_spaceman_counts(sm2, &c1) == APFS_ERR_OK, "counts load 1");
            CHECK(memcmp(&c0, &c1, sizeof(c0)) == 0, "load 1 matches finish 1");
            CHECK(apfs_spaceman_check(sm2) == APFS_ERR_OK, "check loaded CAB sm");
        }
        apfs_spaceman_pool_block_allocated(sm2, c0.pool_start);
    }
    host_free(obj, bytes);
    obj = NULL;

    if (sm2 != NULL) {
        CHECK(apfs_spaceman_begin(sm2, 2) == APFS_ERR_OK, "begin 2");
        CHECK(apfs_spaceman_alloc(sm2, 1, 0, &p) == APFS_ERR_OK, "content alloc 2");
        CHECK(apfs_spaceman_finish(sm2, 2, &g_next_oid, &obj, &bytes) == APFS_ERR_OK,
              "finish 2 CAB");
        CHECK(apfs_spaceman_counts(sm2, &c2) == APFS_ERR_OK, "counts 2");
        /* One chunk changed: its bitmap, its CIB and the CAB above it, as on macOS (B.2). */
        CHECK(c2.pool_queue_blocks == 3 && c2.oldest_pool_xid == 2,
              "old bitmap, CIB and CAB queued: q %llu oldest %llu",
              (unsigned long long)c2.pool_queue_blocks, (unsigned long long)c2.oldest_pool_xid);
        CHECK(apfs_spaceman_check(sm2) == APFS_ERR_OK, "check 2");
        CHECK(apfs_spaceman_queue_walk(sm2, 1, cab_q_cb, &cq) == APFS_ERR_OK, "walk q");
        CHECK(cq.n > 0 && cq.n <= 1024, "queued records %u", cq.n);
    }
    if (obj != NULL) {
        CHECK(apfs_spaceman_create(&host, BLOCK, blocks, &opt, &sm3) == APFS_ERR_OK,
              "create 8TiB reopen 2");
        if (sm3 != NULL) {
            rc = apfs_spaceman_load(sm3, obj, bytes);
            CHECK(rc == APFS_ERR_OK, "load checkpoint 2 rc %d", rc);
            if (rc == APFS_ERR_OK) {
                for (qi = 0; qi < cq.n; qi++)
                    CHECK(apfs_spaceman_queue_load(sm3, 1, cq.e[qi].xid, cq.e[qi].paddr,
                                                   cq.e[qi].count) == APFS_ERR_OK,
                          "queue load");
                CHECK(apfs_spaceman_counts(sm3, &c3) == APFS_ERR_OK, "counts load 2");
                CHECK(memcmp(&c2, &c3, sizeof(c2)) == 0, "load 2 matches finish 2");
            }
        }
        host_free(obj, bytes);
        obj = NULL;
    }
    if (sm3 != NULL) {
        for (xid = 3; xid <= 42; xid++) {
            CHECK(apfs_spaceman_begin(sm3, xid) == APFS_ERR_OK, "empty begin");
            CHECK(apfs_spaceman_finish(sm3, xid, &g_next_oid, &obj, &bytes) == APFS_ERR_OK,
                  "empty finish");
            host_free(obj, bytes);
            obj = NULL;
        }
        CHECK(apfs_spaceman_counts(sm3, &c3) == APFS_ERR_OK, "counts after aging");
        CHECK(c3.oldest_pool_xid == 2 && c3.pool_queue_blocks == 3,
              "pool queue not aged on CAB container: oldest %llu q %llu",
              (unsigned long long)c3.oldest_pool_xid, (unsigned long long)c3.pool_queue_blocks);
        CHECK(apfs_spaceman_begin(sm3, 43) == APFS_ERR_OK, "begin final");
        CHECK(apfs_spaceman_finish(sm3, 43, &g_next_oid, &obj, &bytes) == APFS_ERR_OK,
              "finish final");
        CHECK(apfs_spaceman_counts(sm3, &c3) == APFS_ERR_OK, "counts final");
        if (obj != NULL) {
            CHECK(apfs_spaceman_create(&host, BLOCK, blocks, &opt, &sm4) == APFS_ERR_OK,
                  "create 8TiB reopen 3");
            if (sm4 != NULL) {
                rc = apfs_spaceman_load(sm4, obj, bytes);
                CHECK(rc == APFS_ERR_OK, "load final CAB checkpoint rc %d", rc);
                if (rc == APFS_ERR_OK) {
                    for (qi = 0; qi < cq.n; qi++)
                        CHECK(apfs_spaceman_queue_load(sm4, 1, cq.e[qi].xid, cq.e[qi].paddr,
                                                       cq.e[qi].count) == APFS_ERR_OK,
                              "queue load final");
                    CHECK(apfs_spaceman_counts(sm4, &c4) == APFS_ERR_OK, "counts final");
                    CHECK(memcmp(&c3, &c4, sizeof(c3)) == 0, "final load matches");
                }
            }
            host_free(obj, bytes);
            obj = NULL;
        }
    }
out:
    if (sm1 != NULL)
        apfs_spaceman_destroy(sm1);
    if (sm2 != NULL)
        apfs_spaceman_destroy(sm2);
    if (sm3 != NULL)
        apfs_spaceman_destroy(sm3);
    if (sm4 != NULL)
        apfs_spaceman_destroy(sm4);
    free(disk.b);
}

/* A sparse disk of 4 KiB blocks. Most bitmaps of a large container are all ones, so a block of
   one repeated byte takes no memory of its own. */
#define DISK_SLOTS (1u << 18)

struct big_block {
    uint64_t paddr;
    uint8_t *data; /* NULL: every byte is fill */
    uint8_t fill;
    uint8_t used;
};

struct big_disk {
    struct big_block *slot;
    uint64_t reads;
    uint64_t writes;
    long fail; /* I/O calls left before one fails; negative: none */
};

static struct big_block *big_slot(struct big_disk *d, uint64_t paddr)
{
    uint64_t i = (paddr * 0x9e3779b97f4a7c15ull) >> 46;

    while (d->slot[i].used && d->slot[i].paddr != paddr)
        i = (i + 1u) % DISK_SLOTS;
    return &d->slot[i];
}

static int big_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    struct big_disk *d = dev;
    uint32_t i;

    if (d->fail >= 0 && d->fail-- == 0)
        return 1;
    d->reads++;
    for (i = 0; i < count; i++) {
        const struct big_block *b = big_slot(d, paddr + i);
        uint8_t *to = (uint8_t *)buf + (size_t)i * BLOCK;

        if (b->used && b->data != NULL)
            memcpy(to, b->data, BLOCK);
        else
            memset(to, b->used ? b->fill : 0, BLOCK);
    }
    return 0;
}

static int big_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    struct big_disk *d = dev;
    uint32_t i;

    if (d->fail >= 0 && d->fail-- == 0)
        return 1;
    d->writes++;
    for (i = 0; i < count; i++) {
        struct big_block *b = big_slot(d, paddr + i);
        const uint8_t *from = (const uint8_t *)buf + (size_t)i * BLOCK;

        b->used = 1;
        b->paddr = paddr + i;
        b->fill = from[0];
        if (memcmp(from, from + 1, BLOCK - 1u) == 0) {
            free(b->data);
            b->data = NULL;
            continue;
        }
        if (b->data == NULL)
            b->data = xrealloc(NULL, BLOCK);
        memcpy(b->data, from, BLOCK);
    }
    return 0;
}

static void big_open(struct big_disk *d, struct apfs_host *host)
{
    memset(d, 0, sizeof(*d));
    d->slot = calloc(DISK_SLOTS, sizeof(*d->slot));
    if (d->slot == NULL)
        exit(2);
    d->fail = -1;
    memset(host, 0, sizeof(*host));
    host->dev = d;
    host->block_size = BLOCK;
    host->read_blocks = big_read;
    host->write_blocks = big_write;
    host->alloc = host_alloc;
    host->free = host_free;
}

static void big_close(struct big_disk *d)
{
    size_t i;

    for (i = 0; i < DISK_SLOTS; i++)
        free(d->slot[i].data);
    free(d->slot);
}

static double seconds(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

struct reload {
    struct apfs_spaceman *to;
    int pool;
    int rc;
};

static int reload_cb(void *arg, uint64_t xid, uint64_t paddr, uint64_t count)
{
    struct reload *r = arg;

    r->rc = apfs_spaceman_queue_load(r->to, r->pool, xid, paddr, count);
    return r->rc;
}

/* Opens what finish wrote, with the queues of the space manager that wrote it. */
static int reload(struct apfs_host *host, uint64_t blocks, const struct apfs_spaceman_options *opt,
                  const struct apfs_spaceman *from, const uint8_t *obj, uint32_t bytes,
                  struct apfs_spaceman **out)
{
    struct reload r = {NULL, 1, 0};
    int rc = apfs_spaceman_create(host, BLOCK, blocks, opt, &r.to);

    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_load(r.to, obj, bytes);
    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_queue_walk(from, 1, reload_cb, &r);
    r.pool = 0;
    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_queue_walk(from, 0, reload_cb, &r);
    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_load_done(r.to);
    if (rc != APFS_ERR_OK) {
        apfs_spaceman_destroy(r.to);
        r.to = NULL;
    }
    *out = r.to;
    return rc;
}

/* An 8 TiB container with one free block in every 64th chunk: the search has to pass full
   chunks without reading their bitmaps, and must not hold all of them in memory. */
static void test_nearly_full(void)
{
    const uint64_t blocks = 2147483648ull;
    const struct apfs_spaceman_options opt = {8, 0};
    const uint64_t part = blocks / 32u;
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman *again = NULL;
    struct apfs_sm_counts c;
    struct big_disk disk;
    struct apfs_host host;
    uint8_t *obj = NULL;
    uint32_t bytes = 0;
    uint64_t xid = 1;
    uint64_t p = 0;
    uint64_t at;
    uint64_t reads;
    uint64_t live;
    uint32_t got = 0;
    double start;
    int rc;

    big_open(&disk, &host);
    CHECK(apfs_spaceman_create(&host, BLOCK, blocks, &opt, &sm) == APFS_ERR_OK, "create 8 TiB");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK, "counts");
    for (at = c.content_start; at < blocks; at += part, xid++) {
        const uint64_t n = blocks - at < part ? blocks - at : part;

        host_free_if(&obj, bytes);
        CHECK(apfs_spaceman_begin(sm, xid) == APFS_ERR_OK, "begin fill");
        CHECK(apfs_spaceman_alloc(sm, n, 0, &p) == APFS_ERR_OK && p == at,
              "one run across %llu chunks", (unsigned long long)(n / 32768u));
        CHECK(apfs_spaceman_finish(sm, xid, &g_next_oid, &obj, &bytes) == APFS_ERR_OK,
              "finish fill");
    }
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK && c.content_free == 0, "full");
    host_free_if(&obj, bytes);
    CHECK(apfs_spaceman_begin(sm, xid) == APFS_ERR_OK, "begin free");
    for (at = 64u * 32768u + 77u; at < blocks; at += 64u * 32768u)
        CHECK(apfs_spaceman_free(sm, at, 1) == APFS_ERR_OK, "free one of a chunk");
    CHECK(apfs_spaceman_finish(sm, xid, &g_next_oid, &obj, &bytes) == APFS_ERR_OK, "finish free");
    xid += APFS_SM_AGE;
    host_free_if(&obj, bytes);
    CHECK(apfs_spaceman_begin(sm, xid) == APFS_ERR_OK, "begin release");
    CHECK(apfs_spaceman_finish(sm, xid, &g_next_oid, &obj, &bytes) == APFS_ERR_OK,
          "finish release");
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK && c.content_free == 1023, "%llu holes",
          (unsigned long long)c.content_free);

    live = g_heap_live;
    disk.reads = 0;
    start = seconds();
    rc = reload(&host, blocks, &opt, sm, obj, bytes, &again);
    CHECK(rc == APFS_ERR_OK, "reopen rc %d", rc);
    printf("spaceman_model: open 8 TiB nearly full: %.3f ms, %llu reads\n",
           (seconds() - start) * 1e3, (unsigned long long)disk.reads);
    CHECK(disk.reads < 600, "open read %llu blocks: CIBs, CABs and the pool bitmap",
          (unsigned long long)disk.reads);
    if (again != NULL) {
        xid++;
        CHECK(apfs_spaceman_begin(again, xid) == APFS_ERR_OK, "begin alloc");
        disk.reads = 0;
        start = seconds();
        while ((rc = apfs_spaceman_alloc(again, 1, 0, &p)) == APFS_ERR_OK) {
            got++;
            CHECK(p % (64u * 32768u) == 77u, "hole at %llu", (unsigned long long)p);
        }
        printf("spaceman_model: %u single blocks from 1023 holes: %.3f ms, %llu reads\n", got,
               (seconds() - start) * 1e3, (unsigned long long)disk.reads);
        CHECK(rc == APFS_ERR_NOSPACE && got == 1023, "took %u rc %d", got, rc);
        CHECK(disk.reads == 1023, "one bitmap read for each chunk with a hole: %llu",
              (unsigned long long)disk.reads);
        apfs_spaceman_abort(again);
        CHECK(apfs_spaceman_counts(again, &c) == APFS_ERR_OK && c.content_free == 1023,
              "abort gives the holes back");
        CHECK(apfs_spaceman_begin(again, xid) == APFS_ERR_OK, "the same xid again");
        reads = disk.reads;
        CHECK(apfs_spaceman_alloc(again, 2, 0, &p) == APFS_ERR_NOSPACE, "no hole of two");
        CHECK(apfs_spaceman_alloc(again, 2, 0, &p) == APFS_ERR_NOSPACE, "no hole of two again");
        CHECK(disk.reads - reads < 3100, "a search that fails twice read %llu",
              (unsigned long long)(disk.reads - reads));
        apfs_spaceman_abort(again);
        CHECK(apfs_spaceman_check(again) == APFS_ERR_OK, "check, with every bitmap read");
        CHECK(g_heap_live - live < 1024u, "%llu allocations stay after reading every bitmap",
              (unsigned long long)(g_heap_live - live));
        apfs_spaceman_destroy(again);
    }
    host_free_if(&obj, bytes);
    apfs_spaceman_destroy(sm);
    big_close(&disk);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu", (unsigned long long)g_heap_live);
}

/* A run may start in one chunk and end in another, and the bits of the wrong chunk stay. */
static void test_runs_across_chunks(void)
{
    const struct apfs_spaceman_options opt = {8, 0};
    struct apfs_spaceman *sm = NULL;
    uint64_t bmb[4];
    uint64_t p = 0;
    uint64_t start;

    CHECK(apfs_spaceman_create(&g_host, BLOCK, 5u * 32768u, &opt, &sm) == APFS_ERR_OK, "create");
    CHECK(apfs_spaceman_begin(sm, 1) == APFS_ERR_OK, "begin");
    CHECK(apfs_spaceman_alloc(sm, 5u * 32768u - 42u, 0, &start) == APFS_ERR_OK && start == 42u,
          "all of it at %llu", (unsigned long long)start);
    /* Holes: 10 at the end of chunk 0 and 20 at the start of chunk 1; chunk 3 with the ends of
       its neighbours. */
    CHECK(apfs_spaceman_free(sm, 32758u, 30u) == APFS_ERR_OK, "free 30 across a border");
    CHECK(apfs_spaceman_free(sm, 3u * 32768u - 5u, 32768u + 9u) == APFS_ERR_OK, "free a chunk");
    CHECK(apfs_spaceman_end(sm, bmb) == APFS_ERR_OK, "end");
    CHECK(apfs_spaceman_begin(sm, 40) == APFS_ERR_OK, "begin 40");
    CHECK(apfs_spaceman_alloc(sm, 32768u + 10u, 0, &p) == APFS_ERR_NOSPACE, "one too many");
    CHECK(apfs_spaceman_alloc(sm, 32768u + 9u, 0, &p) == APFS_ERR_OK && p == 3u * 32768u - 5u,
          "over three chunks: %llu", (unsigned long long)p);
    CHECK(apfs_spaceman_owned(sm, p, 32768u + 9u) == 1, "owned");
    CHECK(apfs_spaceman_owned(sm, p - 1u, 2) == 0, "the block before is older");
    CHECK(apfs_spaceman_alloc(sm, 31u, 0, &p) == APFS_ERR_NOSPACE, "no 31");
    CHECK(apfs_spaceman_alloc(sm, 30u, 0, &p) == APFS_ERR_OK && p == 32758u, "over two: %llu",
          (unsigned long long)p);
    CHECK(apfs_spaceman_free(sm, p, 1) == APFS_ERR_OK && apfs_spaceman_owned(sm, p, 1) == 0,
          "a freed block is not owned");
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check");
    apfs_spaceman_abort(sm);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check after abort");
    CHECK(apfs_spaceman_owned(sm, 32758u, 1) == 0, "nothing is owned between transactions");
    apfs_spaceman_destroy(sm);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu", (unsigned long long)g_heap_live);
}

/* A transaction that frees more scattered blocks than the queue tree may hold: the commit gives
   the oldest xids back instead of writing a tree over its node limit. */
static void test_queue_limit(void)
{
    const uint64_t blocks = 262144; /* 1 GiB: 8 chunks, 116 nodes */
    const struct apfs_spaceman_options opt = {8, 0};
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman *again = NULL;
    struct apfs_sm_geom g;
    struct apfs_sm_counts c;
    struct big_disk disk;
    struct apfs_host host;
    uint8_t *obj = NULL;
    uint32_t bytes = 0;
    uint64_t records = 0;
    uint64_t p = 0;
    uint64_t i;
    double start;

    CHECK(apfs_sm_geometry(BLOCK, blocks, &g) == APFS_ERR_OK, "geometry");
    CHECK(apfs_sm_queue_tree_nodes(BLOCK, 0) == 1 && apfs_sm_queue_tree_nodes(BLOCK, 142) == 1 &&
              apfs_sm_queue_tree_nodes(BLOCK, 143) == 3 &&
              apfs_sm_queue_tree_nodes(BLOCK, 145) == 3 &&
              apfs_sm_queue_tree_nodes(BLOCK, 142u * 144u) == 143 &&
              apfs_sm_queue_tree_nodes(BLOCK, 142u * 144u + 1u) == 146,
          "nodes of a packed queue tree");
    big_open(&disk, &host);
    CHECK(apfs_spaceman_create(&host, BLOCK, blocks, &opt, &sm) == APFS_ERR_OK, "create");
    CHECK(apfs_spaceman_begin(sm, 1) == APFS_ERR_OK, "begin 1");
    CHECK(apfs_spaceman_alloc(sm, 200000, 0, &p) == APFS_ERR_OK, "alloc");
    CHECK(apfs_spaceman_free(sm, p + 199990u, 2) == APFS_ERR_OK, "free 2");
    CHECK(apfs_spaceman_finish(sm, 1, &g_next_oid, &obj, &bytes) == APFS_ERR_OK, "finish 1");
    host_free_if(&obj, bytes);
    CHECK(apfs_spaceman_begin(sm, 2) == APFS_ERR_OK, "begin 2");
    /* In an order that is neither up nor down. */
    start = seconds();
    for (i = 0; i < 90000u; i++) {
        const uint64_t k = i * 48611u % 90000u;

        if (apfs_spaceman_free(sm, p + 2u * k, 1) != APFS_ERR_OK)
            break;
    }
    CHECK(i == 90000u, "free %llu", (unsigned long long)i);
    printf("spaceman_model: 90000 scattered frees: %.3f ms\n", (seconds() - start) * 1e3);
    CHECK(apfs_spaceman_queue_records(sm, 0, &records) == APFS_ERR_OK && records == 90001u,
          "%llu records", (unsigned long long)records);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK, "check");
    CHECK(apfs_spaceman_finish(sm, 2, &g_next_oid, &obj, &bytes) == APFS_ERR_OK, "finish 2");
    CHECK(apfs_spaceman_queue_records(sm, 0, &records) == APFS_ERR_OK &&
              apfs_sm_queue_tree_nodes(BLOCK, records) <= g.main_node_limit,
          "%llu records left", (unsigned long long)records);
    CHECK(apfs_spaceman_counts(sm, &c) == APFS_ERR_OK && c.content_allocated == 200000u - 90002u,
          "allocated %llu", (unsigned long long)c.content_allocated);
    CHECK(reload(&host, blocks, &opt, sm, obj, bytes, &again) == APFS_ERR_OK, "reopen");
    if (again != NULL) {
        CHECK(apfs_spaceman_check(again) == APFS_ERR_OK, "check reopened");
        apfs_spaceman_destroy(again);
    }
    host_free_if(&obj, bytes);
    apfs_spaceman_destroy(sm);
    big_close(&disk);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu", (unsigned long long)g_heap_live);
}

/* Frees, allocations and a commit with every allocation and every I/O call failing in turn. An
   error before finish is taken back by abort; an error in finish ends the space manager. */
static void test_failures(void)
{
    const uint64_t blocks = 4u * 32768u;
    const struct apfs_spaceman_options opt = {8, 0};
    struct apfs_spaceman *sm = NULL;
    struct apfs_sm_counts was;
    struct apfs_sm_counts c;
    struct big_disk disk;
    struct apfs_host host;
    uint8_t *obj = NULL;
    uint32_t bytes = 0;
    uint64_t base = 0;
    uint64_t p = 0;
    long n;
    int kind;
    int failed_early = 0;
    int failed_late = 0;

    big_open(&disk, &host);
    CHECK(apfs_spaceman_create(&host, BLOCK, blocks, &opt, &sm) == APFS_ERR_OK, "create");
    CHECK(apfs_spaceman_begin(sm, 1) == APFS_ERR_OK, "begin 1");
    CHECK(apfs_spaceman_alloc(sm, 100000, 0, &base) == APFS_ERR_OK, "alloc");
    CHECK(apfs_spaceman_free(sm, base + 1000u, 40000) == APFS_ERR_OK, "free");
    CHECK(apfs_spaceman_finish(sm, 1, &g_next_oid, &obj, &bytes) == APFS_ERR_OK, "finish 1");
    for (kind = 0; kind < 2; kind++) {
        for (n = 0; n < 2000; n++) {
            struct apfs_spaceman *t = NULL;
            uint8_t *obj2 = NULL;
            uint32_t bytes2 = 0;
            int rc;

            CHECK(reload(&host, blocks, &opt, sm, obj, bytes, &t) == APFS_ERR_OK, "reopen");
            if (t == NULL)
                break;
            CHECK(apfs_spaceman_counts(t, &was) == APFS_ERR_OK, "counts");
            if (kind == 0)
                g_heap_fail = n;
            else
                disk.fail = n;
            rc = apfs_spaceman_begin(t, 2); /* releases the 40000 by amount */
            if (rc == APFS_ERR_OK) {
                rc = apfs_spaceman_alloc(t, 35000, 0, &p);
                if (rc == APFS_ERR_OK)
                    rc = apfs_spaceman_free(t, base, 7);
                if (rc == APFS_ERR_OK)
                    rc = apfs_spaceman_free(t, p + 5u, 7);
                if (rc != APFS_ERR_OK)
                    apfs_spaceman_abort(t);
            }
            if (rc != APFS_ERR_OK) {
                failed_early++;
                g_heap_fail = -1;
                disk.fail = -1;
                CHECK(rc == (kind == 0 ? APFS_ERR_NOMEM : APFS_ERR_IO), "rc %d", rc);
                CHECK(apfs_spaceman_counts(t, &c) == APFS_ERR_OK &&
                          memcmp(&c, &was, sizeof(c)) == 0,
                      "counts after failure %ld of kind %d", n, kind);
                CHECK(apfs_spaceman_check(t) == APFS_ERR_OK, "check after failure %ld", n);
                CHECK(apfs_spaceman_begin(t, 2) == APFS_ERR_OK, "begin after failure %ld", n);
                CHECK(apfs_spaceman_alloc(t, 35000, 0, &p) == APFS_ERR_OK, "alloc after it");
                apfs_spaceman_destroy(t);
                continue;
            }
            rc = apfs_spaceman_finish(t, 2, &g_next_oid, &obj2, &bytes2);
            g_heap_fail = -1;
            disk.fail = -1;
            if (rc != APFS_ERR_OK) {
                failed_late++;
                CHECK(obj2 == NULL, "no object after an error");
                CHECK(apfs_spaceman_begin(t, 3) == APFS_ERR_INVAL, "ended by an error of finish");
            }
            host_free_if(&obj2, bytes2);
            apfs_spaceman_destroy(t);
            if (rc == APFS_ERR_OK)
                break;
        }
    }
    CHECK(failed_early >= 8 && failed_late >= 6, "failures early %d late %d", failed_early,
          failed_late);
    host_free_if(&obj, bytes);
    apfs_spaceman_destroy(sm);
    big_close(&disk);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu bad %llu",
          (unsigned long long)g_heap_live, (unsigned long long)g_heap_bad);
}

static void put(uint8_t *p, uint64_t v, int bytes)
{
    int i;

    for (i = 0; i < bytes; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static uint64_t get(const uint8_t *p, int bytes)
{
    uint64_t v = 0;
    int i;

    for (i = bytes; i-- > 0;)
        v = v << 8 | p[i];
    return v;
}

static void reseal(uint8_t *p, uint32_t bytes)
{
    put(p, apfs_fletcher64(p, bytes), 8);
}

/* A container of 8 TiB, so with CABs: what is wrong in it has to be found, whether or not the
   checksums are right, and nothing read from it may reach outside its bounds. */
static void test_hostile(uint64_t rounds)
{
    const uint64_t blocks = 2147483648ull;
    const struct apfs_spaceman_options opt = {8, 0};
    struct apfs_spaceman *sm = NULL;
    struct apfs_spaceman *t = NULL;
    struct big_disk disk;
    struct apfs_host host;
    uint8_t *obj = NULL;
    uint8_t *bad;
    uint32_t bytes = 0;
    uint64_t p = 0;
    uint64_t where[4];
    uint8_t block[BLOCK];
    uint8_t was[BLOCK];
    uint64_t opened = 0;
    uint32_t addr;
    uint32_t next;
    uint32_t slot;
    uint64_t i;
    int k;

    big_open(&disk, &host);
    CHECK(apfs_spaceman_create(&host, BLOCK, blocks, &opt, &sm) == APFS_ERR_OK, "create");
    CHECK(apfs_spaceman_begin(sm, 1) == APFS_ERR_OK, "begin");
    CHECK(apfs_spaceman_alloc(sm, 100, 0, &p) == APFS_ERR_OK, "alloc");
    CHECK(apfs_spaceman_finish(sm, 1, &g_next_oid, &obj, &bytes) == APFS_ERR_OK, "finish");
    CHECK(apfs_spaceman_begin(sm, 2) == APFS_ERR_OK, "begin 2");
    CHECK(apfs_spaceman_free(sm, p, 50) == APFS_ERR_OK, "free");
    host_free_if(&obj, bytes);
    CHECK(apfs_spaceman_finish(sm, 2, &g_next_oid, &obj, &bytes) == APFS_ERR_OK, "finish 2");
    addr = (uint32_t)get(obj + 80, 4);
    slot = (uint32_t)get(obj + 328, 4);
    next = (uint32_t)get(obj + 332, 4);
    /* fsck_apfs reads the address list of the second device right after that of the first. */
    CHECK(get(obj + 96 + 32, 4) == addr + 8u * 2u, "the second list is at %llu, after 2 CABs",
          (unsigned long long)get(obj + 96 + 32, 4));
    CHECK(reload(&host, blocks, &opt, sm, obj, bytes, &t) == APFS_ERR_OK, "reopen");
    apfs_spaceman_destroy(t);

    bad = xrealloc(NULL, bytes);
    for (k = 0; k < 9; k++) {
        static const char *const what[9] = {"a ring list that starts at a current slot",
                                            "a ring list with a loop",
                                            "a ring tail elsewhere",
                                            "one slot twice in the newest bitmap",
                                            "a CAB outside the pool",
                                            "one CAB twice",
                                            "a wrong free count",
                                            "a queue count that is not the queue's",
                                            "a node limit of 0"};
        const uint32_t head = (uint32_t)get(obj + 320, 2);

        memcpy(bad, obj, bytes);
        if (k == 0)
            put(bad + 320, get(obj + slot, 2), 2);
        else if (k == 1)
            put(bad + next + 2u * head, head, 2);
        else if (k == 2)
            put(bad + 322, head, 2);
        else if (k == 3)
            put(bad + slot, get(obj + slot + 2, 2), 2);
        else if (k == 4)
            put(bad + addr, 5, 8);
        else if (k == 5)
            put(bad + addr, get(obj + addr + 8, 8), 8);
        else if (k == 6)
            put(bad + 72, get(obj + 72, 8) + 1u, 8);
        else if (k == 7)
            put(bad + 240, 51, 8);
        else
            put(bad + 264, 0, 2);
        reseal(bad, bytes);
        CHECK(reload(&host, blocks, &opt, sm, bad, bytes, &t) == APFS_ERR_CORRUPT, "%s", what[k]);
        apfs_spaceman_destroy(t);
        t = NULL;
    }
    memcpy(bad, obj, bytes);
    put(bad + 96, 1000, 8);
    reseal(bad, bytes);
    CHECK(reload(&host, blocks, &opt, sm, bad, bytes, &t) == APFS_ERR_UNSUPPORTED,
          "a second device");
    /* Queues that are to be shorter than a container of this size has them. */
    for (k = 0; k < 2; k++) {
        const uint32_t at = k == 0 ? 264 : 224;

        if (get(obj + at, 2) < 2)
            continue;
        memcpy(bad, obj, bytes);
        put(bad + at, get(obj + at, 2) - 1u, 2);
        reseal(bad, bytes);
        CHECK(reload(&host, blocks, &opt, sm, bad, bytes, &t) == APFS_ERR_UNSUPPORTED,
              "a node limit below the container's, at %u", at);
        apfs_spaceman_destroy(t);
        t = NULL;
        CHECK(k == 1 || get(obj + at, 2) >= 2, "the limit of the main queue is more than one");
    }

    /* The first CAB, its first CIB, the first chunk's bitmap and a block of the pool bitmap. */
    where[0] = get(obj + addr, 8);
    big_read(&disk, where[0], 1, block);
    where[1] = get(block + 40, 8);
    big_read(&disk, where[1], 1, block);
    where[2] = get(block + 40 + 24, 8);
    where[3] = 8u + get(obj + slot, 2);
    /* A chunk's bitmap that says something else than its CIB, and one that frees fixed blocks. */
    for (k = 0; k < 2; k++) {
        big_read(&disk, where[2], 1, was);
        memcpy(block, was, BLOCK);
        block[k == 0 ? 0 : 4000] ^= 1u;
        if (k == 1)
            block[1] ^= 1u << 3; /* bit 11 set again: the count is right, block 32000 is free */
        big_write(&disk, where[2], 1, block);
        CHECK(reload(&host, blocks, &opt, sm, obj, bytes, &t) == APFS_ERR_OK, "opens");
        if (t != NULL) {
            CHECK(apfs_spaceman_check(t) == APFS_ERR_CORRUPT, "the bitmap is found out %d", k);
            apfs_spaceman_destroy(t);
        }
        big_write(&disk, where[2], 1, was);
    }

    g_rng = 0xabcdef12345ull;
    for (i = 0; i < rounds; i++) {
        const uint32_t which = rnd(5u);
        uint32_t changes = 1u + rnd(3u);

        memcpy(bad, obj, bytes);
        if (which < 4u) {
            big_read(&disk, where[which], 1, was);
            memcpy(block, was, BLOCK);
        }
        while (changes-- > 0) {
            uint8_t *to = which < 4u ? block : bad;
            const uint32_t at = rnd(4u) == 0 ? rnd(BLOCK) : rnd(400u);

            if (rnd(2u) == 0)
                to[at] = (uint8_t)rnd(256u);
            else
                put(to + (at & ~7u), rnd(2u) == 0 ? UINT64_MAX : (uint64_t)rnd(1u << 20) << rnd(40),
                    8);
        }
        if (which < 2u)
            reseal(block, BLOCK);
        if (which < 4u)
            big_write(&disk, where[which], 1, block);
        else
            reseal(bad, bytes);
        if (reload(&host, blocks, &opt, sm, bad, bytes, &t) == APFS_ERR_OK) {
            uint8_t *obj2 = NULL;
            uint32_t bytes2 = 0;

            opened++;
            if (apfs_spaceman_begin(t, 40) == APFS_ERR_OK) {
                uint64_t q = 0;

                if (apfs_spaceman_alloc(t, 1u + rnd(70000u), 0, &q) == APFS_ERR_OK)
                    (void)apfs_spaceman_free(t, q, 1);
                if (rnd(2u) == 0)
                    apfs_spaceman_abort(t);
                else
                    (void)apfs_spaceman_finish(t, 40, &g_next_oid, &obj2, &bytes2);
            }
            host_free_if(&obj2, bytes2);
            apfs_spaceman_destroy(t);
        }
        t = NULL;
        if (which < 4u)
            big_write(&disk, where[which], 1, was);
    }
    printf("spaceman_model: %llu damaged containers, %llu opened\n", (unsigned long long)rounds,
           (unsigned long long)opened);
    free(bad);
    host_free_if(&obj, bytes);
    apfs_spaceman_destroy(sm);
    big_close(&disk);
    CHECK(g_heap_bad == 0 && g_heap_live == 0, "heap live %llu", (unsigned long long)g_heap_live);
}

int main(int argc, char **argv)
{
    uint64_t ops = 200000;
    const char *env = getenv("APFS_WRITE_OPS");

    if (env != NULL && *env != '\0')
        ops = strtoull(env, NULL, 10);
    (void)argc;
    (void)argv;
    test_geometry();
    test_layout_and_bits();
    test_age_rule();
    test_amount_rule();
    test_pool_hold();
    test_cab_container();
    test_reserve_and_full();
    test_multi_chunk();
    test_runs_across_chunks();
    test_queue_limit();
    test_nearly_full();
    test_failures();
    test_hostile(ops / 200u);
    test_errors();
    test_random(ops);
    printf("spaceman_model: %d passed, %d failed (ops %llu)\n", g_pass, g_fail,
           (unsigned long long)ops);
    if (g_fail > 0) {
        printf("FAIL\n");
        return 1;
    }
    printf("PASS\n");
    return 0;
}
