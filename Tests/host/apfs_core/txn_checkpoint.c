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

/* The free-queue trees of the plain and roles fixtures. */
#define POOL_QUEUE_OID 1027u
#define MAIN_QUEUE_OID 1029u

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

static struct apfs_txn *begin(struct apfs_writer *w)
{
    struct apfs_txn *t;

    return apfs_txn_begin(w, &t) == APFS_ERR_OK ? t : NULL;
}

static int begin_error(struct apfs_writer *w)
{
    struct apfs_txn *t;
    int rc = apfs_txn_begin(w, &t);

    CHECK((rc == APFS_ERR_OK) == (t != NULL));
    return rc;
}

static uint64_t new_oid(struct apfs_txn *t)
{
    uint64_t oid = 0;

    CHECK(apfs_txn_new_oid(t, &oid) == APFS_ERR_OK && oid != 0);
    return oid;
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

struct qfind {
    uint64_t paddr;
    uint64_t xid;
    uint64_t count;
    int found;
};

static int qfind_cb(void *arg, uint64_t xid, uint64_t paddr, uint64_t count)
{
    struct qfind *f = arg;

    if (paddr == f->paddr) {
        f->xid = xid;
        f->count = count;
        f->found++;
    }
    return APFS_ERR_OK;
}

static int qfind(const struct apfs_spaceman *sm, int pool, uint64_t paddr, struct qfind *out)
{
    memset(out, 0, sizeof(*out));
    out->paddr = paddr;
    return apfs_spaceman_queue_walk(sm, pool, qfind_cb, out);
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

/* ---- raw pool decoder for every checkpoint of a fixture ---- */

struct raw_map {
    uint64_t oid;
    uint64_t paddr;
    uint32_t type;
    uint32_t subtype;
    uint32_t size;
};

struct raw_pool_entry {
    uint64_t xid;
    uint64_t paddr;
    uint64_t count;
};

struct raw_pool_state {
    uint64_t xid;
    uint64_t pool_blocks;
    uint64_t pool_start;
    uint64_t pool_free;
    uint64_t qblocks;
    uint64_t oldest;
    struct raw_pool_entry *entries;
    uint32_t nentries;
    uint32_t capentries;
};

static struct raw_map *g_raw_maps;
static uint32_t g_raw_nmaps;

static int raw_resolve(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr)
{
    uint32_t i;

    (void)tree;
    for (i = 0; i < g_raw_nmaps; i++) {
        if (g_raw_maps[i].oid == oid) {
            *paddr = g_raw_maps[i].paddr;
            return APFS_ERR_OK;
        }
    }
    return APFS_ERR_NOTFOUND;
}

struct raw_walk_ctx {
    struct raw_pool_state *state;
    int error;
};

static int raw_walk_cb(const struct apfs_btree_entry *e, void *arg)
{
    struct raw_walk_ctx *ctx = arg;
    struct raw_pool_entry *ent;

    if (e->key_len != 16 || e->val_len != 8) {
        ctx->error = APFS_ERR_CORRUPT;
        return APFS_ERR_CORRUPT;
    }
    if (ctx->state->nentries == ctx->state->capentries) {
        uint32_t cap = ctx->state->capentries == 0 ? 16 : ctx->state->capentries * 2u;
        struct raw_pool_entry *grown = realloc(ctx->state->entries, (size_t)cap * sizeof(*grown));

        if (grown == NULL) {
            ctx->error = APFS_ERR_NOMEM;
            return APFS_ERR_NOMEM;
        }
        ctx->state->entries = grown;
        ctx->state->capentries = cap;
    }
    ent = &ctx->state->entries[ctx->state->nentries++];
    ent->xid = apfs_le64(e->key);
    ent->paddr = apfs_le64(e->key + 8);
    ent->count = apfs_le64(e->val);
    return APFS_ERR_OK;
}

static int raw_mem_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    const struct {
        const uint8_t *data;
        uint64_t blocks;
    } *m = dev;

    if (paddr > m->blocks || count > m->blocks - paddr)
        return 1;
    memcpy(buf, m->data + paddr * 4096u, (size_t)count * 4096u);
    return 0;
}

static int raw_decode_state(const uint8_t *img, uint64_t image_blocks, const uint8_t *sb,
                            struct raw_pool_state *st)
{
    uint32_t desc_blocks = apfs_le32(sb + 104);
    uint32_t desc_index = apfs_le32(sb + 136);
    uint32_t desc_len = apfs_le32(sb + 140);
    uint64_t desc_base = apfs_le64(sb + 112);
    uint8_t *mapblk = NULL;
    uint8_t *sm = NULL;
    uint32_t k;
    int rc = APFS_ERR_CORRUPT;
    struct apfs_btree tree;
    struct raw_walk_ctx wctx;
    struct apfs_host bhost;
    struct {
        const uint8_t *data;
        uint64_t blocks;
    } mem;

    memset(st, 0, sizeof(*st));
    st->xid = apfs_le64(sb + 16);
    if (desc_len == 0 || desc_len > desc_blocks || desc_index >= desc_blocks ||
        desc_base + desc_blocks > image_blocks)
        return APFS_ERR_BOUNDS;
    g_raw_nmaps = 0;
    mapblk = malloc(4096);
    if (mapblk == NULL)
        return APFS_ERR_NOMEM;
    for (k = 0; k < desc_len - 1u; k++) {
        uint64_t mpaddr = desc_base + (uint64_t)((desc_index + k) % desc_blocks);
        uint32_t count;
        uint32_t j;

        memcpy(mapblk, img + mpaddr * 4096u, 4096);
        if (apfs_obj_verify(mapblk, 4096) != APFS_ERR_OK ||
            (apfs_le32(mapblk + 24) & APFS_OBJ_TYPE_MASK) != APFS_TYPE_CHECKPOINT_MAP)
            continue;
        count = apfs_le32(mapblk + 36);
        if (40u + (uint64_t)count * 40u > 4096u)
            goto out;
        for (j = 0; j < count; j++) {
            const uint8_t *ent = mapblk + 40u + (size_t)j * 40u;

            if (g_raw_nmaps < 256u) {
                g_raw_maps[g_raw_nmaps].type = apfs_le32(ent);
                g_raw_maps[g_raw_nmaps].subtype = apfs_le32(ent + 4);
                g_raw_maps[g_raw_nmaps].size = apfs_le32(ent + 8);
                g_raw_maps[g_raw_nmaps].oid = apfs_le64(ent + 24);
                g_raw_maps[g_raw_nmaps].paddr = apfs_le64(ent + 32);
                g_raw_nmaps++;
            }
        }
    }
    {
        const struct raw_map *sme = NULL;
        const struct raw_map *pqe = NULL;

        for (k = 0; k < g_raw_nmaps; k++) {
            if (g_raw_maps[k].oid == APFS_OID_SPACEMAN)
                sme = &g_raw_maps[k];
            if (g_raw_maps[k].oid == POOL_QUEUE_OID)
                pqe = &g_raw_maps[k];
        }
        if (sme == NULL || sme->size < 340 || sme->size % 4096u != 0)
            goto out;
        if (sme->paddr + sme->size / 4096u > image_blocks)
            goto out;
        sm = malloc(sme->size);
        if (sm == NULL) {
            rc = APFS_ERR_NOMEM;
            goto out;
        }
        memcpy(sm, img + sme->paddr * 4096u, sme->size);
        if (apfs_obj_verify(sm, sme->size) != APFS_ERR_OK)
            goto out;
        st->pool_blocks = apfs_le64(sm + 152);
        st->qblocks = apfs_le64(sm + 200);
        st->oldest = apfs_le64(sm + 216);
        st->pool_start = apfs_le64(sm + 176);
        {
            uint64_t ring_start = apfs_le64(sm + 168);
            uint32_t off_bm = apfs_le32(sm + 328);
            uint32_t off_xid = apfs_le32(sm + 324);
            uint16_t first;
            uint64_t bm_paddr;
            uint64_t i;

            if (off_bm + 2u > sme->size || off_xid + 8u > sme->size)
                goto out;
            first = apfs_le16(sm + off_bm);
            bm_paddr = ring_start + first;
            if (bm_paddr >= image_blocks)
                goto out;
            (void)off_xid;
            st->pool_free = 0;
            for (i = 0; i < st->pool_blocks; i++) {
                const uint8_t *bm = img + bm_paddr * 4096u;

                if (i / 8u < 4096u && !((bm[i / 8u] >> (i & 7u)) & 1u))
                    st->pool_free++;
            }
        }
        if (pqe == NULL) {
            if (st->qblocks == 0 && st->oldest == 0) {
                rc = APFS_ERR_OK;
                goto out;
            }
            goto out;
        }
        memset(&bhost, 0, sizeof(bhost));
        mem.data = img;
        mem.blocks = image_blocks;
        bhost.dev = &mem;
        bhost.block_size = 4096;
        bhost.read_blocks = raw_mem_read;
        bhost.alloc = mem_alloc;
        bhost.free = mem_free;
        rc = apfs_btree_open_at(&bhost, 4096, UINT64_MAX, POOL_QUEUE_OID, pqe->paddr,
                                APFS_TYPE_SPACEMAN_FREE_QUEUE, &tree);
        if (rc != APFS_ERR_OK)
            goto out;
        tree.resolve = raw_resolve;
        memset(&wctx, 0, sizeof(wctx));
        wctx.state = st;
        rc = apfs_btree_walk(&tree, raw_walk_cb, &wctx);
        if (rc == APFS_ERR_OK)
            rc = wctx.error;
        if (rc != APFS_ERR_OK)
            goto out;
        {
            uint64_t sum = 0;
            uint64_t minxid = 0;
            uint32_t i;

            for (i = 0; i < st->nentries; i++) {
                sum += st->entries[i].count;
                if (minxid == 0 || st->entries[i].xid < minxid)
                    minxid = st->entries[i].xid;
                if (st->entries[i].xid == 0 || st->entries[i].xid > st->xid) {
                    rc = APFS_ERR_CORRUPT;
                    goto out;
                }
            }
            if (sum != st->qblocks || minxid != st->oldest) {
                rc = APFS_ERR_CORRUPT;
                goto out;
            }
        }
        rc = APFS_ERR_OK;
    }
out:
    free(mapblk);
    free(sm);
    return rc;
}

static int entry_cmp(const void *a, const void *b)
{
    const struct raw_pool_entry *x = a;
    const struct raw_pool_entry *y = b;

    if (x->xid != y->xid)
        return x->xid < y->xid ? -1 : 1;
    if (x->paddr != y->paddr)
        return x->paddr < y->paddr ? -1 : 1;
    if (x->count != y->count)
        return x->count < y->count ? -1 : 1;
    return 0;
}

struct loaded_q {
    struct raw_pool_entry *e;
    uint32_t n, cap;
    int error;
};

static int loaded_q_cb(void *arg, uint64_t xid, uint64_t paddr, uint64_t count)
{
    struct loaded_q *q = arg;
    struct raw_pool_entry *e;

    if (q->n == q->cap) {
        uint32_t cap = q->cap == 0 ? 16 : q->cap * 2u;
        struct raw_pool_entry *g = realloc(q->e, (size_t)cap * sizeof(*g));

        if (g == NULL) {
            q->error = APFS_ERR_NOMEM;
            return APFS_ERR_NOMEM;
        }
        q->e = g;
        q->cap = cap;
    }
    e = &q->e[q->n++];
    e->xid = xid;
    e->paddr = paddr;
    e->count = count;
    return APFS_ERR_OK;
}

static int check_fixture_file(const char *path)
{
    FILE *f;
    long size;
    uint8_t *img;
    uint8_t *sb;
    uint64_t blocks;
    uint32_t desc_blocks;
    uint64_t desc_base;
    struct raw_pool_state *states = NULL;
    uint32_t nstates = 0;
    uint32_t capstates = 0;
    uint32_t i;
    uint32_t best = 0;
    int rc = 0;
    struct file_dev dev;
    struct apfs_host host;
    struct apfs_writer *w = NULL;
    struct apfs_spaceman *sm;
    struct apfs_sm_counts before, after, expect;
    struct loaded_q lq = {0};
    struct loaded_q lq2 = {0};
    struct apfs_txn *t;
    uint64_t paddr = 0;

    f = fopen(path, "rb");
    CHECK(f != NULL);
    if (f == NULL)
        return 0;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        CHECK(0);
        return 0;
    }
    size = ftell(f);
    CHECK(size > 0 && (size % 4096) == 0);
    if (size <= 0 || (size % 4096) != 0) {
        fclose(f);
        return 0;
    }
    rewind(f);
    img = malloc((size_t)size);
    CHECK(img != NULL);
    if (img == NULL) {
        fclose(f);
        return 0;
    }
    CHECK(fread(img, 1, (size_t)size, f) == (size_t)size);
    fclose(f);
    blocks = (uint64_t)size / 4096u;
    sb = malloc(4096);
    CHECK(sb != NULL);
    if (sb == NULL) {
        free(img);
        return 0;
    }
    memcpy(sb, img, 4096);
    CHECK(apfs_obj_verify(sb, 4096) == APFS_ERR_OK);
    desc_blocks = apfs_le32(sb + 104);
    desc_base = apfs_le64(sb + 112);
    CHECK(desc_blocks > 0 && desc_base + desc_blocks <= blocks);
    {
        uint8_t *blk = malloc(4096);

        CHECK(blk != NULL);
        for (i = 0; blk != NULL && i < desc_blocks; i++) {
            uint64_t sb_paddr = desc_base + i;
            struct raw_pool_state st;

            memcpy(blk, img + sb_paddr * 4096u, 4096);
            if (apfs_obj_verify(blk, 4096) != APFS_ERR_OK ||
                apfs_le64(blk + 8) != APFS_OID_NX_SUPERBLOCK ||
                apfs_le32(blk + 24) != (APFS_OBJ_EPHEMERAL | APFS_TYPE_NX_SUPERBLOCK))
                continue;
            rc = raw_decode_state(img, blocks, blk, &st);
            CHECK(rc == APFS_ERR_OK);
            if (rc != APFS_ERR_OK) {
                free(st.entries);
                continue;
            }
            if (nstates == capstates) {
                uint32_t cap = capstates == 0 ? 4 : capstates * 2u;
                struct raw_pool_state *g = realloc(states, (size_t)cap * sizeof(*g));

                CHECK(g != NULL);
                if (g == NULL) {
                    free(st.entries);
                    break;
                }
                states = g;
                capstates = cap;
            }
            states[nstates++] = st;
        }
        free(blk);
    }
    CHECK(nstates > 0);
    for (i = 1; i < nstates; i++) {
        if (states[i].xid > states[best].xid)
            best = i;
    }
    if (nstates > 0) {
        const struct raw_pool_state *st = &states[best];

        memset(&dev, 0, sizeof(dev));
        dev.f = fopen(path, "r+b");
        CHECK(dev.f != NULL);
        if (dev.f == NULL) {
            free(sb);
            free(img);
            for (i = 0; i < nstates; i++)
                free(states[i].entries);
            free(states);
            return 0;
        }
        dev.block_size = 4096;
        dev.blocks = blocks;
        memset(&host, 0, sizeof(host));
        host.dev = &dev;
        host.block_size = 4096;
        host.read_blocks = dev_read;
        host.write_blocks = dev_write;
        host.barrier = dev_barrier;
        host.alloc = mem_alloc;
        host.free = mem_free;
        rc = apfs_writer_open(&host, &w);
        CHECK(rc == APFS_ERR_OK);
        if (rc == APFS_ERR_OK) {
            sm = apfs_writer_spaceman(w);
            CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
            CHECK(apfs_spaceman_counts(sm, &before) == APFS_ERR_OK);
            CHECK(before.pool_blocks == st->pool_blocks);
            CHECK(before.pool_free == st->pool_free);
            CHECK(before.pool_queue_blocks == st->qblocks);
            CHECK(before.oldest_pool_xid == st->oldest);
            CHECK(apfs_spaceman_queue_walk(sm, 1, loaded_q_cb, &lq) == APFS_ERR_OK);
            CHECK(lq.error == APFS_ERR_OK);
            CHECK(lq.n == st->nentries);
            if (lq.n == st->nentries && lq.n > 0) {
                qsort(lq.e, lq.n, sizeof(*lq.e), entry_cmp);
                qsort(st->entries, st->nentries, sizeof(*st->entries), entry_cmp);
                CHECK(memcmp(lq.e, st->entries, (size_t)lq.n * sizeof(*lq.e)) == 0);
            }

            /* The allocator must release from this fixture's queue only when it
             * needs a pool block, and never a group younger than F+2. */
            expect = before;
            t = begin(w);
            CHECK(t != NULL);
            if (t != NULL) {
                uint64_t xid = states[best].xid;
                uint64_t newxid;
                uint32_t k;
                int expect_release = 0;
                int expect_ok;

                /* before.oldest_pool_xid tells whether a release is due. */
                newxid = xid + 1u;
                if (expect.pool_free == 0 && expect.oldest_pool_xid != 0 &&
                    expect.oldest_pool_xid + APFS_SM_POOL_HOLD <= newxid) {
                    /* Count and drop the oldest xid's records. */
                    uint64_t drop_free = 0;
                    uint64_t oldest_xid = expect.oldest_pool_xid;

                    for (k = 0; k < st->nentries; k++) {
                        if (st->entries[k].xid == oldest_xid)
                            drop_free += st->entries[k].count;
                    }
                    expect.pool_queue_blocks -= drop_free;
                    expect.pool_free += drop_free;
                    expect.oldest_pool_xid = 0;
                    for (k = 0; k < st->nentries; k++) {
                        if (st->entries[k].xid > oldest_xid &&
                            (expect.oldest_pool_xid == 0 ||
                             st->entries[k].xid < expect.oldest_pool_xid))
                            expect.oldest_pool_xid = st->entries[k].xid;
                    }
                    expect_release = 1;
                }
                expect_ok = expect.pool_free > 0;
                if (expect_ok)
                    expect.pool_free--;
                rc = apfs_spaceman_pool_alloc(sm, 1, &paddr);
                CHECK((rc == APFS_ERR_OK) == expect_ok);
                CHECK(apfs_spaceman_counts(sm, &after) == APFS_ERR_OK);
                CHECK(after.pool_free == expect.pool_free);
                CHECK(after.pool_allocated == after.pool_blocks - after.pool_free);
                CHECK(after.pool_queue_blocks == expect.pool_queue_blocks);
                CHECK(after.oldest_pool_xid == expect.oldest_pool_xid);
                CHECK(apfs_spaceman_queue_walk(sm, 1, loaded_q_cb, &lq2) == APFS_ERR_OK);
                CHECK(lq2.n == (expect_release ? lq.n - 1u : lq.n));
                if (expect_release) {
                    CHECK(lq2.n < lq.n);
                    for (k = 0; k < lq2.n; k++)
                        CHECK(lq2.e[k].xid >= before.oldest_pool_xid + 1u);
                }
                else {
                    CHECK(lq2.n == lq.n);
                }
                apfs_txn_abort(t);
            }
            apfs_writer_close(w);
            w = NULL;
        }
        fclose(dev.f);
    }
    for (i = 0; i < nstates; i++)
        free(states[i].entries);
    free(states);
    free(sb);
    free(img);
    free(lq.e);
    free(lq2.e);
    return 0;
}

