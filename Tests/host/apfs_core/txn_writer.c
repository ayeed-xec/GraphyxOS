/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * What the transaction writer must refuse, take back and survive, on images held in memory:
 * damage after open, blocks and object ids that are not the transaction's, abort, two containers
 * at once, power cuts that lose any part of the writes since the last barrier, and a failure of
 * every single read, write, barrier and allocation.
 *
 *   txn_writer <plain.raw> <roles.raw> [transactions]
 */

#include <apfs/apfs.h>
#include <apfs/txn.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 4096u
#define OBJECTS 64u

static int failures;
static int checks;
static uint64_t g_seed = 0x9e3779b97f4a7c15u;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            if (failures < 40)                                                                     \
                fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
        }                                                                                          \
    } while (0)

static uint32_t rnd(uint32_t below)
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return (uint32_t)((g_seed >> 32) % below);
}

/* ---- a disk in memory, with a log of the writes ---- */

struct write {
    uint64_t paddr;
    uint64_t epoch; /* barriers before it */
    uint8_t data[BLOCK];
};

struct disk {
    uint8_t *img;
    uint64_t blocks;
    int logging;
    struct write *log;
    size_t n;
    size_t cap;
    uint64_t epoch;
    long fail_io; /* this many more calls work, then every one fails; -1 for never */
    int io_failed;
};

static long g_heap_fail = -1; /* this many more allocations work, then one fails */
static long g_heap_live;

static int io_fails(struct disk *d)
{
    if (d->fail_io < 0)
        return 0;
    if (d->fail_io > 0) {
        d->fail_io--;
        return 0;
    }
    d->io_failed = 1;
    return 1;
}

static int disk_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    struct disk *d = dev;

    if (io_fails(d) || paddr > d->blocks || count > d->blocks - paddr)
        return 1;
    memcpy(buf, d->img + paddr * BLOCK, (size_t)count * BLOCK);
    return 0;
}

static int disk_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    struct disk *d = dev;
    uint32_t i;

    if (io_fails(d) || paddr > d->blocks || count > d->blocks - paddr)
        return 1;
    for (i = 0; i < count && d->logging; i++) {
        if (d->n == d->cap) {
            d->cap = d->cap == 0 ? 64 : d->cap * 2;
            d->log = realloc(d->log, d->cap * sizeof(*d->log));
            if (d->log == NULL)
                abort();
        }
        d->log[d->n].paddr = paddr + i;
        d->log[d->n].epoch = d->epoch;
        memcpy(d->log[d->n].data, (const uint8_t *)buf + (size_t)i * BLOCK, BLOCK);
        d->n++;
    }
    memcpy(d->img + paddr * BLOCK, buf, (size_t)count * BLOCK);
    return 0;
}

static int disk_barrier(void *dev)
{
    struct disk *d = dev;

    if (io_fails(d))
        return 1;
    d->epoch++;
    return 0;
}

static void *heap_alloc(size_t n)
{
    size_t *p;

    if (g_heap_fail == 0) {
        g_heap_fail = -1;
        return NULL;
    }
    if (g_heap_fail > 0)
        g_heap_fail--;
    p = malloc(n + 16u);
    if (p == NULL)
        return NULL;
    *p = n;
    memset(p + 2, 0xa5, n);
    g_heap_live++;
    return p + 2;
}

static void heap_free(void *p, size_t n)
{
    size_t *h = p;

    CHECK(h[-2] == n); /* a kernel allocator needs the right size */
    g_heap_live--;
    free(h - 2);
}

static struct apfs_host host_on(struct disk *d)
{
    struct apfs_host h;

    memset(&h, 0, sizeof(h));
    h.dev = d;
    h.block_size = BLOCK;
    h.read_blocks = disk_read;
    h.write_blocks = disk_write;
    h.barrier = disk_barrier;
    h.alloc = heap_alloc;
    h.free = heap_free;
    return h;
}

static struct disk disk_load(const char *path)
{
    struct disk d;
    FILE *f = fopen(path, "rb");
    long size;

    memset(&d, 0, sizeof(d));
    d.fail_io = -1;
    if (f == NULL || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0) {
        perror(path);
        exit(2);
    }
    rewind(f);
    d.blocks = (uint64_t)size / BLOCK;
    d.img = malloc((size_t)size);
    if (d.img == NULL || fread(d.img, 1, (size_t)size, f) != (size_t)size)
        exit(2);
    fclose(f);
    return d;
}

static struct disk disk_copy(const struct disk *from)
{
    struct disk d;

