/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/nx.h>
#include <apfs/txn.h>

#include <stddef.h>
#include <string.h>

#define W_MAP_BASE (offsetof(struct apfs_checkpoint_map_phys, cpm_count) + 4u)
#define W_ENTRY_SIZE sizeof(struct apfs_checkpoint_mapping)
#define W_MAX_SPACEMAN_BYTES (1u << 20)

struct w_cp_entry {
    uint32_t type;
    uint32_t subtype;
    uint32_t size;
    uint64_t oid;
    uint64_t paddr;
};

struct w_obj {
    uint32_t type;
    uint32_t subtype;
    uint32_t size;
    uint64_t oid;
    uint64_t paddr;
    int active;
};

struct w_btctx {
    struct apfs_txn *txn;
    uint64_t root_oid;
};

struct apfs_txn {
    struct apfs_writer *w;
    uint64_t xid;
    struct w_obj *objs;
    uint32_t nobjs;
    uint32_t capobjs;
    uint8_t *used;
    uint8_t *old_used;
    uint64_t cursor;
    uint32_t data_start;
    uint32_t data_count;
    int omap_dirty;
    int live;
    struct apfs_btree_txn bt_pool;
    struct apfs_btree_txn bt_main;
    struct apfs_btree_txn bt_phys;
    struct w_btctx ctx_pool;
    struct w_btctx ctx_main;
};

struct apfs_writer {
    struct apfs_host *host;
    struct apfs_nx nx;
    uint32_t bs;
    uint64_t blocks;
    uint8_t *sb;
    uint32_t sb_index;
    uint32_t cp_desc_index;
    uint32_t cp_desc_len;
    struct apfs_spaceman *sm;
    struct apfs_omap omap;
    uint64_t next_xid;
    uint64_t next_oid;
    uint32_t desc_next;
    uint64_t data_cursor;
    struct w_cp_entry *prev;
    uint32_t nprev;
    struct apfs_txn *txn;
    uint32_t checkpoints;
    /* Set when a commit failed partway: the in-memory state no longer
     * matches any state the disk could be in, so further transactions are
     * refused until the writer is closed and reopened. */
    int poisoned;
};

/* The B-tree resolve callback carries no context; one writer transaction or
 * checkpoint walk runs at a time, so file scope is enough. */
static const struct apfs_writer *g_prev_writer;
static const struct apfs_txn *g_cur_txn;

static int read_blocks_checked(struct apfs_host *host, uint64_t paddr, uint32_t count, void *buf)
{
    if (paddr > UINT64_MAX / host->block_size)
        return APFS_ERR_BOUNDS;
    if (host->read_blocks(host->dev, paddr, count, buf) != 0)
        return APFS_ERR_IO;
    return APFS_ERR_OK;
}

static int write_blocks_checked(struct apfs_host *host, uint64_t paddr, uint32_t count,
                                const void *buf)
{
    if (paddr > UINT64_MAX / host->block_size)
        return APFS_ERR_BOUNDS;
    if (host->write_blocks(host->dev, paddr, count, buf) != 0)
        return APFS_ERR_IO;
    return APFS_ERR_OK;
}

static void seal_bytes(uint8_t *buf, size_t len)
{
    memset(buf, 0, 8);
    apfs_put_le64(buf, apfs_fletcher64(buf, len));
}

static int barrier_call(struct apfs_host *host)
{
    if (host->barrier == NULL)
        return APFS_ERR_OK;
    if (host->barrier(host->dev) != 0)
        return APFS_ERR_IO;
    return APFS_ERR_OK;
}

static int prev_resolve(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr)
{
    const struct apfs_writer *w = g_prev_writer;
    uint32_t i;

    (void)tree;
    if (w == NULL || paddr == NULL)
        return APFS_ERR_INVAL;
    for (i = 0; i < w->nprev; i++) {
        if (w->prev[i].oid == oid) {
            *paddr = w->prev[i].paddr;
            return APFS_ERR_OK;
        }
    }
    return APFS_ERR_NOTFOUND;
}

static int txn_resolve(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr)
{
    const struct apfs_txn *t = g_cur_txn;
    uint32_t i;

    (void)tree;
    if (t == NULL || paddr == NULL)
        return APFS_ERR_INVAL;
    for (i = t->nobjs; i > 0; i--) {
        const struct w_obj *o = &t->objs[i - 1u];

        if (o->active && o->oid == oid) {
            *paddr = o->paddr;
            return APFS_ERR_OK;
        }
    }
    return APFS_ERR_NOTFOUND;
}

struct cp_array {
    struct w_cp_entry *list;
    uint32_t count;
    uint32_t cap;
};

static int cp_push(struct apfs_host *host, struct cp_array *a, const struct w_cp_entry *e)
{
    if (a->count == a->cap) {
        uint32_t ncap = a->cap == 0 ? 16u : a->cap * 2u;
        struct w_cp_entry *arr = host->alloc((size_t)ncap * sizeof(*arr));

        if (arr == NULL)
            return APFS_ERR_NOMEM;
        if (a->count != 0)
            memcpy(arr, a->list, (size_t)a->count * sizeof(*arr));
        host->free(a->list, 0);
        a->list = arr;
        a->cap = ncap;
    }
    a->list[a->count++] = *e;
    return APFS_ERR_OK;
}

static int obj_add(struct apfs_txn *t, uint32_t type, uint32_t subtype, uint64_t oid,
                   uint64_t paddr, uint32_t size)
{
    if (t->nobjs == t->capobjs) {
        uint32_t ncap = t->capobjs == 0 ? 16u : t->capobjs * 2u;
        struct w_obj *arr = t->w->host->alloc((size_t)ncap * sizeof(*arr));

        if (arr == NULL)
            return APFS_ERR_NOMEM;
        if (t->nobjs != 0)
            memcpy(arr, t->objs, (size_t)t->nobjs * sizeof(*arr));
        t->w->host->free(t->objs, 0);
        t->objs = arr;
        t->capobjs = ncap;
    }
    t->objs[t->nobjs].type = type;
    t->objs[t->nobjs].subtype = subtype;
    t->objs[t->nobjs].size = size;
    t->objs[t->nobjs].oid = oid;
    t->objs[t->nobjs].paddr = paddr;
    t->objs[t->nobjs].active = 1;
    t->nobjs++;
    return APFS_ERR_OK;
}