static int scan_fixtures(int argc, char **argv)
{
    int i;

    g_raw_maps = calloc(256u, sizeof(*g_raw_maps));
    if (g_raw_maps == NULL)
        return 2;
    for (i = 0; i < argc; i++)
        check_fixture_file(argv[i]);
    free(g_raw_maps);
    g_raw_maps = NULL;
    printf("txn_checkpoint: %d passed, %d failed\n", checks - failures, failures);
    return failures == 0 ? 0 : 1;
}

/* ---- generic roles fixture suite and crash cuts ---- */

static void roles_open(const char *path, struct file_dev *dev, struct apfs_host *host,
                       struct apfs_nx *nx)
{
    memset(dev, 0, sizeof(*dev));
    dev->f = fopen(path, "r+b");
    CHECK(dev->f != NULL);
    if (dev->f == NULL)
        return;
    if (fseek(dev->f, 0, SEEK_END) != 0) {
        CHECK(0);
        return;
    }
    dev->block_size = 4096;
    dev->blocks = (uint64_t)ftell(dev->f) / 4096u;
    memset(host, 0, sizeof(*host));
    host->dev = dev;
    host->block_size = 4096;
    host->read_blocks = dev_read;
    host->write_blocks = dev_write;
    host->barrier = dev_barrier;
    host->alloc = mem_alloc;
    host->free = mem_free;
    memset(nx, 0, sizeof(*nx));
    CHECK(apfs_nx_open(host, nx) == APFS_ERR_OK);
    dev->data_base = nx->xp_data_base;
    dev->data_len = nx->xp_data_blocks;
}