    memset(&d, 0, sizeof(d));
    d.fail_io = -1;
    d.blocks = from->blocks;
    d.img = malloc((size_t)d.blocks * BLOCK);
    if (d.img == NULL)
        exit(2);
    memcpy(d.img, from->img, (size_t)d.blocks * BLOCK);
    return d;
}

static void disk_free(struct disk *d)
{
    free(d->img);
    free(d->log);
    memset(d, 0, sizeof(*d));
}

/* ---- a model of the virtual objects ---- */

struct object {
    uint64_t oid; /* 0: none */
    uint32_t blocks;
    uint8_t fill;
};

struct model {
    struct object o[OBJECTS];
};

static void fill(uint8_t *buf, const struct object *o)
{
    uint32_t i;

    for (i = 0; i < o->blocks * BLOCK; i++)
        buf[i] = (uint8_t)(o->fill + i / 256u + i);
}

static uint64_t newest(struct disk *d)
{
    struct apfs_host h = host_on(d);
    struct apfs_nx nx;

    memset(&nx, 0, sizeof(nx));
    return apfs_nx_open(&h, &nx) == APFS_ERR_OK ? nx.xid : 0;
}

/* The writer's view of the container against the model: every object is there with its bytes, and
   the space manager agrees with itself. */
static int matches(struct apfs_writer *w, struct disk *d, const struct model *m)
{
    static uint8_t want[4 * BLOCK];
    uint32_t i;

    if (apfs_spaceman_check(apfs_writer_spaceman(w)) != APFS_ERR_OK)
        return 0;
    for (i = 0; i < OBJECTS; i++) {
        const struct object *o = &m->o[i];
        struct apfs_omap_val val;

        if (o->oid == 0)
            continue;
        if (apfs_omap_lookup(apfs_writer_omap(w), o->oid, UINT64_MAX, &val) != APFS_ERR_OK ||
            val.ov_size != o->blocks * BLOCK)
            return 0;
        fill(want, o);
        if (memcmp(d->img + val.ov_paddr * BLOCK, want, val.ov_size) != 0)
            return 0;
    }
    return 1;
}

static int reopens_as(struct disk *d, const struct model *m)
{
    struct apfs_host h = host_on(d);
    struct apfs_writer *w = NULL;
    int ok = apfs_writer_open(&h, &w) == APFS_ERR_OK && matches(w, d, m);

    apfs_writer_close(w);
    return ok;
}

/* A few random changes to the objects, in the transaction and in the model. */
static int random_changes(struct apfs_txn *t, struct model *m, uint32_t n)
{
    static uint8_t buf[4 * BLOCK];
    int rc = APFS_ERR_OK;

    while (n-- > 0 && rc == APFS_ERR_OK) {
        struct object *o = &m->o[rnd(OBJECTS)];

        if (o->oid != 0 && rnd(3) == 0) {
            rc = apfs_txn_delete_object(t, o->oid);
            o->oid = 0;
            continue;
        }
        if (o->oid == 0)
            rc = apfs_txn_new_oid(t, &o->oid);
        o->blocks = rnd(4) + 1u;
        o->fill = (uint8_t)rnd(256);
        fill(buf, o);
        if (rc == APFS_ERR_OK)
            rc = apfs_txn_set_object(t, o->oid, o->blocks * BLOCK, buf, NULL);
    }
    return rc;
}

/* ---- the tests ---- */

/* An object that is damaged while the container is open must not get a new checksum. */
static void test_damage_after_open(const struct disk *base)
{
    uint32_t bit;

    for (bit = 0; bit < BLOCK * 8u; bit += 1021u) {
        struct disk d = disk_copy(base);
        struct apfs_host h = host_on(&d);
        struct apfs_writer *w = NULL;
        struct apfs_txn *t = NULL;
        struct apfs_nx nx;
        uint64_t reaper = 0;
        uint64_t xid;

        memset(&nx, 0, sizeof(nx));
        CHECK(apfs_nx_open(&h, &nx) == APFS_ERR_OK);
        xid = nx.xid;
        CHECK(apfs_nx_checkpoint_lookup(&nx, APFS_OID_REAPER, &reaper) == APFS_ERR_OK);
        CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
        CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
        d.img[reaper * BLOCK + bit / 8u] ^= (uint8_t)(1u << bit % 8u);
        CHECK(apfs_txn_commit(t) == APFS_ERR_CKSUM);
        CHECK(apfs_txn_begin(w, &t) == APFS_ERR_CKSUM);
        apfs_writer_close(w);
        d.img[reaper * BLOCK + bit / 8u] ^= (uint8_t)(1u << bit % 8u);
        CHECK(newest(&d) == xid);
        disk_free(&d);
    }
}

