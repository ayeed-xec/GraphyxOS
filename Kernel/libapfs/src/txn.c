/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/format.h>
#include <apfs/nx.h>
#include <apfs/txn.h>

#include "mem.h"

#define SB(field) offsetof(struct apfs_nx_superblock, field)
#define MAPPING(field) offsetof(struct apfs_checkpoint_mapping, field)
#define MAP_ENTRIES (offsetof(struct apfs_checkpoint_map_phys, cpm_count) + 4u)
#define MAP_ENTRY_SIZE sizeof(struct apfs_checkpoint_mapping)
#define MAX_OBJECT_BYTES (1u << 20)
#define SECTOR 512u
/* nx_reaper_phys: its list and the state of an interrupted run. */
#define REAPER_HEAD 48u
#define REAPER_TAIL 56u
#define REAPER_FLAGS 64u
#define REAPER_BHM 1u
#define REAPER_CONTINUE 2u
#define REAPER_NEXT 32u
#define REAPER_BUFFER_SIZE 108u
#define REAPER_BYTES 112u

/* An object of a checkpoint: a line of its map. */
struct cp_entry {
    uint32_t type;
    uint32_t subtype;
    uint32_t size;
    uint64_t fs_oid;
    uint64_t oid;
    uint64_t paddr;
};

struct cp_list {
    struct cp_entry *e;
    uint32_t n;
    uint32_t cap;
};

struct apfs_txn {
    struct apfs_writer *w;
    uint64_t xid;
    int error;
    struct cp_list objs; /* the ephemeral objects of the new checkpoint */
    uint32_t reuse;      /* entries of the last checkpoint looked at for a free-queue node id */
    uint32_t ring_len;   /* data ring blocks taken, from the writer's data_next on */
    struct apfs_btree_txn phys;
    struct apfs_btree_txn queue;
    /* What abort puts back. */
    struct apfs_omap omap;
    uint64_t next_oid;
    uint64_t reserve;
    uint64_t reserve_used;
    int omap_dirty;
    uint8_t *sb; /* the new superblock, once something in it changes that a commit does not set */
};

struct apfs_writer {
    struct apfs_host *host;
    struct apfs_nx nx;
    uint32_t bs;
    uint8_t *sb; /* the superblock of the newest checkpoint */
    uint32_t desc_index;
    uint32_t desc_len;
    uint32_t data_next;
    uint32_t data_room; /* data ring blocks from data_next up to the newest checkpoint's */
    struct apfs_spaceman *sm;
    struct apfs_omap omap;
    uint64_t next_xid;
    uint64_t next_oid;
    struct cp_list objs; /* the ephemeral objects of the newest checkpoint */
    struct apfs_txn *txn;
    uint32_t checkpoints;
    int settled; /* the newest checkpoint is on disk for good, and no superblock is newer */
    int error;   /* of the commit that failed: no more transactions */
};

static int host_read(const struct apfs_host *host, uint64_t paddr, uint32_t count, void *buf)
{
    return host->read_blocks(host->dev, paddr, count, buf) != 0 ? APFS_ERR_IO : APFS_ERR_OK;
}

static int host_write(const struct apfs_host *host, uint64_t paddr, uint32_t count, const void *buf)
{
    return host->write_blocks(host->dev, paddr, count, buf) != 0 ? APFS_ERR_IO : APFS_ERR_OK;
}

static int host_barrier(const struct apfs_host *host)
{
    return host->barrier(host->dev) != 0 ? APFS_ERR_IO : APFS_ERR_OK;
}

static void seal(uint8_t *buf, size_t len)
{
    apfs_put_le64(buf, apfs_fletcher64(buf, len));
}

/* ---- the objects of a checkpoint ---- */

static void cp_free(const struct apfs_host *host, struct cp_list *l)
{
    if (l->e != NULL)
        host->free(l->e, (size_t)l->cap * sizeof(*l->e));
    apfs_zero(l, sizeof(*l));
}

static int cp_push(const struct apfs_host *host, struct cp_list *l, const struct cp_entry *e)
{
    if (l->n == l->cap) {
        const uint32_t cap = l->cap == 0 ? 16u : l->cap * 2u;
        struct cp_entry *bigger = host->alloc((size_t)cap * sizeof(*bigger));

        if (bigger == NULL)
            return APFS_ERR_NOMEM;
        apfs_copy(bigger, l->e, (size_t)l->n * sizeof(*bigger));
        if (l->e != NULL)
            host->free(l->e, (size_t)l->cap * sizeof(*l->e));
        l->e = bigger;
        l->cap = cap;
    }
    l->e[l->n++] = *e;
    return APFS_ERR_OK;
}

static const struct cp_entry *cp_find(const struct cp_list *l, uint64_t oid)
{
    uint32_t i;

    for (i = 0; i < l->n; i++) {
        if (l->e[i].oid == oid)
            return &l->e[i];
    }
    return NULL;
}

static int is_queue_node(const struct cp_entry *e, uint32_t type)
{
    return e->type == (APFS_OBJ_EPHEMERAL | type) && e->subtype == APFS_TYPE_SPACEMAN_FREE_QUEUE;
}

/* Reads an object of the newest checkpoint and holds it to its line in the map. An object that was
   damaged since the container was opened must not get a new checksum. */
static int cp_read(const struct apfs_writer *w, const struct cp_entry *e, uint8_t **out)
{
    uint8_t *buf = w->host->alloc(e->size);
    int rc;

    *out = NULL;
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    rc = host_read(w->host, e->paddr, e->size / w->bs, buf);
    if (rc == APFS_ERR_OK)
        rc = apfs_obj_verify(buf, e->size);
    if (rc == APFS_ERR_OK && (apfs_le64(buf + 8) != e->oid || apfs_le64(buf + 16) != w->nx.xid ||
                              apfs_le32(buf + 24) != e->type || apfs_le32(buf + 28) != e->subtype))
        rc = APFS_ERR_CORRUPT;
    if (rc != APFS_ERR_OK) {
        w->host->free(buf, e->size);
        return rc;
    }
    *out = buf;
    return APFS_ERR_OK;
}

/* ---- opening ---- */