static void roles_close(struct file_dev *dev)
{
    if (dev->f != NULL)
        fclose(dev->f);
    dev->f = NULL;
}

static void test_roles_fixture(const char *path)
{
    uint64_t oid = 0;
    struct file_dev dev;
    struct apfs_host host;
    struct apfs_nx nx;
    struct apfs_writer *w = NULL;
    struct apfs_writer_stats st;
    struct apfs_sm_counts c0, c1, c2;
    struct apfs_spaceman *sm;
    struct apfs_omap *omap;
    struct apfs_omap_val val;
    struct apfs_txn *t;
    struct loaded_q lq = {0};
    uint8_t blk[4096];
    uint64_t p1 = 0;
    uint64_t base_xid;
    uint64_t paddr = 0;
    int i;

    roles_open(path, &dev, &host, &nx);
    if (dev.f == NULL)
        return;
    base_xid = nx.xid;
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        sm = apfs_writer_spaceman(w);
        omap = apfs_writer_omap(w);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
        CHECK(apfs_spaceman_counts(sm, &c0) == APFS_ERR_OK);
        CHECK(c0.pool_blocks == 18);
        CHECK(c0.oldest_pool_xid == 2);
        CHECK(c0.pool_queue_blocks == 10);
        CHECK(apfs_spaceman_queue_walk(sm, 1, loaded_q_cb, &lq) == APFS_ERR_OK);
        CHECK(lq.n == 5);
        for (i = 0; i < (int)lq.n && i < 5; i++)
            CHECK(lq.e[i].xid == (uint64_t)(i + 2));
        /* The fixture's two ghosts (voff 0xffff) are one-block extents. */
        CHECK(c0.main_queue_blocks == 28u);
        {
            struct qfind qf;

            CHECK(qfind(sm, 0, 718, &qf) == APFS_ERR_OK);
            CHECK(qf.found == 1 && qf.count == 1 && qf.xid == 4);
            CHECK(qfind(sm, 0, 732, &qf) == APFS_ERR_OK);
            CHECK(qf.found == 1 && qf.count == 1 && qf.xid == 5);
        }

        /* Commit on roles: the allocation reuses free pool blocks, so the
         * fixture's oldest pool xid 2 stays queued. */
        t = begin(w);
        CHECK(t != NULL);
        if (t != NULL) {
            CHECK(apfs_txn_alloc(t, 1, 0, &p1) == APFS_ERR_OK);
            fill_block(blk, 0x55);
            CHECK(apfs_txn_write(t, p1, 1, blk) == APFS_ERR_OK);
            oid = new_oid(t);
            CHECK(apfs_txn_set_mapping(t, oid, 4096, p1) == APFS_ERR_OK);
            CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
            CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
            CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
            CHECK(c1.oldest_pool_xid == 2);
            CHECK(c1.pool_free < c0.pool_free);
            CHECK(apfs_omap_lookup(omap, oid, base_xid + 1u, &val) == APFS_ERR_OK);
            CHECK(val.ov_paddr == p1);
        }
        apfs_writer_close(w);
        w = NULL;
    }
    roles_close(&dev);

    /* Reopen and check the commit persisted. */
    roles_open(path, &dev, &host, &nx);
    CHECK(nx.xid == base_xid + 1u);
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        sm = apfs_writer_spaceman(w);
        omap = apfs_writer_omap(w);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
        CHECK(apfs_omap_lookup(omap, oid, base_xid + 1u, &val) == APFS_ERR_OK);
        CHECK(val.ov_paddr == p1);
        CHECK(host.read_blocks(host.dev, p1, 1, blk) == 0);
        {
            uint8_t expect[4096];

            fill_block(expect, 0x55);
            CHECK(memcmp(blk, expect, sizeof(blk)) == 0);
        }
        /* Abort discards the open transaction and leaves the image unchanged. */
        t = begin(w);
        CHECK(t != NULL);
        if (t != NULL) {
            CHECK(apfs_txn_alloc(t, 1, 0, &paddr) == APFS_ERR_OK);
            apfs_txn_abort(t);
        }
        apfs_writer_close(w);
        w = NULL;
    }
    roles_close(&dev);
    roles_open(path, &dev, &host, &nx);
    CHECK(nx.xid == base_xid + 1u);
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        sm = apfs_writer_spaceman(w);
        omap = apfs_writer_omap(w);
        CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
        CHECK(apfs_omap_lookup(omap, oid, base_xid + 1u, &val) == APFS_ERR_OK);
        CHECK(val.ov_paddr == p1);
        /* Empty transactions age the main queue, never the pool queue. */
        for (i = 0; i < 33; i++) {
            t = begin(w);
            CHECK(t != NULL);
            if (t == NULL)
                break;
            CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
            CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
        }
        CHECK(apfs_writer_stats(w, &st) == APFS_ERR_OK);
        CHECK(st.xid == base_xid + 34u);
        CHECK(apfs_spaceman_counts(sm, &c2) == APFS_ERR_OK);
        /* Aged main-queue blocks dirty the CIBs; pool blocks are released only
         * when needed, so the oldest xid advances from 2 to 6 and the pool holds
         * 8 xid groups (16 of its 18 blocks) rather than aging to T - 2. */
        CHECK(c2.oldest_pool_xid == 6);
        CHECK(c2.pool_queue_blocks == 16);
        CHECK(c2.pool_free == 0);
        CHECK(c2.pool_allocated == c2.pool_blocks - c2.pool_free);
        CHECK(c2.content_free >= c0.content_free);
        CHECK(apfs_spaceman_block_allocated(sm, 718) == 0);
        CHECK(apfs_spaceman_block_allocated(sm, 732) == 0);
        apfs_writer_close(w);
        w = NULL;
    }
    roles_close(&dev);
    roles_open(path, &dev, &host, &nx);
    CHECK(nx.xid == base_xid + 34u);
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        omap = apfs_writer_omap(w);
        CHECK(apfs_omap_lookup(omap, oid, base_xid + 34u, &val) == APFS_ERR_OK);
        CHECK(val.ov_paddr == p1);
        apfs_writer_close(w);
        w = NULL;
    }
    roles_close(&dev);
    free(lq.e);
}

struct log_ev {
    uint64_t paddr;
    uint64_t gen; /* barriers completed before this write */
    uint8_t data[4096];
};

struct log_dev {
    struct file_dev base;
    struct log_ev *ev;
    size_t n;
    size_t cap;
    uint64_t gen;
    size_t barrier_at[5]; /* event index just past each barrier's writes */
    size_t nbarriers;
};

static int log_write(void *d, uint64_t paddr, uint32_t count, const void *buf);
static int log_barrier(void *d);
static int log_read(void *d, uint64_t paddr, uint32_t count, void *buf);

/* A device whose writes start failing at a chosen barrier generation, or
 * from a chosen write count (1 = every write after the first one). */
struct fail_dev {
    struct log_dev *ld;
    int fail_write_from_barrier; /* writes at/after this barrier gen fail */
    size_t fail_write_from_n;    /* writes with log index >= this fail */
    int fail_barrier_nth;        /* the Nth barrier call fails (1-based) */
    int barriers_seen;
    int failed;
};

static int fail_read(void *d, uint64_t paddr, uint32_t count, void *buf)
{
    struct fail_dev *fd = d;

    return log_read(fd->ld, paddr, count, buf);
}

static int fail_barrier(void *d)
{
    struct fail_dev *fd = d;

    fd->barriers_seen++;
    if (fd->failed || fd->barriers_seen == fd->fail_barrier_nth) {
        fd->failed = 1;
        return 1;
    }
    return log_barrier(fd->ld);
}

static int fail_write(void *d, uint64_t paddr, uint32_t count, const void *buf)
{
    struct fail_dev *fd = d;

    if (fd->failed || (fd->fail_write_from_n > 0 && fd->ld->n >= fd->fail_write_from_n) ||
        (fd->fail_write_from_barrier > 0 && (int)fd->ld->gen >= fd->fail_write_from_barrier)) {
        fd->failed = 1;
        return 1;
    }
    return log_write(fd->ld, paddr, count, buf);
}