static void test_refusals(const struct disk *base)
{
    static uint8_t buf[3 * BLOCK];
    struct disk d = disk_copy(base);
    struct apfs_host h = host_on(&d);
    struct apfs_writer *w = NULL;
    struct apfs_txn *t = NULL;
    struct apfs_writer_stats st;
    struct apfs_omap_val val;
    struct apfs_nx nx;
    uint64_t paddr = 0;
    uint64_t other = 0;
    uint64_t oid = 0;
    uint64_t next = 0;
    uint64_t p;

    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&h, &nx) == APFS_ERR_OK);
    CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
    CHECK(apfs_writer_stats(w, &st) == APFS_ERR_OK);
    CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
    CHECK(apfs_txn_xid(t) == nx.xid + 1u);
    /* No block may be written that the transaction did not allocate: not the rings, not block 0,
       not the space manager's, not content that is in use, not free blocks. */
    d.logging = 1;
    for (p = 0; p < d.blocks; p++)
        CHECK(apfs_txn_write(t, p, 1, buf) == APFS_ERR_INVAL);
    CHECK(apfs_txn_write(t, d.blocks, 1, buf) == APFS_ERR_INVAL);
    CHECK(apfs_txn_write(t, UINT64_MAX, 2, buf) == APFS_ERR_INVAL);
    CHECK(d.n == 0);
    CHECK(apfs_txn_alloc(t, 2, 0, &paddr) == APFS_ERR_OK);
    CHECK(apfs_txn_write(t, paddr, 2, buf) == APFS_ERR_OK);
    CHECK(d.n == 2);
    CHECK(apfs_txn_write(t, paddr, 3, buf) == APFS_ERR_INVAL);
    CHECK(apfs_txn_write(t, paddr - 1u, 2, buf) == APFS_ERR_INVAL);
    CHECK(apfs_txn_write(t, paddr, 0, buf) == APFS_ERR_INVAL);
    CHECK(d.n == 2);

    /* Object ids: only those that were given out, and not to an ephemeral object. */
    CHECK(apfs_txn_set_mapping(t, st.next_oid, BLOCK, paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, 4000, BLOCK, paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, 0, BLOCK, paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, 1, BLOCK, paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, APFS_OID_REAPER, BLOCK, paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_new_oid(t, &oid) == APFS_ERR_OK && oid == st.next_oid);
    CHECK(apfs_txn_new_oid(t, &next) == APFS_ERR_OK && next == oid + 1u);

    /* Sizes are whole blocks, and all of them the transaction's own. */
    CHECK(apfs_txn_set_mapping(t, oid, 100, paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, oid, 0, paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, oid, BLOCK + 512u, paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, oid, 3 * BLOCK, paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, oid, BLOCK, nx.omap_oid) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_object(t, oid, 100, buf, &other) == APFS_ERR_INVAL);
    CHECK(apfs_txn_delete_object(t, oid) == APFS_ERR_NOTFOUND);
    CHECK(apfs_txn_set_mapping(t, oid, 2 * BLOCK, paddr) == APFS_ERR_OK);

    /* An object of three blocks gets three blocks. */
    memset(buf, 0x5c, sizeof(buf));
    CHECK(apfs_txn_set_object(t, next, 3 * BLOCK, buf, &other) == APFS_ERR_OK);
    CHECK(apfs_spaceman_owned(apfs_writer_spaceman(w), other, 3));
    CHECK(memcmp(d.img + other * BLOCK, buf, sizeof(buf)) == 0);

    /* None of the refusals makes the transaction fail. */
    CHECK(apfs_txn_error(t) == APFS_ERR_OK);
    CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
    apfs_writer_close(w);
    w = NULL;
    CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
    CHECK(apfs_omap_lookup(apfs_writer_omap(w), next, UINT64_MAX, &val) == APFS_ERR_OK);
    CHECK(val.ov_paddr == other && val.ov_size == 3 * BLOCK);
    /* Its blocks now belong to a checkpoint. */
    CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
    CHECK(apfs_txn_write(t, other, 1, buf) == APFS_ERR_INVAL);
    apfs_writer_close(w);
    disk_free(&d);
}

/* A block that is freed twice belongs to two owners: no such state may become a checkpoint, also
   when a tree update, which cannot return an error for it, frees the block the second time. */
