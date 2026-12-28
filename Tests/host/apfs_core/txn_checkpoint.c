/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Container transactions and checkpoints against the plain macOS fixture: a
 * writer opens the newest checkpoint, commits transactions that map, replace
 * and free blocks, and every checkpoint is read back with the container reader.
 * The fixture is modified in place, so the caller passes a copy.
 */

#include <apfs/apfs.h>
#include <apfs/nx.h>
#include <apfs/omap.h>
#include <apfs/spaceman.h>
#include <apfs/txn.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

struct file_dev {
    FILE *f;
    uint32_t block_size;
    uint64_t blocks;
    uint64_t data_base;
    uint64_t data_len;
    uint64_t data_ring_writes;
    int barrier_calls;
};

static int dev_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    struct file_dev *d = dev;

    if (paddr > d->blocks || count > d->blocks - paddr)
        return 1;
    if (fseek(d->f, (long)(paddr * d->block_size), SEEK_SET) != 0)
        return 1;
    if (fread(buf, d->block_size, count, d->f) != count)
        return 1;
    return 0;
}

static int dev_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    struct file_dev *d = dev;

    if (paddr > d->blocks || count > d->blocks - paddr)
        return 1;
    if (fseek(d->f, (long)(paddr * d->block_size), SEEK_SET) != 0)
        return 1;
    if (fwrite(buf, d->block_size, count, d->f) != count)
        return 1;
    if (paddr >= d->data_base && paddr < d->data_base + d->data_len)
        d->data_ring_writes += count;
    return 0;
}

static int dev_barrier(void *dev)
{
    struct file_dev *d = dev;

    d->barrier_calls++;
    return fflush(d->f) == 0 ? 0 : 1;
}

static void *mem_alloc(size_t n)
{
    return malloc(n);
}

static void mem_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static void fill_block(uint8_t *buf, uint8_t seed)
{
    uint32_t i;

    for (i = 0; i < 4096; i++)
        buf[i] = (uint8_t)(seed + (i & 0xffu));
}

struct qsum {
    uint64_t blocks;
    uint64_t records;
};

static int qsum_cb(void *arg, uint64_t xid, uint64_t paddr, uint64_t count)
{
    struct qsum *s = arg;

    (void)xid;
    (void)paddr;
    s->blocks += count;
    s->records++;
    return APFS_ERR_OK;
}

static int qsum_read(const struct apfs_spaceman *sm, int pool, struct qsum *out)
{
    memset(out, 0, sizeof(*out));
    return apfs_spaceman_queue_walk(sm, pool, qsum_cb, out);
}