static int log_read(void *d, uint64_t paddr, uint32_t count, void *buf)
{
    struct log_dev *ld = d;
    uint32_t i;

    for (i = 0; i < count; i++) {
        uint64_t pa = paddr + i;
        size_t j;
        int found = 0;

        for (j = ld->n; j > 0; j--) {
            if (ld->ev[j - 1].paddr == pa) {
                memcpy((uint8_t *)buf + (size_t)i * 4096u, ld->ev[j - 1].data, 4096);
                found = 1;
                break;
            }
        }
        if (!found) {
            if (dev_read(&ld->base, pa, 1, (uint8_t *)buf + (size_t)i * 4096u) != 0)
                return 1;
        }
    }
    return 0;
}

static int log_write(void *d, uint64_t paddr, uint32_t count, const void *buf)
{
    struct log_dev *ld = d;
    uint32_t i;

    for (i = 0; i < count; i++) {
        if (ld->n == ld->cap) {
            size_t cap = ld->cap == 0 ? 64 : ld->cap * 2;
            struct log_ev *g = realloc(ld->ev, cap * sizeof(*g));

            if (g == NULL)
                return APFS_ERR_NOMEM;
            ld->ev = g;
            ld->cap = cap;
        }
        ld->ev[ld->n].paddr = paddr + i;
        ld->ev[ld->n].gen = ld->gen;
        memcpy(ld->ev[ld->n].data, (const uint8_t *)buf + (size_t)i * 4096u, 4096);
        ld->n++;
    }
    return 0;
}

static int log_barrier(void *d)
{
    struct log_dev *ld = d;

    if (ld->nbarriers < 5)
        ld->barrier_at[ld->nbarriers] = ld->n;
    ld->nbarriers++;
    ld->gen++;
    return 0;
}

struct cut_dev {
    struct log_dev *ld;
    size_t k;
};

static int cut_read(void *d, uint64_t paddr, uint32_t count, void *buf)
{
    struct cut_dev *cd = d;
    struct log_dev *ld = cd->ld;
    uint32_t i;

    for (i = 0; i < count; i++) {
        uint64_t pa = paddr + i;
        size_t j;
        int found = 0;

        for (j = cd->k; j > 0; j--) {
            if (ld->ev[j - 1].paddr == pa) {
                memcpy((uint8_t *)buf + (size_t)i * 4096u, ld->ev[j - 1].data, 4096);
                found = 1;
                break;
            }
        }
        if (!found) {
            if (dev_read(&ld->base, pa, 1, (uint8_t *)buf + (size_t)i * 4096u) != 0)
                return 1;
        }
    }
    return 0;
}

static int cut_write(void *d, uint64_t paddr, uint32_t count, const void *buf)
{
    struct cut_dev *cd = d;
    struct log_dev *ld = cd->ld;
    uint32_t i;
    size_t k;

    /* Only used if something tries to write while checking; persist nothing. */
    (void)paddr;
    for (i = 0; i < count; i++) {
        for (k = 0; k < cd->k; k++) {
            if (ld->ev[k].paddr == paddr + i)
                break;
        }
    }
    (void)buf;
    return 0;
}

static void test_crash_cuts(const char *path)
{
    uint64_t oid = 0;
    struct file_dev base_dev;
    struct apfs_nx nx;
    struct log_dev ld;
    struct apfs_host rhost;
    struct apfs_writer *w = NULL;
    struct apfs_writer_stats st;
    struct apfs_sm_counts cold, cnew, ccut;
    struct apfs_spaceman *sm;
    struct apfs_omap *omap;
    struct apfs_omap_val val;
    struct apfs_txn *t;
    uint8_t blk[4096];
    uint64_t p1 = 0;
    uint64_t base_xid;
    size_t k;
    int cuts = 0;

    memset(&ld, 0, sizeof(ld));
    memset(&base_dev, 0, sizeof(base_dev));
    base_dev.f = fopen(path, "rb");
    CHECK(base_dev.f != NULL);
    if (base_dev.f == NULL)
        return;
    if (fseek(base_dev.f, 0, SEEK_END) != 0) {
        fclose(base_dev.f);
        CHECK(0);
        return;
    }
    base_dev.block_size = 4096;
    base_dev.blocks = (uint64_t)ftell(base_dev.f) / 4096u;
    ld.base = base_dev;
    memset(&rhost, 0, sizeof(rhost));
    rhost.dev = &ld;
    rhost.block_size = 4096;
    rhost.read_blocks = log_read;
    rhost.write_blocks = log_write;
    rhost.barrier = log_barrier;
    rhost.alloc = mem_alloc;
    rhost.free = mem_free;
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&rhost, &nx) == APFS_ERR_OK);
    base_xid = nx.xid;
    ld.base.data_base = nx.xp_data_base;
    ld.base.data_len = nx.xp_data_blocks;
    CHECK(apfs_writer_open(&rhost, &w) == APFS_ERR_OK);
    if (w == NULL) {
        fclose(base_dev.f);
        free(ld.ev);
        return;
    }
    sm = apfs_writer_spaceman(w);
    omap = apfs_writer_omap(w);
    CHECK(apfs_spaceman_counts(sm, &cold) == APFS_ERR_OK);
    t = begin(w);
    CHECK(t != NULL);
    if (t != NULL) {
        CHECK(apfs_txn_alloc(t, 1, 0, &p1) == APFS_ERR_OK);
        fill_block(blk, 0x5a);
        CHECK(apfs_txn_write(t, p1, 1, blk) == APFS_ERR_OK);
        oid = new_oid(t);
        CHECK(apfs_txn_set_mapping(t, oid, 4096, p1) == APFS_ERR_OK);
        CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        CHECK(apfs_writer_stats(w, &st) == APFS_ERR_OK);
        CHECK(st.xid == base_xid + 1u);
        CHECK(apfs_spaceman_counts(sm, &cnew) == APFS_ERR_OK);
        CHECK(apfs_omap_lookup(omap, oid, base_xid + 1u, &val) == APFS_ERR_OK);
        CHECK(val.ov_paddr == p1);
    }
    apfs_writer_close(w);
    w = NULL;
    CHECK(ld.n > 0);

    for (k = 0; k <= ld.n; k++) {
        struct cut_dev cd;
        struct apfs_host chost;
        struct apfs_nx cnx;

        cd.ld = &ld;
        cd.k = k;
        memset(&chost, 0, sizeof(chost));
        chost.dev = &cd;
        chost.block_size = 4096;
        chost.read_blocks = cut_read;
        chost.write_blocks = cut_write;
        chost.barrier = log_barrier;
        chost.alloc = mem_alloc;
        chost.free = mem_free;
        memset(&cnx, 0, sizeof(cnx));
        CHECK(apfs_nx_open(&chost, &cnx) == APFS_ERR_OK);
        CHECK(cnx.xid == base_xid || cnx.xid == base_xid + 1u);
        if (cnx.xid == base_xid) {
            CHECK(apfs_writer_open(&chost, &w) == APFS_ERR_OK);
            if (w != NULL) {
                sm = apfs_writer_spaceman(w);
                omap = apfs_writer_omap(w);
                CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
                CHECK(apfs_spaceman_counts(sm, &ccut) == APFS_ERR_OK);
                CHECK(memcmp(&ccut, &cold, sizeof(cold)) == 0);
                CHECK(apfs_omap_lookup(omap, oid, base_xid, &val) == APFS_ERR_NOTFOUND);
                apfs_writer_close(w);
                w = NULL;
            }
        }
        else {
            CHECK(cnx.xid == base_xid + 1u);
            CHECK(apfs_writer_open(&chost, &w) == APFS_ERR_OK);
            if (w != NULL) {
                sm = apfs_writer_spaceman(w);
                omap = apfs_writer_omap(w);
                CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
                CHECK(apfs_spaceman_counts(sm, &ccut) == APFS_ERR_OK);
                CHECK(memcmp(&ccut, &cnew, sizeof(cnew)) == 0);
                CHECK(apfs_omap_lookup(omap, oid, base_xid + 1u, &val) == APFS_ERR_OK);
                CHECK(val.ov_paddr == p1);
                CHECK(apfs_omap_lookup(omap, oid, base_xid, &val) == APFS_ERR_NOTFOUND);
                CHECK(cut_read(&cd, p1, 1, blk) == 0);
                {
                    uint8_t expect[4096];

                    fill_block(expect, 0x5a);
                    CHECK(memcmp(blk, expect, sizeof(blk)) == 0);
                }
                apfs_writer_close(w);
                w = NULL;
            }
        }
        cuts++;
    }
    CHECK(cuts == (int)ld.n + 1);
    fclose(base_dev.f);
    free(ld.ev);
    return;
}

/* Crash cut that honours barrier generations: everything written from the cut
 * on (k onward) is lost, and older writes may be reordered arbitrarily, so
 * the reader may see any interleaving of pre-cut generations but never a
 * post-barrier write without the barrier's predecessors. */
struct reorder_dev {
    struct log_dev *ld;
    uint64_t drop_gen;
};

static int reorder_read(void *d, uint64_t paddr, uint32_t count, void *buf)
{
    struct reorder_dev *rd = d;
    struct log_dev *ld = rd->ld;
    uint32_t i;

    for (i = 0; i < count; i++) {
        uint64_t pa = paddr + i;
        size_t j;
        int found = 0;

        for (j = ld->n; j > 0; j--) {
            uint64_t gen = ld->ev[j - 1].gen;

            if (ld->ev[j - 1].paddr != pa)
                continue;
            if (gen >= rd->drop_gen)
                break; /* written after the surviving barrier: not on disk */
            /* Same data written repeatedly across generations: the newest
             * surviving one wins, which is what reorder can produce. */
            memcpy((uint8_t *)buf + (size_t)i * 4096u, ld->ev[j - 1].data, 4096);
            found = 1;
            break;
        }
        if (!found) {
            if (dev_read(&ld->base, pa, 1, (uint8_t *)buf + (size_t)i * 4096u) != 0)
                return 1;
        }
    }
    return 0;
}

