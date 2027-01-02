/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Copy-on-write B-tree updates against a disk kept in memory: node shapes for splits, merges and
 * root collapse; ghosts; error paths; and a random model with full block accounting.
 */
#include <apfs/apfs.h>
#include <apfs/btree.h>
#include <apfs/byteorder.h>
#include <apfs/fletcher.h>
#include <apfs/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 4096u
#define NBLOCKS 1024u
#define MAP_SIZE 4096u
#define KMAX 16u
#define VMAX 256u
#define MAXKEYS 1024u
#define SUBTYPE 3u
#define HDR 56u
#define INFO 40u
#define INIT_ROOT_OID 500u

static int g_pass;
static int g_fail;
static int g_verbose;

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

struct memdisk {
    uint8_t *data;
    uint8_t state[NBLOCKS]; /* 0 free, 1 live, 2 freed this transaction */
    uint32_t free_stack[NBLOCKS];
    uint32_t nfree;
    uint32_t pending[NBLOCKS];
    uint32_t npending;
    uint8_t mine[NBLOCKS]; /* allocated since the last checkpoint */
    uint32_t taken;        /* allocations so far */
    int fail_write;
    uint32_t live;
    uint32_t usable;
    uint64_t map_oid[MAP_SIZE];
    uint32_t map_paddr[MAP_SIZE];
    uint8_t map_used[MAP_SIZE]; /* 0 empty, 1 live, 2 deleted */
    uint32_t map_count;
    uint32_t reads;
    uint32_t writes;
};

struct txnctx {
    struct memdisk *d;
    int virt;
    uint64_t next_oid;
    int fail_after; /* < 0 never fail; otherwise allocations allowed before one fails */
};

static uint32_t map_slot(uint64_t oid)
{
    return (uint32_t)((oid * 0x9e3779b97f4a7c15ull) >> 52);
}

static void map_put(struct memdisk *d, uint64_t oid, uint64_t paddr)
{
    uint32_t i = map_slot(oid);
    uint32_t n;
    for (n = 0; n < MAP_SIZE; n++) {
        if (!d->map_used[i] || d->map_used[i] == 2 || d->map_oid[i] == oid) {
            if (d->map_used[i] == 1 && d->map_oid[i] == oid) {
                d->map_paddr[i] = (uint32_t)paddr;
                return;
            }
            d->map_used[i] = 1;
            d->map_oid[i] = oid;
            d->map_paddr[i] = (uint32_t)paddr;
            d->map_count++;
            return;
        }
        i = (i + 1u) % MAP_SIZE;
    }
    fprintf(stderr, "virtual map full\n");
    abort();
}

static int map_get(struct memdisk *d, uint64_t oid, uint64_t *paddr)
{
    uint32_t i = map_slot(oid);
    uint32_t n;
    for (n = 0; n < MAP_SIZE; n++) {
        if (!d->map_used[i])
            return 0;
        if (d->map_used[i] == 1 && d->map_oid[i] == oid) {
            *paddr = d->map_paddr[i];
            return 1;
        }
        i = (i + 1u) % MAP_SIZE;
    }
    return 0;
}

static int map_del(struct memdisk *d, uint64_t oid, uint64_t paddr)
{
    uint32_t i = map_slot(oid);
    uint32_t n;
    for (n = 0; n < MAP_SIZE; n++) {
        if (!d->map_used[i])
            return 0;
        if (d->map_used[i] == 1 && d->map_oid[i] == oid) {
            if (d->map_paddr[i] != paddr)
                return 0; /* the root kept its object id at a new block */
            d->map_used[i] = 2;
            d->map_count--;
            return 1;
        }
        i = (i + 1u) % MAP_SIZE;
    }
    return 0;
}

static void disk_init(struct memdisk *d, uint32_t usable)
{
    uint32_t i;
    memset(d, 0, sizeof(*d));
    d->data = calloc(NBLOCKS, BLOCK);
    if (d->data == NULL) {
        fprintf(stderr, "out of memory\n");
        exit(2);
    }
    d->usable = usable;
    d->nfree = 0;
    for (i = usable; i >= 1; i--)
        d->free_stack[d->nfree++] = i;
}

static void disk_free(struct memdisk *d)
{
    free(d->data);
    d->data = NULL;
}

static int mem_take(struct memdisk *d, uint32_t *b)
{
    if (d->nfree == 0)
        return APFS_ERR_NOSPACE;
    *b = d->free_stack[--d->nfree];
    d->state[*b] = 1;
    d->mine[*b] = 1;
    d->taken++;
    d->live++;
    return APFS_ERR_OK;
}

/* A checkpoint releases what transactions freed. */
static void disk_checkpoint(struct memdisk *d)
{
    uint32_t i;
    for (i = 0; i < d->npending; i++) {
        uint32_t b = d->pending[i];
        if (d->state[b] != 2) {
            fprintf(stderr, "checkpoint: block %u is not pending\n", b);
            abort();
        }
        d->state[b] = 0;
        d->free_stack[d->nfree++] = b;
    }
    d->npending = 0;
    memset(d->mine, 0, sizeof(d->mine));
}

static int host_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    struct memdisk *d = dev;
    if (paddr == 0 || count == 0 || paddr > NBLOCKS || count > NBLOCKS - paddr)
        return -1;
    memcpy(buf, d->data + (size_t)paddr * BLOCK, (size_t)count * BLOCK);
    d->reads++;
    return 0;
}

static int host_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    struct memdisk *d = dev;
    if (paddr == 0 || count == 0 || paddr > NBLOCKS || count > NBLOCKS - paddr)
        return -1;
    if (d->state[paddr] != 1) {
        fprintf(stderr, "write to block %llu in state %u\n", (unsigned long long)paddr,
                d->state[paddr]);
        abort();
    }
    if (d->fail_write)
        return -1;
    memcpy(d->data + (size_t)paddr * BLOCK, buf, (size_t)count * BLOCK);
    d->writes++;
    return 0;
}

static int host_barrier(void *dev)
{
    (void)dev;
    return 0;
}

static void *host_alloc(size_t n)
{
    return malloc(n == 0 ? 1 : n);
}

static void host_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static void host_lock(void *dev)
{
    (void)dev;
}

static void host_unlock(void *dev)
{
    (void)dev;
}

static struct apfs_host make_host(struct memdisk *d)
{
    struct apfs_host h;
    memset(&h, 0, sizeof(h));
    h.block_size = BLOCK;
    h.dev = d;
    h.read_blocks = host_read;
    h.write_blocks = host_write;
    h.barrier = host_barrier;
    h.alloc = host_alloc;
    h.free = host_free;
    h.lock = host_lock;
    h.unlock = host_unlock;
    return h;
}

static int txn_alloc(void *ctx, uint64_t *oid, uint64_t *paddr)
{
    struct txnctx *t = ctx;
    uint32_t b;
    int rc;
    if (t->fail_after >= 0) {
        if (t->fail_after == 0)
            return APFS_ERR_NOSPACE;
        t->fail_after--;
    }
    rc = mem_take(t->d, &b);
    if (rc != APFS_ERR_OK)
        return rc;
    *paddr = b;
    if (t->virt) {
        if (*oid == 0)
            *oid = t->next_oid++;
    }
    else {
        *oid = b;
    }
    return APFS_ERR_OK;
}

static void txn_free(void *ctx, uint64_t oid, uint64_t paddr)
{
    struct txnctx *t = ctx;
    if (paddr == 0 || paddr >= NBLOCKS || t->d->state[paddr] != 1) {
        fprintf(stderr, "free of block %llu in state %u\n", (unsigned long long)paddr,
                paddr < NBLOCKS ? t->d->state[paddr] : 99u);
        abort();
    }
    (void)oid;
    if (t->d->npending >= NBLOCKS) {
        fprintf(stderr, "too many pending blocks: a checkpoint is missing\n");
        abort();
    }
    t->d->state[paddr] = 2;
    t->d->live--;
    t->d->pending[t->d->npending++] = (uint32_t)paddr;
}

static int txn_map(void *ctx, uint64_t oid, uint64_t old_paddr, uint64_t new_paddr)
{
    struct txnctx *t = ctx;
    uint64_t cur = 0;

    if (map_get(t->d, oid, &cur) != (old_paddr != 0) || cur != old_paddr) {
        fprintf(stderr, "node %llu moves from %llu but is at %llu\n", (unsigned long long)oid,
                (unsigned long long)old_paddr, (unsigned long long)cur);
        abort();
    }
    if (new_paddr != 0)
        map_put(t->d, oid, new_paddr);
    else
        map_del(t->d, oid, old_paddr);
    if (old_paddr != 0)
        txn_free(ctx, oid, old_paddr);
    return APFS_ERR_OK;
}