static int data_alloc(struct apfs_txn *t, uint32_t blocks, uint64_t *paddr_out)
{
    struct apfs_writer *w = t->w;
    uint32_t db = w->nx.xp_data_blocks;
    uint32_t slot;
    uint32_t scanned = 0;
    uint32_t i;

    if (blocks == 0 || db == 0 || blocks > db)
        return APFS_ERR_NOSPACE;
    while (scanned < db) {
        slot = (uint32_t)(t->cursor % db);
        if (blocks > db - slot) {
            uint32_t skip = db - slot;

            scanned += skip;
            t->cursor += skip;
            continue;
        }
        {
            int ok = 1;

            for (i = 0; i < blocks; i++) {
                if (t->used[slot + i] || t->old_used[slot + i]) {
                    ok = 0;
                    break;
                }
            }
            if (ok) {
                for (i = 0; i < blocks; i++)
                    t->used[slot + i] = 1;
                if (t->data_count == 0)
                    t->data_start = slot;
                t->data_count += blocks;
                t->cursor += blocks;
                *paddr_out = w->nx.xp_data_base + slot;
                return APFS_ERR_OK;
            }
        }
        scanned++;
        t->cursor++;
    }
    return APFS_ERR_NOSPACE;
}

static int eph_alloc(void *ctx, uint64_t *oid, uint64_t *paddr)
{
    struct w_btctx *c = ctx;
    struct apfs_txn *t = c->txn;
    struct apfs_writer *w = t->w;
    uint64_t p = 0;
    uint32_t type;
    int rc;

    if (oid == NULL || paddr == NULL)
        return APFS_ERR_INVAL;
    rc = data_alloc(t, 1, &p);
    if (rc != APFS_ERR_OK)
        return rc;
    if (*oid == 0) {
        if (w->next_oid < APFS_OID_RESERVED_COUNT + 1u)
            w->next_oid = APFS_OID_RESERVED_COUNT + 1u;
        *oid = w->next_oid++;
        type = APFS_OBJ_EPHEMERAL | APFS_TYPE_BTREE_NODE;
    }
    else {
        type = (*oid == c->root_oid) ? (APFS_OBJ_EPHEMERAL | APFS_TYPE_BTREE)
                                     : (APFS_OBJ_EPHEMERAL | APFS_TYPE_BTREE_NODE);
    }
    rc = obj_add(t, type, APFS_TYPE_SPACEMAN_FREE_QUEUE, *oid, p, w->bs);
    if (rc != APFS_ERR_OK)
        return rc;
    *paddr = p;
    return APFS_ERR_OK;
}

static void eph_free(void *ctx, uint64_t oid, uint64_t paddr)
{
    struct w_btctx *c = ctx;
    struct apfs_txn *t = c->txn;
    uint32_t i;

    for (i = t->nobjs; i > 0; i--) {
        struct w_obj *o = &t->objs[i - 1u];

        if (o->active && o->oid == oid && o->paddr == paddr) {
            o->active = 0;
            break;
        }
    }
}