/* A commit whose first barrier fails: the superblock is never written, so the
 * container must reopen at the old xid with the old state, and the writer
 * must refuse further transactions afterwards. */
static void test_barrier1_fails(const char *path)
{
    uint64_t oid = 0;
    struct file_dev base_dev;
    struct log_dev ld;
    struct fail_dev fd;
    struct apfs_host host;
    struct apfs_nx nx;
    struct apfs_writer *w = NULL;
    struct apfs_txn *t;
    struct apfs_sm_counts c0, c1;
    struct apfs_omap_val val;
    uint8_t blk[4096];
    uint64_t p1 = 0;
    uint64_t base_xid;
    struct apfs_spaceman *sm;
    struct apfs_omap *omap;

    memset(&ld, 0, sizeof(ld));
    memset(&base_dev, 0, sizeof(base_dev));
    base_dev.f = fopen(path, "rb");
    CHECK(base_dev.f != NULL);
    if (base_dev.f == NULL)
        return;
    if (fseek(base_dev.f, 0, SEEK_END) != 0) {
        fclose(base_dev.f);
        CHECK(0);
        return;
    }
    base_dev.block_size = 4096;
    base_dev.blocks = (uint64_t)ftell(base_dev.f) / 4096u;
    ld.base = base_dev;
    memset(&host, 0, sizeof(host));
    host.dev = &ld;
    host.block_size = 4096;
    host.read_blocks = log_read;
    host.write_blocks = log_write;
    host.barrier = log_barrier;
    host.alloc = mem_alloc;
    host.free = mem_free;
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK);
    base_xid = nx.xid;
    ld.base.data_base = nx.xp_data_base;
    ld.base.data_len = nx.xp_data_blocks;
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w == NULL) {
        fclose(base_dev.f);
        free(ld.ev);
        return;
    }
    sm = apfs_writer_spaceman(w);
    omap = apfs_writer_omap(w);
    CHECK(apfs_spaceman_counts(sm, &c0) == APFS_ERR_OK);

    /* Every barrier fails.  The first barrier precedes the superblock
     * write, so the checkpoint never takes effect. */
    memset(&fd, 0, sizeof(fd));
    fd.ld = &ld;
    fd.fail_barrier_nth = 2; /* the first settles the disk, this one is of the commit */
    host.dev = &fd;
    host.read_blocks = fail_read;
    host.write_blocks = fail_write;
    host.barrier = fail_barrier;
    t = begin(w);
    CHECK(t != NULL);
    if (t != NULL) {
        CHECK(apfs_txn_alloc(t, 1, 0, &p1) == APFS_ERR_OK);
        fill_block(blk, 0xa5);
        CHECK(apfs_txn_write(t, p1, 1, blk) == APFS_ERR_OK);
        oid = new_oid(t);
        CHECK(apfs_txn_set_mapping(t, oid, 4096, p1) == APFS_ERR_OK);
        CHECK(apfs_txn_commit(t) == APFS_ERR_IO);
        /* The writer is poisoned: no further transaction can begin. */
        CHECK(begin_error(w) == APFS_ERR_IO);
        /* Committed state is still readable from memory: this xid's mapping
         * was adopted in memory only if the checkpoint finished, which it
         * did not, so the lookup must show the old state. */
        CHECK(apfs_omap_lookup(omap, oid, base_xid, &val) == APFS_ERR_NOTFOUND);
    }
    apfs_writer_close(w);
    w = NULL;

    /* Reopen from the same log: only the old state is on disk. */
    host.dev = &ld;
    host.read_blocks = log_read;
    host.write_blocks = log_write;
    host.barrier = log_barrier;
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK);
    CHECK(nx.xid == base_xid);
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        sm = apfs_writer_spaceman(w);
        omap = apfs_writer_omap(w);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
        CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
        CHECK(memcmp(&c1, &c0, sizeof(c0)) == 0);
        CHECK(apfs_omap_lookup(omap, oid, base_xid, &val) == APFS_ERR_NOTFOUND);
        apfs_writer_close(w);
        w = NULL;
    }
    fclose(base_dev.f);
    free(ld.ev);
}

/* A commit whose second barrier fails: the superblock write raced with the
 * failure, so no state is known to be on disk.  The commit must report an
 * error and the writer must refuse every further transaction. */
static void test_barrier2_fails(const char *path)
{
    uint64_t oid = 0;
    struct file_dev base_dev;
    struct log_dev ld;
    struct fail_dev fd;
    struct apfs_host host;
    struct apfs_nx nx;
    struct apfs_writer *w = NULL;
    struct apfs_txn *t;
    uint8_t blk[4096];
    uint64_t p1 = 0;
    uint64_t base_xid;

    memset(&ld, 0, sizeof(ld));
    memset(&base_dev, 0, sizeof(base_dev));
    base_dev.f = fopen(path, "rb");
    CHECK(base_dev.f != NULL);
    if (base_dev.f == NULL)
        return;
    if (fseek(base_dev.f, 0, SEEK_END) != 0) {
        fclose(base_dev.f);
        CHECK(0);
        return;
    }
    base_dev.block_size = 4096;
    base_dev.blocks = (uint64_t)ftell(base_dev.f) / 4096u;
    ld.base = base_dev;
    memset(&host, 0, sizeof(host));
    host.dev = &ld;
    host.block_size = 4096;
    host.read_blocks = log_read;
    host.write_blocks = log_write;
    host.barrier = log_barrier;
    host.alloc = mem_alloc;
    host.free = mem_free;
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK);
    base_xid = nx.xid;
    ld.base.data_base = nx.xp_data_base;
    ld.base.data_len = nx.xp_data_blocks;
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w == NULL) {
        fclose(base_dev.f);
        free(ld.ev);
        return;
    }
    memset(&fd, 0, sizeof(fd));
    fd.ld = &ld;
    fd.fail_barrier_nth = 3; /* the barrier after the superblock fails */
    host.dev = &fd;
    host.read_blocks = fail_read;
    host.write_blocks = fail_write;
    host.barrier = fail_barrier;
    t = begin(w);
    CHECK(t != NULL);
    if (t != NULL) {
        CHECK(apfs_txn_alloc(t, 1, 0, &p1) == APFS_ERR_OK);
        fill_block(blk, 0xa6);
        CHECK(apfs_txn_write(t, p1, 1, blk) == APFS_ERR_OK);
        oid = new_oid(t);
        CHECK(apfs_txn_set_mapping(t, oid, 4096, p1) == APFS_ERR_OK);
        CHECK(apfs_txn_commit(t) == APFS_ERR_IO);
        /* Neither the old nor the new superblock is known to be on disk, so
         * the writer must never accept another transaction. */
        CHECK(begin_error(w) == APFS_ERR_IO);
        CHECK(base_xid != 0);
    }
    apfs_writer_close(w);
    w = NULL;
    fclose(base_dev.f);
    free(ld.ev);
}

/* A commit whose very first write fails: nothing reached the disk, the
 * container must reopen unchanged and the writer must refuse to continue. */
static void test_first_write_fails(const char *path)
{
    struct file_dev base_dev;
    struct log_dev ld;
    struct fail_dev fd;
    struct apfs_host host;
    struct apfs_nx nx;
    struct apfs_writer *w = NULL;
    struct apfs_txn *t;
    struct apfs_sm_counts c0, c1;
    uint8_t blk[4096];
    uint64_t p1 = 0;
    uint64_t base_xid;
    struct apfs_spaceman *sm;

    memset(&ld, 0, sizeof(ld));
    memset(&base_dev, 0, sizeof(base_dev));
    base_dev.f = fopen(path, "rb");
    CHECK(base_dev.f != NULL);
    if (base_dev.f == NULL)
        return;
    if (fseek(base_dev.f, 0, SEEK_END) != 0) {
        fclose(base_dev.f);
        CHECK(0);
        return;
    }
    base_dev.block_size = 4096;
    base_dev.blocks = (uint64_t)ftell(base_dev.f) / 4096u;
    ld.base = base_dev;
    memset(&host, 0, sizeof(host));
    host.dev = &ld;
    host.block_size = 4096;
    host.read_blocks = log_read;
    host.write_blocks = log_write;
    host.barrier = log_barrier;
    host.alloc = mem_alloc;
    host.free = mem_free;
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK);
    base_xid = nx.xid;
    ld.base.data_base = nx.xp_data_base;
    ld.base.data_len = nx.xp_data_blocks;
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w == NULL) {
        fclose(base_dev.f);
        free(ld.ev);
        return;
    }
    sm = apfs_writer_spaceman(w);
    CHECK(apfs_spaceman_counts(sm, &c0) == APFS_ERR_OK);
    memset(&fd, 0, sizeof(fd));
    fd.ld = &ld;
    fd.fail_write_from_n = 1; /* the first write of the commit fails */
    host.dev = &fd;
    host.read_blocks = fail_read;
    host.write_blocks = fail_write;
    host.barrier = fail_barrier;
    t = begin(w);
    CHECK(t != NULL);
    if (t != NULL) {
        CHECK(apfs_txn_alloc(t, 1, 0, &p1) == APFS_ERR_OK);
        fill_block(blk, 0xa7);
        CHECK(apfs_txn_write(t, p1, 1, blk) == APFS_ERR_OK);
        CHECK(apfs_txn_commit(t) == APFS_ERR_IO);
        CHECK(begin_error(w) == APFS_ERR_IO);
    }
    apfs_writer_close(w);
    w = NULL;
    host.dev = &ld;
    host.read_blocks = log_read;
    host.write_blocks = log_write;
    host.barrier = log_barrier;
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK);
    CHECK(nx.xid == base_xid);
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        sm = apfs_writer_spaceman(w);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
        CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
        CHECK(memcmp(&c1, &c0, sizeof(c0)) == 0);
        apfs_writer_close(w);
        w = NULL;
    }
    fclose(base_dev.f);
    free(ld.ev);
}