static int read_checkpoint_object(struct apfs_host *host, const struct apfs_nx *nx, uint64_t oid,
                                  uint8_t **buf_out, uint32_t *size_out, uint64_t *paddr_out)
{
    uint64_t paddr = 0;
    uint32_t size = 0;
    uint8_t *buf;
    int rc;

    rc = apfs_nx_checkpoint_lookup_size(nx, oid, &paddr, &size);
    if (rc != APFS_ERR_OK)
        return rc;
    if (size == 0 || size % nx->block_size != 0)
        return APFS_ERR_CORRUPT;
    buf = host->alloc(size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    if (host->read_blocks(host->dev, paddr, size / nx->block_size, buf) != 0) {
        host->free(buf, size);
        return APFS_ERR_IO;
    }
    *buf_out = buf;
    *size_out = size;
    if (paddr_out != NULL)
        *paddr_out = paddr;
    return APFS_ERR_OK;
}

int main(int argc, char **argv)
{
    FILE *f;
    long file_size;
    struct file_dev dev;
    struct apfs_host host;
    struct apfs_host ro;
    struct apfs_writer *w = NULL;
    struct apfs_writer *bad = NULL;
    struct apfs_writer_stats st;
    struct apfs_nx nx;
    struct apfs_sm_counts c0;
    struct apfs_sm_counts c1;
    struct apfs_sm_counts c2;
    struct apfs_sm_counts cprev;
    struct apfs_spaceman *sm;
    struct apfs_omap *omap;
    struct apfs_txn *t;
    struct qsum q;
    uint8_t blk[4096];
    uint8_t *reaper0 = NULL;
    uint32_t reaper0_size = 0;
    uint8_t *reaper1 = NULL;
    uint32_t reaper1_size = 0;
    uint64_t reaper_p0 = 0;
    uint64_t reaper_p1 = 0;
    uint64_t base_xid;
    uint64_t p1 = 0;
    uint64_t p2 = 0;
    uint64_t p3 = 0;
    uint64_t pf = 0;
    uint64_t q1 = 0;
    uint64_t q2 = 0;
    uint64_t q3 = 0;
    uint64_t paddr = 0;
    uint32_t size = 0;
    struct apfs_omap_val val;
    int rc;
    int i;

    if (argc < 2) {
        fprintf(stderr, "usage: %s plain.raw\n", argv[0]);
        return 2;
    }
    f = fopen(argv[1], "r+b");
    if (f == NULL) {
        perror(argv[1]);
        return 2;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 2;
    }
    file_size = ftell(f);
    if (file_size <= 0 || (file_size % 4096) != 0) {
        fclose(f);
        return 2;
    }
    memset(&dev, 0, sizeof(dev));
    dev.f = f;
    dev.block_size = 4096;
    dev.blocks = (uint64_t)file_size / 4096u;
    memset(&host, 0, sizeof(host));
    host.dev = &dev;
    host.block_size = 4096;
    host.read_blocks = dev_read;
    host.write_blocks = dev_write;
    host.barrier = dev_barrier;
    host.alloc = mem_alloc;
    host.free = mem_free;

    memset(&nx, 0, sizeof(nx));
    rc = apfs_nx_open(&host, &nx);
    CHECK(rc == APFS_ERR_OK);
    if (rc != APFS_ERR_OK)
        goto out;
    base_xid = nx.xid;
    CHECK(base_xid >= 1);
    dev.data_base = nx.xp_data_base;
    dev.data_len = nx.xp_data_blocks;

    CHECK(apfs_writer_open(NULL, &w) == APFS_ERR_INVAL);
    CHECK(apfs_writer_open(&host, NULL) == APFS_ERR_INVAL);
    ro = host;
    ro.write_blocks = NULL;
    CHECK(apfs_writer_open(&ro, &bad) == APFS_ERR_INVAL);
    CHECK(bad == NULL);

    rc = apfs_writer_open(&host, &w);
    CHECK(rc == APFS_ERR_OK);
    if (rc != APFS_ERR_OK)
        goto out;
    sm = apfs_writer_spaceman(w);
    omap = apfs_writer_omap(w);
    CHECK(sm != NULL);
    CHECK(omap != NULL);
    CHECK(apfs_writer_stats(w, &st) == APFS_ERR_OK);
    CHECK(st.xid == base_xid);
    CHECK(st.next_xid == base_xid + 1u);
    CHECK(st.spaceman_oid == APFS_OID_SPACEMAN);
    CHECK(st.omap_oid == nx.omap_oid);
    CHECK(st.checkpoints == 0);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
    CHECK(apfs_spaceman_counts(sm, &c0) == APFS_ERR_OK);
    CHECK(st.free_blocks == c0.content_free);
    CHECK(c0.content_free + c0.content_allocated == c0.content_blocks);
    CHECK(qsum_read(sm, 1, &q) == APFS_ERR_OK);
    CHECK(q.blocks == c0.pool_queue_blocks);
    CHECK(qsum_read(sm, 0, &q) == APFS_ERR_OK);
    CHECK(q.blocks == c0.main_queue_blocks);
    CHECK(c0.main_queue_blocks > 0);
    CHECK(apfs_nx_checkpoint_lookup_size(&nx, APFS_OID_SPACEMAN, &paddr, &size) == APFS_ERR_OK);
    CHECK(size % 4096 == 0);
    CHECK(apfs_nx_checkpoint_lookup(&nx, APFS_OID_POOL_QUEUE, &paddr) == APFS_ERR_OK);
    CHECK(apfs_nx_checkpoint_lookup(&nx, APFS_OID_MAIN_QUEUE, &paddr) == APFS_ERR_OK);
    rc = read_checkpoint_object(&host, &nx, APFS_OID_REAPER, &reaper0, &reaper0_size, &reaper_p0);
    CHECK(rc == APFS_ERR_OK);

    /* Transaction 1: map three objects and free one block. */
    t = apfs_txn_begin(w);
    CHECK(t != NULL);
    if (t == NULL)
        goto out;
    CHECK(apfs_txn_begin(w) == NULL);
    CHECK(apfs_txn_alloc(t, &p1) == APFS_ERR_OK);
    CHECK(apfs_txn_alloc(t, &p2) == APFS_ERR_OK);
    CHECK(apfs_txn_alloc(t, &p3) == APFS_ERR_OK);
    CHECK(apfs_txn_alloc(t, &pf) == APFS_ERR_OK);
    CHECK(p1 != p2 && p2 != p3 && p3 != pf);
    fill_block(blk, 0x11);
    CHECK(apfs_txn_write(t, p1, blk) == APFS_ERR_OK);
    fill_block(blk, 0x22);
    CHECK(apfs_txn_write(t, p2, blk) == APFS_ERR_OK);
    fill_block(blk, 0x33);
    CHECK(apfs_txn_write(t, p3, blk) == APFS_ERR_OK);
    CHECK(apfs_txn_set_mapping(t, 2000, 100, p1) == APFS_ERR_OK);
    CHECK(apfs_txn_set_mapping(t, 2001, 4096, p2) == APFS_ERR_OK);
    CHECK(apfs_txn_set_mapping(t, 2002, 512, p3) == APFS_ERR_OK);
    CHECK(apfs_txn_free(t, pf) == APFS_ERR_OK);
    CHECK(apfs_txn_write(t, 0, blk) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, 0, 10, p1) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, 2003, 0, p1) == APFS_ERR_INVAL);
    CHECK(apfs_txn_free(t, 0) == APFS_ERR_INVAL);
    CHECK(apfs_txn_alloc(NULL, &paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_commit(NULL) == APFS_ERR_INVAL);
    CHECK(dev.barrier_calls == 0);
    rc = apfs_txn_commit(t);
    CHECK(rc == APFS_ERR_OK);
    if (rc != APFS_ERR_OK)
        goto out;
    CHECK(dev.barrier_calls >= 2);
    CHECK(apfs_writer_stats(w, &st) == APFS_ERR_OK);
    CHECK(st.xid == base_xid + 1u);
    CHECK(st.next_xid == base_xid + 2u);
    CHECK(st.checkpoints == 1);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
    CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
    CHECK(c1.content_free + c1.content_allocated == c1.content_blocks);
    CHECK(c1.content_free <= c0.content_free - 4u);
    CHECK(c1.content_free >= c0.content_free - 12u);
    /* No mapping change: two allocated blocks cost exactly two free blocks. */
    cprev = c1;
    t = apfs_txn_begin(w);
    CHECK(t != NULL);
    if (t == NULL)
        goto out;
    CHECK(apfs_txn_alloc(t, &q2) == APFS_ERR_OK);
    CHECK(apfs_txn_alloc(t, &q3) == APFS_ERR_OK);
    CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
    CHECK(apfs_spaceman_counts(sm, &c2) == APFS_ERR_OK);
    CHECK(c2.content_free == cprev.content_free - 2u);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
    CHECK(apfs_spaceman_block_allocated(sm, pf) == 1);
    apfs_writer_close(w);
    w = NULL;

    /* Read the first checkpoint back from disk. */
    memset(&nx, 0, sizeof(nx));
    rc = apfs_nx_open(&host, &nx);
    CHECK(rc == APFS_ERR_OK);
    if (rc != APFS_ERR_OK)
        goto out;
    CHECK(nx.xid == base_xid + 2u);
    CHECK(nx.omap_oid == st.omap_oid);
    CHECK(apfs_nx_checkpoint_lookup_size(&nx, APFS_OID_SPACEMAN, &paddr, &size) == APFS_ERR_OK);
    CHECK(size % 4096 == 0);
    CHECK(apfs_nx_checkpoint_lookup(&nx, APFS_OID_POOL_QUEUE, &paddr) == APFS_ERR_OK);
    CHECK(apfs_nx_checkpoint_lookup(&nx, APFS_OID_MAIN_QUEUE, &paddr) == APFS_ERR_OK);
    CHECK(read_checkpoint_object(&host, &nx, APFS_OID_REAPER, &reaper1, &reaper1_size,
                                 &reaper_p1) == APFS_ERR_OK);
    CHECK(reaper1_size == reaper0_size);
    CHECK(reaper_p1 != reaper_p0);
    if (reaper1_size == reaper0_size && reaper0 != NULL && reaper1 != NULL) {
        CHECK(apfs_le64(reaper0 + 16) == base_xid);
        CHECK(apfs_le64(reaper1 + 16) == base_xid + 2u);
        CHECK(memcmp(reaper0 + 32, reaper1 + 32, reaper0_size - 32u) == 0);
    }

    rc = apfs_writer_open(&host, &w);
    CHECK(rc == APFS_ERR_OK);
    if (rc != APFS_ERR_OK)
        goto out;
    sm = apfs_writer_spaceman(w);
    omap = apfs_writer_omap(w);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
    CHECK(apfs_omap_lookup(omap, 2000, base_xid + 1u, &val) == APFS_ERR_OK);
    CHECK(val.ov_size == 100 && val.ov_paddr == p1);
    CHECK(apfs_omap_lookup(omap, 2001, base_xid + 1u, &val) == APFS_ERR_OK);
    CHECK(val.ov_size == 4096 && val.ov_paddr == p2);
    CHECK(apfs_omap_lookup(omap, 2002, base_xid + 1u, &val) == APFS_ERR_OK);
    CHECK(val.ov_size == 512 && val.ov_paddr == p3);
    CHECK(apfs_omap_lookup(omap, 2000, base_xid + 2u, &val) == APFS_ERR_OK);
    CHECK(val.ov_paddr == p1);
    CHECK(host.read_blocks(host.dev, p1, 1, blk) == 0);
    {
        uint8_t expect[4096];

        fill_block(expect, 0x11);
        CHECK(memcmp(blk, expect, sizeof(blk)) == 0);
    }
    CHECK(apfs_spaceman_block_allocated(sm, pf) == 1);
    CHECK(qsum_read(sm, 1, &q) == APFS_ERR_OK);
    CHECK(qsum_read(sm, 0, &q) == APFS_ERR_OK);

    /* Transaction 3: replace the mapping of 2001 and free its old block. */
    t = apfs_txn_begin(w);
    CHECK(t != NULL);
    if (t == NULL)
        goto out;
    CHECK(apfs_txn_alloc(t, &q1) == APFS_ERR_OK);
    fill_block(blk, 0x44);
    CHECK(apfs_txn_write(t, q1, blk) == APFS_ERR_OK);
    CHECK(apfs_txn_set_mapping(t, 2001, 4096, q1) == APFS_ERR_OK);
    CHECK(apfs_txn_free(t, p2) == APFS_ERR_OK);
    CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
    CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
    CHECK(c1.content_free <= c2.content_free - 2u);
    CHECK(apfs_omap_lookup(omap, 2001, base_xid + 3u, &val) == APFS_ERR_OK);
    CHECK(val.ov_paddr == q1 && val.ov_size == 4096);
    CHECK(apfs_omap_lookup(omap, 2001, base_xid + 2u, &val) == APFS_ERR_OK);
    CHECK(val.ov_paddr == p2);
    CHECK(apfs_omap_lookup(omap, 2001, base_xid + 1u, &val) == APFS_ERR_OK);
    CHECK(val.ov_paddr == p2);
    CHECK(apfs_spaceman_block_allocated(sm, p2) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, pf) == 1);

    /* Empty transactions until the main queue ages out the freed blocks (33 xids)
     * and the data ring wraps. */
    for (i = 0; i < 33; i++) {
        t = apfs_txn_begin(w);
        CHECK(t != NULL);
        if (t == NULL)
            goto out;
        CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
    }
    CHECK(apfs_writer_stats(w, &st) == APFS_ERR_OK);
    CHECK(st.xid == base_xid + 36u);
    CHECK(st.checkpoints == 34);
    CHECK(dev.data_ring_writes > nx.xp_data_blocks);
    CHECK(apfs_spaceman_block_allocated(sm, pf) == 0);
    CHECK(apfs_spaceman_block_allocated(sm, p2) == 0);
    CHECK(apfs_spaceman_block_allocated(sm, p1) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, q1) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, q2) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, q3) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, p3) == 1);
    CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
    /* The fixture's 28 queued blocks and its 2 replaced container omap blocks
     * age out; 7 blocks stay allocated (5 object blocks, omap tree and header). */
    CHECK(c1.content_free == c0.content_free + 23u);
    CHECK(c1.content_free + c1.content_allocated == c1.content_blocks);
    CHECK(qsum_read(sm, 1, &q) == APFS_ERR_OK);
    CHECK(q.blocks == c1.pool_queue_blocks);
    CHECK(qsum_read(sm, 0, &q) == APFS_ERR_OK);
    CHECK(q.blocks == c1.main_queue_blocks);

    /* Abort discards the open transaction; the writer must then be closed. */
    t = apfs_txn_begin(w);
    CHECK(t != NULL);
    if (t != NULL) {
        CHECK(apfs_txn_alloc(t, &paddr) == APFS_ERR_OK);
        apfs_txn_abort(t);
        CHECK(apfs_txn_commit(t) == APFS_ERR_INVAL);
        CHECK(apfs_txn_begin(w) == NULL);
    }
    apfs_writer_close(w);
    w = NULL;
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK);
    CHECK(nx.xid == base_xid + 36u);
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        sm = apfs_writer_spaceman(w);
        omap = apfs_writer_omap(w);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
        CHECK(apfs_omap_lookup(omap, 2001, base_xid + 36u, &val) == APFS_ERR_OK);
        CHECK(val.ov_paddr == q1);
        CHECK(apfs_omap_lookup(omap, 2000, base_xid + 36u, &val) == APFS_ERR_OK);
        CHECK(val.ov_paddr == p1);
        apfs_writer_close(w);
        w = NULL;
    }

out:
    if (w != NULL)
        apfs_writer_close(w);
    if (reaper0 != NULL)
        mem_free(reaper0, reaper0_size);
    if (reaper1 != NULL)
        mem_free(reaper1, reaper1_size);
    fclose(f);
    printf("txn_checkpoint: %d passed, %d failed\n", checks - failures, failures);
    return failures == 0 ? 0 : 1;
}