static int phys_alloc(void *ctx, uint64_t *oid, uint64_t *paddr)
{
    struct apfs_txn *t = ctx;
    uint64_t p = 0;
    int rc;

    if (oid == NULL || paddr == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_spaceman_alloc(t->w->sm, 1, 0, &p);
    if (rc != APFS_ERR_OK)
        return rc;
    *paddr = p;
    *oid = p;
    return APFS_ERR_OK;
}

static void phys_free(void *ctx, uint64_t oid, uint64_t paddr)
{
    struct apfs_txn *t = ctx;

    (void)oid;
    (void)apfs_spaceman_free(t->w->sm, paddr, 1);
}

static int queue_key_cmp(const uint8_t *entry_key, uint32_t entry_len, const void *target,
                         uint32_t target_len)
{
    const uint8_t *t = target;
    uint64_t exid;
    uint64_t epaddr;
    uint64_t txid;
    uint64_t tpaddr;

    if (entry_len != 16 || target_len != 16)
        return entry_len < target_len ? -1 : (entry_len > target_len ? 1 : 0);
    exid = apfs_le64(entry_key);
    epaddr = apfs_le64(entry_key + 8);
    txid = apfs_le64(t);
    tpaddr = apfs_le64(t + 8);
    if (exid != txid)
        return exid < txid ? -1 : 1;
    if (epaddr != tpaddr)
        return epaddr < tpaddr ? -1 : 1;
    return 0;
}

struct qload_arg {
    struct apfs_writer *w;
    int pool;
};

static int queue_load_cb(const struct apfs_btree_entry *e, void *arg)
{
    struct qload_arg *qa = arg;

    if (e == NULL || e->key == NULL || e->key_len != 16)
        return APFS_ERR_CORRUPT;
    /* A ghost record is a one-block extent. */
    if (e->val == NULL && e->val_len == 0)
        return apfs_spaceman_queue_load(qa->w->sm, qa->pool, apfs_le64(e->key),
                                        apfs_le64(e->key + 8), 1u);
    if (e->val == NULL || e->val_len != 8)
        return APFS_ERR_CORRUPT;
    return apfs_spaceman_queue_load(qa->w->sm, qa->pool, apfs_le64(e->key), apfs_le64(e->key + 8),
                                    apfs_le64(e->val));
}

static int writer_find_entry(const struct apfs_writer *w, uint64_t oid, uint32_t type_mask,
                             uint32_t want_type, struct w_cp_entry *out)
{
    uint32_t i;

    for (i = 0; i < w->nprev; i++) {
        const struct w_cp_entry *e = &w->prev[i];

        if (e->oid == oid && (e->type & APFS_OBJ_TYPE_MASK) == want_type &&
            (type_mask == 0 || (e->type & APFS_OBJ_STORAGETYPE_MASK) == type_mask)) {
            *out = *e;
            return APFS_ERR_OK;
        }
    }
    return APFS_ERR_NOTFOUND;
}

static int load_free_queue(struct apfs_writer *w, int pool, uint64_t oid)
{
    struct w_cp_entry e;
    struct apfs_btree tree;
    struct qload_arg arg;
    int rc;

    rc = writer_find_entry(w, oid, APFS_OBJ_EPHEMERAL, APFS_TYPE_BTREE, &e);
    if (rc == APFS_ERR_NOTFOUND)
        return APFS_ERR_OK;
    if (rc != APFS_ERR_OK)
        return rc;
    if (e.subtype != APFS_TYPE_SPACEMAN_FREE_QUEUE)
        return APFS_ERR_TYPE;
    rc = apfs_btree_open_at(w->host, w->bs, oid, e.paddr, APFS_TYPE_SPACEMAN_FREE_QUEUE, &tree);
    if (rc != APFS_ERR_OK)
        return rc;
    tree.resolve = prev_resolve;
    arg.w = w;
    arg.pool = pool;
    g_prev_writer = w;
    rc = apfs_btree_walk(&tree, queue_load_cb, &arg);
    g_prev_writer = NULL;
    return rc;
}

static int writer_read_sb(struct apfs_writer *w)
{
    struct apfs_nx *nx = &w->nx;
    uint32_t bs = nx->block_size;
    uint32_t i;
    uint8_t *buf;
    int rc = APFS_ERR_NOTFOUND;
    int found = 0;

    buf = w->host->alloc(bs);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    for (i = 0; i < nx->xp_desc_blocks; i++) {
        uint64_t paddr = nx->xp_desc_base + i;

        if (paddr >= nx->block_count)
            continue;
        if (read_blocks_checked(w->host, paddr, 1, buf) != APFS_ERR_OK)
            continue;
        if (apfs_obj_verify(buf, bs) != APFS_ERR_OK)
            continue;
        if (apfs_le64(buf + 8) != APFS_OID_NX_SUPERBLOCK)
            continue;
        if (apfs_le32(buf + 24) != (APFS_OBJ_EPHEMERAL | APFS_TYPE_NX_SUPERBLOCK))
            continue;
        if (apfs_le64(buf + 16) != nx->xid)
            continue;
        memcpy(w->sb, buf, bs);
        w->sb_index = i;
        found = 1;
        rc = APFS_ERR_OK;
        break;
    }
    w->host->free(buf, bs);
    if (!found)
        return APFS_ERR_CORRUPT;
    return rc;
}

static int writer_read_map(struct apfs_writer *w)
{
    struct apfs_nx *nx = &w->nx;
    uint32_t bs = nx->block_size;
    uint32_t desc_index = apfs_le32(w->sb + offsetof(struct apfs_nx_superblock, nx_xp_desc_index));
    uint32_t desc_len = apfs_le32(w->sb + offsetof(struct apfs_nx_superblock, nx_xp_desc_len));
    uint32_t desc_blocks = nx->xp_desc_blocks;
    uint32_t map_blocks;
    uint32_t k;
    uint32_t capacity = (bs - (uint32_t)W_MAP_BASE) / (uint32_t)W_ENTRY_SIZE;
    uint8_t *buf;
    struct cp_array arr;
    int rc = APFS_ERR_OK;

    if (desc_len < 1 || desc_len > desc_blocks || desc_index >= desc_blocks)
        return APFS_ERR_CORRUPT;
    if ((desc_index + desc_len - 1u) % desc_blocks != w->sb_index)
        return APFS_ERR_CORRUPT;
    map_blocks = desc_len - 1u;
    w->cp_desc_index = desc_index;
    w->cp_desc_len = desc_len;
    arr.list = NULL;
    arr.count = 0;
    arr.cap = 0;
    buf = w->host->alloc(bs);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    for (k = 0; k < map_blocks && rc == APFS_ERR_OK; k++) {
        uint64_t mpaddr = nx->xp_desc_base + ((desc_index + k) % desc_blocks);
        uint32_t flags;
        uint32_t count;
        uint32_t j;

        rc = read_blocks_checked(w->host, mpaddr, 1, buf);
        if (rc == APFS_ERR_OK)
            rc = apfs_obj_verify(buf, bs);
        if (rc != APFS_ERR_OK)
            break;
        if (apfs_le64(buf + 8) != mpaddr || apfs_le64(buf + 16) != nx->xid ||
            apfs_le32(buf + 24) != (APFS_OBJ_PHYSICAL | APFS_TYPE_CHECKPOINT_MAP)) {
            rc = APFS_ERR_TYPE;
            break;
        }
        flags = apfs_le32(buf + offsetof(struct apfs_checkpoint_map_phys, cpm_flags));
        count = apfs_le32(buf + offsetof(struct apfs_checkpoint_map_phys, cpm_count));
        if ((flags & ~APFS_CHECKPOINT_MAP_LAST) != 0 ||
            ((k + 1u == map_blocks) ? (flags & APFS_CHECKPOINT_MAP_LAST) == 0
                                    : (flags & APFS_CHECKPOINT_MAP_LAST) != 0) ||
            count > capacity) {
            rc = APFS_ERR_CORRUPT;
            break;
        }
        for (j = 0; j < count && rc == APFS_ERR_OK; j++) {
            const uint8_t *ent = buf + W_MAP_BASE + (size_t)j * W_ENTRY_SIZE;
            struct w_cp_entry e;

            e.type = apfs_le32(ent + offsetof(struct apfs_checkpoint_mapping, cpm_type));
            e.subtype = apfs_le32(ent + offsetof(struct apfs_checkpoint_mapping, cpm_subtype));
            e.size = apfs_le32(ent + offsetof(struct apfs_checkpoint_mapping, cpm_size));
            e.oid = apfs_le64(ent + offsetof(struct apfs_checkpoint_mapping, cpm_oid));
            e.paddr = apfs_le64(ent + offsetof(struct apfs_checkpoint_mapping, cpm_paddr));
            rc = cp_push(w->host, &arr, &e);
        }
    }
    w->host->free(buf, bs);
    if (rc != APFS_ERR_OK) {
        w->host->free(arr.list, 0);
        return rc;
    }
    w->prev = arr.list;
    w->nprev = arr.count;
    if (w->nprev != nx->checkpoint_count)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

static int writer_load_spaceman(struct apfs_writer *w)
{
    struct apfs_nx *nx = &w->nx;
    struct w_cp_entry e;
    struct apfs_spaceman_options opts;
    uint64_t nblocks;
    uint8_t *obuf;
    int rc;

    rc = writer_find_entry(w, nx->spaceman_oid, APFS_OBJ_EPHEMERAL, APFS_TYPE_SPACEMAN, &e);
    if (rc != APFS_ERR_OK)
        return rc == APFS_ERR_NOTFOUND ? APFS_ERR_CORRUPT : rc;
    if (e.size == 0 || e.size % w->bs != 0 || e.size > W_MAX_SPACEMAN_BYTES)
        return APFS_ERR_CORRUPT;
    nblocks = e.size / w->bs;
    if (e.paddr >= nx->block_count || nblocks > nx->block_count - e.paddr)
        return APFS_ERR_BOUNDS;
    obuf = w->host->alloc(e.size);
    if (obuf == NULL)
        return APFS_ERR_NOMEM;
    rc = read_blocks_checked(w->host, e.paddr, (uint32_t)nblocks, obuf);
    if (rc == APFS_ERR_OK)
        rc = apfs_obj_verify(obuf, e.size);
    if (rc == APFS_ERR_OK && (apfs_le64(obuf + 8) != e.oid || apfs_le32(obuf + 24) != e.type ||
                              apfs_le64(obuf + 16) != nx->xid))
        rc = APFS_ERR_TYPE;
    if (rc == APFS_ERR_OK) {
        opts.fixed_end = apfs_le64(obuf + 168);
        opts.reserve = 0;
        rc = apfs_spaceman_create(w->host, w->bs, nx->block_count, &opts, &w->sm);
    }
    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_load(w->sm, obuf, e.size);
    w->host->free(obuf, e.size);
    return rc;
}

static uint64_t writer_next_oid(const struct apfs_writer *w)
{
    uint64_t max = APFS_OID_RESERVED_COUNT;
    uint32_t i;

    if (w->nx.omap_oid > max)
        max = w->nx.omap_oid;
    if (w->nx.spaceman_oid > max)
        max = w->nx.spaceman_oid;
    for (i = 0; i < w->nx.max_fs && i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
        if (w->nx.fs_oid[i] > max)
            max = w->nx.fs_oid[i];
    }
    for (i = 0; i < w->nprev; i++) {
        if (w->prev[i].oid > max)
            max = w->prev[i].oid;
        if ((w->prev[i].type & APFS_OBJ_TYPE_MASK) == APFS_TYPE_CHECKPOINT_MAP)
            continue;
    }
    return max + 1u;
}

static void writer_free_prev(struct apfs_writer *w)
{
    if (w->prev != NULL) {
        w->host->free(w->prev, 0);
        w->prev = NULL;
    }
    w->nprev = 0;
}

int apfs_writer_open(struct apfs_host *host, struct apfs_writer **out)
{
    struct apfs_writer *w;
    struct apfs_nx *nx;
    uint64_t sb_next_oid;
    uint64_t sb_next_xid;
    uint32_t desc_index;
    uint32_t desc_len;
    int rc;

    if (out == NULL)
        return APFS_ERR_INVAL;
    *out = NULL;
    rc = apfs_host_check(host, 0);
    if (rc != APFS_ERR_OK)
        return rc;
    w = host->alloc(sizeof(*w));
    if (w == NULL)
        return APFS_ERR_NOMEM;
    memset(w, 0, sizeof(*w));
    w->host = host;
    rc = apfs_nx_open(host, &w->nx);
    if (rc != APFS_ERR_OK)
        goto fail;
    nx = &w->nx;
    w->bs = nx->block_size;
    w->blocks = nx->block_count;
    if (nx->xp_desc_blocks == 0 || nx->xp_data_blocks == 0 || nx->xp_desc_base > nx->block_count ||
        nx->xp_desc_blocks > nx->block_count - nx->xp_desc_base ||
        nx->xp_data_base > nx->block_count ||
        nx->xp_data_blocks > nx->block_count - nx->xp_data_base) {
        rc = APFS_ERR_CORRUPT;
        goto fail;
    }
    w->sb = host->alloc(w->bs);
    if (w->sb == NULL) {
        rc = APFS_ERR_NOMEM;
        goto fail;
    }
    rc = writer_read_sb(w);
    if (rc != APFS_ERR_OK)
        goto fail;
    rc = writer_read_map(w);
    if (rc != APFS_ERR_OK)
        goto fail;
    rc = writer_load_spaceman(w);
    if (rc != APFS_ERR_OK)
        goto fail;
    rc = load_free_queue(w, 1, APFS_OID_POOL_QUEUE);
    if (rc != APFS_ERR_OK)
        goto fail;
    rc = load_free_queue(w, 0, APFS_OID_MAIN_QUEUE);
    if (rc != APFS_ERR_OK)
        goto fail;
    rc = apfs_omap_open(host, w->bs, nx->omap_oid, &w->omap);
    if (rc != APFS_ERR_OK)
        goto fail;
    desc_index = apfs_le32(w->sb + offsetof(struct apfs_nx_superblock, nx_xp_desc_index));
    desc_len = apfs_le32(w->sb + offsetof(struct apfs_nx_superblock, nx_xp_desc_len));
    w->cp_desc_index = desc_index;
    w->cp_desc_len = desc_len;
    w->desc_next = (desc_index + desc_len) % nx->xp_desc_blocks;
    sb_next_oid = apfs_le64(w->sb + offsetof(struct apfs_nx_superblock, nx_next_oid));
    sb_next_xid = apfs_le64(w->sb + offsetof(struct apfs_nx_superblock, nx_next_xid));
    w->next_oid = writer_next_oid(w);
    if (sb_next_oid > w->next_oid)
        w->next_oid = sb_next_oid;
    w->next_xid = nx->xid + 1u;
    if (sb_next_xid > w->next_xid)
        w->next_xid = sb_next_xid;
    {
        struct apfs_sm_counts c;

        if (apfs_spaceman_counts(w->sm, &c) == APFS_ERR_OK && c.pool_bitmap_xid >= w->next_xid)
            w->next_xid = c.pool_bitmap_xid + 1u;
    }
    w->data_cursor = 0;
    w->txn = NULL;
    w->checkpoints = 0;
    *out = w;
    return APFS_ERR_OK;
fail:
    apfs_writer_close(w);
    return rc;
}

static void txn_release(struct apfs_txn *t)
{
    struct apfs_writer *w = t->w;

    if (w->txn == t)
        w->txn = NULL;
    if (t->objs != NULL)
        w->host->free(t->objs, 0);
    if (t->used != NULL)
        w->host->free(t->used, 0);
    if (t->old_used != NULL)
        w->host->free(t->old_used, 0);
    w->host->free(t, sizeof(*t));
}

void apfs_writer_close(struct apfs_writer *w)
{
    if (w == NULL)
        return;
    if (w->txn != NULL)
        txn_release(w->txn);
    if (w->sm != NULL) {
        apfs_spaceman_destroy(w->sm);
        w->sm = NULL;
    }
    writer_free_prev(w);
    if (w->sb != NULL)
        w->host->free(w->sb, w->bs != 0 ? w->bs : 4096u);
    w->host->free(w, sizeof(*w));
}

int apfs_writer_stats(const struct apfs_writer *w, struct apfs_writer_stats *out)
{
    struct apfs_sm_counts c;
    int rc;

    if (w == NULL || out == NULL || w->sm == NULL)
        return APFS_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    rc = apfs_spaceman_counts(w->sm, &c);
    if (rc != APFS_ERR_OK)
        return rc;
    out->xid = w->nx.xid;
    out->next_xid = w->next_xid;
    out->omap_oid = w->nx.omap_oid;
    out->spaceman_oid = w->nx.spaceman_oid;
    out->free_blocks = c.content_free;
    out->desc_next = w->desc_next;
    out->data_next = (uint32_t)(w->data_cursor % w->nx.xp_data_blocks);
    out->checkpoints = w->checkpoints;
    return APFS_ERR_OK;
}

struct apfs_spaceman *apfs_writer_spaceman(struct apfs_writer *w)
{
    return w != NULL ? w->sm : NULL;
}

struct apfs_omap *apfs_writer_omap(struct apfs_writer *w)
{
    return w != NULL ? &w->omap : NULL;
}

static int old_slots_mark(struct apfs_txn *t)
{
    struct apfs_writer *w = t->w;
    const struct apfs_nx *nx = &w->nx;
    uint32_t db = nx->xp_data_blocks;
    uint32_t i;

    for (i = 0; i < w->nprev; i++) {
        const struct w_cp_entry *e = &w->prev[i];
        uint64_t start;
        uint32_t n;
        uint32_t j;

        if (e->paddr < nx->xp_data_base || e->paddr >= nx->xp_data_base + db)
            continue;
        if (e->size == 0 || e->size % w->bs != 0)
            return APFS_ERR_CORRUPT;
        n = e->size / w->bs;
        start = e->paddr - nx->xp_data_base;
        if (n == 0 || start + n > db)
            return APFS_ERR_CORRUPT;
        for (j = 0; j < n; j++)
            t->old_used[(uint32_t)start + j] = 1;
    }
    return APFS_ERR_OK;
}

struct apfs_txn *apfs_txn_begin(struct apfs_writer *w)
{
    struct apfs_txn *t;
    int rc;

    if (w == NULL || w->sm == NULL || w->txn != NULL || w->poisoned)
        return NULL;
    t = w->host->alloc(sizeof(*t));
    if (t == NULL)
        return NULL;
    memset(t, 0, sizeof(*t));
    t->w = w;
    t->xid = w->next_xid;
    t->used = w->host->alloc(w->nx.xp_data_blocks);
    t->old_used = w->host->alloc(w->nx.xp_data_blocks);
    if (t->used == NULL || t->old_used == NULL) {
        t->w->txn = NULL;
        txn_release(t);
        return NULL;
    }
    memset(t->used, 0, w->nx.xp_data_blocks);
    memset(t->old_used, 0, w->nx.xp_data_blocks);
    t->cursor = w->data_cursor;
    rc = old_slots_mark(t);
    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_begin(w->sm, t->xid);
    if (rc != APFS_ERR_OK) {
        t->w->txn = NULL;
        txn_release(t);
        return NULL;
    }
    w->next_xid = t->xid + 1u;
    t->bt_pool.xid = t->xid;
    t->bt_pool.ctx = &t->ctx_pool;
    t->bt_pool.alloc_node = eph_alloc;
    t->bt_pool.free_node = eph_free;
    t->ctx_pool.txn = t;
    t->ctx_pool.root_oid = APFS_OID_POOL_QUEUE;
    t->bt_main = t->bt_pool;
    t->bt_main.ctx = &t->ctx_main;
    t->ctx_main.txn = t;
    t->ctx_main.root_oid = APFS_OID_MAIN_QUEUE;
    t->bt_phys.xid = t->xid;
    t->bt_phys.ctx = t;
    t->bt_phys.alloc_node = phys_alloc;
    t->bt_phys.free_node = phys_free;
    t->live = 1;
    w->txn = t;
    return t;
}

static int txn_check(const struct apfs_txn *t)
{
    if (t == NULL || !t->live || t->w == NULL || t->w->txn != t)
        return APFS_ERR_INVAL;
    return APFS_ERR_OK;
}

int apfs_txn_alloc(struct apfs_txn *t, uint64_t *paddr)
{
    int rc = txn_check(t);

    if (rc != APFS_ERR_OK)
        return rc;
    if (paddr == NULL)
        return APFS_ERR_INVAL;
    return apfs_spaceman_alloc(t->w->sm, 1, 0, paddr);
}

int apfs_txn_free(struct apfs_txn *t, uint64_t paddr)
{
    int rc = txn_check(t);

    if (rc != APFS_ERR_OK)
        return rc;
    if (paddr == 0)
        return APFS_ERR_INVAL;
    return apfs_spaceman_free(t->w->sm, paddr, 1);
}

int apfs_txn_write(struct apfs_txn *t, uint64_t paddr, const void *buf)
{
    int rc = txn_check(t);

    if (rc != APFS_ERR_OK)
        return rc;
    if (paddr == 0 || paddr >= t->w->blocks || buf == NULL)
        return APFS_ERR_INVAL;
    return write_blocks_checked(t->w->host, paddr, 1, buf);
}

int apfs_txn_set_mapping(struct apfs_txn *t, uint64_t oid, uint32_t size, uint64_t paddr)
{
    struct apfs_omap *omap;
    int rc = txn_check(t);

    if (rc != APFS_ERR_OK)
        return rc;
    if (oid == 0 || size == 0 || paddr == 0 || paddr >= t->w->blocks)
        return APFS_ERR_INVAL;
    omap = &t->w->omap;
    rc = apfs_omap_set(omap, &t->bt_phys, oid, t->xid, 0, size, paddr);
    if (rc == APFS_ERR_OK)
        t->omap_dirty = 1;
    return rc;
}

int apfs_txn_set_object(struct apfs_txn *t, uint64_t oid, uint32_t size, const void *data,
                        uint64_t *paddr_out)
{
    uint64_t paddr = 0;
    int rc = txn_check(t);

    if (rc != APFS_ERR_OK)
        return rc;
    if (oid == 0 || size == 0 || data == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_txn_alloc(t, &paddr);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = apfs_txn_write(t, paddr, data);
    if (rc == APFS_ERR_OK)
        rc = apfs_txn_set_mapping(t, oid, size, paddr);
    if (rc != APFS_ERR_OK) {
        (void)apfs_spaceman_free(t->w->sm, paddr, 1);
        return rc;
    }
    if (paddr_out != NULL)
        *paddr_out = paddr;
    return APFS_ERR_OK;
}

static int carry_forward(struct apfs_txn *t, const struct w_cp_entry *e)
{
    struct apfs_writer *w = t->w;
    uint32_t nblocks;
    uint64_t paddr = 0;
    uint8_t *buf;
    int rc;

    if ((e->type & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_EPHEMERAL)
        return APFS_ERR_OK;
    if (e->size == 0 || e->size % w->bs != 0)
        return APFS_ERR_CORRUPT;
    nblocks = e->size / w->bs;
    if (e->paddr >= w->blocks || nblocks > w->blocks - e->paddr)
        return APFS_ERR_BOUNDS;
    buf = w->host->alloc(e->size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    rc = read_blocks_checked(w->host, e->paddr, nblocks, buf);
    if (rc == APFS_ERR_OK) {
        if (apfs_le64(buf + 8) != e->oid || apfs_le32(buf + 24) != e->type ||
            apfs_le32(buf + 28) != e->subtype) {
            rc = APFS_ERR_TYPE;
        }
    }
    if (rc == APFS_ERR_OK) {
        apfs_put_le64(buf + 16, t->xid);
        seal_bytes(buf, e->size);
        rc = data_alloc(t, nblocks, &paddr);
    }
    if (rc == APFS_ERR_OK)
        rc = write_blocks_checked(w->host, paddr, nblocks, buf);
    w->host->free(buf, e->size);
    if (rc != APFS_ERR_OK)
        return rc;
    return obj_add(t, e->type, e->subtype, e->oid, paddr, e->size);
}

struct qbuild_arg {
    struct apfs_txn *t;
    struct apfs_btree *tree;
    const struct apfs_btree_txn *bt;
};

static int queue_insert_cb(void *arg, uint64_t xid, uint64_t paddr, uint64_t count)
{
    struct qbuild_arg *a = arg;
    uint8_t key[16];
    uint8_t val[8];

    apfs_put_le64(key, xid);
    apfs_put_le64(key + 8, paddr);
    if (count == 1u)
        return apfs_btree_insert(a->tree, a->bt, queue_key_cmp, key, sizeof key, NULL, 0, 0);
    apfs_put_le64(val, count);
    return apfs_btree_insert(a->tree, a->bt, queue_key_cmp, key, sizeof key, val, sizeof val, 0);
}

static int build_queue_tree(struct apfs_txn *t, int pool, uint64_t root_oid)
{
    struct apfs_writer *w = t->w;
    struct apfs_btree tree;
    const struct apfs_btree_txn *bt = pool ? &t->bt_pool : &t->bt_main;
    struct qbuild_arg arg;
    int rc;

    rc = apfs_btree_create(w->host, w->bs, APFS_OBJ_EPHEMERAL, APFS_TYPE_SPACEMAN_FREE_QUEUE,
                           APFS_BTREE_EPHEMERAL | APFS_BTREE_SEQUENTIAL_INSERT |
                               APFS_BTREE_ALLOW_GHOSTS,
                           16, 8, root_oid, bt, &tree);
    if (rc != APFS_ERR_OK)
        return rc;
    tree.resolve = txn_resolve;
    arg.t = t;
    arg.tree = &tree;
    arg.bt = bt;
    g_cur_txn = t;
    rc = apfs_spaceman_queue_walk(w->sm, pool, queue_insert_cb, &arg);
    g_cur_txn = NULL;
    return rc;
}

static int txn_collect(struct apfs_txn *t, struct cp_array *out)
{
    struct apfs_host *host = t->w->host;
    uint32_t i;
    uint32_t j;

    out->list = NULL;
    out->count = 0;
    out->cap = 0;
    for (i = 0; i < t->nobjs; i++) {
        const struct w_obj *o = &t->objs[i];
        int keep = o->active;

        for (j = i + 1u; keep && j < t->nobjs; j++) {
            if (t->objs[j].active && t->objs[j].oid == o->oid)
                keep = 0;
        }
        if (!keep)
            continue;
        {
            struct w_cp_entry e;

            e.type = o->type;
            e.subtype = o->subtype;
            e.size = o->size;
            e.oid = o->oid;
            e.paddr = o->paddr;
            {
                int rc = cp_push(host, out, &e);

                if (rc != APFS_ERR_OK) {
                    host->free(out->list, 0);
                    out->list = NULL;
                    out->count = 0;
                    out->cap = 0;
                    return rc;
                }
            }
        }
    }
    return APFS_ERR_OK;
}

static int desc_overlaps_current(const struct apfs_writer *w, uint32_t slot)
{
    uint32_t i;

    for (i = 0; i < w->cp_desc_len; i++) {
        if ((w->cp_desc_index + i) % w->nx.xp_desc_blocks == slot)
            return 1;
    }
    return 0;
}

static int write_checkpoint(struct apfs_txn *t, uint64_t omap_oid)
{
    struct apfs_writer *w = t->w;
    struct apfs_host *host = w->host;
    uint32_t bs = w->bs;
    struct apfs_nx *nx = &w->nx;
    struct cp_array entries;
    uint32_t capacity = (bs - (uint32_t)W_MAP_BASE) / (uint32_t)W_ENTRY_SIZE;
    uint32_t map_blocks;
    uint32_t k;
    uint32_t sb_slot;
    uint32_t desc_len;
    uint8_t *mapbuf = NULL;
    uint8_t *sbbuf = NULL;
    int rc;

    rc = txn_collect(t, &entries);
    if (rc != APFS_ERR_OK)
        return rc;
    if (entries.count == 0 || capacity == 0) {
        host->free(entries.list, 0);
        return APFS_ERR_CORRUPT;
    }
    map_blocks = (entries.count + capacity - 1u) / capacity;
    desc_len = map_blocks + 1u;
    if (desc_len <= map_blocks || desc_len > nx->xp_desc_blocks) {
        host->free(entries.list, 0);
        return APFS_ERR_NOSPACE;
    }
    for (k = 0; k < desc_len; k++) {
        if (desc_overlaps_current(w, (w->desc_next + k) % nx->xp_desc_blocks)) {
            host->free(entries.list, 0);
            return APFS_ERR_NOSPACE;
        }
    }
    mapbuf = host->alloc(bs);
    if (mapbuf == NULL) {
        host->free(entries.list, 0);
        return APFS_ERR_NOMEM;
    }
    for (k = 0; k < map_blocks && rc == APFS_ERR_OK; k++) {
        uint32_t start = k * capacity;
        uint32_t n = entries.count - start;
        uint64_t mpaddr = nx->xp_desc_base + ((w->desc_next + k) % nx->xp_desc_blocks);
        uint32_t j;

        if (n > capacity)
            n = capacity;
        memset(mapbuf, 0, bs);
        apfs_put_le64(mapbuf + 8, mpaddr);
        apfs_put_le64(mapbuf + 16, t->xid);
        apfs_put_le32(mapbuf + 24, APFS_OBJ_PHYSICAL | APFS_TYPE_CHECKPOINT_MAP);
        apfs_put_le32(mapbuf + 28, 0);
        apfs_put_le32(mapbuf + offsetof(struct apfs_checkpoint_map_phys, cpm_flags),
                      (k + 1u == map_blocks) ? APFS_CHECKPOINT_MAP_LAST : 0u);
        apfs_put_le32(mapbuf + offsetof(struct apfs_checkpoint_map_phys, cpm_count), n);
        for (j = 0; j < n; j++) {
            uint8_t *ent = mapbuf + W_MAP_BASE + (size_t)j * W_ENTRY_SIZE;
            const struct w_cp_entry *e = &entries.list[start + j];

            apfs_put_le32(ent + offsetof(struct apfs_checkpoint_mapping, cpm_type), e->type);
            apfs_put_le32(ent + offsetof(struct apfs_checkpoint_mapping, cpm_subtype), e->subtype);
            apfs_put_le32(ent + offsetof(struct apfs_checkpoint_mapping, cpm_size), e->size);
            apfs_put_le32(ent + offsetof(struct apfs_checkpoint_mapping, cpm_pad), 0);
            apfs_put_le64(ent + offsetof(struct apfs_checkpoint_mapping, cpm_fs_oid), 0);
            apfs_put_le64(ent + offsetof(struct apfs_checkpoint_mapping, cpm_oid), e->oid);
            apfs_put_le64(ent + offsetof(struct apfs_checkpoint_mapping, cpm_paddr), e->paddr);
        }
        seal_bytes(mapbuf, bs);
        rc = write_blocks_checked(host, mpaddr, 1, mapbuf);
    }
    host->free(mapbuf, bs);
    if (rc != APFS_ERR_OK) {
        host->free(entries.list, 0);
        return rc;
    }
    rc = barrier_call(host);
    if (rc != APFS_ERR_OK) {
        /* The first barrier failed: the superblock was not written, so the
         * new checkpoint never took effect; the writer is poisoned by the
         * commit caller. */
        host->free(entries.list, 0);
        return rc;
    }
    sbbuf = host->alloc(bs);
    if (sbbuf == NULL) {
        host->free(entries.list, 0);
        return APFS_ERR_NOMEM;
    }
    memcpy(sbbuf, w->sb, bs);
    sb_slot = (w->desc_next + map_blocks) % nx->xp_desc_blocks;
    apfs_put_le64(sbbuf + 8, APFS_OID_NX_SUPERBLOCK);
    apfs_put_le64(sbbuf + 16, t->xid);
    apfs_put_le32(sbbuf + 24, APFS_OBJ_EPHEMERAL | APFS_TYPE_NX_SUPERBLOCK);
    apfs_put_le32(sbbuf + 28, 0);
    apfs_put_le32(sbbuf + offsetof(struct apfs_nx_superblock, nx_xp_desc_index), w->desc_next);
    apfs_put_le32(sbbuf + offsetof(struct apfs_nx_superblock, nx_xp_desc_len), desc_len);
    apfs_put_le32(sbbuf + offsetof(struct apfs_nx_superblock, nx_xp_desc_next),
                  (w->desc_next + desc_len) % nx->xp_desc_blocks);
    apfs_put_le32(sbbuf + offsetof(struct apfs_nx_superblock, nx_xp_data_index), t->data_start);
    apfs_put_le32(sbbuf + offsetof(struct apfs_nx_superblock, nx_xp_data_len), t->data_count);
    apfs_put_le32(sbbuf + offsetof(struct apfs_nx_superblock, nx_xp_data_next),
                  (uint32_t)(t->cursor % nx->xp_data_blocks));
    apfs_put_le64(sbbuf + offsetof(struct apfs_nx_superblock, nx_omap_oid), omap_oid);
    apfs_put_le64(sbbuf + offsetof(struct apfs_nx_superblock, nx_spaceman_oid), nx->spaceman_oid);
    apfs_put_le64(sbbuf + offsetof(struct apfs_nx_superblock, nx_next_oid), w->next_oid);
    apfs_put_le64(sbbuf + offsetof(struct apfs_nx_superblock, nx_next_xid), t->xid + 1u);
    seal_bytes(sbbuf, bs);
    rc = write_blocks_checked(host, nx->xp_desc_base + sb_slot, 1, sbbuf);
    if (rc == APFS_ERR_OK)
        rc = barrier_call(host);
    if (rc != APFS_ERR_OK) {
        /* The second barrier failed: neither the old nor the new superblock
         * is known to be on disk, so the new checkpoint is never adopted in
         * memory and the writer is poisoned by the commit caller. */
        host->free(sbbuf, bs);
        host->free(entries.list, 0);
        return rc;
    }
    memcpy(w->sb, sbbuf, bs);
    w->sb_index = sb_slot;
    w->cp_desc_index = w->desc_next;
    w->cp_desc_len = desc_len;
    w->desc_next = (w->desc_next + desc_len) % nx->xp_desc_blocks;
    w->nx.xid = t->xid;
    w->nx.omap_oid = omap_oid;
    w->data_cursor = t->cursor;
    writer_free_prev(w);
    w->prev = entries.list;
    w->nprev = entries.count;
    w->checkpoints++;
    entries.list = NULL;
    host->free(sbbuf, bs);
    return APFS_ERR_OK;
}

int apfs_txn_commit(struct apfs_txn *t)
{
    struct apfs_writer *w;
    uint64_t xid;
    uint64_t sm_paddr = 0;
    uint64_t new_omap = 0;
    uint64_t omap_oid;
    uint8_t *sm_obj = NULL;
    uint32_t sm_bytes = 0;
    uint32_t sm_blocks;
    uint32_t i;
    int rc;

    rc = txn_check(t);
    if (rc != APFS_ERR_OK)
        return rc;
    w = t->w;
    xid = t->xid;
    for (i = 0; i < w->nprev && rc == APFS_ERR_OK; i++) {
        const struct w_cp_entry *e = &w->prev[i];

        if ((e->type & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_EPHEMERAL)
            continue;
        if (e->oid == w->nx.spaceman_oid && (e->type & APFS_OBJ_TYPE_MASK) == APFS_TYPE_SPACEMAN)
            continue;
        if ((e->type & APFS_OBJ_TYPE_MASK) == APFS_TYPE_BTREE &&
            e->subtype == APFS_TYPE_SPACEMAN_FREE_QUEUE)
            continue;
        rc = carry_forward(t, e);
    }
    if (rc == APFS_ERR_OK && t->omap_dirty) {
        rc = apfs_omap_write_phys(&w->omap, &t->bt_phys, xid, &new_omap);
        if (rc == APFS_ERR_OK && new_omap == 0)
            rc = APFS_ERR_CORRUPT;
    }
    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_finish(w->sm, xid, &sm_obj, &sm_bytes);
    if (rc == APFS_ERR_OK) {
        if (sm_bytes == 0 || sm_bytes % w->bs != 0) {
            rc = APFS_ERR_CORRUPT;
        }
        else {
            sm_blocks = sm_bytes / w->bs;
            rc = data_alloc(t, sm_blocks, &sm_paddr);
            if (rc == APFS_ERR_OK)
                rc = write_blocks_checked(w->host, sm_paddr, sm_blocks, sm_obj);
            if (rc == APFS_ERR_OK)
                rc = obj_add(t, APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN, 0, w->nx.spaceman_oid,
                             sm_paddr, sm_bytes);
        }
    }
    if (sm_obj != NULL)
        w->host->free(sm_obj, sm_bytes);
    if (rc == APFS_ERR_OK)
        rc = build_queue_tree(t, 1, APFS_OID_POOL_QUEUE);
    if (rc == APFS_ERR_OK)
        rc = build_queue_tree(t, 0, APFS_OID_MAIN_QUEUE);
    if (rc == APFS_ERR_OK) {
        omap_oid = t->omap_dirty ? new_omap : w->nx.omap_oid;
        rc = write_checkpoint(t, omap_oid);
    }
    if (rc != APFS_ERR_OK) {
        /* The commit failed partway: blocks may already be written with this
         * xid and the space manager has rotated, so the in-memory state
         * cannot be rewound. Poison the writer; every further transaction is
         * refused until it is closed and reopened. */
        w->poisoned = 1;
        w->next_xid = xid;
        txn_release(t);
        return rc;
    }
    w->next_xid = xid + 1u;
    txn_release(t);
    return APFS_ERR_OK;
}

void apfs_txn_abort(struct apfs_txn *t)
{
    if (t == NULL)
        return;
    t->live = 0;
    txn_release(t);
}