/* Every write since the last barrier may be lost or reordered by the device:
 * a cut at any barrier boundary must reopen at the state of an earlier
 * barrier, never a mixture of two. */
/*
 * A checkpoint whose maps name one object as often as two blocks have room for. Every object is
 * in blocks of its own in the data area, so that is more than the area holds: such a checkpoint
 * is not the newest good one, whatever the checksums say.
 */
static void test_map_repeats(const char *path)
{
    struct file_dev base_dev;
    struct log_dev ld;
    struct apfs_host host;
    struct apfs_nx nx;
    struct apfs_nx again;
    struct apfs_writer *w = NULL;
    uint8_t map[4096];
    uint8_t sb[4096];
    const uint32_t first = 40;
    const uint32_t each = 40;
    const uint32_t most = (4096u - first) / each;
    const size_t len_at = offsetof(struct apfs_nx_superblock, nx_xp_desc_len);
    uint64_t at;
    uint32_t i;
    int rc;

    memset(&ld, 0, sizeof(ld));
    memset(&base_dev, 0, sizeof(base_dev));
    base_dev.f = fopen(path, "rb");
    CHECK(base_dev.f != NULL);
    if (base_dev.f == NULL)
        return;
    CHECK(fseek(base_dev.f, 0, SEEK_END) == 0);
    base_dev.block_size = 4096;
    base_dev.blocks = (uint64_t)ftell(base_dev.f) / 4096u;
    ld.base = base_dev;
    memset(&host, 0, sizeof(host));
    host.dev = &ld;
    host.block_size = 4096;
    host.read_blocks = log_read;
    host.write_blocks = log_write;
    host.barrier = log_barrier;
    host.alloc = mem_alloc;
    host.free = mem_free;
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK);
    ld.base.data_base = nx.xp_data_base;
    ld.base.data_len = nx.xp_data_blocks;
    /* One map and the superblock become two maps and the superblock, a block further on. */
    at = nx.checkpoint_paddr - nx.xp_desc_base;
    CHECK(nx.sb_paddr == nx.checkpoint_paddr + 1u && at + 2u < nx.xp_desc_blocks &&
          nx.xp_data_blocks < 2u * most);
    CHECK(log_read(&ld, nx.checkpoint_paddr, 1, map) == 0 &&
          log_read(&ld, nx.sb_paddr, 1, sb) == 0);
    CHECK(apfs_le32(map + 36) != 0 && apfs_le32(sb + len_at) == 2);
    for (i = 1; i < most; i++)
        memcpy(map + first + (size_t)i * each, map + first, each);
    apfs_put_le32(map + 36, most);
    for (i = 0; i < 2; i++) {
        apfs_put_le32(map + 32, i == 0 ? 0 : APFS_CHECKPOINT_MAP_LAST);
        apfs_put_le64(map + 8, nx.checkpoint_paddr + i);
        apfs_put_le64(map, apfs_fletcher64(map, 4096));
        CHECK(log_write(&ld, nx.checkpoint_paddr + i, 1, map) == 0);
    }
    apfs_put_le32(sb + len_at, 3);
    apfs_put_le64(sb, apfs_fletcher64(sb, 4096));
    CHECK(log_write(&ld, nx.sb_paddr + 1u, 1, sb) == 0);
    rc = apfs_nx_open(&host, &again);
    CHECK(rc != APFS_ERR_OK || again.xid < nx.xid);
    rc = apfs_writer_open(&host, &w);
    CHECK(rc != APFS_ERR_OK || apfs_writer_nx(w)->xid < nx.xid);
    if (w != NULL)
        apfs_writer_close(w);
    free(ld.ev);
    fclose(base_dev.f);
}

static size_t g_asked;

static void *counting_alloc(size_t n)
{
    g_asked += n;
    return malloc(n);
}

/*
 * A superblock counts far more blocks than the device has. What a writer keeps in memory for the
 * space manager grows with that count, so it asks the device for the last of them first, and
 * makes no room for the rest when the device has no such block.
 */
static void test_count_beyond_device(const char *path)
{
    struct file_dev base_dev;
    struct log_dev ld;
    struct apfs_host host;
    struct apfs_nx nx;
    struct apfs_writer *w = NULL;
    uint8_t sb[4096];
    const size_t count_at = offsetof(struct apfs_nx_superblock, nx_block_count);
    int rc;

    memset(&ld, 0, sizeof(ld));
    memset(&base_dev, 0, sizeof(base_dev));
    base_dev.f = fopen(path, "rb");
    CHECK(base_dev.f != NULL);
    if (base_dev.f == NULL)
        return;
    CHECK(fseek(base_dev.f, 0, SEEK_END) == 0);
    base_dev.block_size = 4096;
    base_dev.blocks = (uint64_t)ftell(base_dev.f) / 4096u;
    ld.base = base_dev;
    memset(&host, 0, sizeof(host));
    host.dev = &ld;
    host.block_size = 4096;
    host.read_blocks = log_read;
    host.write_blocks = log_write;
    host.barrier = log_barrier;
    host.alloc = counting_alloc;
    host.free = mem_free;
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK);
    ld.base.data_base = nx.xp_data_base;
    ld.base.data_len = nx.xp_data_blocks;
    CHECK(nx.block_count == base_dev.blocks);
    CHECK(log_read(&ld, nx.sb_paddr, 1, sb) == 0);
    apfs_put_le64(sb + count_at, (uint64_t)1 << 37);
    apfs_put_le64(sb, apfs_fletcher64(sb, 4096));
    CHECK(log_write(&ld, nx.sb_paddr, 1, sb) == 0);
    g_asked = 0;
    rc = apfs_writer_open(&host, &w);
    CHECK(rc == APFS_ERR_IO && w == NULL);
    CHECK(g_asked < ((size_t)16 << 20));
    if (w != NULL)
        apfs_writer_close(w);
    free(ld.ev);
    fclose(base_dev.f);
}

static void test_reorder_cuts(const char *path)
{
    uint64_t oid2 = 0;
    uint64_t oid1 = 0;
    struct file_dev base_dev;
    struct log_dev ld;
    struct apfs_host host;
    struct apfs_nx nx;
    struct apfs_writer *w = NULL;
    struct apfs_writer_stats st;
    struct apfs_sm_counts cbase, c1s, c2s;
    struct apfs_spaceman *sm;
    struct apfs_omap_val val;
    struct apfs_txn *t;
    uint8_t blk[4096];
    uint64_t p1 = 0;
    uint64_t p2 = 0;
    uint64_t base_xid;
    size_t b;

    memset(&ld, 0, sizeof(ld));
    memset(&base_dev, 0, sizeof(base_dev));
    base_dev.f = fopen(path, "rb");
    CHECK(base_dev.f != NULL);
    if (base_dev.f == NULL)
        return;
    if (fseek(base_dev.f, 0, SEEK_END) != 0) {
        fclose(base_dev.f);
        CHECK(0);
        return;
    }
    base_dev.block_size = 4096;
    base_dev.blocks = (uint64_t)ftell(base_dev.f) / 4096u;
    ld.base = base_dev;
    memset(&host, 0, sizeof(host));
    host.dev = &ld;
    host.block_size = 4096;
    host.read_blocks = log_read;
    host.write_blocks = log_write;
    host.barrier = log_barrier;
    host.alloc = mem_alloc;
    host.free = mem_free;
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(&host, &nx) == APFS_ERR_OK);
    base_xid = nx.xid;
    ld.base.data_base = nx.xp_data_base;
    ld.base.data_len = nx.xp_data_blocks;
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w == NULL) {
        fclose(base_dev.f);
        free(ld.ev);
        return;
    }
    sm = apfs_writer_spaceman(w);
    CHECK(apfs_spaceman_counts(sm, &cbase) == APFS_ERR_OK);

    /* Two committed transactions, so the log holds two barriers plus the
     * base checkpoint's. */
    t = begin(w);
    CHECK(t != NULL);
    if (t != NULL) {
        CHECK(apfs_txn_alloc(t, 1, 0, &p1) == APFS_ERR_OK);
        fill_block(blk, 0x33);
        CHECK(apfs_txn_write(t, p1, 1, blk) == APFS_ERR_OK);
        oid1 = new_oid(t);
        CHECK(apfs_txn_set_mapping(t, oid1, 4096, p1) == APFS_ERR_OK);
        CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        CHECK(apfs_spaceman_counts(sm, &c1s) == APFS_ERR_OK);
    }
    t = begin(w);
    CHECK(t != NULL);
    if (t != NULL) {
        CHECK(apfs_txn_alloc(t, 1, 0, &p2) == APFS_ERR_OK);
        fill_block(blk, 0x44);
        CHECK(apfs_txn_write(t, p2, 1, blk) == APFS_ERR_OK);
        oid2 = new_oid(t);
        CHECK(apfs_txn_set_mapping(t, oid2, 4096, p2) == APFS_ERR_OK);
        CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        CHECK(apfs_writer_stats(w, &st) == APFS_ERR_OK);
        CHECK(st.xid == base_xid + 2u);
        CHECK(apfs_spaceman_counts(sm, &c2s) == APFS_ERR_OK);
    }
    apfs_writer_close(w);
    w = NULL;

    /* Cut at each barrier: state after that barrier's predecessors, with all
     * later writes gone and older ones possibly reordered. */
    for (b = 0; b < ld.nbarriers && b < 5; b++) {
        struct reorder_dev rd;
        struct apfs_host rhost;
        struct apfs_nx rnx;
        struct apfs_writer *rw = NULL;
        struct apfs_spaceman *rsm;
        struct apfs_omap *romap;
        struct apfs_sm_counts rc;
        uint64_t want_xid;

        memset(&rd, 0, sizeof(rd));
        rd.ld = &ld;
        rd.drop_gen = (uint64_t)b + 1u;
        memset(&rhost, 0, sizeof(rhost));
        rhost.dev = &rd;
        rhost.block_size = 4096;
        rhost.read_blocks = reorder_read;
        rhost.write_blocks = log_write;
        rhost.barrier = log_barrier;
        rhost.alloc = mem_alloc;
        rhost.free = mem_free;
        memset(&rnx, 0, sizeof(rnx));
        CHECK(apfs_nx_open(&rhost, &rnx) == APFS_ERR_OK);
        want_xid = rnx.xid;
        CHECK(want_xid >= base_xid && want_xid <= base_xid + 2u);
        CHECK(apfs_writer_open(&rhost, &rw) == APFS_ERR_OK);
        if (rw != NULL) {
            rsm = apfs_writer_spaceman(rw);
            romap = apfs_writer_omap(rw);
            CHECK(apfs_spaceman_check(rsm) == APFS_ERR_OK);
            CHECK(apfs_spaceman_counts(rsm, &rc) == APFS_ERR_OK);
            /* State must be exactly one of the committed states. */
            if (want_xid == base_xid)
                CHECK(memcmp(&rc, &cbase, sizeof(cbase)) == 0);
            else if (want_xid == base_xid + 1u)
                CHECK(memcmp(&rc, &c1s, sizeof(c1s)) == 0);
            else
                CHECK(memcmp(&rc, &c2s, sizeof(c2s)) == 0);
            /* Newer mappings must never be visible from an older state. */
            if (want_xid < base_xid + 2u)
                CHECK(apfs_omap_lookup(romap, oid2, base_xid + 2u, &val) == APFS_ERR_NOTFOUND);
            if (want_xid < base_xid + 1u)
                CHECK(apfs_omap_lookup(romap, oid1, base_xid + 1u, &val) == APFS_ERR_NOTFOUND);
            apfs_writer_close(rw);
        }
    }
    fclose(base_dev.f);
    free(ld.ev);
}