static void test_double_free(const struct disk *base)
{
    struct disk d = disk_copy(base);
    struct apfs_host h = host_on(&d);
    struct apfs_writer *w = NULL;
    struct apfs_txn *t = NULL;
    static uint8_t buf[BLOCK];
    uint64_t oid = 0;
    const uint64_t xid = newest(&d);

    CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
    CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
    CHECK(apfs_txn_free(t, apfs_writer_omap(w)->tree.root_paddr, 1) == APFS_ERR_OK);
    CHECK(apfs_txn_free(t, apfs_writer_omap(w)->tree.root_paddr, 1) != APFS_ERR_OK);
    CHECK(apfs_txn_error(t) == APFS_ERR_OK);
    CHECK(apfs_txn_new_oid(t, &oid) == APFS_ERR_OK);
    (void)apfs_txn_set_object(t, oid, BLOCK, buf, NULL);
    CHECK(apfs_txn_error(t) == APFS_ERR_CORRUPT);
    CHECK(apfs_txn_commit(t) == APFS_ERR_CORRUPT);
    CHECK(newest(&d) == xid);
    apfs_writer_close(w);
    disk_free(&d);
}

/* Abort puts everything back, and the writer goes on: the next commit gives the same image as if
   the aborted transaction had never been. */
static void test_abort(const struct disk *base)
{
    struct disk with = disk_copy(base);
    struct disk without = disk_copy(base);
    struct disk *disks[2] = {&without, &with};
    struct model model;
    uint32_t k;

    memset(&model, 0, sizeof(model));
    for (k = 0; k < 2; k++) {
        struct apfs_host h = host_on(disks[k]);
        struct apfs_writer *w = NULL;
        struct apfs_txn *t = NULL;
        uint32_t i;

        memset(&model, 0, sizeof(model));
        CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
        for (i = 0; i < 12; i++) {
            const uint64_t seed = 77u + i;

            if (k == 1) {
                struct apfs_writer_stats s0;
                struct apfs_writer_stats s1;
                struct apfs_sm_counts c0;
                struct apfs_sm_counts c1;
                struct model scratch = model;

                memset(&s0, 0, sizeof(s0));
                memset(&s1, 0, sizeof(s1));
                CHECK(apfs_writer_stats(w, &s0) == APFS_ERR_OK);
                CHECK(apfs_spaceman_counts(apfs_writer_spaceman(w), &c0) == APFS_ERR_OK);
                g_seed = 1234u + i;
                CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
                CHECK(random_changes(t, &scratch, 40) == APFS_ERR_OK);
                apfs_txn_abort(t);
                CHECK(apfs_writer_stats(w, &s1) == APFS_ERR_OK);
                CHECK(apfs_spaceman_counts(apfs_writer_spaceman(w), &c1) == APFS_ERR_OK);
                CHECK(memcmp(&s0, &s1, sizeof(s0)) == 0);
                CHECK(memcmp(&c0, &c1, sizeof(c0)) == 0);
                CHECK(matches(w, &with, &model));
            }
            g_seed = seed;
            CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
            CHECK(random_changes(t, &model, 20) == APFS_ERR_OK);
            CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        }
        apfs_writer_close(w);
        CHECK(reopens_as(disks[k], &model));
    }
    /* Block 0 to the end of the rings: the checkpoints are the same to the byte. */
    CHECK(newest(&with) == newest(&without));
    {
        struct apfs_host h = host_on(&with);
        struct apfs_nx nx;

        memset(&nx, 0, sizeof(nx));
        CHECK(apfs_nx_open(&h, &nx) == APFS_ERR_OK);
        CHECK(memcmp(with.img, without.img,
                     (size_t)(nx.xp_data_base + nx.xp_data_blocks) * BLOCK) == 0);
    }
    disk_free(&with);
    disk_free(&without);
}

/* A data ring with too little room before the newest checkpoint: a commit fails, and writes over
   no block of that checkpoint. */