static int read_superblock(struct apfs_writer *w)
{
    int rc = host_read(w->host, w->nx.sb_paddr, 1, w->sb);

    if (rc == APFS_ERR_OK)
        rc = apfs_obj_verify(w->sb, w->bs);
    if (rc != APFS_ERR_OK)
        return rc;
    /* It was held to all of this a moment ago. */
    w->desc_index = apfs_le32(w->sb + SB(nx_xp_desc_index));
    w->desc_len = apfs_le32(w->sb + SB(nx_xp_desc_len));
    if (apfs_le64(w->sb + 16) != w->nx.xid || w->desc_len < 2 ||
        w->desc_len > w->nx.xp_desc_blocks || w->desc_index >= w->nx.xp_desc_blocks)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

/* What a commit could not keep right. The object map, the incompatible features and the geometry
   were checked when the container was opened. */
static int check_superblock(const struct apfs_writer *w)
{
    const uint8_t *sb = w->sb;

    if (apfs_le64(sb + SB(nx_readonly_compatible_features)) != 0 ||
        apfs_le64(sb + SB(nx_blocked_out_prange) + 8) != 0 ||
        apfs_le64(sb + SB(nx_evict_mapping_tree_oid)) != 0 ||
        apfs_le64(sb + SB(nx_fusion_mt_oid)) != 0 || apfs_le64(sb + SB(nx_fusion_wbc_oid)) != 0 ||
        apfs_le64(sb + SB(nx_spaceman_oid)) != APFS_OID_SPACEMAN ||
        apfs_le64(sb + SB(nx_reaper_oid)) != APFS_OID_REAPER)
        return APFS_ERR_UNSUPPORTED;
    /* One step back is always sound, more are not (probes D.3, check_ring); and a checkpoint that
       could not be read today may be readable tomorrow. */
    if (w->nx.fallbacks > 1 || w->nx.unread)
        return APFS_ERR_UNSUPPORTED;
    return APFS_ERR_OK;
}

/* Sorts object ids. */
static void sift(uint64_t *id, uint32_t at, uint32_t n)
{
    for (;;) {
        uint32_t most = at;
        const uint32_t left = 2u * at + 1u;
        uint64_t t;

        if (left < n && id[left] > id[most])
            most = left;
        if (left + 1u < n && id[left + 1u] > id[most])
            most = left + 1u;
        if (most == at)
            return;
        t = id[at];
        id[at] = id[most];
        id[most] = t;
        at = most;
    }
}

/* No object is in the map twice. The list keeps its order; a copy of the ids is sorted, so that
 * a long map costs its length and not the square of it. */
static int distinct(const struct apfs_writer *w)
{
    const uint32_t n = w->objs.n;
    uint64_t *id;
    uint32_t i;
    int rc = APFS_ERR_OK;

    if (n < 2)
        return APFS_ERR_OK;
    id = w->host->alloc((size_t)n * sizeof(*id));
    if (id == NULL)
        return APFS_ERR_NOMEM;
    for (i = 0; i < n; i++)
        id[i] = w->objs.e[i].oid;
    for (i = n / 2u; i-- > 0;)
        sift(id, i, n);
    for (i = n; i-- > 1;) {
        const uint64_t t = id[0];

        id[0] = id[i];
        id[i] = t;
        sift(id, 0, i);
    }
    for (i = 1; i < n && rc == APFS_ERR_OK; i++) {
        if (id[i] == id[i - 1u])
            rc = APFS_ERR_CORRUPT;
    }
    w->host->free(id, (size_t)n * sizeof(*id));
    return rc;
}

/* `blocks` counts what the objects take: together they are in the data area, and no more. */
static int read_map_entry(struct apfs_writer *w, const uint8_t *p, uint32_t *blocks)
{
    const struct apfs_nx *nx = &w->nx;
    struct cp_entry e;

    e.type = apfs_le32(p + MAPPING(cpm_type));
    e.subtype = apfs_le32(p + MAPPING(cpm_subtype));
    e.size = apfs_le32(p + MAPPING(cpm_size));
    e.fs_oid = apfs_le64(p + MAPPING(cpm_fs_oid));
    e.oid = apfs_le64(p + MAPPING(cpm_oid));
    e.paddr = apfs_le64(p + MAPPING(cpm_paddr));
    if ((e.type & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_EPHEMERAL)
        return APFS_ERR_UNSUPPORTED;
    if (e.size == 0 || e.size % w->bs != 0 || e.size > MAX_OBJECT_BYTES || e.oid == 0 ||
        e.paddr < nx->xp_data_base || e.paddr - nx->xp_data_base >= nx->xp_data_blocks ||
        e.size / w->bs > nx->xp_data_blocks - (e.paddr - nx->xp_data_base) ||
        e.size / w->bs > nx->xp_data_blocks - *blocks)
        return APFS_ERR_CORRUPT;
    *blocks += e.size / w->bs;
    return cp_push(w->host, &w->objs, &e);
}

static int read_map(struct apfs_writer *w)
{
    const struct apfs_nx *nx = &w->nx;
    const uint32_t most = (w->bs - (uint32_t)MAP_ENTRIES) / (uint32_t)MAP_ENTRY_SIZE;
    uint8_t *buf = w->host->alloc(w->bs);
    uint32_t blocks = 0;
    uint32_t k;
    uint32_t j;
    int rc = APFS_ERR_OK;

    if (buf == NULL)
        return APFS_ERR_NOMEM;
    for (k = 0; k + 1u < w->desc_len && rc == APFS_ERR_OK; k++) {
        const uint64_t paddr = nx->xp_desc_base + (w->desc_index + k) % nx->xp_desc_blocks;
        const uint32_t last = k + 2u == w->desc_len ? APFS_CHECKPOINT_MAP_LAST : 0u;
        uint32_t count;

        rc = host_read(w->host, paddr, 1, buf);
        if (rc == APFS_ERR_OK)
            rc = apfs_obj_verify(buf, w->bs);
        if (rc != APFS_ERR_OK)
            break;
        count = apfs_le32(buf + offsetof(struct apfs_checkpoint_map_phys, cpm_count));
        if (apfs_le64(buf + 8) != paddr || apfs_le64(buf + 16) != nx->xid ||
            apfs_le32(buf + 24) != (APFS_OBJ_PHYSICAL | APFS_TYPE_CHECKPOINT_MAP) ||
            apfs_le32(buf + offsetof(struct apfs_checkpoint_map_phys, cpm_flags)) != last ||
            count > most) {
            rc = APFS_ERR_CORRUPT;
            break;
        }
        for (j = 0; j < count && rc == APFS_ERR_OK; j++)
            rc = read_map_entry(w, buf + MAP_ENTRIES + (size_t)j * MAP_ENTRY_SIZE, &blocks);
    }
    w->host->free(buf, w->bs);
    return rc == APFS_ERR_OK ? distinct(w) : rc;
}

/* The data ring blocks that the next checkpoint may use: from nx_xp_data_next up to the first
   block of the newest checkpoint. */
static int data_ring_room(struct apfs_writer *w)
{
    const uint32_t ring = w->nx.xp_data_blocks;
    uint32_t i;

    if (w->data_next >= ring)
        return APFS_ERR_CORRUPT;
    w->data_room = ring;
    for (i = 0; i < w->objs.n; i++) {
        const uint32_t first = (uint32_t)(w->objs.e[i].paddr - w->nx.xp_data_base);
        const uint32_t away = (first + ring - w->data_next) % ring;
        const uint32_t blocks = w->objs.e[i].size / w->bs;

        if (first < w->data_next && blocks > w->data_next - first)
            return APFS_ERR_CORRUPT;
        if (away < w->data_room)
            w->data_room = away;
    }
    return APFS_ERR_OK;
}

static int check_reaper(const struct apfs_writer *w)
{
    const struct cp_entry *e = cp_find(&w->objs, APFS_OID_REAPER);
    uint8_t *buf;
    int busy;
    int rc;

    if (e == NULL || e->type != (APFS_OBJ_EPHEMERAL | APFS_TYPE_REAPER))
        return APFS_ERR_CORRUPT;
    rc = cp_read(w, e, &buf);
    if (rc != APFS_ERR_OK)
        return rc;
    busy = apfs_le64(buf + REAPER_HEAD) != 0 || apfs_le64(buf + REAPER_TAIL) != 0 ||
           (apfs_le32(buf + REAPER_FLAGS) & REAPER_CONTINUE) != 0;
    w->host->free(buf, e->size);
    return busy ? APFS_ERR_UNSUPPORTED : APFS_ERR_OK;
}

/* The device has the last block the container counts. What the space manager keeps in memory
   grows with that count, so it is the device that vouches for it, before room is made. */
static int check_last_block(const struct apfs_writer *w)
{
    uint8_t *buf = w->host->alloc(w->bs);
    int rc;

    if (buf == NULL)
        return APFS_ERR_NOMEM;
    rc = host_read(w->host, w->nx.block_count - 1u, 1, buf);
    w->host->free(buf, w->bs);
    return rc;
}

static int load_spaceman(struct apfs_writer *w)
{
    const struct cp_entry *e = cp_find(&w->objs, APFS_OID_SPACEMAN);
    const struct apfs_nx *nx = &w->nx;
    struct apfs_spaceman_options options = {0, 0};
    uint8_t *obj;
    int rc;

    if (e == NULL || e->type != (APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN))
        return APFS_ERR_CORRUPT;
    rc = cp_read(w, e, &obj);
    if (rc != APFS_ERR_OK)
        return rc;
    options.fixed_end = apfs_le64(obj + 168);
    /* What lies before the space manager's own blocks is in use for good: the two rings too. */
    if (options.fixed_end < nx->xp_desc_base + nx->xp_desc_blocks ||
        options.fixed_end < nx->xp_data_base + nx->xp_data_blocks)
        rc = APFS_ERR_UNSUPPORTED;
    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_create(w->host, w->bs, nx->block_count, &options, &w->sm);
    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_load(w->sm, obj, e->size);
    w->host->free(obj, e->size);
    return rc;
}

static int writer_resolve(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr)
{
    const struct apfs_writer *w = tree->resolve_ctx;
    const struct cp_entry *e = cp_find(&w->objs, oid);

    if (e == NULL || !is_queue_node(e, APFS_TYPE_BTREE_NODE) || e->size != w->bs)
        return APFS_ERR_CORRUPT;
    *paddr = e->paddr;
    return APFS_ERR_OK;
}

struct queue_arg {
    struct apfs_spaceman *sm;
    int pool;
};

static int queue_load_cb(const struct apfs_btree_entry *e, void *arg)
{
    const struct queue_arg *q = arg;

    if (e->key_len != 16 || (e->val != NULL && e->val_len != 8))
        return APFS_ERR_CORRUPT;
    /* A ghost record is a one-block extent. */
    return apfs_spaceman_queue_load(q->sm, q->pool, apfs_le64(e->key), apfs_le64(e->key + 8),
                                    e->val == NULL ? 1u : apfs_le64(e->val));
}

static int load_queue(struct apfs_writer *w, int pool)
{
    const uint64_t oid = apfs_spaceman_queue_oid(w->sm, pool);
    const struct cp_entry *e = cp_find(&w->objs, oid);
    struct queue_arg arg = {w->sm, pool};
    struct apfs_btree tree;
    int rc;

    if (oid == 0)
        return APFS_ERR_OK;
    if (e == NULL || !is_queue_node(e, APFS_TYPE_BTREE) || e->size != w->bs)
        return APFS_ERR_CORRUPT;
    rc = apfs_btree_open_at(w->host, w->bs, w->nx.block_count, oid, e->paddr,
                            APFS_TYPE_SPACEMAN_FREE_QUEUE, &tree);
    if (rc != APFS_ERR_OK)
        return rc;
    if (!tree.fixed || tree.key_size != 16 || tree.val_size != 8)
        return APFS_ERR_CORRUPT;
    tree.resolve = writer_resolve;
    tree.resolve_ctx = w;
    tree.max_xid = w->nx.xid;
    return apfs_btree_walk(&tree, queue_load_cb, &arg);
}

/* New objects get ids from nx_next_oid on, so nothing may have one already. */
static int check_next_oid(const struct apfs_writer *w)
{
    uint32_t i;

    if (w->next_oid <= APFS_OID_RESERVED_COUNT || w->next_oid > UINT64_MAX / 2u ||
        w->next_xid <= w->nx.xid || w->next_xid > UINT64_MAX / 2u)
        return APFS_ERR_CORRUPT;
    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
        if (w->nx.fs_oid[i] >= w->next_oid)
            return APFS_ERR_CORRUPT;
    }
    for (i = 0; i < w->objs.n; i++) {
        if (w->objs.e[i].oid >= w->next_oid)
            return APFS_ERR_CORRUPT;
    }
    return APFS_ERR_OK;
}

static int is_superblock(const uint8_t *b)
{
    return (apfs_le32(b + 24) & APFS_OBJ_TYPE_MASK) == APFS_TYPE_NX_SUPERBLOCK;
}

/* One step back is always sound, more are not (probes D.3). A superblock with a wrong checksum is
   passed over in silence, since a power cut can have torn it, but only the one of the transaction
   that comes next here. Any block in the ring that is newer still shows that this one had been
   committed, and more after it. The maps count as well as the superblocks: the damage may be in
   what tells a superblock apart, and the transaction id of its map is then all that is left. */
static int check_ring(struct apfs_writer *w)
{
    uint8_t *buf = w->host->alloc(w->bs);
    uint32_t i;
    int rc = buf == NULL ? APFS_ERR_NOMEM : APFS_ERR_OK;

    for (i = 0; i < w->nx.xp_desc_blocks && rc == APFS_ERR_OK; i++) {
        int known;

        rc = host_read(w->host, w->nx.xp_desc_base + i, 1, buf);
        if (rc != APFS_ERR_OK)
            break;
        if (apfs_obj_verify(buf, w->bs) == APFS_ERR_OK)
            known = is_superblock(buf) ||
                    (apfs_le32(buf + 24) & APFS_OBJ_TYPE_MASK) == APFS_TYPE_CHECKPOINT_MAP;
        else
            known = is_superblock(buf) && apfs_le32(buf + SB(nx_magic)) == APFS_NX_MAGIC_DISK;
        if (known && apfs_le64(buf + 16) > w->next_xid)
            rc = APFS_ERR_UNSUPPORTED;
    }
    if (buf != NULL)
        w->host->free(buf, w->bs);
    return rc;
}

static int writer_load(struct apfs_writer *w, uint64_t before)
{
    int rc = apfs_nx_open_before(w->host, before, &w->nx);

    if (rc != APFS_ERR_OK)
        return rc;
    w->bs = w->nx.block_size;
    w->sb = w->host->alloc(w->bs);
    if (w->sb == NULL)
        return APFS_ERR_NOMEM;
    rc = read_superblock(w);
    if (rc == APFS_ERR_OK)
        rc = check_superblock(w);
    if (rc == APFS_ERR_OK)
        rc = read_map(w);
    if (rc != APFS_ERR_OK)
        return rc;
    w->next_oid = apfs_le64(w->sb + SB(nx_next_oid));
    w->next_xid = apfs_le64(w->sb + SB(nx_next_xid));
    w->data_next = apfs_le32(w->sb + SB(nx_xp_data_next));
    rc = check_next_oid(w);
    if (rc == APFS_ERR_OK)
        rc = check_ring(w);
    if (rc == APFS_ERR_OK)
        rc = data_ring_room(w);
    if (rc == APFS_ERR_OK)
        rc = check_reaper(w);
    if (rc == APFS_ERR_OK)
        rc = check_last_block(w);
    if (rc == APFS_ERR_OK)
        rc = load_spaceman(w);
    if (rc == APFS_ERR_OK)
        rc = load_queue(w, 1);
    if (rc == APFS_ERR_OK)
        rc = load_queue(w, 0);
    if (rc == APFS_ERR_OK)
        rc = apfs_spaceman_load_done(w->sm);
    if (rc == APFS_ERR_OK)
        rc = apfs_omap_open(w->host, w->bs, w->nx.block_count, w->nx.omap_oid, &w->omap);
    if (rc == APFS_ERR_OK && w->omap.xid > w->nx.xid)
        rc = APFS_ERR_CORRUPT;
    w->omap.tree.max_xid = w->nx.xid;
    return rc;
}

int apfs_writer_open(struct apfs_host *host, struct apfs_writer **out)
{
    return apfs_writer_open_before(host, 0, out);
}

int apfs_writer_open_before(struct apfs_host *host, uint64_t before, struct apfs_writer **out)
{
    struct apfs_writer *w;
    int rc;

    if (out == NULL)
        return APFS_ERR_INVAL;
    *out = NULL;
    rc = apfs_host_check(host, 0);
    if (rc != APFS_ERR_OK)
        return rc;
    /* Without a barrier no commit is safe against a power cut. */
    if (host->barrier == NULL)
        return APFS_ERR_INVAL;
    w = host->alloc(sizeof(*w));
    if (w == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(w, sizeof(*w));
    w->host = host;
    rc = writer_load(w, before);
    if (rc != APFS_ERR_OK) {
        apfs_writer_close(w);
        return rc;
    }
    *out = w;
    return APFS_ERR_OK;
}

void apfs_writer_close(struct apfs_writer *w)
{
    if (w == NULL)
        return;
    apfs_txn_abort(w->txn);
    apfs_spaceman_destroy(w->sm);
    cp_free(w->host, &w->objs);
    if (w->sb != NULL)
        w->host->free(w->sb, w->bs);
    w->host->free(w, sizeof(*w));
}

int apfs_writer_stats(const struct apfs_writer *w, struct apfs_writer_stats *out)
{
    struct apfs_sm_counts c;
    int rc;

    if (w == NULL || out == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_spaceman_counts(w->sm, &c);
    if (rc != APFS_ERR_OK)
        return rc;
    out->xid = w->nx.xid;
    out->next_xid = w->next_xid;
    out->next_oid = w->next_oid;
    out->omap_oid = w->nx.omap_oid;
    out->spaceman_oid = w->nx.spaceman_oid;
    out->free_blocks = c.content_free;
    out->desc_next = (w->desc_index + w->desc_len) % w->nx.xp_desc_blocks;
    out->data_next = w->data_next;
    out->checkpoints = w->checkpoints;
    return APFS_ERR_OK;
}

const struct apfs_nx *apfs_writer_nx(const struct apfs_writer *w)
{
    return w == NULL ? NULL : &w->nx;
}

struct apfs_spaceman *apfs_writer_spaceman(struct apfs_writer *w)
{
    return w != NULL ? w->sm : NULL;
}

struct apfs_omap *apfs_writer_omap(struct apfs_writer *w)
{
    return w != NULL ? &w->omap : NULL;
}

/* ---- a new container ---- */

/* The reaper of a container that has nothing to delete. */
static int new_reaper(struct apfs_txn *t);

static void new_superblock(uint8_t *b, const struct apfs_container_options *o,
                           const struct apfs_container_layout *l)
{
    apfs_zero(b, o->block_size);
    apfs_put_le64(b + 8, APFS_OID_NX_SUPERBLOCK);
    apfs_put_le32(b + 24, APFS_OBJ_EPHEMERAL | APFS_TYPE_NX_SUPERBLOCK);
    apfs_put_le32(b + SB(nx_magic), APFS_NX_MAGIC_DISK);
    apfs_put_le32(b + SB(nx_block_size), o->block_size);
    apfs_put_le64(b + SB(nx_block_count), o->blocks);
    apfs_put_le64(b + SB(nx_incompatible_features), APFS_NX_INCOMPAT_VERSION2);
    apfs_copy(b + SB(nx_uuid), o->uuid, sizeof(o->uuid));
    apfs_put_le32(b + SB(nx_xp_desc_blocks), l->desc_blocks);
    apfs_put_le32(b + SB(nx_xp_data_blocks), l->data_blocks);
    apfs_put_le64(b + SB(nx_xp_desc_base), 1);
    apfs_put_le64(b + SB(nx_xp_data_base), 1ull + l->desc_blocks);
    apfs_put_le64(b + SB(nx_spaceman_oid), APFS_OID_SPACEMAN);
    apfs_put_le64(b + SB(nx_reaper_oid), APFS_OID_REAPER);
    apfs_put_le32(b + SB(nx_max_file_systems), l->max_volumes);
    /* The least room for checkpoint data, the structures a volume may have there, version 1. */
    apfs_put_le64(b + SB(nx_ephemeral_info), (uint64_t)l->volume_nodes << 32 | 4u << 16 | 1u);
}

/* Takes away what an older container could still be known by. */
static int clear_checkpoints(const struct apfs_host *host, uint32_t bs, uint32_t desc_blocks)
{
    uint8_t *zero = host->alloc(bs);
    uint32_t i;
    int rc;

    if (zero == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(zero, bs);
    rc = host_write(host, 0, 1, zero);
    if (rc == APFS_ERR_OK)
        rc = host_barrier(host);
    for (i = 0; i < desc_blocks && rc == APFS_ERR_OK; i++)
        rc = host_write(host, 1ull + i, 1, zero);
    host->free(zero, bs);
    return rc;
}

/* The writer of a container that has no checkpoint yet: the first commit writes number 1. */
static int writer_new(struct apfs_writer *w, const struct apfs_container_options *o,
                      const struct apfs_container_layout *l)
{
    const struct apfs_spaceman_options space = {
        .fixed_end = 1ull + l->desc_blocks + l->data_blocks,
    };
    struct apfs_txn *t;
    int rc;

    w->bs = o->block_size;
    w->sb = w->host->alloc(w->bs);
    if (w->sb == NULL)
        return APFS_ERR_NOMEM;
    new_superblock(w->sb, o, l);
    w->nx.host = w->host;
    w->nx.block_size = o->block_size;
    w->nx.block_count = o->blocks;
    w->nx.spaceman_oid = APFS_OID_SPACEMAN;
    w->nx.max_fs = l->max_volumes;
    w->nx.xp_desc_base = 1;
    w->nx.xp_desc_blocks = l->desc_blocks;
    w->nx.xp_data_base = 1ull + l->desc_blocks;
    w->nx.xp_data_blocks = l->data_blocks;
    w->data_room = l->data_blocks;
    w->next_xid = 1;
    w->next_oid = APFS_OID_REAPER + 1u;
    rc = apfs_spaceman_create(w->host, w->bs, o->blocks, &space, &w->sm);
    if (rc == APFS_ERR_OK)
        rc = clear_checkpoints(w->host, w->bs, l->desc_blocks);
    if (rc != APFS_ERR_OK)
        return rc;
    w->settled = 1; /* no superblock is newer than this container */
    rc = apfs_txn_begin(w, &t);
    if (rc == APFS_ERR_OK)
        rc = apfs_omap_create(w->host, w->bs, APFS_OMAP_MANUALLY_MANAGED, &t->phys, &w->omap);
    if (rc == APFS_ERR_OK)
        rc = new_reaper(t);
    return rc != APFS_ERR_OK ? rc : apfs_txn_commit(t);
}

int apfs_container_create(struct apfs_host *host, const struct apfs_container_options *options,
                          struct apfs_writer **out)
{
    struct apfs_container_layout layout;
    struct apfs_writer *w;
    int rc;

    if (out == NULL || options == NULL)
        return APFS_ERR_INVAL;
    *out = NULL;
    rc = apfs_host_check(host, 0);
    if (rc == APFS_ERR_OK && host->barrier == NULL)
        rc = APFS_ERR_INVAL;
    if (rc == APFS_ERR_OK)
        rc = apfs_container_layout(options->block_size, options->blocks, &layout);
    if (rc != APFS_ERR_OK)
        return rc;
    host->block_size = options->block_size;
    w = host->alloc(sizeof(*w));
    if (w == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(w, sizeof(*w));
    w->host = host;
    rc = writer_new(w, options, &layout);
    if (rc != APFS_ERR_OK) {
        apfs_writer_close(w);
        return rc;
    }
    *out = w;
    return APFS_ERR_OK;
}

/* A power cut can tear a block between two sectors, and a container whose block 0 has a wrong
   checksum does not open. So a sound block 0 changes in its first sector alone, where everything
   that a checkpoint moves is; behind it are volumes past the fortieth, counters and settings, which
   readers take from the ring. */
int apfs_writer_write_block0(struct apfs_writer *w)
{
    uint8_t *b;
    int rc;

    if (w == NULL || w->txn != NULL)
        return APFS_ERR_INVAL;
    if (w->error != APFS_ERR_OK)
        return w->error;
    b = w->host->alloc(w->bs);
    if (b == NULL)
        return APFS_ERR_NOMEM;
    rc = host_read(w->host, 0, 1, b);
    if (rc == APFS_ERR_OK) {
        const int sound = apfs_obj_verify(b, w->bs) == APFS_ERR_OK && is_superblock(b);

        apfs_copy(b, w->sb, sound ? SECTOR : w->bs);
        seal(b, w->bs);
        rc = host_write(w->host, 0, 1, b);
        if (rc == APFS_ERR_OK)
            rc = host_barrier(w->host);
        w->error = rc; /* nobody knows what is there now (ADR-212) */
    }
    w->host->free(b, w->bs);
    return rc;
}

/* ---- the node stores ---- */

static void txn_fail(struct apfs_txn *t, int rc)
{
    if (t->error == APFS_ERR_OK)
        t->error = rc;
}

static int phys_alloc(void *ctx, uint64_t *oid, uint64_t *paddr)
{
    struct apfs_txn *t = ctx;
    const int rc = apfs_spaceman_alloc(t->w->sm, 1, 0, paddr);

    if (rc == APFS_ERR_OK)
        *oid = *paddr;
    return rc;
}

/* A block that cannot be freed is one that something else frees or owns too: the transaction must
   not become a checkpoint. */
static void phys_free(void *ctx, uint64_t oid, uint64_t paddr)
{
    struct apfs_txn *t = ctx;
    const int rc = apfs_spaceman_free(t->w->sm, paddr, 1);

    (void)oid;
    if (rc != APFS_ERR_OK)
        txn_fail(t, rc);
    else if (t->w->host->forget != NULL)
        t->w->host->forget(t->w->host->dev, paddr, 1);
}

static int phys_owns(void *ctx, uint64_t paddr)
{
    const struct apfs_txn *t = ctx;

    return apfs_spaceman_owned(t->w->sm, paddr, 1);
}

static int txn_check(const struct apfs_txn *t)
{
    return t == NULL || t->w->txn != t ? APFS_ERR_INVAL : APFS_ERR_OK;
}

/* Maps an object and frees the bytes that it had. A step that fails after the map changed cannot
   be taken back alone. */
static int map_object(struct apfs_txn *t, struct apfs_omap *omap, uint64_t oid, uint32_t size,
                      uint64_t paddr)
{
    struct apfs_omap_val old;
    int rc = apfs_omap_set(omap, &t->phys, oid, size, paddr, &old);

    if (rc == APFS_ERR_OK && old.ov_paddr != 0) {
        rc = old.ov_size % t->w->bs != 0 || old.ov_size == 0
                 ? APFS_ERR_CORRUPT
                 : apfs_spaceman_free(t->w->sm, old.ov_paddr, old.ov_size / t->w->bs);
        if (rc != APFS_ERR_OK)
            txn_fail(t, rc);
    }
    if (omap->tree.damaged)
        txn_fail(t, APFS_ERR_IO);
    return rc;
}

static int virtual_alloc(void *ctx, uint64_t *oid, uint64_t *paddr)
{
    struct apfs_txn_virtual *v = ctx;
    int rc = APFS_ERR_OK;

    if (*oid == 0)
        rc = apfs_txn_new_oid(v->txn, oid);
    return rc != APFS_ERR_OK ? rc : apfs_spaceman_alloc(v->txn->w->sm, 1, 0, paddr);
}

static void virtual_free(void *ctx, uint64_t oid, uint64_t paddr)
{
    struct apfs_txn_virtual *v = ctx;

    phys_free(v->txn, oid, paddr);
}

static int virtual_map(void *ctx, uint64_t oid, uint64_t old_paddr, uint64_t new_paddr)
{
    struct apfs_txn_virtual *v = ctx;
    int rc = map_object(v->txn, v->omap, oid, v->txn->w->bs, new_paddr);

    (void)old_paddr; /* the object map knows */
    if (rc != APFS_ERR_OK)
        txn_fail(v->txn, rc);
    return rc;
}

static int virtual_owns(void *ctx, uint64_t paddr)
{
    const struct apfs_txn_virtual *v = ctx;

    return apfs_spaceman_owned(v->txn->w->sm, paddr, 1);
}

int apfs_txn_virtual_init(struct apfs_txn_virtual *v, struct apfs_txn *t, struct apfs_omap *omap)
{
    if (v == NULL || omap == NULL || !omap->tree_open || txn_check(t) != APFS_ERR_OK ||
        omap->host != t->w->host || omap->block_size != t->w->bs)
        return APFS_ERR_INVAL;
    v->txn = t;
    v->omap = omap;
    v->nodes.xid = t->xid;
    v->nodes.ctx = v;
    v->nodes.alloc_node = virtual_alloc;
    v->nodes.free_node = virtual_free;
    v->nodes.map_node = virtual_map;
    v->nodes.owns_node = virtual_owns;
    return APFS_ERR_OK;
}

int apfs_txn_virtual_resolve(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr)
{
    const struct apfs_txn_virtual *v = tree->resolve_ctx;
    struct apfs_omap_val val;
    int rc = apfs_omap_lookup(v->omap, oid, v->txn->xid, &val);

    if (rc != APFS_ERR_OK)
        return rc;
    if (val.ov_size != tree->node_size || val.ov_paddr >= v->txn->w->nx.block_count)
        return APFS_ERR_CORRUPT;
    *paddr = val.ov_paddr;
    return APFS_ERR_OK;
}

const struct apfs_btree_txn *apfs_txn_physical(struct apfs_txn *t)
{
    return txn_check(t) == APFS_ERR_OK ? &t->phys : NULL;
}

/* Takes adjacent blocks of the data ring. An object is never split at the ring's end: the blocks
   before it stay unused and count as part of the checkpoint's range. */
static int ring_alloc(struct apfs_txn *t, uint32_t blocks, uint64_t *paddr)
{
    const struct apfs_writer *w = t->w;
    const uint32_t ring = w->nx.xp_data_blocks;
    const uint32_t at = (w->data_next + t->ring_len) % ring;
    const uint32_t skip = blocks > ring - at ? ring - at : 0;

    if (blocks > w->data_room || skip + blocks > w->data_room - t->ring_len)
        return APFS_ERR_NOSPACE;
    *paddr = w->nx.xp_data_base + (at + skip) % ring;
    t->ring_len += skip + blocks;
    return APFS_ERR_OK;
}

/* A node of a free-queue tree. The ids that the nodes of the last checkpoint had are used first,
   so that they do not grow with every commit. */
static int queue_alloc(void *ctx, uint64_t *oid, uint64_t *paddr)
{
    struct apfs_txn *t = ctx;
    const struct cp_list *last = &t->w->objs;
    const uint32_t type = *oid != 0 ? APFS_TYPE_BTREE : APFS_TYPE_BTREE_NODE;
    struct cp_entry e = {APFS_OBJ_EPHEMERAL, APFS_TYPE_SPACEMAN_FREE_QUEUE, t->w->bs, 0, 0, 0};
    int rc;

    while (*oid == 0 && t->reuse < last->n) {
        if (is_queue_node(&last->e[t->reuse], APFS_TYPE_BTREE_NODE))
            *oid = last->e[t->reuse].oid;
        t->reuse++;
    }
    rc = *oid == 0 ? apfs_txn_new_oid(t, oid) : APFS_ERR_OK;
    if (rc == APFS_ERR_OK)
        rc = ring_alloc(t, 1, paddr);
    if (rc != APFS_ERR_OK)
        return rc;
    e.type |= type;
    e.oid = *oid;
    e.paddr = *paddr;
    return cp_push(t->w->host, &t->objs, &e);
}

static void queue_free(void *ctx, uint64_t oid, uint64_t paddr)
{
    (void)ctx;
    (void)oid;
    (void)paddr;
}

/* ---- transactions ---- */

/* Makes the checkpoint that was opened the one to go on from, before any block is used again.

   Superblocks in the ring that are newer are cleared. A power cut tore them, or what they need is
   damaged. The next commit uses their transaction id, their blocks and their place in the ring
   again; if it was torn as well, what arrived of its superblock could make the old one whole, over
   blocks that are no longer its own. Until they are cleared all that a torn one needs is still on
   disk.

   The barrier comes in any case. After a barrier that failed behind a superblock (ADR-212) the
   disk may read that superblock back and lose it later. Then the checkpoint before it is the one
   that counts, and its blocks must still be there. */
static int settle(struct apfs_writer *w)
{
    uint8_t *buf;
    uint32_t i;
    int rc = APFS_ERR_OK;

    if (w->settled)
        return APFS_ERR_OK;
    buf = w->host->alloc(w->bs);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    for (i = 0; i < w->nx.xp_desc_blocks && rc == APFS_ERR_OK; i++) {
        const uint64_t paddr = w->nx.xp_desc_base + i;

        rc = host_read(w->host, paddr, 1, buf);
        /* The checksum is in the first sector: without its header a superblock never gets whole. */
        if (rc != APFS_ERR_OK || !is_superblock(buf) || apfs_le64(buf + 16) <= w->nx.xid)
            continue;
        apfs_zero(buf, w->bs);
        rc = host_write(w->host, paddr, 1, buf);
    }
    if (rc == APFS_ERR_OK)
        rc = host_barrier(w->host);
    /* After a failed write or barrier nobody knows what the disk holds (ADR-212). */
    w->error = rc;
    w->settled = rc == APFS_ERR_OK;
    w->host->free(buf, w->bs);
    return rc;
}

int apfs_txn_begin(struct apfs_writer *w, struct apfs_txn **out)
{
    struct apfs_txn *t;
    int rc;

    if (out == NULL)
        return APFS_ERR_INVAL;
    *out = NULL;
    if (w == NULL || w->txn != NULL)
        return APFS_ERR_INVAL;
    if (w->error != APFS_ERR_OK)
        return w->error;
    rc = settle(w);
    if (rc != APFS_ERR_OK)
        return rc;
    t = w->host->alloc(sizeof(*t));
    if (t == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(t, sizeof(*t));
    t->w = w;
    t->xid = w->next_xid;
    t->omap = w->omap;
    t->next_oid = w->next_oid;
    apfs_spaceman_volume_reserve(w->sm, &t->reserve, &t->reserve_used);
    t->phys.xid = t->xid;
    t->phys.ctx = t;
    t->phys.alloc_node = phys_alloc;
    t->phys.free_node = phys_free;
    t->phys.owns_node = phys_owns;
    t->queue.xid = t->xid;
    t->queue.ctx = t;
    t->queue.alloc_node = queue_alloc;
    t->queue.free_node = queue_free;
    rc = apfs_spaceman_begin(w->sm, t->xid);
    if (rc != APFS_ERR_OK) {
        w->host->free(t, sizeof(*t));
        return rc;
    }
    w->txn = t;
    *out = t;
    return APFS_ERR_OK;
}

static void txn_end(struct apfs_txn *t)
{
    struct apfs_writer *w = t->w;

    w->txn = NULL;
    cp_free(w->host, &t->objs);
    if (t->sb != NULL)
        w->host->free(t->sb, w->bs);
    w->host->free(t, sizeof(*t));
}

void apfs_txn_abort(struct apfs_txn *t)
{
    if (txn_check(t) != APFS_ERR_OK)
        return;
    apfs_spaceman_abort(t->w->sm);
    apfs_spaceman_set_volume_reserve(t->w->sm, t->reserve, t->reserve_used);
    t->w->omap = t->omap;
    t->w->next_oid = t->next_oid;
    txn_end(t);
}

uint64_t apfs_txn_xid(const struct apfs_txn *t)
{
    return txn_check(t) == APFS_ERR_OK ? t->xid : 0;
}

struct apfs_host *apfs_txn_host(struct apfs_txn *t)
{
    return txn_check(t) == APFS_ERR_OK ? t->w->host : NULL;
}

int apfs_txn_error(const struct apfs_txn *t)
{
    return txn_check(t) == APFS_ERR_OK ? t->error : APFS_ERR_INVAL;
}

int apfs_txn_alloc(struct apfs_txn *t, uint64_t count, int data, uint64_t *paddr)
{
    if (txn_check(t) != APFS_ERR_OK || paddr == NULL)
        return APFS_ERR_INVAL;
    return apfs_spaceman_alloc(t->w->sm, count, data, paddr);
}

int apfs_txn_alloc_some(struct apfs_txn *t, uint64_t most, uint64_t near, uint64_t *paddr,
                        uint64_t *count)
{
    if (txn_check(t) != APFS_ERR_OK)
        return APFS_ERR_INVAL;
    return apfs_spaceman_alloc_some(t->w->sm, most, near, paddr, count);
}

int apfs_txn_free(struct apfs_txn *t, uint64_t paddr, uint64_t count)
{
    if (txn_check(t) != APFS_ERR_OK)
        return APFS_ERR_INVAL;
    return apfs_spaceman_free(t->w->sm, paddr, count);
}

int apfs_txn_write(struct apfs_txn *t, uint64_t paddr, uint32_t count, const void *buf)
{
    if (txn_check(t) != APFS_ERR_OK || buf == NULL || !apfs_spaceman_owned(t->w->sm, paddr, count))
        return APFS_ERR_INVAL;
    return host_write(t->w->host, paddr, count, buf);
}

int apfs_txn_new_oid(struct apfs_txn *t, uint64_t *oid)
{
    if (txn_check(t) != APFS_ERR_OK || oid == NULL)
        return APFS_ERR_INVAL;
    if (t->w->next_oid > UINT64_MAX / 2u)
        return APFS_ERR_OVERFLOW;
    *oid = t->w->next_oid++;
    return APFS_ERR_OK;
}

/* Whether an id is one that a virtual object can have: given out, and not reserved. */
static int is_virtual_oid(const struct apfs_txn *t, uint64_t oid)
{
    return oid > APFS_OID_RESERVED_COUNT && oid < t->w->next_oid &&
           cp_find(&t->w->objs, oid) == NULL;
}

int apfs_txn_set_mapping(struct apfs_txn *t, uint64_t oid, uint32_t size, uint64_t paddr)
{
    int rc;

    if (txn_check(t) != APFS_ERR_OK || !is_virtual_oid(t, oid) || size == 0 ||
        size % t->w->bs != 0 || !apfs_spaceman_owned(t->w->sm, paddr, size / t->w->bs))
        return APFS_ERR_INVAL;
    rc = map_object(t, &t->w->omap, oid, size, paddr);
    if (rc == APFS_ERR_OK)
        t->omap_dirty = 1;
    return rc;
}

int apfs_txn_set_object(struct apfs_txn *t, uint64_t oid, uint32_t size, const void *data,
                        uint64_t *paddr_out)
{
    uint64_t paddr = 0;
    uint32_t blocks;
    int rc;

    if (txn_check(t) != APFS_ERR_OK || !is_virtual_oid(t, oid) || data == NULL || size == 0 ||
        size % t->w->bs != 0)
        return APFS_ERR_INVAL;
    blocks = size / t->w->bs;
    rc = apfs_spaceman_alloc(t->w->sm, blocks, 0, &paddr);
    if (rc != APFS_ERR_OK)
        return rc;
    rc = host_write(t->w->host, paddr, blocks, data);
    if (rc == APFS_ERR_OK)
        rc = apfs_txn_set_mapping(t, oid, size, paddr);
    if (rc != APFS_ERR_OK) {
        if (apfs_spaceman_free(t->w->sm, paddr, blocks) != APFS_ERR_OK)
            txn_fail(t, rc);
        return rc;
    }
    if (paddr_out != NULL)
        *paddr_out = paddr;
    return APFS_ERR_OK;
}

int apfs_txn_delete_object(struct apfs_txn *t, uint64_t oid)
{
    int rc;

    if (txn_check(t) != APFS_ERR_OK || !is_virtual_oid(t, oid))
        return APFS_ERR_INVAL;
    rc = map_object(t, &t->w->omap, oid, 0, 0);
    if (rc == APFS_ERR_OK)
        t->omap_dirty = 1;
    return rc;
}

int apfs_txn_add_volume(struct apfs_txn *t, uint64_t oid, uint64_t reserve, uint64_t takes,
                        uint32_t *index)
{
    struct apfs_writer *w;
    struct apfs_sm_counts c;
    uint64_t blocks;
    uint64_t used;
    uint32_t i;
    int rc;

    if (txn_check(t) != APFS_ERR_OK || index == NULL || !is_virtual_oid(t, oid))
        return APFS_ERR_INVAL;
    w = t->w;
    if (t->sb == NULL) {
        t->sb = w->host->alloc(w->bs);
        if (t->sb == NULL)
            return APFS_ERR_NOMEM;
        apfs_copy(t->sb, w->sb, w->bs);
    }
    for (i = 0; i < w->nx.max_fs && i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
        if (apfs_le64(t->sb + SB(nx_fs_oid) + 8u * i) == 0)
            break;
    }
    if (i == w->nx.max_fs || i == APFS_NX_MAX_FILE_SYSTEMS)
        return APFS_ERR_OVERFLOW;
    rc = apfs_spaceman_counts(w->sm, &c);
    if (rc != APFS_ERR_OK)
        return rc;
    apfs_spaceman_volume_reserve(w->sm, &blocks, &used);
    if (used > blocks || blocks - used > c.content_free ||
        reserve > c.content_free - (blocks - used))
        return APFS_ERR_NOSPACE;
    /* What the volume has counts as taken from its reserve first. */
    apfs_spaceman_set_volume_reserve(w->sm, blocks + reserve,
                                     used + (takes < reserve ? takes : reserve));
    apfs_put_le64(t->sb + SB(nx_fs_oid) + 8u * i, oid);
    *index = i;
    return APFS_ERR_OK;
}

/* ---- commit ---- */

static int write_object(struct apfs_txn *t, const struct cp_entry *like, const uint8_t *buf)
{
    struct cp_entry e = *like;
    const uint32_t blocks = e.size / t->w->bs;
    int rc = ring_alloc(t, blocks, &e.paddr);

    if (rc == APFS_ERR_OK)
        rc = host_write(t->w->host, e.paddr, blocks, buf);
    return rc != APFS_ERR_OK ? rc : cp_push(t->w->host, &t->objs, &e);
}

static int new_reaper(struct apfs_txn *t)
{
    const struct cp_entry e = {
        APFS_OBJ_EPHEMERAL | APFS_TYPE_REAPER, 0, t->w->bs, 0, APFS_OID_REAPER, 0};
    uint8_t *b = t->w->host->alloc(e.size);
    int rc;

    if (b == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(b, e.size);
    apfs_put_le64(b + 8, e.oid);
    apfs_put_le64(b + 16, t->xid);
    apfs_put_le32(b + 24, e.type);
    apfs_put_le64(b + REAPER_NEXT, 1u);
    apfs_put_le32(b + REAPER_FLAGS, REAPER_BHM);
    apfs_put_le32(b + REAPER_BUFFER_SIZE, e.size - REAPER_BYTES);
    seal(b, e.size);
    rc = write_object(t, &e, b);
    t->w->host->free(b, e.size);
    return rc;
}

/* Copies the ephemeral objects that this code does not make itself. */
static int carry_forward(struct apfs_txn *t)
{
    const struct apfs_writer *w = t->w;
    uint32_t i;

    for (i = 0; i < w->objs.n; i++) {
        const struct cp_entry *e = &w->objs.e[i];
        uint8_t *buf;
        int rc;

        if (e->oid == APFS_OID_SPACEMAN || is_queue_node(e, APFS_TYPE_BTREE) ||
            is_queue_node(e, APFS_TYPE_BTREE_NODE))
            continue;
        rc = cp_read(w, e, &buf);
        if (rc != APFS_ERR_OK)
            return rc;
        apfs_put_le64(buf + 16, t->xid);
        seal(buf, e->size);
        rc = write_object(t, e, buf);
        w->host->free(buf, e->size);
        if (rc != APFS_ERR_OK)
            return rc;
    }
    return APFS_ERR_OK;
}

static int write_spaceman(struct apfs_txn *t)
{
    struct cp_entry e = {APFS_OBJ_EPHEMERAL | APFS_TYPE_SPACEMAN, 0, 0, 0, APFS_OID_SPACEMAN, 0};
    uint8_t *obj;
    int rc = apfs_spaceman_finish(t->w->sm, t->xid, &t->w->next_oid, &obj, &e.size);

    if (rc != APFS_ERR_OK)
        return rc;
    rc = write_object(t, &e, obj);
    t->w->host->free(obj, e.size);
    return rc;
}

/* A walk of one queue, a record at a time. */
struct queue_records {
    uint8_t *rec; /* 24 bytes for each */
    uint64_t n;
    uint64_t at;
};

static int queue_collect_cb(void *arg, uint64_t xid, uint64_t paddr, uint64_t count)
{
    struct queue_records *q = arg;
    uint8_t *p = q->rec + q->at * 24u;

    if (q->at == q->n)
        return APFS_ERR_CORRUPT;
    apfs_put_le64(p, xid);
    apfs_put_le64(p + 8, paddr);
    apfs_put_le64(p + 16, count);
    q->at++;
    return APFS_ERR_OK;
}

static int queue_next(void *arg, uint8_t *key, uint8_t *val, int *ghost)
{
    struct queue_records *q = arg;
    const uint8_t *p = q->rec + q->at * 24u;

    if (q->at == q->n)
        return APFS_ERR_CORRUPT;
    apfs_copy(key, p, 16);
    apfs_copy(val, p + 16, 8);
    *ghost = apfs_le64(val) == 1u;
    q->at++;
    return APFS_ERR_OK;
}

static int write_queue(struct apfs_txn *t, int pool)
{
    const struct apfs_writer *w = t->w;
    struct queue_records q = {NULL, 0, 0};
    const uint64_t oid = apfs_spaceman_queue_oid(w->sm, pool);
    struct apfs_btree tree;
    size_t bytes;
    int rc = apfs_spaceman_queue_records(w->sm, pool, &q.n);

    if (rc != APFS_ERR_OK || oid == 0)
        return rc;
    bytes = (size_t)(q.n + 1u) * 24u;
    q.rec = w->host->alloc(bytes);
    if (q.rec == NULL)
        return APFS_ERR_NOMEM;
    rc = apfs_spaceman_queue_walk(w->sm, pool, queue_collect_cb, &q);
    q.at = 0;
    if (rc == APFS_ERR_OK)
        rc = apfs_btree_build(w->host, w->bs, APFS_OBJ_EPHEMERAL, APFS_TYPE_SPACEMAN_FREE_QUEUE,
                              APFS_BTREE_EPHEMERAL | APFS_BTREE_SEQUENTIAL_INSERT |
                                  APFS_BTREE_ALLOW_GHOSTS,
                              16, 8, oid, &t->queue, q.n, queue_next, &q, &tree);
    w->host->free(q.rec, bytes);
    return rc;
}

static void put_map_block(const struct apfs_txn *t, uint8_t *buf, uint64_t paddr, uint32_t from,
                          uint32_t n)
{
    uint32_t j;

    apfs_zero(buf, t->w->bs);
    apfs_put_le64(buf + 8, paddr);
    apfs_put_le64(buf + 16, t->xid);
    apfs_put_le32(buf + 24, APFS_OBJ_PHYSICAL | APFS_TYPE_CHECKPOINT_MAP);
    apfs_put_le32(buf + offsetof(struct apfs_checkpoint_map_phys, cpm_flags),
                  from + n == t->objs.n ? APFS_CHECKPOINT_MAP_LAST : 0u);
    apfs_put_le32(buf + offsetof(struct apfs_checkpoint_map_phys, cpm_count), n);
    for (j = 0; j < n; j++) {
        uint8_t *p = buf + MAP_ENTRIES + (size_t)j * MAP_ENTRY_SIZE;
        const struct cp_entry *e = &t->objs.e[from + j];

        apfs_put_le32(p + MAPPING(cpm_type), e->type);
        apfs_put_le32(p + MAPPING(cpm_subtype), e->subtype);
        apfs_put_le32(p + MAPPING(cpm_size), e->size);
        apfs_put_le64(p + MAPPING(cpm_fs_oid), e->fs_oid);
        apfs_put_le64(p + MAPPING(cpm_oid), e->oid);
        apfs_put_le64(p + MAPPING(cpm_paddr), e->paddr);
    }
    seal(buf, t->w->bs);
}

/* The checkpoint map, a barrier, the superblock that makes the checkpoint valid, a barrier. */
static int write_checkpoint(struct apfs_txn *t)
{
    struct apfs_writer *w = t->w;
    const struct apfs_nx *nx = &w->nx;
    const uint32_t most = (w->bs - (uint32_t)MAP_ENTRIES) / (uint32_t)MAP_ENTRY_SIZE;
    const uint32_t len = (t->objs.n + most - 1u) / most + 1u;
    const uint32_t ring = nx->xp_desc_blocks;
    const uint32_t first = (w->desc_index + w->desc_len) % ring;
    const uint32_t data_next = (w->data_next + t->ring_len) % nx->xp_data_blocks;
    uint32_t k;
    uint8_t *buf;
    int rc = APFS_ERR_OK;

    if (len > ring - w->desc_len)
        return APFS_ERR_NOSPACE;
    buf = w->host->alloc(w->bs);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    for (k = 0; k + 1u < len && rc == APFS_ERR_OK; k++) {
        const uint64_t paddr = nx->xp_desc_base + (first + k) % ring;
        const uint32_t left = t->objs.n - k * most;

        put_map_block(t, buf, paddr, k * most, left < most ? left : most);
        rc = host_write(w->host, paddr, 1, buf);
    }
    if (rc == APFS_ERR_OK)
        rc = host_barrier(w->host);
    if (rc == APFS_ERR_OK) {
        apfs_copy(buf, t->sb != NULL ? t->sb : w->sb, w->bs);
        apfs_put_le64(buf + 16, t->xid);
        apfs_put_le64(buf + SB(nx_next_oid), w->next_oid);
        apfs_put_le64(buf + SB(nx_next_xid), t->xid + 1u);
        apfs_put_le32(buf + SB(nx_xp_desc_index), first);
        apfs_put_le32(buf + SB(nx_xp_desc_len), len);
        apfs_put_le32(buf + SB(nx_xp_desc_next), (first + len) % ring);
        apfs_put_le32(buf + SB(nx_xp_data_index), w->data_next);
        apfs_put_le32(buf + SB(nx_xp_data_len), t->ring_len);
        apfs_put_le32(buf + SB(nx_xp_data_next), data_next);
        apfs_put_le64(buf + SB(nx_omap_oid), w->omap.oid);
        seal(buf, w->bs);
        rc = host_write(w->host, nx->xp_desc_base + (first + len - 1u) % ring, 1, buf);
    }
    if (rc == APFS_ERR_OK)
        rc = host_barrier(w->host);
    if (rc == APFS_ERR_OK) {
        apfs_copy(w->sb, buf, w->bs);
        w->desc_index = first;
        w->desc_len = len;
        w->data_next = data_next;
        w->data_room = nx->xp_data_blocks - t->ring_len;
    }
    w->host->free(buf, w->bs);
    return rc;
}

int apfs_txn_commit(struct apfs_txn *t)
{
    struct apfs_writer *w;
    struct cp_list last;
    uint64_t paddr;
    uint32_t i;
    int rc;

    if (txn_check(t) != APFS_ERR_OK)
        return APFS_ERR_INVAL;
    w = t->w;
    rc = t->error;
    if (rc == APFS_ERR_OK)
        rc = carry_forward(t);
    if (rc == APFS_ERR_OK && t->omap_dirty)
        rc = apfs_omap_write_phys(&w->omap, &t->phys, &paddr);
    if (rc == APFS_ERR_OK)
        rc = t->error; /* freeing the old map object is part of that */
    if (rc == APFS_ERR_OK)
        rc = write_spaceman(t);
    if (rc == APFS_ERR_OK)
        rc = write_queue(t, 1);
    if (rc == APFS_ERR_OK)
        rc = write_queue(t, 0);
    if (rc == APFS_ERR_OK)
        rc = write_checkpoint(t);
    if (rc != APFS_ERR_OK) {
        /* Neither memory nor disk is known to be at the old or at the new state (ADR-212). */
        w->error = rc;
        w->omap = t->omap;
        w->next_oid = t->next_oid;
        txn_end(t);
        return rc;
    }
    w->nx.xid = t->xid;
    w->nx.omap_oid = w->omap.oid;
    for (i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++)
        w->nx.fs_oid[i] = apfs_le64(w->sb + SB(nx_fs_oid) + 8u * i);
    w->next_xid = t->xid + 1u;
    w->checkpoints++;
    last = w->objs;
    w->objs = t->objs;
    t->objs = last;
    txn_end(t);
    return APFS_ERR_OK;
}