/* ---- clean images: commit and reopen a full checkpoint ---- */

struct clean_rec {
    uint64_t paddr;
    uint64_t count;
};

struct clean_list {
    struct clean_rec e[64];
    size_t n;
};

static int clean_rec_cb(void *arg, uint64_t xid, uint64_t paddr, uint64_t count)
{
    struct clean_list *l = arg;

    (void)xid;
    if (l->n < sizeof(l->e) / sizeof(l->e[0])) {
        l->e[l->n].paddr = paddr;
        l->e[l->n].count = count;
        l->n++;
    }
    return APFS_ERR_OK;
}

static void clean_image(const char *path)
{
    struct file_dev dev;
    struct apfs_host host;
    struct apfs_nx nx;
    struct apfs_writer *w = NULL;
    struct apfs_spaceman *sm;
    struct apfs_sm_counts c0, c1;
    struct apfs_txn *t;
    struct qsum q0, q1;
    struct clean_list cl;
    uint64_t base_xid;
    int i;
    size_t j;

    memset(&cl, 0, sizeof(cl));
    roles_open(path, &dev, &host, &nx);
    if (dev.f == NULL)
        return;
    base_xid = nx.xid;
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        sm = apfs_writer_spaceman(w);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
        CHECK(apfs_spaceman_counts(sm, &c0) == APFS_ERR_OK);
        CHECK(qsum_read(sm, 0, &q0) == APFS_ERR_OK);
        CHECK(q0.blocks == c0.main_queue_blocks);
        CHECK(apfs_spaceman_queue_walk(sm, 0, clean_rec_cb, &cl) == APFS_ERR_OK);
        /* Empty transactions age every queued block, ghosts included. */
        for (i = 0; i < 34; i++) {
            t = begin(w);
            CHECK(t != NULL);
            if (t == NULL)
                break;
            CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
            CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
        }
        CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
        CHECK(qsum_read(sm, 0, &q1) == APFS_ERR_OK);
        CHECK(q1.blocks == 0u && q1.records == 0u);
        CHECK(c1.main_queue_blocks == 0u);
        if (q0.blocks != 0u)
            CHECK(c1.content_free > c0.content_free);
        for (j = 0; j < cl.n; j++) {
            uint64_t k;

            for (k = 0; k < cl.e[j].count; k++)
                CHECK(apfs_spaceman_block_allocated(sm, cl.e[j].paddr + k) == 0);
        }
        apfs_writer_close(w);
        w = NULL;
    }
    roles_close(&dev);

    roles_open(path, &dev, &host, &nx);
    CHECK(nx.xid == base_xid + 34u);
    CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        sm = apfs_writer_spaceman(w);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
        CHECK(qsum_read(sm, 0, &q1) == APFS_ERR_OK);
        CHECK(q1.blocks == 0u && q1.records == 0u);
        apfs_writer_close(w);
        w = NULL;
    }
    roles_close(&dev);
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
    uint64_t o1 = 0;
    uint64_t o2 = 0;
    uint64_t o3 = 0;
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

    if (argc >= 2 && strcmp(argv[1], "--scan") == 0)
        return scan_fixtures(argc - 2, argv + 2);
    if (argc >= 2 && strcmp(argv[1], "--write") == 0) {
        /* Commit a full checkpoint on any raw image (mkapfs output, possibly
         * a sparse 8 TiB container with CABs), then reopen and verify. */
        const char *img = argc >= 3 ? argv[2] : NULL;
        struct file_dev wdev;
        struct apfs_host whost;
        struct apfs_nx wnx;
        struct apfs_writer *ww = NULL;
        struct apfs_txn *wt;
        struct apfs_spaceman *wsm;
        struct apfs_omap *womap;
        struct apfs_omap_val wval;
        struct apfs_writer_stats wst;
        uint64_t wvol;
        uint64_t wvol_paddr = 0;
        uint64_t wxid;

        if (img == NULL)
            return 2;
        memset(&wdev, 0, sizeof(wdev));
        wdev.f = fopen(img, "r+b");
        if (wdev.f == NULL) {
            perror(img);
            return 2;
        }
        if (fseek(wdev.f, 0, SEEK_END) != 0) {
            fclose(wdev.f);
            return 2;
        }
        wdev.block_size = 4096;
        wdev.blocks = (uint64_t)ftell(wdev.f) / 4096u;
        memset(&whost, 0, sizeof(whost));
        whost.dev = &wdev;
        whost.block_size = 4096;
        whost.read_blocks = dev_read;
        whost.write_blocks = dev_write;
        whost.barrier = dev_barrier;
        whost.alloc = mem_alloc;
        whost.free = mem_free;
        memset(&wnx, 0, sizeof(wnx));
        CHECK(apfs_nx_open(&whost, &wnx) == APFS_ERR_OK);
        wxid = wnx.xid;
        wvol = wnx.fs_oid[0];
        CHECK(wvol != 0);
        wdev.data_base = wnx.xp_data_base;
        wdev.data_len = wnx.xp_data_blocks;
        CHECK(apfs_writer_open(&whost, &ww) == APFS_ERR_OK);
        if (ww != NULL) {
            wsm = apfs_writer_spaceman(ww);
            womap = apfs_writer_omap(ww);
            CHECK(apfs_spaceman_check(wsm) == APFS_ERR_OK);
            CHECK(apfs_omap_lookup(womap, wvol, wxid, &wval) == APFS_ERR_OK);
            CHECK(wval.ov_paddr != 0);
            wvol_paddr = wval.ov_paddr;
            wt = begin(ww);
            CHECK(wt != NULL);
            if (wt != NULL)
                CHECK(apfs_txn_commit(wt) == APFS_ERR_OK);
            apfs_writer_close(ww);
            ww = NULL;
            /* Reopen: the new checkpoint must be on disk. */
            memset(&wnx, 0, sizeof(wnx));
            CHECK(apfs_nx_open(&whost, &wnx) == APFS_ERR_OK);
            CHECK(wnx.xid == wxid + 1u);
            CHECK(apfs_writer_open(&whost, &ww) == APFS_ERR_OK);
            if (ww != NULL) {
                wsm = apfs_writer_spaceman(ww);
                womap = apfs_writer_omap(ww);
                CHECK(apfs_spaceman_check(wsm) == APFS_ERR_OK);
                CHECK(apfs_omap_lookup(womap, wvol, wxid + 1u, &wval) == APFS_ERR_OK);
                CHECK(wval.ov_paddr == wvol_paddr);
                CHECK(apfs_writer_stats(ww, &wst) == APFS_ERR_OK);
                CHECK(wst.xid == wxid + 1u);
                apfs_writer_close(ww);
            }
        }
        fclose(wdev.f);
        printf("txn_checkpoint --write: %d passed, %d failed\n", checks - failures, failures);
        return failures == 0 ? 0 : 1;
    }
    if (argc >= 2 && strcmp(argv[1], "--clean") == 0) {
        int a;

        if (argc < 3)
            return 2;
        for (a = 2; a < argc; a++)
            clean_image(argv[a]);
        printf("txn_checkpoint --clean: %d passed, %d failed\n", checks - failures, failures);
        return failures == 0 ? 0 : 1;
    }
    if (argc < 2) {
        fprintf(stderr,
                "usage: %s plain.raw [roles.raw] | --scan <raw>... | --write <img> | "
                "--clean <raw>...\n",
                argv[0]);
        return 2;
    }
    test_crash_cuts(argv[1]);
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
    /* 8 records, 30 blocks: two of the records are ghosts (one-block extents). */
    CHECK(q.records == 8u && c0.main_queue_blocks == 30u);
    {
        struct qfind qf;

        CHECK(qfind(sm, 0, 202, &qf) == APFS_ERR_OK);
        CHECK(qf.found == 1 && qf.count == 1 && qf.xid == 4);
        CHECK(qfind(sm, 0, 222, &qf) == APFS_ERR_OK);
        CHECK(qf.found == 1 && qf.count == 1 && qf.xid == 5);
    }
    CHECK(apfs_nx_checkpoint_lookup_size(&nx, APFS_OID_SPACEMAN, &paddr, &size) == APFS_ERR_OK);
    CHECK(size % 4096 == 0);
    CHECK(apfs_nx_checkpoint_lookup(&nx, POOL_QUEUE_OID, &paddr) == APFS_ERR_OK);
    CHECK(apfs_nx_checkpoint_lookup(&nx, MAIN_QUEUE_OID, &paddr) == APFS_ERR_OK);
    rc = read_checkpoint_object(&host, &nx, APFS_OID_REAPER, &reaper0, &reaper0_size, &reaper_p0);
    CHECK(rc == APFS_ERR_OK);

    /* Transaction 1: map three objects and free one block. */
    t = begin(w);
    CHECK(t != NULL);
    if (t == NULL)
        goto out;
    CHECK(begin_error(w) == APFS_ERR_INVAL);
    CHECK(apfs_txn_alloc(t, 1, 0, &p1) == APFS_ERR_OK);
    CHECK(apfs_txn_alloc(t, 1, 0, &p2) == APFS_ERR_OK);
    CHECK(apfs_txn_alloc(t, 1, 0, &p3) == APFS_ERR_OK);
    CHECK(apfs_txn_alloc(t, 1, 0, &pf) == APFS_ERR_OK);
    CHECK(p1 != p2 && p2 != p3 && p3 != pf);
    fill_block(blk, 0x11);
    CHECK(apfs_txn_write(t, p1, 1, blk) == APFS_ERR_OK);
    fill_block(blk, 0x22);
    CHECK(apfs_txn_write(t, p2, 1, blk) == APFS_ERR_OK);
    fill_block(blk, 0x33);
    CHECK(apfs_txn_write(t, p3, 1, blk) == APFS_ERR_OK);
    o1 = new_oid(t);
    o2 = new_oid(t);
    o3 = new_oid(t);
    CHECK(apfs_txn_set_mapping(t, o1, 4096, p1) == APFS_ERR_OK);
    CHECK(apfs_txn_set_mapping(t, o2, 4096, p2) == APFS_ERR_OK);
    CHECK(apfs_txn_set_mapping(t, o3, 4096, p3) == APFS_ERR_OK);
    CHECK(apfs_txn_free(t, pf, 1) == APFS_ERR_OK);
    CHECK(apfs_txn_write(t, 0, 1, blk) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, 0, 4096, p1) == APFS_ERR_INVAL);
    CHECK(apfs_txn_set_mapping(t, o3, 0, p1) == APFS_ERR_INVAL);
    CHECK(apfs_txn_free(t, 0, 1) != APFS_ERR_OK);
    CHECK(apfs_txn_alloc(NULL, 1, 0, &paddr) == APFS_ERR_INVAL);
    CHECK(apfs_txn_commit(NULL) == APFS_ERR_INVAL);
    CHECK(dev.barrier_calls == 1); /* the first transaction settled the disk */
    rc = apfs_txn_commit(t);
    CHECK(rc == APFS_ERR_OK);
    if (rc != APFS_ERR_OK)
        goto out;
    CHECK(dev.barrier_calls == 3);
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
    t = begin(w);
    CHECK(t != NULL);
    if (t == NULL)
        goto out;
    CHECK(apfs_txn_alloc(t, 1, 0, &q2) == APFS_ERR_OK);
    CHECK(apfs_txn_alloc(t, 1, 0, &q3) == APFS_ERR_OK);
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
    CHECK(apfs_nx_checkpoint_lookup(&nx, POOL_QUEUE_OID, &paddr) == APFS_ERR_OK);
    CHECK(apfs_nx_checkpoint_lookup(&nx, MAIN_QUEUE_OID, &paddr) == APFS_ERR_OK);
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
    CHECK(apfs_omap_lookup(omap, o1, base_xid + 1u, &val) == APFS_ERR_OK);
    CHECK(val.ov_size == 4096 && val.ov_paddr == p1);
    CHECK(apfs_omap_lookup(omap, o2, base_xid + 1u, &val) == APFS_ERR_OK);
    CHECK(val.ov_size == 4096 && val.ov_paddr == p2);
    CHECK(apfs_omap_lookup(omap, o3, base_xid + 1u, &val) == APFS_ERR_OK);
    CHECK(val.ov_size == 4096 && val.ov_paddr == p3);
    CHECK(apfs_omap_lookup(omap, o1, base_xid + 2u, &val) == APFS_ERR_OK);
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
    {
        struct qfind qf;

        CHECK(qfind(sm, 0, pf, &qf) == APFS_ERR_OK);
        CHECK(qf.found == 1 && qf.xid == base_xid + 1u && qf.count >= 1u);
    }

    /* Transaction 3: replace the mapping of o2, which frees its old block. */
    t = begin(w);
    CHECK(t != NULL);
    if (t == NULL)
        goto out;
    CHECK(apfs_txn_alloc(t, 1, 0, &q1) == APFS_ERR_OK);
    fill_block(blk, 0x44);
    CHECK(apfs_txn_write(t, q1, 1, blk) == APFS_ERR_OK);
    CHECK(apfs_txn_set_mapping(t, o2, 4096, q1) == APFS_ERR_OK);
    CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
    CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
    CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
    CHECK(c1.content_free <= c2.content_free - 2u);
    CHECK(apfs_omap_lookup(omap, o2, base_xid + 3u, &val) == APFS_ERR_OK);
    CHECK(val.ov_paddr == q1 && val.ov_size == 4096);
    CHECK(apfs_omap_lookup(omap, o2, base_xid + 2u, &val) == APFS_ERR_NOTFOUND);
    {
        struct qfind qf;

        /* p2 sits between two live blocks, so it is freed as a one-block run,
         * stored as a ghost and read back with count 1. */
        CHECK(qfind(sm, 0, p2, &qf) == APFS_ERR_OK);
        CHECK(qf.found == 1 && qf.count == 1 && qf.xid == base_xid + 3u);
    }
    CHECK(apfs_spaceman_block_allocated(sm, p2) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, pf) == 1);

    /* Empty transactions until the main queue ages out the freed blocks (33 xids)
     * and the data ring wraps. */
    for (i = 0; i < 33; i++) {
        t = begin(w);
        CHECK(t != NULL);
        if (t == NULL)
            goto out;
        CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        CHECK(apfs_spaceman_check(sm) == APFS_ERR_OK);
    }
    CHECK(apfs_writer_stats(w, &st) == APFS_ERR_OK);
    CHECK(st.xid == base_xid + 36u);
    CHECK(st.checkpoints == 34);
    CHECK(dev.data_ring_writes >= 4u * 36u);
    CHECK(apfs_spaceman_block_allocated(sm, pf) == 0);
    CHECK(apfs_spaceman_block_allocated(sm, p2) == 0);
    CHECK(apfs_spaceman_block_allocated(sm, p1) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, q1) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, q2) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, q3) == 1);
    CHECK(apfs_spaceman_block_allocated(sm, p3) == 1);
    CHECK(apfs_spaceman_counts(sm, &c1) == APFS_ERR_OK);
    /* The fixture's 30 queued blocks (two are ghosts) and its 2 replaced
     * container omap blocks age out; 7 blocks stay allocated (5 object blocks,
     * omap tree and header). */
    CHECK(c1.content_free == c0.content_free + 25u);
    CHECK(c1.content_free + c1.content_allocated == c1.content_blocks);
    CHECK(qsum_read(sm, 1, &q) == APFS_ERR_OK);
    CHECK(q.blocks == c1.pool_queue_blocks);
    CHECK(qsum_read(sm, 0, &q) == APFS_ERR_OK);
    CHECK(q.blocks == c1.main_queue_blocks);

    /* Abort takes the open transaction back, and the writer goes on. */
    t = begin(w);
    CHECK(t != NULL);
    if (t != NULL) {
        CHECK(apfs_txn_alloc(t, 1, 0, &paddr) == APFS_ERR_OK);
        apfs_txn_abort(t);
        CHECK(apfs_spaceman_counts(sm, &c2) == APFS_ERR_OK);
        CHECK(memcmp(&c1, &c2, sizeof(c1)) == 0);
        t = begin(w);
        CHECK(t != NULL);
        apfs_txn_abort(t);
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
        CHECK(apfs_omap_lookup(omap, o2, base_xid + 36u, &val) == APFS_ERR_OK);
        CHECK(val.ov_paddr == q1);
        CHECK(apfs_omap_lookup(omap, o1, base_xid + 36u, &val) == APFS_ERR_OK);
        CHECK(val.ov_paddr == p1);
        apfs_writer_close(w);
        w = NULL;
    }
    if (argc >= 3)
        test_roles_fixture(argv[2]);

    if (argc >= 3) {
        test_barrier1_fails(argv[1]);
        test_barrier2_fails(argv[1]);
        test_first_write_fails(argv[1]);
        test_map_repeats(argv[1]);
        test_count_beyond_device(argv[1]);
        test_reorder_cuts(argv[1]);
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