static void test_short_ring(const struct disk *base)
{
    struct disk d = disk_copy(base);
    struct apfs_host h = host_on(&d);
    struct apfs_nx nx;
    const struct model none = {0};
    uint32_t room;
    uint32_t i;

    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&h, &nx) == APFS_ERR_OK);
    for (room = 0; room < 8; room++) {
        struct apfs_writer *w = NULL;
        struct apfs_txn *t = NULL;
        int rc;

        for (i = 0; i < nx.xp_desc_blocks; i++) {
            uint8_t *sb = d.img + (nx.xp_desc_base + i) * BLOCK;
            const uint32_t index =
                apfs_le32(sb + offsetof(struct apfs_nx_superblock, nx_xp_data_index));

            if (apfs_le64(sb + 8) != APFS_OID_NX_SUPERBLOCK || apfs_le64(sb + 16) != nx.xid)
                continue;
            CHECK(index >= 8);
            apfs_put_le32(sb + offsetof(struct apfs_nx_superblock, nx_xp_data_next), index - room);
            apfs_put_le64(sb, apfs_fletcher64(sb, BLOCK));
        }
        CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
        CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
        rc = apfs_txn_commit(t);
        apfs_writer_close(w);
        /* A space manager, a reaper and two queues. */
        CHECK(rc == (room < 4 ? APFS_ERR_NOSPACE : APFS_ERR_OK));
        CHECK(newest(&d) == nx.xid + (room < 4 ? 0u : 1u));
        CHECK(reopens_as(&d, &none));
        memcpy(d.img, base->img, (size_t)d.blocks * BLOCK);
    }
    disk_free(&d);
}

/* A transaction id is used twice when a damaged checkpoint was passed over (probes D.3), so an
   older superblock with the same id can lie earlier in the ring. The writer goes on from the
   checkpoint that the reader found sound. */
static void test_stale_superblock(const struct disk *base)
{
    struct disk d = disk_copy(base);
    struct apfs_host h = host_on(&d);
    struct apfs_writer *w = NULL;
    struct apfs_txn *t = NULL;
    const struct model none = {0};
    struct apfs_nx nx;
    uint8_t *stale;

    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&h, &nx) == APFS_ERR_OK);
    CHECK(nx.sb_paddr > nx.xp_desc_base + 1u);
    stale = d.img + (nx.xp_desc_base + 1u) * BLOCK;
    memcpy(stale, d.img + nx.sb_paddr * BLOCK, BLOCK);
    apfs_put_le32(stale + offsetof(struct apfs_nx_superblock, nx_xp_desc_index), 0);
    apfs_put_le32(stale + offsetof(struct apfs_nx_superblock, nx_xp_desc_len), 2);
    apfs_put_le64(stale, apfs_fletcher64(stale, BLOCK));
    CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
    CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
    CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
    apfs_writer_close(w);
    CHECK(newest(&d) == nx.xid + 1u);
    CHECK(reopens_as(&d, &none));
    disk_free(&d);
}

/* Two containers are open and change in turns, with queue trees and object maps of more than one
   node, so that both look nodes up. */
static void test_two_writers(const struct disk *a, const struct disk *b, uint32_t rounds)
{
    struct disk d[2] = {disk_copy(a), disk_copy(b)};
    struct apfs_host h[2] = {host_on(&d[0]), host_on(&d[1])};
    struct apfs_writer *w[2] = {NULL, NULL};
    static struct model m[2];
    uint64_t runs[2] = {0, 0};
    uint32_t i;
    uint32_t k;

    memset(m, 0, sizeof(m));
    for (k = 0; k < 2; k++)
        CHECK(apfs_writer_open(&h[k], &w[k]) == APFS_ERR_OK);
    for (i = 0; i < rounds; i++) {
        struct apfs_txn *t[2] = {NULL, NULL};

        for (k = 0; k < 2; k++) {
            uint64_t p[300];
            uint32_t j;

            CHECK(apfs_txn_begin(w[k], &t[k]) == APFS_ERR_OK);
            /* Many single blocks that are freed again: a long queue. */
            for (j = 0; j < 300; j++)
                CHECK(apfs_txn_alloc(t[k], 1, 0, &p[j]) == APFS_ERR_OK);
            for (j = 0; j < 300; j += 1u + k)
                CHECK(apfs_txn_free(t[k], p[j], 1) == APFS_ERR_OK);
            for (j = 1; j < 300 && k == 1; j += 2)
                CHECK(apfs_txn_free(t[k], p[j], 1) == APFS_ERR_OK);
        }
        for (k = 0; k < 2; k++)
            CHECK(random_changes(t[k], &m[k], 10) == APFS_ERR_OK);
        for (k = 0; k < 2; k++)
            CHECK(apfs_txn_commit(t[k]) == APFS_ERR_OK);
        for (k = 0; k < 2; k++)
            CHECK(matches(w[k], &d[k], &m[k]));
        if (rnd(4) == 0) {
            const uint32_t again = rnd(2);

            apfs_writer_close(w[again]);
            CHECK(apfs_writer_open(&h[again], &w[again]) == APFS_ERR_OK);
        }
    }
    for (k = 0; k < 2; k++) {
        CHECK(apfs_spaceman_queue_records(apfs_writer_spaceman(w[k]), 0, &runs[k]) == APFS_ERR_OK);
        apfs_writer_close(w[k]);
        CHECK(reopens_as(&d[k], &m[k]));
        disk_free(&d[k]);
    }
    CHECK(runs[0] + runs[1] != 0);
}