static int tree_resolve(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr)
{
    uint64_t p;
    if (map_get(tree->host->dev, oid, &p)) {
        *paddr = p;
        return APFS_ERR_OK;
    }
    return APFS_ERR_NOTFOUND;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static int cmp_key(const uint8_t *ek, uint32_t eklen, const void *tk, uint32_t tklen)
{
    uint64_t ea;
    uint64_t eb = 0;
    uint64_t ta;
    uint64_t tb = 0;
    uint32_t i;
    if (eklen > 16 || tklen > 16)
        return eklen < tklen ? -1 : eklen > tklen ? 1 : 0;
    ea = apfs_le64(ek);
    ta = apfs_le64(tk);
    for (i = 0; i < 8 && 8u + i < eklen; i++)
        eb |= (uint64_t)ek[8u + i] << (8u * i);
    for (i = 0; i < 8 && 8u + i < tklen; i++)
        tb |= (uint64_t)((const uint8_t *)tk)[8u + i] << (8u * i);
    if (ea != ta)
        return ea < ta ? -1 : 1;
    if (eb != tb)
        return eb < tb ? -1 : 1;
    return 0;
}

static void encode_key(uint8_t *k, uint32_t ksz, uint64_t a)
{
    memset(k, 0, ksz);
    put64(k, a);
}

struct config {
    const char *name;
    int fixed;
    int virt;
    uint32_t ksz;
    uint32_t vsize; /* fixed value size, or 0 for variable */
    uint32_t vmax;
    uint32_t flags;
    int ghost;
    uint32_t keys;
};

static const struct config g_configs[] = {
    {"physical-fixed", 1, 0, 16, 16, 16, 0x10 /* APFS_BTREE_PHYSICAL */, 0, 1024},
    {"physical-variable", 0, 0, 8, 0, 200, 0x10, 0, 1024},
    {"virtual-variable", 0, 1, 8, 0, 120, 0, 0, 1024},
    /* As the free queues: 144 records with a value fit a node, but far more ghosts. */
    {"ghost-fixed", 1, 0, 16, 8, 8, 0x10 | 0x04, 1, 1024},
    {"ghost-variable", 0, 0, 8, 0, 64, 0x10 | 0x04 /* ELLOW_GHOSTS */, 1, 512},
};

struct harness {
    struct memdisk d;
    struct apfs_host host;
    struct apfs_btree tree;
    struct txnctx tx;
    struct apfs_btree_txn txn;
    const struct config *c;
    uint64_t next_oid;
    uint64_t xid;
};

static int make_tree(struct harness *h, const struct config *c, uint32_t usable)
{
    uint8_t *buf;
    uint32_t end;
    uint32_t toc;
    uint32_t b;
    uint32_t info_off;
    uint16_t flags;
    uint32_t storage = c->virt ? APFS_OBJ_VIRTUAL : APFS_OBJ_PHYSICAL;
    uint64_t root_oid;
    int rc;

    disk_init(&h->d, usable);
    h->host = make_host(&h->d);
    memset(&h->txn, 0, sizeof(h->txn));
    h->c = c;
    rc = mem_take(&h->d, &b);
    if (rc != APFS_ERR_OK)
        return rc;
    end = BLOCK - INFO;
    if (c->fixed)
        toc = ((end - HDR) / (4u + c->ksz + c->vsize) + 7u) / 8u * 8u * 4u;
    else
        toc = 64u;
    buf = calloc(1, BLOCK);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    root_oid = c->virt ? INIT_ROOT_OID : b;
    if (c->virt)
        map_put(&h->d, root_oid, b);
    put64(buf + 8, root_oid);
    put64(buf + 16, 1);
    put32(buf + 24, storage | APFS_TYPE_BTREE);
    put32(buf + 28, SUBTYPE);
    flags = (uint16_t)(0x0001u /* ROOT */ | 0x0002u /* LEAF */ |
                       (c->fixed ? 0x0004u /* FIXED_KV_SIZE */ : 0u));
    put16(buf + 32, flags);
    put16(buf + 34, 0);
    put32(buf + 36, 0);
    put16(buf + 40, 0);
    put16(buf + 42, (uint16_t)toc);
    put16(buf + 44, 0);
    put16(buf + 46, (uint16_t)(end - HDR - toc));
    put16(buf + 48, 0xffff);
    put16(buf + 50, 0);
    put16(buf + 52, 0xffff);
    put16(buf + 54, 0);
    info_off = BLOCK - INFO;
    put32(buf + info_off, c->flags);
    put32(buf + info_off + 4, BLOCK);
    put32(buf + info_off + 8, c->fixed ? c->ksz : 0);
    put32(buf + info_off + 12, c->fixed ? c->vsize : 0);
    put32(buf + info_off + 16, 0);
    put32(buf + info_off + 20, 0);
    put64(buf + info_off + 24, 0);
    put64(buf + info_off + 32, 1);
    put64(buf, apfs_fletcher64(buf, BLOCK));
    rc = host_write(&h->d, b, 1, buf);
    free(buf);
    if (rc != 0)
        return APFS_ERR_IO;
    rc = apfs_btree_open_at(&h->host, BLOCK, UINT64_MAX, root_oid, b, SUBTYPE, &h->tree);
    if (rc != APFS_ERR_OK)
        return rc;
    if (c->virt)
        h->tree.resolve = tree_resolve;
    h->xid = 2;
    h->next_oid = 1000;
    h->tx.d = &h->d;
    h->tx.virt = c->virt;
    h->tx.next_oid = h->next_oid;
    h->tx.fail_after = -1;
    h->txn.xid = h->xid;
    h->txn.ctx = &h->tx;
    h->txn.alloc_node = txn_alloc;
    h->txn.free_node = txn_free;
    h->txn.map_node = txn_map;
    return APFS_ERR_OK;
}

static void next_xid(struct harness *h)
{
    h->xid++;
    h->txn.xid = h->xid;
}

static int do_insert(struct harness *h, uint64_t a, const uint8_t *v, uint32_t vlen, int ghost,
                     uint32_t flags)
{
    uint8_t k[KMAX];
    encode_key(k, h->c->ksz, a);
    next_xid(h);
    if (ghost)
        return apfs_btree_insert(&h->tree, &h->txn, cmp_key, k, h->c->ksz, NULL, 0, flags);
    return apfs_btree_insert(&h->tree, &h->txn, cmp_key, k, h->c->ksz, v, vlen, flags);
}

static int do_delete(struct harness *h, uint64_t a)
{
    uint8_t k[KMAX];
    encode_key(k, h->c->ksz, a);
    next_xid(h);
    return apfs_btree_delete(&h->tree, &h->txn, cmp_key, k, h->c->ksz);
}

static int lookup(struct harness *h, uint64_t a, uint8_t *val, uint32_t *vlen)
{
    uint8_t k[KMAX];
    uint8_t ek[KMAX];
    struct apfs_btree_match m;
    int err;
    encode_key(k, h->c->ksz, a);
    memset(&m, 0, sizeof(m));
    m.key = ek;
    m.key_cap = KMAX;
    m.val = val;
    m.val_cap = VMAX;
    err = apfs_btree_find_le(&h->tree, cmp_key, k, h->c->ksz, &m);
    if (err != APFS_ERR_OK)
        return err == APFS_ERR_NOTFOUND ? APFS_ERR_NOTFOUND : err;
    if (m.key_len != h->c->ksz || memcmp(ek, k, h->c->ksz) != 0)
        return APFS_ERR_NOTFOUND;
    *vlen = m.val_len;
    return APFS_ERR_OK;
}

/* Reads a block and checks its checksum. */
static int read_block(struct harness *h, uint64_t paddr, uint8_t *buf)
{
    if (host_read(&h->d, paddr, 1, buf) != 0)
        return APFS_ERR_IO;
    if (apfs_le64(buf) != apfs_fletcher64(buf, BLOCK))
        return APFS_ERR_CKSUM;
    return APFS_ERR_OK;
}

/* A raw view of one node for shape checks. */
struct raw {
    uint8_t buf[BLOCK];
    uint32_t nkeys;
    uint16_t level;
    uint16_t flags;
    uint64_t oid;
    int fixed;
};

static int raw_read(struct harness *h, uint64_t oid, uint64_t paddr, uint16_t want_level,
                    int want_root, uint32_t *nkeys_out)
{
    struct raw r;
    int err = read_block(h, paddr, r.buf);
    if (err != APFS_ERR_OK)
        return err;
    r.oid = apfs_le64(r.buf + 8);
    r.nkeys = apfs_le32(r.buf + 36);
    r.level = apfs_le16(r.buf + 34);
    r.flags = apfs_le16(r.buf + 32);
    if (r.oid != oid || r.level != want_level)
        return APFS_ERR_CORRUPT;
    if (want_root != ((r.flags & 1u) != 0))
        return APFS_ERR_CORRUPT;
    *nkeys_out = r.nkeys;
    return APFS_ERR_OK;
}

/* Fixed-tree helpers: key i bytes and child oid / value i. */
static void raw_fixed_key(const uint8_t *b, uint32_t ksz, uint32_t i, uint8_t *out)
{
    uint16_t koff = apfs_le16((uint8_t *)b + HDR + (size_t)i * 4u);
    memcpy(out, b + HDR + apfs_le16((uint8_t *)b + 42) + koff, ksz);
}

static uint64_t raw_child(struct harness *h, const uint8_t *b, uint32_t i, int is_root)
{
    uint32_t toc = apfs_le16((uint8_t *)b + 42);
    uint32_t end = BLOCK - (is_root ? INFO : 0u);
    uint16_t voff;
    if (h->tree.fixed) {
        voff = apfs_le16((uint8_t *)b + HDR + (size_t)i * 4u + 2u);
        return apfs_le64(b + end - voff);
    }
    voff = apfs_le16((uint8_t *)b + HDR + (size_t)i * 8u + 4u);
    (void)toc;
    return apfs_le64(b + end - voff);
}

struct ver {
    struct harness *h;
    const struct apfs_btree *tree;
    uint64_t max_xid;
    uint8_t visited[NBLOCKS];
    uint32_t nodes;
    int bad;
    int current;
    uint8_t last_key[KMAX];
    uint32_t last_len;
    int have_last;
};

static int ver_node(struct ver *v, uint64_t oid, uint64_t paddr, uint16_t level, int is_root,
                    const uint8_t *min_key, uint32_t min_len)
{
    struct harness *h = v->h;
    const struct apfs_btree *tree = v->tree;
    uint8_t buf[BLOCK];
    uint32_t type;
    uint32_t storage;
    uint32_t nkeys;
    uint32_t i;
    uint32_t prev_off = 0;
    int err;
    int virt_child = !(tree->flags & 0x10u /* APFS_BTREE_PHYSICAL */);
    uint32_t expected_storage =
        (is_root ? tree->root_virtual : virt_child) ? APFS_OBJ_VIRTUAL : APFS_OBJ_PHYSICAL;

    if (v->bad)
        return 0;
    if (paddr == 0 || paddr >= NBLOCKS) {
        v->bad = 1;
        fprintf(stderr, "bad paddr %llu\n", (unsigned long long)paddr);
        return 0;
    }
    if (v->visited[paddr] || (h->d.state[paddr] != 1 && !(!v->current && h->d.state[paddr] == 2))) {
        v->bad = 1;
        fprintf(stderr, "block %llu visited %d state %u\n", (unsigned long long)paddr,
                v->visited[paddr], h->d.state[paddr]);
        return 0;
    }
    v->visited[paddr] = 1;
    v->nodes++;
    err = read_block(h, paddr, buf);
    if (err != APFS_ERR_OK) {
        v->bad = 1;
        fprintf(stderr, "checksum of block %llu\n", (unsigned long long)paddr);
        return 0;
    }
    type = apfs_le32(buf + 24);
    storage = type & 0xc0000000u;
    if ((type & APFS_OBJ_TYPE_MASK) != (is_root ? APFS_TYPE_BTREE : APFS_TYPE_BTREE_NODE) ||
        (type & APFS_OBJ_NOHEADER) || storage != expected_storage ||
        apfs_le32(buf + 28) != SUBTYPE) {
        v->bad = 1;
        fprintf(stderr, "type %x of block %llu\n", type, (unsigned long long)paddr);
        return 0;
    }
    if (apfs_le64(buf + 8) != oid) {
        v->bad = 1;
        fprintf(stderr, "oid %llu != %llu\n", (unsigned long long)apfs_le64(buf + 8),
                (unsigned long long)oid);
        return 0;
    }
    if (apfs_le64(buf + 16) == 0 || apfs_le64(buf + 16) > v->max_xid) {
        v->bad = 1;
        fprintf(stderr, "xid %llu\n", (unsigned long long)apfs_le64(buf + 16));
        return 0;
    }
    if (apfs_le16(buf + 34) != level || ((apfs_le16(buf + 32) & 1u) != 0) != (is_root != 0) ||
        ((apfs_le16(buf + 32) & 2u) != 0) != (level == 0) ||
        ((apfs_le16(buf + 32) & 4u) != 0) != (tree->fixed != 0)) {
        v->bad = 1;
        fprintf(stderr, "flags/level of block %llu\n", (unsigned long long)paddr);
        return 0;
    }
    if (level > tree->root_level) {
        v->bad = 1;
        return 0;
    }
    nkeys = apfs_le32(buf + 36);
    if (level > 0 && nkeys == 0) {
        v->bad = 1;
        fprintf(stderr, "index node with no children\n");
        return 0;
    }
    for (i = 0; i < nkeys; i++) {
        struct apfs_btree_entry e;
        uint8_t k[KMAX];
        uint32_t kl = 0;
        uint32_t vl = 0;
        const uint8_t *vp = NULL;
        if (tree->fixed) {
            uint16_t koff = apfs_le16(buf + HDR + (size_t)i * 4u);
            uint16_t voff = apfs_le16(buf + HDR + (size_t)i * 4u + 2u);
            uint32_t toc = apfs_le16(buf + 42);
            uint32_t end = BLOCK - (is_root ? INFO : 0u);
            if (koff < prev_off || HDR + toc + koff > end)
                goto corrupt;
            prev_off = koff;
            kl = tree->key_size;
            memcpy(k, buf + HDR + toc + koff, kl);
            kl = tree->key_size;
            if (voff != 0xffff) {
                vl = level > 0 ? 8u : tree->val_size;
                if (voff < vl || voff > end - HDR - toc)
                    goto corrupt;
                vp = buf + end - voff;
            }
        }
        else {
            uint16_t koff = apfs_le16(buf + HDR + (size_t)i * 8u);
            uint16_t kln = apfs_le16(buf + HDR + (size_t)i * 8u + 2u);
            uint16_t voff = apfs_le16(buf + HDR + (size_t)i * 8u + 4u);
            uint16_t vln = apfs_le16(buf + HDR + (size_t)i * 8u + 6u);
            uint32_t toc = apfs_le16(buf + 42);
            uint32_t end = BLOCK - (is_root ? INFO : 0u);
            if (koff < prev_off || kln == 0 || kln > KMAX || HDR + toc + koff + kln > end)
                goto corrupt;
            prev_off = koff;
            memcpy(k, buf + HDR + toc + koff, kln);
            kl = kln;
            if (voff != 0xffff) {
                if (vln > VMAX || voff < vln || voff > end - HDR - toc)
                    goto corrupt;
                vl = vln;
                vp = buf + end - voff;
            }
        }
        if (tree->fixed && kl != tree->key_size)
            goto corrupt;
        /* A node's first key is the lowest key below it (the parent's index key). */
        if (i == 0 && min_key != NULL) {
            if (kl != min_len || memcmp(k, min_key, kl) != 0)
                goto corrupt;
        }
        if (level == 0) {
            if (i > 0) {
                uint8_t lk[KMAX];
                if (!v->have_last)
                    goto corrupt;
                memcpy(lk, v->last_key, v->last_len);
                if (cmp_key(lk, v->last_len, k, kl) >= 0)
                    goto corrupt;
            }
            memcpy(v->last_key, k, kl);
            v->last_len = kl;
            v->have_last = 1;
            if (vp == NULL && !(tree->flags & APFS_BTREE_ALLOW_GHOSTS))
                goto corrupt;
        }
        else {
            uint64_t coid;
            uint64_t cp;
            if (i > 0) {
                uint8_t lk[KMAX];
                if (!v->have_last)
                    goto corrupt;
                memcpy(lk, v->last_key, v->last_len);
                if (cmp_key(lk, v->last_len, k, kl) >= 0)
                    goto corrupt;
            }
            if (vp == NULL || vl != 8)
                goto corrupt;
            coid = apfs_le64(vp);
            if (coid == 0)
                goto corrupt;
            if (tree->root_virtual || !(tree->flags & APFS_BTREE_PHYSICAL)) {
                if (!map_get(&h->d, coid, &cp))
                    goto corrupt;
            }
            else {
                cp = coid;
            }
            if (!ver_node(v, coid, cp, (uint16_t)(level - 1u), 0, k, kl))
                return 0;
        }
        (void)e;
    }
    return !v->bad;

corrupt:
    v->bad = 1;
    fprintf(stderr, "corrupt node at block %llu entry %u\n", (unsigned long long)paddr, i);
    return 0;
}

struct collect {
    struct harness *h;
    int bad;
    uint32_t count;
    uint64_t hash;
};

static uint64_t hash_bytes(uint64_t h, const uint8_t *p, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static int collect_cb(const struct apfs_btree_entry *e, void *arg)
{
    struct collect *c = arg;
    uint64_t h = c->hash;
    h = hash_bytes(h, e->key, e->key_len);
    if (e->val == NULL) {
        uint8_t z = 0;
        h = hash_bytes(h, &z, 1);
    }
    else {
        uint8_t z = 1;
        uint8_t vl = (uint8_t)e->val_len;
        h = hash_bytes(h, &z, 1);
        h = hash_bytes(h, &vl, 1);
        h = hash_bytes(h, e->val, e->val_len);
    }
    c->hash = h;
    c->count++;
    return 0;
}

/* Checks the tree reaches exactly the live blocks and matches the model hash. */
/* The numbers at the end of the root on disk are those of the tree in memory. */
static int root_agrees(struct harness *h, const struct apfs_btree *tree)
{
    uint8_t b[4096];

    return read_block(h, tree->root_paddr, b) == APFS_ERR_OK &&
           apfs_le64(b + 4096 - 16) == tree->key_count &&
           apfs_le64(b + 4096 - 8) == tree->node_count &&
           apfs_le32(b + 4096 - 24) == tree->longest_key &&
           apfs_le32(b + 4096 - 20) == tree->longest_val;
}

static void verify_tree(struct harness *h, const struct apfs_btree *tree, uint32_t expect_keys,
                        uint64_t expect_hash, const char *what, int current)
{
    struct ver v;
    struct collect col;
    uint32_t b;
    int rc;

    memset(&v, 0, sizeof(v));
    v.h = h;
    v.tree = tree;
    v.max_xid = h->xid;
    v.current = current;
    rc = ver_node(&v, tree->root_oid, tree->root_paddr, tree->root_level, 1, NULL, 0);
    CHECK(rc && !v.bad, "%s: node structure", what);
    CHECK(v.nodes == tree->node_count, "%s: node_count %llu != nodes %u", what,
          (unsigned long long)tree->node_count, v.nodes);
    CHECK(root_agrees(h, tree), "%s: the root on disk has other counts", what);
    if (current) {
        CHECK(h->d.live == tree->node_count, "%s: live %u != node_count %llu", what, h->d.live,
              (unsigned long long)tree->node_count);
        for (b = 1; b <= h->d.usable; b++) {
            if ((h->d.state[b] == 1) != (v.visited[b] != 0)) {
                CHECK(0, "%s: block %u state %u visited %u", what, b, h->d.state[b], v.visited[b]);
                break;
            }
        }
        CHECK(h->d.nfree + h->d.live + h->d.npending + 1u == h->d.usable + 1u,
              "%s: blocks lost free %u live %u pending %u", what, h->d.nfree, h->d.live,
              h->d.npending);
        if (h->c->virt)
            CHECK(h->d.map_count == tree->node_count, "%s: map entries %u != nodes %llu", what,
                  h->d.map_count, (unsigned long long)tree->node_count);
    }
    else {
        /* An older tree shares untouched nodes with the current one; none was reused yet. */
        for (b = 1; b <= h->d.usable; b++) {
            if (v.visited[b] && h->d.state[b] == 0) {
                CHECK(0, "%s: old block %u was reused", what, b);
                break;
            }
        }
    }
    memset(&col, 0, sizeof(col));
    col.h = h;
    col.hash = 0xcbf29ce484222325ull;
    rc = apfs_btree_walk(tree, collect_cb, &col);
    CHECK(rc == APFS_ERR_OK, "%s: walk rc %d", what, rc);
    CHECK(col.count == expect_keys && tree->key_count == expect_keys,
          "%s: keys walked %u key_count %llu expected %u", what, col.count,
          (unsigned long long)tree->key_count, expect_keys);
    CHECK(col.hash == expect_hash, "%s: content hash differs", what);
}

/* ---- tests ---- */

/* A new empty tree's root leaf still carries a valid table space: the full
 * fixed-KV capacity (round8(4000 / (4 + 16 + 16)) * 4 = 448 bytes, as in the
 * fixtures' 0xb nodes) and 576 bytes for the free queues' 24-byte records, or one 8-entry
 * variable-KV block (64 bytes). fsck_apfs
 * rejects a root with btn_table_space.len == 0. */
static void test_empty_root(void)
{
    struct harness h;
    uint8_t buf[BLOCK];
    size_t i;

    for (i = 0; i < sizeof(g_configs) / sizeof(g_configs[0]); i++) {
        const struct config *c = &g_configs[i];
        uint32_t want = !c->fixed ? 64u : c->vsize == 8u ? 576u : 448u;

        CHECK(make_tree(&h, c, 900) == APFS_ERR_OK, "%s: make empty tree", c->name);
        CHECK(read_block(&h, h.tree.root_paddr, buf) == APFS_ERR_OK, "%s: read empty root",
              c->name);
        CHECK(apfs_le32(buf + 36) == 0, "%s: empty root has no keys", c->name);
        CHECK(apfs_le16(buf + 40) == 0, "%s: table space offset %u", c->name, apfs_le16(buf + 40));
        CHECK(apfs_le16(buf + 42) == want, "%s: empty root table space %u, expected %u", c->name,
              apfs_le16(buf + 42), want);
        CHECK(apfs_le16(buf + 44) == 0 &&
                  apfs_le16(buf + 44) + apfs_le16(buf + 46) == BLOCK - INFO - HDR - want,
              "%s: free space %u+%u", c->name, apfs_le16(buf + 44), apfs_le16(buf + 46));
        CHECK(apfs_le16(buf + 48) == 0xffff && apfs_le16(buf + 52) == 0xffff,
              "%s: key/val free lists are empty", c->name);
        verify_tree(&h, &h.tree, 0, 0xcbf29ce484222325ull, c->name, 1);
        disk_free(&h.d);
    }
}

static void test_split_shape(void)
{
    struct harness h;
    const struct config *c = &g_configs[0];
    uint8_t v[16];
    uint8_t buf[BLOCK];
    uint64_t left;
    uint64_t right;
    uint32_t n;
    uint32_t i;
    int rc;
    uint8_t k0[16];

    memset(v, 0x5a, sizeof(v));
    CHECK(make_tree(&h, c, 900) == APFS_ERR_OK, "make fixed tree");
    for (i = 0; i < 111; i++) {
        put64(v, i);
        rc = do_insert(&h, i, v, 16, 0, 0);
        CHECK(rc == APFS_ERR_OK, "insert %u rc %d", i, rc);
    }
    CHECK(h.tree.root_level == 0, "root is a leaf with 111 records");
    rc = do_insert(&h, 111, v, 16, 0, 0);
    CHECK(rc == APFS_ERR_OK, "insert 111 rc %d", rc);
    CHECK(h.tree.root_level == 1, "root split to level 1");
    rc = read_block(&h, h.tree.root_paddr, buf);
    CHECK(rc == APFS_ERR_OK, "read root");
    CHECK(apfs_le32(buf + 36) == 2, "new root has two children, has %u", apfs_le32(buf + 36));
    left = raw_child(&h, buf, 0, 1);
    right = raw_child(&h, buf, 1, 1);
    /* The left half keeps every old record; the new right leaf holds only the last record. */
    CHECK(raw_read(&h, left, left, 0, 0, &n) == APFS_ERR_OK && n == 111,
          "left leaf keeps 111 records, has %u", n);
    CHECK(raw_read(&h, right, right, 0, 0, &n) == APFS_ERR_OK && n == 1,
          "right leaf holds 1 record, has %u", n);
    rc = read_block(&h, right, buf);
    CHECK(rc == APFS_ERR_OK, "read right");
    raw_fixed_key(buf, 16, 0, k0);
    CHECK(apfs_le64(k0) == 111, "right leaf holds the last record, has %llu",
          (unsigned long long)apfs_le64(k0));
    rc = read_block(&h, h.tree.root_paddr, buf);
    raw_fixed_key(buf, 16, 0, k0);
    CHECK(apfs_le64(k0) == 0, "root key 0 is 0");
    raw_fixed_key(buf, 16, 1, k0);
    CHECK(apfs_le64(k0) == 111, "root key 1 is 111");
    /* Fill the right leaf to 112 records without another split, then one more splits it. */
    for (i = 112; i <= 222; i++) {
        put64(v, i);
        rc = do_insert(&h, i, v, 16, 0, 0);
        CHECK(rc == APFS_ERR_OK, "insert %u rc %d", i, rc);
    }
    CHECK(h.tree.root_level == 1, "still level 1");
    rc = read_block(&h, h.tree.root_paddr, buf);
    CHECK(apfs_le32(buf + 36) == 2, "root still two children, has %u", apfs_le32(buf + 36));
    right = raw_child(&h, buf, 1, 1);
    rc = raw_read(&h, right, right, 0, 0, &n);
    CHECK(rc == APFS_ERR_OK && n == 112, "right leaf full at 112, has %u", n);
    put64(v, 223);
    rc = do_insert(&h, 223, v, 16, 0, 0);
    CHECK(rc == APFS_ERR_OK, "insert 223 rc %d", rc);
    rc = read_block(&h, h.tree.root_paddr, buf);
    CHECK(rc == APFS_ERR_OK && apfs_le32(buf + 36) == 3, "parent took the split, has %u",
          apfs_le32(buf + 36));
    right = raw_child(&h, buf, 2, 1);
    rc = raw_read(&h, right, right, 0, 0, &n);
    CHECK(rc == APFS_ERR_OK && n == 1, "new right leaf has 1 record, has %u", n);
    disk_free(&h.d);
}

static void test_split_middle(void)
{
    struct harness h;
    const struct config *c = &g_configs[0];
    uint8_t v[16];
    uint8_t buf[BLOCK];
    uint8_t k0[16];
    uint64_t left;
    uint64_t right;
    uint32_t n;
    uint32_t i;
    int rc;

    memset(v, 0x33, sizeof(v));
    CHECK(make_tree(&h, c, 900) == APFS_ERR_OK, "make fixed tree");
    /* 111 even keys 0..220 fill the root leaf exactly. */
    for (i = 0; i < 111; i++) {
        put64(v, i * 2);
        rc = do_insert(&h, i * 2, v, 16, 0, 0);
        CHECK(rc == APFS_ERR_OK, "insert even rc %d", rc);
    }
    /* An odd key in the middle overflows the leaf. */
    put64(v, 21);
    rc = do_insert(&h, 21, v, 16, 0, 0);
    CHECK(rc == APFS_ERR_OK, "insert 21 rc %d", rc);
    CHECK(h.tree.root_level == 1, "root split");
    rc = read_block(&h, h.tree.root_paddr, buf);
    left = raw_child(&h, buf, 0, 1);
    right = raw_child(&h, buf, 1, 1);
    CHECK(raw_read(&h, left, left, 0, 0, &n) == APFS_ERR_OK && n == 111,
          "left keeps all but the last, has %u", n);
    CHECK(raw_read(&h, right, right, 0, 0, &n) == APFS_ERR_OK && n == 1,
          "right holds the last record, has %u", n);
    rc = read_block(&h, right, buf);
    raw_fixed_key(buf, 16, 0, k0);
    CHECK(rc == APFS_ERR_OK && apfs_le64(k0) == 220,
          "right holds the old last record 220, has %llu", (unsigned long long)apfs_le64(k0));
    /* The middle record lives in the left leaf, in order. */
    rc = read_block(&h, left, buf);
    CHECK(rc == APFS_ERR_OK, "read left");
    for (i = 0; i < 111; i++) {
        raw_fixed_key(buf, 16, i, k0);
        if (i < 11 && apfs_le64(k0) != i * 2)
            CHECK(0, "left key %u is %llu", i, (unsigned long long)apfs_le64(k0));
        if (i == 11 && apfs_le64(k0) != 21)
            CHECK(0, "inserted key at 11 is %llu", (unsigned long long)apfs_le64(k0));
        if (i > 11 && apfs_le64(k0) != (i - 1) * 2)
            CHECK(0, "left key %u is %llu", i, (unsigned long long)apfs_le64(k0));
    }
    g_pass++;
    disk_free(&h.d);
}

/* What does not fit goes to the right neighbour first, and only then to a new node. */
static void test_split_neighbour(void)
{
    struct harness h;
    uint8_t v[16];
    uint8_t buf[BLOCK];
    uint8_t k0[16];
    uint64_t right;
    uint32_t n;
    uint32_t i;
    int rc;

    memset(v, 0x44, sizeof(v));
    CHECK(make_tree(&h, &g_configs[0], 900) == APFS_ERR_OK, "make fixed tree");
    for (i = 0; i < 111; i++) {
        put64(v, i * 1000);
        rc = do_insert(&h, i * 1000, v, 16, 0, 0);
        CHECK(rc == APFS_ERR_OK, "insert rc %d", rc);
    }
    /* The first makes the right leaf, the second fits the left one, which is no root now. From
     * there one record goes over each time, until both are full. The last one belongs into the
     * right leaf, which has no neighbour. */
    for (i = 1; i <= 114; i++) {
        const uint32_t want = i == 1 ? 1u : i == 114 ? 112u : i - 1u;

        put64(v, i);
        rc = do_insert(&h, i, v, 16, 0, 0);
        CHECK(rc == APFS_ERR_OK, "insert %u rc %d", i, rc);
        rc = read_block(&h, h.tree.root_paddr, buf);
        CHECK(rc == APFS_ERR_OK && apfs_le32(buf + 36) == (i <= 113 ? 2u : 3u),
              "%u children after %u", apfs_le32(buf + 36), i);
        raw_fixed_key(buf, 16, 1, k0);
        right = raw_child(&h, buf, 1, 1);
        CHECK(raw_read(&h, right, right, 0, 0, &n) == APFS_ERR_OK && n == want,
              "right leaf has %u after %u", n, i);
        rc = read_block(&h, right, buf);
        raw_fixed_key(buf, 16, 0, v);
        CHECK(rc == APFS_ERR_OK && memcmp(k0, v, 16) == 0, "the parent has the first key");
    }
    g_pass++;
    disk_free(&h.d);
}

/* Records in any order fill the leaves to about two thirds, as they do on macOS. */
static void test_fill(void)
{
    struct harness h;
    uint8_t v[16];
    uint32_t i;

    memset(v, 0x55, sizeof(v));
    CHECK(make_tree(&h, &g_configs[0], 900) == APFS_ERR_OK, "make fixed tree");
    for (i = 0; i < 5000; i++) {
        const uint64_t k = (i * 2654435761ull) & 0xffffffffu;

        put64(v, k);
        CHECK(do_insert(&h, k, v, 16, 0, 0) == APFS_ERR_OK, "insert %u", i);
        disk_checkpoint(&h.d);
    }
    CHECK(h.tree.node_count < 5000 / 112 * 2, "%llu nodes for 5000 records",
          (unsigned long long)h.tree.node_count);
    g_pass++;
    disk_free(&h.d);
}

static void test_virtual_root(void)
{
    struct harness h;
    const struct config *c = &g_configs[2];
    uint8_t val[64];
    uint8_t out[VMAX];
    uint32_t vlen = 0;
    uint32_t i;
    int rc;

    CHECK(make_tree(&h, c, 900) == APFS_ERR_OK, "make virtual tree");
    for (i = 0; i < 400; i++) {
        memset(val, (int)(i & 0xffu), sizeof(val));
        rc = do_insert(&h, i, val, 64, 0, 0);
        CHECK(rc == APFS_ERR_OK, "insert %u rc %d", i, rc);
        if ((i & 15u) == 15u)
            disk_checkpoint(&h.d);
    }
    CHECK(h.tree.root_level >= 1, "virtual tree grew a level, level %u", h.tree.root_level);
    CHECK(h.tree.root_oid == INIT_ROOT_OID, "root keeps its object id after splits");
    rc = lookup(&h, 123, out, &vlen);
    CHECK(rc == APFS_ERR_OK && vlen == 64 && out[0] == (uint8_t)123, "lookup 123");
    /* Delete everything, smallest first: the leftmost leaf empties and takes its neighbour. */
    for (i = 0; i < 400; i++) {
        rc = do_delete(&h, i);
        CHECK(rc == APFS_ERR_OK, "delete %u rc %d", i, rc);
        if ((i & 15u) == 15u)
            disk_checkpoint(&h.d);
    }
    CHECK(h.tree.root_level == 0, "root collapsed to a leaf, level %u", h.tree.root_level);
    CHECK(h.tree.root_oid == INIT_ROOT_OID, "root still keeps its id, oid %llu",
          (unsigned long long)h.tree.root_oid);
    CHECK(h.tree.key_count == 0, "tree empty");
    CHECK(h.tree.node_count == 1, "one node left, has %llu", (unsigned long long)h.tree.node_count);
    rc = lookup(&h, 7, out, &vlen);
    CHECK(rc == APFS_ERR_NOTFOUND, "empty tree lookup rc %d", rc);
    disk_checkpoint(&h.d);
    verify_tree(&h, &h.tree, 0, 0xcbf29ce484222325ull, "virtual empty", 1);
    disk_free(&h.d);
}

static void test_ghosts(void)
{
    struct harness h;
    const struct config *c = &g_configs[4];
    uint8_t val[40];
    uint8_t out[VMAX];
    uint32_t vlen = 0;
    uint32_t i;
    int rc;

    for (i = 0; i < sizeof(val); i++)
        val[i] = (uint8_t)(i * 7u + 1u);
    CHECK(make_tree(&h, c, 900) == APFS_ERR_OK, "make ghost tree");
    for (i = 0; i < 60; i++) {
        rc = do_insert(&h, i * 2, val, 40, (i % 2) == 0, 0);
        CHECK(rc == APFS_ERR_OK, "insert ghost/value %u rc %d", i, rc);
    }
    rc = lookup(&h, 0, out, &vlen);
    CHECK(rc == APFS_ERR_OK && vlen == 0, "ghost reads as a zero-length value");
    rc = lookup(&h, 2, out, &vlen);
    CHECK(rc == APFS_ERR_OK && vlen == 40 && memcmp(out, val, 40) == 0, "value reads back");
    rc = do_insert(&h, 0, val, 40, 0, APFS_BTREE_INSERT_REPLACE);
    CHECK(rc == APFS_ERR_OK, "ghost replaced by a value rc %d", rc);
    rc = lookup(&h, 0, out, &vlen);
    CHECK(rc == APFS_ERR_OK && vlen == 40, "replaced ghost has the value, len %u", vlen);
    rc = do_insert(&h, 4, val, 40, 0, APFS_BTREE_INSERT_REPLACE);
    CHECK(rc == APFS_ERR_OK, "value replaced by a value rc %d", rc);
    /* A ghost on a tree that does not allow them is refused. */
    {
        struct harness h2;
        CHECK(make_tree(&h2, &g_configs[1], 900) == APFS_ERR_OK, "make plain tree");
        rc = do_insert(&h2, 1, NULL, 0, 1, 0);
        CHECK(rc == APFS_ERR_INVAL, "ghost refused without ALLOW_GHOSTS, rc %d", rc);
        CHECK(h2.tree.key_count == 0 && h2.tree.node_count == 1, "refused insert changed nothing");
        rc = do_insert(&h2, 2, NULL, 5, 1, 0);
        CHECK(rc == APFS_ERR_INVAL, "null value with a length refused, rc %d", rc);
        disk_free(&h2.d);
    }
    for (i = 0; i < 60; i++)
        rc = do_delete(&h, i * 2);
    CHECK(rc == APFS_ERR_OK, "delete last ghost rc %d", rc);
    CHECK(h.tree.key_count == 0 && h.tree.node_count == 1, "ghost tree emptied");
    disk_free(&h.d);
}

static void test_errors_and_rollback(void)
{
    struct harness h;
    const struct config *c = &g_configs[1];
    uint8_t val[32];
    uint8_t big[BLOCK + 64];
    uint8_t out[VMAX];
    uint32_t vlen = 0;
    uint32_t i;
    int rc;
    struct apfs_btree before;

    memset(val, 0x77, sizeof(val));
    memset(big, 0x11, sizeof(big));
    CHECK(make_tree(&h, c, 900) == APFS_ERR_OK, "make plain tree");
    CHECK(do_insert(&h, 5, val, 32, 0, 0) == APFS_ERR_OK, "insert 5");
    rc = do_insert(&h, 5, val, 32, 0, 0);
    CHECK(rc == APFS_ERR_KEYORDER, "duplicate without REPLACE rc %d", rc);
    rc = do_delete(&h, 6);
    CHECK(rc == APFS_ERR_NOTFOUND, "delete missing rc %d", rc);
    rc = do_insert(&h, 7, big, BLOCK + 1, 0, 0);
    CHECK(rc == APFS_ERR_NOSPACE, "oversize value rc %d", rc);
    rc = do_insert(&h, 1, big, BLOCK + 1, 1, 0);
    CHECK(rc == APFS_ERR_INVAL || rc == APFS_ERR_NOSPACE, "oversize ghost rc %d", rc);
    CHECK(h.tree.key_count == 1, "key count unchanged after errors");
    rc = do_insert(&h, 5, val, 32, 0, APFS_BTREE_INSERT_REPLACE);
    CHECK(rc == APFS_ERR_OK, "replace rc %d", rc);
    /* Fill a small disk until the allocator refuses, then check nothing changed. */
    disk_free(&h.d);
    CHECK(make_tree(&h, c, 24) == APFS_ERR_OK, "make tree on a small disk");
    for (i = 0; i < 200; i++) {
        memset(val, (int)(i & 0xffu), 32);
        before = h.tree;
        rc = do_insert(&h, i, val, 32, 0, 0);
        if (rc == APFS_ERR_NOSPACE) {
            CHECK(h.tree.root_paddr == before.root_paddr && h.tree.key_count == before.key_count &&
                      h.tree.node_count == before.node_count,
                  "failed insert left the tree as it was");
            CHECK(h.d.live == h.tree.node_count, "no leak after failed insert");
            break;
        }
        CHECK(rc == APFS_ERR_OK, "small disk insert %u rc %d", i, rc);
    }
    CHECK(rc == APFS_ERR_NOSPACE, "small disk filled");
    rc = lookup(&h, 0, out, &vlen);
    CHECK(rc == APFS_ERR_OK && vlen == 32, "earlier key still reads after ENOSPC");
    /* Injected allocation failure mid-operation (after the leaf was written). */
    {
        struct harness h2;
        uint32_t free_before;
        CHECK(make_tree(&h2, &g_configs[2], 900) == APFS_ERR_OK, "make virtual tree");
        for (i = 0; i < 100; i++) {
            memset(val, (int)(i & 0xffu), 32);
            CHECK(do_insert(&h2, i, val, 32, 0, 0) == APFS_ERR_OK, "virtual insert %u", i);
        }
        /* The leaf is written first; refusing the root allocation must roll the leaf back
         * and restore the object map entry of the root object id. */
        before = h2.tree;
        free_before = h2.d.nfree;
        {
            uint32_t live_before = h2.d.live;
            uint32_t map_before = h2.d.map_count;
            memset(val, 0x5a, 32);
            h2.tx.fail_after = 1;
            rc = do_insert(&h2, 500, val, 32, 0, 0);
            h2.tx.fail_after = -1;
            CHECK(rc == APFS_ERR_NOSPACE, "injected alloc failure rc %d", rc);
            CHECK(h2.tree.root_paddr == before.root_paddr && h2.tree.root_oid == before.root_oid &&
                      h2.tree.key_count == before.key_count &&
                      h2.tree.node_count == before.node_count &&
                      h2.tree.root_level == before.root_level,
                  "failed insert left the virtual tree as it was");
            CHECK(h2.d.live == live_before && h2.d.live == h2.tree.node_count,
                  "no leak after rollback");
            CHECK(h2.d.map_count == map_before, "root mapping restored after rollback");
            CHECK(h2.d.nfree == free_before - 1u, "rollback block held until checkpoint");
            CHECK(lookup(&h2, 50, out, &vlen) == APFS_ERR_OK && vlen == 32,
                  "lookup after rollback");
            CHECK(lookup(&h2, 500, out, &vlen) == APFS_ERR_NOTFOUND,
                  "failed key absent after rollback");
        }
        /* With allocation working the same insert succeeds and checkpoints. */
        CHECK(do_insert(&h2, 500, val, 32, 0, 0) == APFS_ERR_OK, "insert after rollback");
        CHECK(lookup(&h2, 500, out, &vlen) == APFS_ERR_OK && vlen == 32 && out[0] == 0x5a,
              "key present after retry");
        disk_checkpoint(&h2.d);
        CHECK(h2.d.nfree + h2.d.live == h2.d.usable, "free list consistent after checkpoint");
        CHECK(h2.d.live == h2.tree.node_count, "virtual accounting after checkpoint");
        CHECK(lookup(&h2, 50, out, &vlen) == APFS_ERR_OK, "virtual lookup after checkpoint");
        disk_free(&h2.d);
    }
    /* The same injected failure on a physical tree, where the root has a fresh paddr. */
    {
        struct harness h3;
        CHECK(make_tree(&h3, &g_configs[1], 900) == APFS_ERR_OK, "make physical tree");
        for (i = 0; i < 100; i++) {
            memset(val, (int)(i & 0xffu), 32);
            CHECK(do_insert(&h3, i, val, 32, 0, 0) == APFS_ERR_OK, "physical insert %u", i);
        }
        before = h3.tree;
        {
            uint32_t live_before = h3.d.live;
            uint32_t free_before = h3.d.nfree;
            memset(val, 0x5a, 32);
            h3.tx.fail_after = 1;
            rc = do_insert(&h3, 500, val, 32, 0, 0);
            h3.tx.fail_after = -1;
            CHECK(rc == APFS_ERR_NOSPACE, "physical injected alloc failure rc %d", rc);
            CHECK(h3.tree.root_paddr == before.root_paddr &&
                      h3.tree.key_count == before.key_count &&
                      h3.tree.node_count == before.node_count,
                  "failed insert left the physical tree as it was");
            CHECK(h3.d.live == live_before && h3.d.live == h3.tree.node_count,
                  "no leak after physical rollback");
            CHECK(h3.d.nfree == free_before - 1u, "physical rollback block held until checkpoint");
            CHECK(lookup(&h3, 50, out, &vlen) == APFS_ERR_OK && vlen == 32,
                  "physical lookup after rollback");
            CHECK(lookup(&h3, 500, out, &vlen) == APFS_ERR_NOTFOUND,
                  "physical failed key absent after rollback");
        }
        CHECK(do_insert(&h3, 500, val, 32, 0, 0) == APFS_ERR_OK, "physical insert after rollback");
        disk_checkpoint(&h3.d);
        CHECK(h3.d.live == h3.tree.node_count, "physical accounting after checkpoint");
        CHECK(h3.d.nfree + h3.d.live == h3.d.usable, "physical free list consistent");
        disk_free(&h3.d);
    }
    disk_free(&h.d);
}

struct model {
    uint32_t nkeys;
    uint8_t present[MAXKEYS];
    uint8_t ghost[MAXKEYS];
    uint8_t vlen[MAXKEYS];
    uint8_t val[MAXKEYS][VMAX];
    uint32_t count;
};

static uint64_t rng_state;

static uint64_t rnd64(void)
{
    uint64_t x = rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng_state = x;
    return x * 0x2545f4914f6cdd1dull;
}

static uint64_t model_hash(const struct config *c, const struct model *m)
{
    uint64_t h = 0xcbf29ce484222325ull;
    uint8_t k[KMAX];
    uint32_t a;
    for (a = 0; a < m->nkeys; a++) {
        if (!m->present[a])
            continue;
        encode_key(k, c->ksz, a);
        h = hash_bytes(h, k, c->ksz);
        if (m->ghost[a]) {
            uint8_t z = 0;
            h = hash_bytes(h, &z, 1);
        }
        else {
            uint8_t z = 1;
            h = hash_bytes(h, &z, 1);
            h = hash_bytes(h, &m->vlen[a], 1);
            h = hash_bytes(h, m->val[a], m->vlen[a]);
        }
    }
    return h;
}

static void test_model(const struct config *c, uint64_t ops)
{
    struct harness h;
    struct model *m = calloc(1, sizeof(*m));
    uint32_t i;
    uint32_t ckpt_every;
    uint32_t since = 0;
    uint64_t op;
    int rc;
    struct apfs_btree snap;
    uint64_t old_hash = 0;
    uint32_t old_count = 0;
    uint8_t old_root[BLOCK];

    if (m == NULL) {
        fprintf(stderr, "out of memory\n");
        exit(2);
    }
    m->nkeys = c->keys;
    CHECK(make_tree(&h, c, 1000) == APFS_ERR_OK, "%s: make tree", c->name);
    rng_state = 0x123456789abcdefull ^ (uint64_t)c->keys ^ (c->fixed ? 1u : 0u) ^
                (c->virt ? 2u : 0u) ^ (c->ghost ? 4u : 0u);
    /* The test disk holds under 1024 blocks, so a checkpoint must come before
     * the blocks freed since the last one fill it. */
    ckpt_every = 64u;
    for (op = 0; op < ops; op++) {
        uint64_t a = rnd64() % m->nkeys;
        uint32_t r = (uint32_t)(rnd64() % 100u);
        uint8_t v[VMAX];
        uint32_t vlen = 0;
        int ghost = 0;
        int expect = 0; /* 1 insert/replace, 2 delete, 3 keyorder, 4 notfound */
        uint8_t out[VMAX];
        uint32_t outlen = 0;

        if (c->ghost && r < 30)
            ghost = 1;
        if (!ghost) {
            vlen = c->fixed ? c->vsize : 8u + (uint32_t)(rnd64() % (c->vmax - 8u + 1u));
            for (i = 0; i < vlen; i++)
                v[i] = (uint8_t)rnd64();
        }
        if (m->present[a]) {
            if (r < 55u)
                expect = 1; /* replace */
            else if (r < 85u)
                expect = 2;
            else
                expect = 3; /* duplicate without replace */
        }
        else {
            if (r < 90u)
                expect = 1;
            else
                expect = 4;
        }
        if (since == 0) {
            snap = h.tree;
            old_hash = model_hash(c, m);
            old_count = m->count;
            if (read_block(&h, snap.root_paddr, old_root) != APFS_ERR_OK)
                memset(old_root, 0, sizeof(old_root));
        }
        if (expect == 1) {
            rc = do_insert(&h, a, v, vlen, ghost, m->present[a] ? APFS_BTREE_INSERT_REPLACE : 0);
            if (rc != APFS_ERR_OK) {
                CHECK(0, "%s op %llu insert %llu rc %d (free %u live %u pending %u)", c->name,
                      (unsigned long long)op, (unsigned long long)a, rc, h.d.nfree, h.d.live,
                      h.d.npending);
                break;
            }
            if (!m->present[a]) {
                m->present[a] = 1;
                m->count++;
            }
            m->ghost[a] = (uint8_t)ghost;
            m->vlen[a] = (uint8_t)(ghost ? 0 : vlen);
            if (!ghost)
                memcpy(m->val[a], v, vlen);
        }
        else if (expect == 2) {
            rc = do_delete(&h, a);
            if (rc != APFS_ERR_OK) {
                CHECK(0, "%s op %llu delete %llu rc %d", c->name, (unsigned long long)op,
                      (unsigned long long)a, rc);
                break;
            }
            m->present[a] = 0;
            m->count--;
        }
        else if (expect == 3) {
            rc = do_insert(&h, a, v, vlen, ghost, 0);
            if (rc != APFS_ERR_KEYORDER) {
                CHECK(0, "%s op %llu duplicate %llu rc %d", c->name, (unsigned long long)op,
                      (unsigned long long)a, rc);
                break;
            }
        }
        else {
            rc = do_delete(&h, a);
            if (rc != APFS_ERR_NOTFOUND) {
                CHECK(0, "%s op %llu missing %llu rc %d", c->name, (unsigned long long)op,
                      (unsigned long long)a, rc);
                break;
            }
        }

        /* After every operation: the key, the count and the block accounting. */
        {
            int lr = lookup(&h, a, out, &outlen);
            if (m->present[a]) {
                if (lr != APFS_ERR_OK || outlen != m->vlen[a] ||
                    (outlen != 0 && memcmp(out, m->val[a], outlen) != 0)) {
                    CHECK(0, "%s op %llu lookup %llu: rc %d len %u expect %u", c->name,
                          (unsigned long long)op, (unsigned long long)a, lr, outlen, m->vlen[a]);
                    break;
                }
            }
            else if (lr != APFS_ERR_NOTFOUND) {
                CHECK(0, "%s op %llu lookup absent %llu: rc %d", c->name, (unsigned long long)op,
                      (unsigned long long)a, lr);
                break;
            }
        }
        if (h.tree.key_count != m->count || h.d.live != h.tree.node_count ||
            h.d.nfree + h.d.live + h.d.npending + 1u != h.d.usable + 1u) {
            CHECK(0, "%s op %llu accounting: keys %llu/%u live %u nodes %llu free %u pending %u",
                  c->name, (unsigned long long)op, (unsigned long long)h.tree.key_count, m->count,
                  h.d.live, (unsigned long long)h.tree.node_count, h.d.nfree, h.d.npending);
            break;
        }
        since++;
        if (since == ckpt_every) {
            char what[96];
            /* The old root was copied on write: it reads back unchanged before the checkpoint. */
            if (c->virt) {
                uint8_t now[BLOCK];
                CHECK(read_block(&h, snap.root_paddr, now) == APFS_ERR_OK &&
                          h.d.state[snap.root_paddr] != 0 && memcmp(now, old_root, BLOCK) == 0,
                      "%s op %llu: old root block changed", c->name, (unsigned long long)op);
            }
            else {
                verify_tree(&h, &snap, old_count, old_hash, "old tree before checkpoint", 0);
            }
            snprintf(what, sizeof(what), "%s op %llu", c->name, (unsigned long long)op);
            verify_tree(&h, &h.tree, m->count, model_hash(c, m), what, 1);
            disk_checkpoint(&h.d);
            verify_tree(&h, &h.tree, m->count, model_hash(c, m), what, 1);
            since = 0;
        }
    }
    if (since != 0 && g_fail == 0) {
        disk_checkpoint(&h.d);
        verify_tree(&h, &h.tree, m->count, model_hash(c, m), c->name, 1);
    }
    /* Delete everything left and check the empty tree. */
    for (i = 0; i < m->nkeys && g_fail == 0; i++) {
        if (!m->present[i])
            continue;
        rc = do_delete(&h, i);
        if (rc != APFS_ERR_OK) {
            CHECK(0, "%s final delete %u rc %d", c->name, i, rc);
            break;
        }
        m->present[i] = 0;
        m->count--;
        if ((i & 15u) == 15u)
            disk_checkpoint(&h.d);
    }
    if (g_fail == 0) {
        CHECK(h.tree.key_count == 0 && h.tree.node_count == 1 && h.tree.root_level == 0,
              "%s emptied: keys %llu nodes %llu level %u", c->name,
              (unsigned long long)h.tree.key_count, (unsigned long long)h.tree.node_count,
              h.tree.root_level);
        disk_checkpoint(&h.d);
        verify_tree(&h, &h.tree, 0, 0xcbf29ce484222325ull, c->name, 1);
    }
    disk_free(&h.d);
    free(m);
}

/* ---- long keys and large values ---- */

#define WIDE_KEYS 300u
#define WIDE_KEY_MAX 832u
#define WIDE_VAL_MAX 2900u

struct wide {
    uint8_t key[WIDE_KEYS][WIDE_KEY_MAX];
    uint32_t klen[WIDE_KEYS];
    uint32_t vlen[WIDE_KEYS]; /* 0: not in the tree */
    uint8_t fill[WIDE_KEYS];
    uint32_t next;
    uint32_t seen;
    int bad;
};

static int wide_cmp(const uint8_t *a, uint32_t alen, const void *b, uint32_t blen)
{
    const int c = memcmp(a, b, alen < blen ? alen : blen);

    return c != 0 ? c : (alen > blen) - (alen < blen);
}

static int wide_walk(const struct apfs_btree_entry *e, void *arg)
{
    struct wide *w = arg;

    while (w->next < WIDE_KEYS && w->vlen[w->next] == 0)
        w->next++;
    if (w->next == WIDE_KEYS || e->key_len != w->klen[w->next] ||
        memcmp(e->key, w->key[w->next], e->key_len) != 0 || e->val_len != w->vlen[w->next] ||
        e->val[0] != w->fill[w->next] || e->val[e->val_len - 1u] != w->fill[w->next])
        w->bad = 1;
    w->next++;
    w->seen++;
    return w->bad ? APFS_ERR_CORRUPT : APFS_ERR_OK;
}

static int owns_state1(void *ctx, uint64_t paddr)
{
    const struct txnctx *t = ctx;

    return t->d->mine[paddr];
}

static long g_heap_fail = -1;

static void *failing_alloc(size_t n)
{
    if (g_heap_fail >= 0 && g_heap_fail-- == 0)
        return NULL;
    return malloc(n);
}

/* Records as large as a file system's, with keys from 9 to 832 bytes: three-way splits, separators
   that grow when a record is deleted, nodes with few children. in_place: a node allocated since
   the last checkpoint is written over. fail: allocations fail now and then. */
static void test_wide(int virt, int in_place, int fail, uint64_t ops)
{
    struct harness h;
    struct config c = g_configs[virt ? 2 : 1];
    struct wide *w = calloc(1, sizeof(*w));
    uint8_t *val = malloc(WIDE_VAL_MAX);
    uint64_t op;
    uint32_t count = 0;
    uint32_t failed = 0;
    uint32_t i;
    uint32_t j;

    if (w == NULL || val == NULL)
        exit(2);
    rng_state = 0x9d5cu + (virt ? 1u : 0u) + (in_place ? 2u : 0u);
    for (i = 0; i < WIDE_KEYS; i++) {
        w->klen[i] = rnd64() % 3u == 0 ? 9u + (uint32_t)(rnd64() % 823u) : 9u;
        for (j = 0; j < w->klen[i]; j++)
            w->key[i][j] = (uint8_t)(i * 7u + j);
        w->key[i][0] = (uint8_t)(i >> 8);
        w->key[i][1] = (uint8_t)i;
    }
    CHECK(make_tree(&h, &c, 1000) == APFS_ERR_OK, "make wide tree");
    if (in_place)
        h.txn.owns_node = owns_state1;
    if (fail)
        h.host.alloc = failing_alloc;
    for (op = 0; op < ops; op++) {
        const uint32_t k = (uint32_t)(rnd64() % WIDE_KEYS);
        const int shrink = (op / 600u) % 2u;
        const int del = w->vlen[k] != 0 && rnd64() % 4u < (shrink ? 3u : 1u);
        const uint32_t len = rnd64() % 4u == 0 ? 1u + (uint32_t)(rnd64() % WIDE_VAL_MAX)
                                               : 1u + (uint32_t)(rnd64() % 60u);
        int rc;

        if (shrink && !del)
            continue;
        memset(val, (int)(op & 0xffu), len);
        if (fail && rnd64() % 2u == 0)
            g_heap_fail = (long)(rnd64() % 24u);
        if (del)
            rc = apfs_btree_delete(&h.tree, &h.txn, wide_cmp, w->key[k], w->klen[k]);
        else
            rc = apfs_btree_insert(&h.tree, &h.txn, wide_cmp, w->key[k], w->klen[k], val, len,
                                   APFS_BTREE_INSERT_REPLACE);
        if (fail && rc == APFS_ERR_NOMEM) {
            failed++;
        }
        else {
            CHECK(rc == APFS_ERR_OK, "wide op %llu del %d key %u len %u rc %d",
                  (unsigned long long)op, del, w->klen[k], len, rc);
            if (rc != APFS_ERR_OK)
                break;
            count += del ? 0u : w->vlen[k] == 0;
            count -= del ? 1u : 0u;
            w->vlen[k] = del ? 0 : len;
            w->fill[k] = (uint8_t)op;
        }
        g_heap_fail = -1;
        w->next = 0;
        w->seen = 0;
        rc = apfs_btree_walk(&h.tree, wide_walk, w);
        CHECK(rc == APFS_ERR_OK && w->seen == count && h.tree.key_count == count,
              "wide op %llu: walk rc %d saw %u of %u, tree says %llu", (unsigned long long)op, rc,
              w->seen, count, (unsigned long long)h.tree.key_count);
        CHECK(h.d.live == h.tree.node_count, "wide op %llu: %u blocks, %llu nodes",
              (unsigned long long)op, h.d.live, (unsigned long long)h.tree.node_count);
        CHECK(root_agrees(&h, &h.tree), "wide op %llu: the root on disk has other counts",
              (unsigned long long)op);
        if (rc != APFS_ERR_OK || h.d.live != h.tree.node_count)
            break;
        if (op % 16u == 15u)
            disk_checkpoint(&h.d);
    }
    CHECK(!fail || failed > 50u, "only %u failures", failed);
    disk_free(&h.d);
    free(val);
    free(w);
}

/* A node allocated in the same transaction is written over, its parents stay. */
static void test_in_place(void)
{
    int virt;

    for (virt = 0; virt < 2; virt++) {
        struct harness h;
        uint8_t val[200];
        uint32_t i;
        uint32_t taken;

        CHECK(make_tree(&h, &g_configs[virt ? 2 : 1], 1000) == APFS_ERR_OK, "make tree");
        h.txn.owns_node = owns_state1;
        disk_checkpoint(&h.d);
        memset(val, 7, sizeof(val));
        taken = h.d.taken;
        for (i = 0; i < 2000; i++)
            CHECK(apfs_btree_insert(&h.tree, &h.txn, cmp_key, (uint8_t *)&(uint64_t){i}, 8, val,
                                    100, 0) == APFS_ERR_OK,
                  "insert %u", i);
        CHECK(h.d.npending <= 1u && h.d.taken - taken <= h.tree.node_count + 1u,
              "%u blocks taken for %llu nodes, %u freed", h.d.taken - taken,
              (unsigned long long)h.tree.node_count, h.d.npending);
        disk_checkpoint(&h.d);
        taken = h.d.taken;
        i = h.d.writes;
        memset(val, 8, sizeof(val));
        CHECK(apfs_btree_insert(&h.tree, &h.txn, cmp_key, (uint8_t *)&(uint64_t){55}, 8, val, 100,
                                APFS_BTREE_INSERT_REPLACE) == APFS_ERR_OK,
              "replace");
        /* A virtual leaf keeps its object id: nothing above it changes. */
        CHECK(h.d.taken - taken == (virt ? 1u : h.tree.root_level + 1u) &&
                  h.d.writes - i == h.d.taken - taken,
              "a replaced value copies %u nodes", h.d.taken - taken);
        disk_free(&h.d);
    }
}

struct seq {
    uint64_t at;
};

static int seq_next(void *arg, uint8_t *key, uint8_t *val, int *ghost)
{
    struct seq *q = arg;

    memset(key, 0, 16);
    put64(key, q->at);
    put64(val, q->at * 3u);
    *ghost = q->at % 3u != 0;
    q->at++;
    return APFS_ERR_OK;
}

static int seq_check(const struct apfs_btree_entry *e, void *arg)
{
    struct seq *q = arg;
    const int ok =
        e->key_len == 16 && apfs_le64(e->key) == q->at &&
        (q->at % 3u != 0 ? e->val == NULL : e->val_len == 8 && apfs_le64(e->val) == q->at * 3u);

    q->at++;
    return ok ? APFS_ERR_OK : APFS_ERR_CORRUPT;
}

/* Whole trees of every interesting size, which then take ordinary updates. */
static void test_build(void)
{
    static const uint32_t sizes[] = {0,   1,     142,   143,   144,   145,   288,
                                     289, 20447, 20448, 20449, 30000, 100000};
    uint32_t i;

    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        struct harness h;
        struct apfs_btree t;
        struct seq q = {0};
        uint8_t key[16] = {0};
        uint8_t val[8] = {0};
        int rc;

        CHECK(make_tree(&h, &g_configs[3], 1000) == APFS_ERR_OK, "make tree");
        rc = apfs_btree_build(&h.host, BLOCK, APFS_OBJ_PHYSICAL, SUBTYPE, 0x14, 16, 8, 0, &h.txn,
                              sizes[i], seq_next, &q, &t);
        CHECK(rc == APFS_ERR_OK && q.at == sizes[i], "build %u rc %d", sizes[i], rc);
        if (rc == APFS_ERR_OK) {
            struct apfs_btree again;

            CHECK(h.d.live == t.node_count + 1u, "%u: %u blocks, %llu nodes", sizes[i],
                  h.d.live - 1u, (unsigned long long)t.node_count);
            CHECK(sizes[i] < 143u || t.node_count >= (sizes[i] + 143u) / 144u + 1u, "nodes");
            CHECK(t.node_count <= (sizes[i] + 143u) / 144u + 7u, "%u: packed in %llu nodes",
                  sizes[i], (unsigned long long)t.node_count);
            q.at = 0;
            CHECK(apfs_btree_open(&h.host, BLOCK, UINT64_MAX, t.root_oid, SUBTYPE, &again) ==
                          APFS_ERR_OK &&
                      again.key_count == sizes[i] && again.node_count == t.node_count,
                  "open built tree");
            CHECK(apfs_btree_walk(&again, seq_check, &q) == APFS_ERR_OK && q.at == sizes[i],
                  "walk built tree %u stopped at %llu", sizes[i], (unsigned long long)q.at);
            put64(key, sizes[i] / 2u);
            put64(key + 8, 1);
            CHECK(apfs_btree_insert(&again, &h.txn, cmp_key, key, 16, val, 8, 0) == APFS_ERR_OK &&
                      h.d.live == again.node_count + 1u,
                  "insert in built tree");
        }
        disk_free(&h.d);
    }
}

static int count_cb(const struct apfs_btree_entry *e, void *arg)
{
    (void)e;
    ++*(uint64_t *)arg;
    return APFS_ERR_OK;
}

/* Makes every entry of an index node name the child of its first entry. */
static uint64_t name_one_child(struct harness *h, uint64_t paddr, int is_root)
{
    uint8_t b[BLOCK];
    const uint32_t end = BLOCK - (is_root ? INFO : 0u);
    uint64_t child;
    uint32_t i;

    if (read_block(h, paddr, b) != APFS_ERR_OK || apfs_le16(b + 34) == 0)
        return 0;
    child = raw_child(h, b, 0, is_root);
    for (i = 1; i < apfs_le32(b + 36); i++)
        put64(b + end - apfs_le16(b + HDR + (size_t)i * 4u + 2u), child);
    put64(b, apfs_fletcher64(b, BLOCK));
    memcpy(h->d.data + (size_t)paddr * BLOCK, b, BLOCK);
    return child;
}

/*
 * A tree reaches each of its nodes once. One whose nodes name a child many times has as many
 * places to go as the image likes, and a walk reads no more nodes than the tree has.
 */
static void test_repeats(void)
{
    struct harness h;
    struct apfs_btree t;
    struct apfs_btree again;
    struct seq q = {0};
    uint64_t seen = 0;
    uint64_t child;
    uint8_t key[16] = {0};
    int rc;

    CHECK(make_tree(&h, &g_configs[3], 1000) == APFS_ERR_OK, "make tree");
    rc = apfs_btree_build(&h.host, BLOCK, APFS_OBJ_PHYSICAL, SUBTYPE, 0x14, 16, 8, 0, &h.txn, 30000,
                          seq_next, &q, &t);
    CHECK(rc == APFS_ERR_OK && t.root_level == 2, "build rc %d, level %u", rc, t.root_level);
    h.tree = t;
    CHECK(apfs_btree_open(&h.host, BLOCK, t.node_count - 1u, t.root_oid, SUBTYPE, &again) ==
              APFS_ERR_CORRUPT,
          "more nodes than blocks");
    CHECK(apfs_btree_open(&h.host, BLOCK, t.node_count, t.root_oid, SUBTYPE, &again) == APFS_ERR_OK,
          "as many nodes as blocks");
    h.d.reads = 0;
    CHECK(apfs_btree_walk(&again, count_cb, &seen) == APFS_ERR_OK && seen == 30000 &&
              h.d.reads == t.node_count,
          "a walk reads each node once: %u of %llu", h.d.reads, (unsigned long long)t.node_count);
    child = name_one_child(&h, t.root_oid, 1);
    CHECK(child != 0 && name_one_child(&h, child, 0) != 0, "nodes that name one child");
    h.d.reads = 0;
    seen = 0;
    rc = apfs_btree_walk(&again, count_cb, &seen);
    CHECK(rc == APFS_ERR_CORRUPT && h.d.reads <= t.node_count,
          "a walk of such a tree ends: rc %d after %u reads for %llu nodes", rc, h.d.reads,
          (unsigned long long)t.node_count);
    h.d.reads = 0;
    seen = 0;
    put64(key, 1);
    rc = apfs_btree_walk_from(&again, cmp_key, key, 16, count_cb, &seen);
    CHECK(rc == APFS_ERR_CORRUPT && h.d.reads <= t.node_count, "and one from a key: rc %d", rc);
    disk_free(&h.d);
}

/* What an update must refuse: a node newer than the checkpoint, a tree with flags it would lose,
   an I/O error after the first node was replaced. */
static void test_refusals(void)
{
    struct harness h;
    uint8_t val[100] = {1};
    uint8_t key[8] = {0};
    uint8_t *root;
    uint32_t i;

    CHECK(make_tree(&h, &g_configs[1], 1000) == APFS_ERR_OK, "make tree");
    for (i = 0; i < 200; i++)
        CHECK(do_insert(&h, i, val, 100, 0, 0) == APFS_ERR_OK, "insert %u", i);
    h.tree.max_xid = 1;
    CHECK(lookup(&h, 5, val, &i) == APFS_ERR_CORRUPT, "a node of a later transaction");
    h.tree.max_xid = h.xid;
    CHECK(lookup(&h, 5, val, &i) == APFS_ERR_OK, "a node of this one");
    root = h.d.data + (size_t)h.tree.root_paddr * BLOCK;
    put32(root + 24, apfs_le32(root + 24) | APFS_OBJ_ENCRYPTED);
    put64(root, apfs_fletcher64(root, BLOCK));
    CHECK(do_insert(&h, 900, val, 100, 0, 0) == APFS_ERR_UNSUPPORTED, "an encrypted node");
    put32(root + 24, apfs_le32(root + 24) & ~APFS_OBJ_ENCRYPTED);
    put64(root, apfs_fletcher64(root, BLOCK));
    disk_checkpoint(&h.d);
    h.txn.owns_node = owns_state1;
    CHECK(do_insert(&h, 900, val, 100, 0, 0) == APFS_ERR_OK, "insert");
    h.d.fail_write = 1;
    put64(key, 901);
    CHECK(apfs_btree_insert(&h.tree, &h.txn, cmp_key, key, 8, val, 100, 0) == APFS_ERR_IO,
          "write error in place");
    CHECK(apfs_btree_insert(&h.tree, &h.txn, cmp_key, key, 8, val, 100, 0) == APFS_ERR_IO,
          "the tree takes no more updates");
    disk_free(&h.d);
}

int main(int argc, char **argv)
{
    uint64_t ops = 200000;
    const char *env = getenv("APFS_WRITE_OPS");
    size_t i;

    if (env != NULL && *env != '\0')
        ops = strtoull(env, NULL, 10);
    if (argc > 1 && strcmp(argv[1], "-v") == 0)
        g_verbose = 1;

    test_empty_root();
    test_split_shape();
    test_split_middle();
    test_split_neighbour();
    test_fill();
    test_virtual_root();
    test_ghosts();
    test_errors_and_rollback();
    for (i = 0; i < sizeof(g_configs) / sizeof(g_configs[0]); i++)
        test_model(&g_configs[i], ops);
    test_in_place();
    test_build();
    test_repeats();
    test_refusals();
    for (i = 0; i < 6; i++)
        test_wide(i & 1u, i >= 2u, i >= 4u, ops / 20u);

    printf("btree_write: %d passed, %d failed (ops per model %llu)\n", g_pass, g_fail,
           (unsigned long long)ops);
    (void)g_verbose;
    return g_fail == 0 ? 0 : 1;
}