/* Free queues of several tree nodes in two containers, opened and read in turns. */
static void test_long_queues(const struct disk *a, const struct disk *b)
{
    struct disk d[2] = {disk_copy(a), disk_copy(b)};
    struct apfs_host h[2] = {host_on(&d[0]), host_on(&d[1])};
    struct apfs_writer *w[2] = {NULL, NULL};
    uint32_t k;
    uint32_t round;

    for (round = 0; round < 6; round++) {
        for (k = 0; k < 2; k++) {
            struct apfs_txn *t = NULL;
            uint64_t p[360 + 90];
            uint32_t j;

            if (w[k] == NULL)
                CHECK(apfs_writer_open(&h[k], &w[k]) == APFS_ERR_OK);
            CHECK(apfs_txn_begin(w[k], &t) == APFS_ERR_OK);
            for (j = 0; j < 360u + 90u * k; j++)
                CHECK(apfs_txn_alloc(t, 1, 0, &p[j]) == APFS_ERR_OK);
            CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
            CHECK(apfs_txn_begin(w[k], &t) == APFS_ERR_OK);
            /* Every other block, so that no two make one record. */
            for (j = 0; j < 360u + 90u * k; j += 2)
                CHECK(apfs_txn_free(t, p[j], 1) == APFS_ERR_OK);
            CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        }
        for (k = 0; k < 2; k++) {
            uint64_t before = 0;
            uint64_t after = 0;

            CHECK(apfs_spaceman_queue_records(apfs_writer_spaceman(w[k]), 0, &before) ==
                  APFS_ERR_OK);
            CHECK(before > 142u); /* more than one leaf holds */
            apfs_writer_close(w[k]);
            w[k] = NULL;
            CHECK(apfs_writer_open(&h[k], &w[k]) == APFS_ERR_OK);
            CHECK(apfs_spaceman_queue_records(apfs_writer_spaceman(w[k]), 0, &after) ==
                  APFS_ERR_OK);
            CHECK(before == after);
            CHECK(apfs_spaceman_check(apfs_writer_spaceman(w[k])) == APFS_ERR_OK);
        }
    }
    for (k = 0; k < 2; k++) {
        apfs_writer_close(w[k]);
        disk_free(&d[k]);
    }
}

/* Many transactions, some aborted, with the container opened again now and then. The rings go
   round several times, and what is freed comes back. */
static void test_long_run(const struct disk *base, uint32_t transactions)
{
    struct disk d = disk_copy(base);
    struct apfs_host h = host_on(&d);
    struct apfs_writer *w = NULL;
    static struct model m;
    uint32_t wraps = 0;
    uint32_t last = 0;
    uint32_t i;

    memset(&m, 0, sizeof(m));
    CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
    for (i = 0; i < transactions && failures == 0; i++) {
        const uint32_t kind = rnd(10);
        struct model changed = m;
        struct apfs_writer_stats st;
        struct apfs_txn *t = NULL;

        CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
        CHECK(random_changes(t, &changed, rnd(30)) == APFS_ERR_OK);
        if (kind == 0) {
            apfs_txn_abort(t);
        }
        else {
            CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
            m = changed;
        }
        CHECK(matches(w, &d, &m));
        CHECK(apfs_writer_stats(w, &st) == APFS_ERR_OK);
        wraps += st.data_next < last;
        last = st.data_next;
        if (kind == 1) {
            apfs_writer_close(w);
            w = NULL;
            CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
        }
    }
    CHECK(wraps >= transactions / 60u);
    /* Everything goes: what is left is what the image had, and the queues let go of the rest. */
    if (failures == 0) {
        struct apfs_txn *t = NULL;
        struct apfs_sm_counts c;

        CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
        for (i = 0; i < OBJECTS; i++) {
            if (m.o[i].oid != 0)
                CHECK(apfs_txn_delete_object(t, m.o[i].oid) == APFS_ERR_OK);
        }
        CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        for (i = 0; i < 40; i++) {
            CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
            CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        }
        CHECK(apfs_spaceman_counts(apfs_writer_spaceman(w), &c) == APFS_ERR_OK);
        CHECK(c.main_queue_blocks == 0);
        apfs_writer_close(w);
        w = NULL;
        {
            struct disk fresh = disk_copy(base);
            struct apfs_host fh = host_on(&fresh);
            struct apfs_sm_counts f;

            CHECK(apfs_writer_open(&fh, &w) == APFS_ERR_OK);
            CHECK(apfs_spaceman_counts(apfs_writer_spaceman(w), &f) == APFS_ERR_OK);
            CHECK(f.content_allocated - f.main_queue_blocks == c.content_allocated);
            apfs_writer_close(w);
            w = NULL;
            disk_free(&fresh);
        }
    }
    apfs_writer_close(w);
    disk_free(&d);
}

/* Power goes at any moment. What was written before the last barrier is on the disk; of what came
   after it any part is, and of the last block perhaps half. The container opens at the last
   checkpoint whose second barrier returned, or at the one after it. */
static void test_power_cuts(const struct disk *base, uint32_t cuts)
{
    enum { COMMITS = 6 };
    struct disk d = disk_copy(base);
    struct apfs_host h = host_on(&d);
    struct apfs_writer *w = NULL;
    static struct model m[COMMITS + 1];
    const uint64_t first = newest(&d);
    struct disk cut;
    uint32_t i;
    uint32_t seen = 0;

    memset(m, 0, sizeof(m));
    CHECK(apfs_writer_open(&h, &w) == APFS_ERR_OK);
    d.logging = 1;
    for (i = 0; i < COMMITS; i++) {
        struct apfs_txn *t = NULL;

        m[i + 1u] = m[i];
        CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
        CHECK(random_changes(t, &m[i + 1u], 12) == APFS_ERR_OK);
        CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        CHECK(d.epoch == 1u + 2u * (i + 1u)); /* the first one settles the disk */
    }
    apfs_writer_close(w);
    cut = disk_copy(base);
    for (i = 0; i < cuts && failures == 0; i++) {
        const uint64_t epoch = 1u + i % (2u * COMMITS); /* the one that was cut off */
        const uint64_t safe = first + (epoch - 1u) / 2u;
        const uint32_t part = rnd(4);
        uint64_t xid;
        size_t k;

        memcpy(cut.img, base->img, (size_t)cut.blocks * BLOCK);
        for (k = 0; k < d.n; k++) {
            const struct write *e = &d.log[k];
            size_t bytes = BLOCK;

            if (e->epoch > epoch)
                break;
            if (e->epoch == epoch) {
                if (rnd(4) < part)
                    continue;
                if (rnd(16) == 0)
                    bytes = 512u * rnd(8);
            }
            memcpy(cut.img + e->paddr * BLOCK, e->data, bytes);
        }
        xid = newest(&cut);
        CHECK(xid == safe || xid == safe + 1u);
        CHECK(xid == safe || epoch % 2u == 0);
        seen |= 1u << (xid - first);
        CHECK(xid >= first && xid - first <= COMMITS && reopens_as(&cut, &m[xid - first]));
        /* And the writer goes on from there. */
        if (i % 8u == 0) {
            struct apfs_host ch = host_on(&cut);
            struct apfs_txn *t = NULL;
            struct model next = m[xid - first];

            w = NULL;
            CHECK(apfs_writer_open(&ch, &w) == APFS_ERR_OK);
            CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
            CHECK(random_changes(t, &next, 12) == APFS_ERR_OK);
            CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
            apfs_writer_close(w);
            CHECK(newest(&cut) == xid + 1u);
            CHECK(reopens_as(&cut, &next));
        }
    }
    CHECK(seen == (1u << (COMMITS + 1)) - 1u);
    disk_free(&cut);
    disk_free(&d);
}

/* One failure at every place in turn. The container opens afterwards at the state before the
   transaction or at the one after it, and nothing leaks. */
static void test_failures(const struct disk *base, int heap, uint32_t step)
{
    struct disk d = disk_copy(base);
    struct model start;
    uint32_t at;
    int done = 0;

    memset(&start, 0, sizeof(start));
    for (at = 0; !done && failures == 0; at += step) {
        struct apfs_host h = host_on(&d);
        struct apfs_writer *w = NULL;
        struct apfs_txn *t = NULL;
        struct model m = start;
        const long live = g_heap_live;
        const uint64_t xid = newest(&d);
        int rc;

        g_seed = 4242;
        if (heap)
            g_heap_fail = (long)at;
        else
            d.fail_io = (long)at;
        rc = apfs_writer_open(&h, &w);
        CHECK((rc == APFS_ERR_OK) == (w != NULL));
        if (rc == APFS_ERR_OK)
            rc = apfs_txn_begin(w, &t);
        if (rc == APFS_ERR_OK) {
            rc = random_changes(t, &m, 12);
            if (rc != APFS_ERR_OK) {
                apfs_txn_abort(t);
                d.fail_io = -1; /* the check reads */
                CHECK(apfs_spaceman_check(apfs_writer_spaceman(w)) == APFS_ERR_OK);
            }
            else {
                rc = apfs_txn_commit(t);
                if (rc != APFS_ERR_OK)
                    CHECK(apfs_txn_begin(w, &t) == rc);
            }
        }
        /* A failure may never look like a success. */
        done = rc == APFS_ERR_OK && (heap ? g_heap_fail != -1 : !d.io_failed);
        if (!heap)
            CHECK(rc != APFS_ERR_OK || !d.io_failed);
        apfs_writer_close(w);
        g_heap_fail = -1;
        d.fail_io = -1;
        d.io_failed = 0;
        CHECK(g_heap_live == live);
        if (rc == APFS_ERR_OK)
            CHECK(newest(&d) == xid + 1u && reopens_as(&d, &m));
        else if (newest(&d) == xid)
            CHECK(reopens_as(&d, &start));
        else
            CHECK(newest(&d) == xid + 1u && reopens_as(&d, &m));
        memcpy(d.img, base->img, (size_t)d.blocks * BLOCK);
        CHECK(at < 100000u);
    }
    disk_free(&d);
}

/* Random damage with good checksums, in the blocks of the checkpoint and of the object map. */
static void test_hostile(const struct disk *base, uint32_t rounds)
{
    struct disk d = disk_copy(base);
    struct apfs_host h = host_on(&d);
    struct apfs_nx nx;
    uint32_t opened = 0;
    uint32_t i;

    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&h, &nx) == APFS_ERR_OK);
    for (i = 0; i < rounds; i++) {
        const long live = g_heap_live;
        struct apfs_writer *w = NULL;
        struct model m;
        uint64_t hit[4];
        uint32_t n = rnd(4) + 1u;
        uint32_t k;

        memset(&m, 0, sizeof(m));
        for (k = 0; k < n; k++) {
            uint32_t bytes = rnd(3) + 1u;
            uint8_t *b;

            hit[k] = rnd(3) == 0 ? nx.omap_oid + rnd(2) : 1u + rnd(48);
            b = d.img + hit[k] * BLOCK;
            while (bytes-- > 0)
                b[8u + rnd(rnd(2) ? 400 : BLOCK - 8u)] = (uint8_t)(rnd(2) ? rnd(256) : rnd(3));
            apfs_put_le64(b, apfs_fletcher64(b, BLOCK));
        }
        if (apfs_writer_open(&h, &w) == APFS_ERR_OK) {
            struct apfs_txn *t = NULL;

            opened++;
            if (apfs_txn_begin(w, &t) == APFS_ERR_OK) {
                if (random_changes(t, &m, 10) == APFS_ERR_OK)
                    (void)apfs_txn_commit(t);
                else
                    apfs_txn_abort(t);
            }
        }
        apfs_writer_close(w);
        CHECK(g_heap_live == live);
        memcpy(d.img, base->img, (size_t)d.blocks * BLOCK);
    }
    CHECK(opened > 0 && opened < rounds);
    printf("txn_writer: %u damaged containers, %u opened\n", rounds, opened);
    disk_free(&d);
}

int main(int argc, char **argv)
{
    const uint32_t transactions = argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 10) : 1500u;
    struct disk plain;
    struct disk roles;

    if (argc < 3) {
        fprintf(stderr, "usage: %s <plain.raw> <roles.raw> [transactions]\n", argv[0]);
        return 2;
    }
    plain = disk_load(argv[1]);
    roles = disk_load(argv[2]);
    test_damage_after_open(&plain);
    test_refusals(&plain);
    test_double_free(&plain);
    test_abort(&plain);
    test_short_ring(&plain);
    test_stale_superblock(&plain);
    test_long_queues(&roles, &roles);
    test_two_writers(&plain, &roles, transactions / 50u);
    test_long_run(&plain, transactions);
    test_power_cuts(&plain, transactions / 5u);
    test_failures(&plain, 0, 1);
    test_failures(&plain, 1, 1);
    test_hostile(&plain, transactions / 3u);
    CHECK(g_heap_live == 0);
    disk_free(&plain);
    disk_free(&roles);
    printf("txn_writer: %d passed, %d failed\n", checks - failures, failures);
    return failures == 0 ? 0 : 1;
}
