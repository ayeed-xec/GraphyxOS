/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A container that is open for writing: its cache, its writer and the open transaction, and the
 * part that each volume has in them. ADR-216 to ADR-219; the design is
 * Docs/design/apfs/read-write.md.
 */

#include <apfs/cache.h>
#include <apfs/format.h>
#include <apfs/spaceman.h>

#include "edit.h"

#define FEATURE_HARDLINK_MAP 0x2u
#define SYSTEM_BLOCKS 8u /* that a commit allocates for the container: its object map and more */
#define VOLUME_BLOCKS 6u /* and for each volume */
#define IDS_LEFT 16u     /* more than any operation uses */
#define DIRTY_MOST 2048u
#define HOLD_LEAST 256u
#define HOLD_MOST (2u * DIRTY_MOST)
#define STEP_LEAST 8u
#define STEP_MOST 256u
/* What a promised block can add to the trees at most: it is an extent of its own behind a new hole,
   and the first one of its file, whose inode and stream record grow with it. */
#define PROMISE_PLACES 3u /* leaves of the file-system tree */
#define PROMISE_BYTES 192u
#define EXTENT_BYTES 40u /* in the extent-reference tree */
#define NODE_BYTES 40u   /* in the object map, for a new node */
#define MODIFIED_ENTRY (APFS_MODIFIED_NAMELEN + 16u)
#define MODIFIED_ENTRIES 8u

struct apfs_container {
    struct apfs_host *device;
    struct apfs_cache *cache;
    struct apfs_writer *w;
    struct apfs_txn *txn;
    struct apfs_edit *volumes;
    uint32_t count;
    uint64_t hold; /* blocks that contents do not get, so that there is always a way to delete */
    uint32_t dirty_limit;
    uint64_t run_limit; /* freed runs of one transaction */
    uint64_t reserved;
    int starved; /* a commit has to come even when nothing changed: it lets freed blocks go */
    int tails;   /* see apfs_open_options */
    int error;
    char name[APFS_MODIFIED_NAMELEN];
};

/* ---- the container ---- */

static uint64_t clamp(uint64_t v, uint64_t least, uint64_t most)
{
    return v < least ? least : v > most ? most : v;
}

int apfs_container_open(struct apfs_host *device, const struct apfs_open_options *o,
                        struct apfs_container **out)
{
    struct apfs_container *c;
    struct apfs_nx nx;
    uint64_t freed;
    uint32_t i;
    int rc;

    if (out == NULL)
        return APFS_ERR_INVAL;
    *out = NULL;
    if (o == NULL || o->name == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_host_check(device, 0);
    if (rc != APFS_ERR_OK)
        return rc;
    c = device->alloc(sizeof(*c));
    if (c == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(c, sizeof(*c));
    c->device = device;
    c->tails = o->clears_tails;
    for (i = 0; i + 1u < sizeof(c->name) && o->name[i] != '\0'; i++)
        c->name[i] = o->name[i];
    apfs_zero(&nx, sizeof(nx));
    rc = apfs_nx_open_before(device, o->before, &nx); /* the cache needs the block size */
    if (rc == APFS_ERR_OK)
        rc = apfs_cache_create(device, o->cache_blocks, &c->cache);
    if (rc == APFS_ERR_OK)
        rc = apfs_writer_open_before(apfs_cache_host(c->cache), o->before, &c->w);
    if (rc != APFS_ERR_OK) {
        apfs_container_close(c);
        return rc;
    }
    c->hold = clamp(nx.block_count / 64u, HOLD_LEAST, HOLD_MOST);
    c->dirty_limit = (uint32_t)clamp(o->cache_blocks / 4u, 1, c->hold / 2u);
    apfs_spaceman_runs(apfs_writer_spaceman(c->w), &freed, &c->run_limit);
    /* The transaction before this one has as many, and both have to fit. */
    c->run_limit /= 2u;
    *out = c;
    return APFS_ERR_OK;
}

void apfs_container_close(struct apfs_container *c)
{
    if (c == NULL)
        return;
    apfs_writer_close(c->w);
    apfs_cache_destroy(c->cache);
    c->device->free(c, sizeof(*c));
}

const struct apfs_nx *apfs_container_nx(const struct apfs_container *c)
{
    return apfs_writer_nx(c->w);
}

int apfs_container_error(const struct apfs_container *c)
{
    return c->error;
}

int apfs_container_barrier(struct apfs_container *c)
{
    if (c->error == APFS_ERR_OK && c->device->barrier(c->device->dev) != 0)
        c->error = APFS_ERR_IO;
    return c->error;
}

int apfs_container_changed(const struct apfs_container *c)
{
    const struct apfs_edit *e;

    for (e = c->volumes; e != NULL; e = e->next) {
        if (e->changed)
            return 1;
    }
    return c->starved;
}

static uint32_t dirty_blocks(const struct apfs_container *c)
{
    struct apfs_cache_stats s;

    apfs_cache_stats(c->cache, &s);
    return s.dirty;
}

static uint64_t freed_runs(const struct apfs_container *c)
{
    uint64_t freed;
    uint64_t limit;

    apfs_spaceman_runs(apfs_writer_spaceman(c->w), &freed, &limit);
    return freed;
}

int apfs_container_due(const struct apfs_container *c)
{
    return c->error == APFS_ERR_OK && apfs_container_changed(c) &&
           (dirty_blocks(c) >= c->dirty_limit || freed_runs(c) >= c->run_limit / 2u);
}

/* ---- the transaction ---- */

static int txn_open(struct apfs_container *c)
{
    struct apfs_edit *e;
    int rc;

    if (c->txn != NULL)
        return APFS_ERR_OK;
    rc = apfs_txn_begin(c->w, &c->txn);
    for (e = c->volumes; rc == APFS_ERR_OK && e != NULL; e = e->next) {
        rc = apfs_txn_virtual_init(&e->nodes, c->txn, &e->vol->omap);
        apfs_volume_advance(e->vol, apfs_txn_xid(c->txn));
        e->extents.max_xid = e->vol->xid;
    }
    return rc;
}

static uint64_t tree_nodes(const struct apfs_edit *e)
{
    return e->vol->tree.node_count + e->vol->omap.tree.node_count + e->extents.node_count;
}

static uint64_t reserve_used(const struct apfs_edit *e)
{
    const struct apfs_volume_info *i = &e->vol->info;

    return i->alloc_count < i->reserve_count ? i->alloc_count : i->reserve_count;
}

static void add_to(uint8_t *field, uint64_t n)
{
    apfs_put_le64(field, apfs_le64(field) + n);
}

static int volume_commit(struct apfs_edit *e)
{
    struct apfs_container *c = e->c;
    struct apfs_volume_info *info = &e->vol->info;
    struct apfs_spaceman *sm = apfs_writer_spaceman(c->w);
    const uint64_t used_before = apfs_le64(e->sb + V(apfs_fs_alloc_count));
    uint64_t map = 0;
    uint64_t nodes;
    uint64_t total;
    uint64_t used;
    int rc = apfs_omap_write_phys(&e->vol->omap, apfs_txn_physical(c->txn), &map);

    if (rc != APFS_ERR_OK)
        return rc;
    nodes = tree_nodes(e);
    if (nodes >= e->tree_nodes)
        add_to(e->sb + V(apfs_total_blocks_alloced), nodes - e->tree_nodes);
    else
        add_to(e->sb + V(apfs_total_blocks_freed), e->tree_nodes - nodes);
    info->alloc_count += nodes - e->tree_nodes;
    e->tree_nodes = nodes;
    apfs_spaceman_volume_reserve(sm, &total, &used);
    used += reserve_used(e);
    used -= used_before < info->reserve_count ? used_before : info->reserve_count;
    apfs_spaceman_set_volume_reserve(sm, total, used <= total ? used : 0);
    info->modified_time = e->time;
    apfs_put_le64(e->sb + 16, apfs_txn_xid(c->txn));
    apfs_put_le64(e->sb + V(apfs_fs_alloc_count), info->alloc_count);
    apfs_put_le64(e->sb + V(apfs_omap_oid), map);
    apfs_put_le64(e->sb + V(apfs_extentref_tree_oid), e->extents.root_paddr);
    apfs_put_le64(e->sb + V(apfs_next_obj_id), e->next_id);
    apfs_put_le64(e->sb + V(apfs_num_files), info->files);
    apfs_put_le64(e->sb + V(apfs_num_directories), info->directories);
    apfs_put_le64(e->sb + V(apfs_num_symlinks), info->symlinks);
    apfs_put_le64(e->sb + V(apfs_num_other_fsobjects), info->others);
    apfs_put_le64(e->sb + V(apfs_last_mod_time), e->time);
    apfs_put_le64(e->sb, apfs_fletcher64(e->sb, e->vol->block_size));
    e->vol->omap_oid = map;
    return apfs_txn_set_object(c->txn, e->vol->fs_oid, e->vol->block_size, e->sb, NULL);
}

int apfs_container_commit(struct apfs_container *c)
{
    struct apfs_edit *e;
    int rc;

    if (c->error != APFS_ERR_OK)
        return c->error;
    if (!apfs_container_changed(c))
        return APFS_ERR_OK;
    rc = txn_open(c);
    for (e = c->volumes; rc == APFS_ERR_OK && e != NULL; e = e->next) {
        if (e->changed)
            rc = volume_commit(e);
    }
    if (rc == APFS_ERR_OK) {
        rc = apfs_txn_commit(c->txn);
        c->txn = NULL;
    }
    c->error = rc;
    c->starved = 0;
    for (e = c->volumes; rc == APFS_ERR_OK && e != NULL; e = e->next)
        e->changed = 0;
    return rc;
}

/* ---- space ---- */

/* What the other volumes have set aside and do not use. */
static uint64_t others_reserve(const struct apfs_edit *e)
{
    const struct apfs_volume_info *i = &e->vol->info;
    const uint64_t at_commit = apfs_le64(e->sb + V(apfs_fs_alloc_count));
    const uint64_t own = i->reserve_count > at_commit ? i->reserve_count - at_commit : 0;
    uint64_t total;
    uint64_t used;

    apfs_spaceman_volume_reserve(apfs_writer_spaceman(e->c->w), &total, &used);
    if (used >= total || total - used <= own)
        return 0;
    return total - used - own;
}

static uint64_t least(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

/* The nodes that a tree can grow by. A full node makes another when it gets a record, and that one
   takes what comes next: a third needs half a node of records (wr_finish_node). The nodes above
   the leaves hold more than sixteen each. */
static uint64_t growth(const struct apfs_edit *e, const struct apfs_btree *tree, uint64_t places,
                       uint64_t bytes)
{
    const uint64_t leaves =
        least(places, tree->node_count) + bytes / (e->vol->block_size / 2u - 128u) + 1u;

    return leaves + leaves / 16u + tree->root_level + 1u;
}

/* The same for all trees of a volume, once so many promised blocks are the files'. */
static uint64_t promise_nodes(const struct apfs_edit *e, uint64_t blocks)
{
    uint64_t nodes;

    if (blocks == 0)
        return 0;
    nodes = growth(e, &e->vol->tree, PROMISE_PLACES * blocks, PROMISE_BYTES * blocks);
    return nodes + growth(e, &e->vol->omap.tree, nodes, NODE_BYTES * nodes) +
           growth(e, &e->extents, blocks, EXTENT_BYTES * blocks);
}

/* All that is promised in the container, and what the trees need for it. */
static uint64_t promised(const struct apfs_container *c)
{
    const struct apfs_edit *e;
    uint64_t blocks = c->reserved;

    for (e = c->volumes; e != NULL; e = e->next)
        blocks += promise_nodes(e, e->reserved);
    return blocks;
}

/* Whether the volume may take so many blocks more. */
static int within_quota(const struct apfs_edit *e, uint64_t blocks)
{
    const struct apfs_volume_info *i = &e->vol->info;
    uint64_t used = tree_nodes(e);

    if (i->quota_count == 0)
        return 1;
    used = used > e->tree_nodes ? used - e->tree_nodes : 0;
    used += i->alloc_count + e->reserved + promise_nodes(e, e->reserved);
    return used <= i->quota_count && blocks <= i->quota_count - used;
}

static uint32_t height(const struct apfs_edit *e)
{
    return 3u + e->vol->tree.root_level + e->vol->omap.tree.root_level + e->extents.root_level;
}

/* The nodes that an operation can have to allocate, those for its commit included. A record that
   lies anywhere can split its leaf and needs a leaf of the object map; every level above can split
   once or twice. */
static uint64_t nodes_for(const struct apfs_edit *e, const struct need *n)
{
    return SYSTEM_BLOCKS + (uint64_t)VOLUME_BLOCKS * e->c->count + 3ull * n->records + n->runs +
           (n->neighbours + 31u) / 32u + 2u * height(e);
}

int apfs_edit_begin(struct apfs_edit *e, const struct need *n)
{
    struct apfs_container *c = e->c;
    struct apfs_spaceman *sm = apfs_writer_spaceman(c->w);
    const uint64_t nodes = nodes_for(e, n);
    struct apfs_sm_counts now;
    uint64_t want;
    int rc;

    if (e->next_id >= APFS_JKEY_ID_MASK - IDS_LEFT)
        return APFS_ERR_OVERFLOW;
    /* What was promised was looked at then, together with all other promises. */
    if (n->kind != NEED_REMOVE && n->reserved == 0 && !within_quota(e, n->blocks + nodes))
        return APFS_ERR_NOSPACE;
    if (apfs_container_changed(c) &&
        (dirty_blocks(c) + nodes > 2ull * c->dirty_limit + nodes_for(e, &(struct need){0}) ||
         freed_runs(c) + nodes + n->runs > c->run_limit))
        return APFS_ERR_AGAIN;
    rc = txn_open(c);
    if (rc != APFS_ERR_OK) {
        c->error = rc;
        return rc;
    }
    want = nodes + n->blocks;
    if (n->kind != NEED_REMOVE)
        want += others_reserve(e) + (n->reserved == 0 ? promised(c) : 0);
    want += n->kind == NEED_CONTENTS && n->reserved == 0 ? c->hold
            : n->kind == NEED_CREATE                     ? c->hold / 2u
                                                         : 0;
    rc = apfs_spaceman_counts(sm, &now);
    if (rc == APFS_ERR_OK && now.content_free < want) {
        rc = apfs_spaceman_release(sm, want);
        if (rc == APFS_ERR_OK)
            rc = apfs_spaceman_counts(sm, &now);
    }
    if (rc != APFS_ERR_OK) {
        c->error = rc;
        return rc;
    }
    if (now.content_free >= want)
        return APFS_ERR_OK;
    if (now.content_free + now.main_queue_blocks < want)
        return APFS_ERR_NOSPACE;
    /* Each commit makes the blocks that were freed before it a step older. */
    c->starved = 1;
    return APFS_ERR_AGAIN;
}

int apfs_edit_end(struct apfs_edit *e, int rc, uint64_t time)
{
    if (rc == APFS_ERR_OK)
        rc = apfs_txn_error(e->c->txn);
    if (rc != APFS_ERR_OK)
        e->c->error = rc;
    e->changed = 1;
    e->touched = 1;
    if (time > e->time)
        e->time = time;
    return rc;
}

struct apfs_txn *apfs_edit_txn(struct apfs_edit *e)
{
    return e->c->txn;
}

uint32_t apfs_edit_step(const struct apfs_edit *e)
{
    uint64_t step = e->c->hold / 16u;

    if (step > e->c->run_limit / 4u)
        step = e->c->run_limit / 4u;
    return (uint32_t)clamp(step, STEP_LEAST, STEP_MOST);
}

/* apfs_edit_begin has seen that there are some left. */
uint64_t apfs_edit_new_id(struct apfs_edit *e)
{
    return e->next_id++;
}

int apfs_volume_space(const struct apfs_volume *vol, struct apfs_space *out)
{
    struct apfs_sm_counts now;
    struct apfs_edit *e;
    uint64_t others;
    uint64_t taken;
    int rc = vol == NULL || out == NULL || vol->edit == NULL ? APFS_ERR_INVAL : APFS_ERR_OK;

    if (rc != APFS_ERR_OK)
        return rc;
    e = vol->edit;
    rc = apfs_spaceman_counts(apfs_writer_spaceman(e->c->w), &now);
    if (rc != APFS_ERR_OK)
        return rc;
    others = others_reserve(e);
    taken = others + e->c->reserved + e->c->hold;
    out->blocks = vol->block_count - (others < vol->block_count ? others : 0);
    out->free = now.content_free + now.main_queue_blocks;
    out->free = out->free > taken ? out->free - taken : 0;
    out->used = vol->info.alloc_count + tree_nodes(e) - e->tree_nodes;
    if (vol->info.quota_count != 0) {
        const uint64_t used = out->used + e->reserved;
        const uint64_t left = vol->info.quota_count > used ? vol->info.quota_count - used : 0;

        out->blocks = vol->info.quota_count;
        out->free = out->free < left ? out->free : left;
    }
    return APFS_ERR_OK;
}

int apfs_volume_reserve(struct apfs_volume *vol, uint64_t blocks)
{
    struct apfs_space s;
    struct apfs_edit *e;
    int rc = apfs_edit_of(vol, &e);

    if (rc == APFS_ERR_OK)
        rc = apfs_volume_space(vol, &s);
    if (rc != APFS_ERR_OK)
        return rc;
    if (blocks > s.free)
        return APFS_ERR_NOSPACE;
    /* The space that programs are told of is without what the trees may need. */
    e->reserved += blocks;
    e->c->reserved += blocks;
    if (promised(e->c) - e->c->reserved <= s.free - blocks)
        return APFS_ERR_OK;
    apfs_volume_unreserve(vol, blocks);
    return APFS_ERR_NOSPACE;
}

int apfs_container_promises(const struct apfs_container *c)
{
    return c->reserved != 0;
}

void apfs_volume_unreserve(struct apfs_volume *vol, uint64_t blocks)
{
    struct apfs_edit *e = vol->edit;

    if (blocks > e->reserved)
        blocks = e->reserved;
    e->reserved -= blocks;
    e->c->reserved -= blocks;
}

/* ---- volumes ---- */

int apfs_edit_of(const struct apfs_volume *vol, struct apfs_edit **e)
{
    if (vol == NULL || vol->edit == NULL)
        return APFS_ERR_INVAL;
    *e = vol->edit;
    return (*e)->c->error;
}

static int read_superblock(struct apfs_container *c, struct apfs_edit *e, uint64_t fs_oid)
{
    struct apfs_host *host = apfs_cache_host(c->cache);
    struct apfs_omap_val val;
    int rc = apfs_omap_lookup(apfs_writer_omap(c->w), fs_oid, UINT64_MAX, &val);

    if (rc == APFS_ERR_OK && host->read_blocks(host->dev, val.ov_paddr, 1, e->sb) != 0)
        rc = APFS_ERR_IO;
    return rc != APFS_ERR_OK ? rc : apfs_obj_verify(e->sb, host->block_size);
}

/* apfs_volume_open has looked at what a reader needs. */
static int can_write(const uint8_t *sb)
{
    const uint64_t incompatible = apfs_le64(sb + V(apfs_incompatible_features));

    return apfs_le64(sb + V(apfs_readonly_compatible_features)) == 0 &&
           (incompatible & ~(uint64_t)(APFS_INCOMPAT_CASE_INSENSITIVE |
                                       APFS_INCOMPAT_NORMALIZATION_INSENSITIVE)) == 0 &&
           (apfs_le64(sb + V(apfs_features)) & FEATURE_HARDLINK_MAP) != 0 &&
           apfs_le64(sb + V(apfs_fs_flags)) == APFS_FS_UNENCRYPTED &&
           apfs_le64(sb + V(apfs_num_snapshots)) == 0 &&
           apfs_le64(sb + V(apfs_revert_to_xid)) == 0 &&
           apfs_le64(sb + V(apfs_revert_to_sblock_oid)) == 0 &&
           apfs_le64(sb + V(apfs_root_to_xid)) == 0 && apfs_le64(sb + V(apfs_er_state_oid)) == 0 &&
           apfs_le64(sb + V(apfs_integrity_meta_oid)) == 0 &&
           apfs_le64(sb + V(apfs_fext_tree_oid)) == 0 &&
           apfs_le32(sb + V(apfs_root_tree_type)) == (APFS_OBJ_VIRTUAL | APFS_TYPE_BTREE) &&
           apfs_le32(sb + V(apfs_extentref_tree_type)) == (APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE);
}

/* Every extent belongs to one stream of this volume, which is all that is known here. */
static int extent_is_plain(const struct apfs_btree_entry *r, void *arg)
{
    const struct apfs_volume *vol = arg;
    uint64_t paddr;
    uint64_t count;

    if (r->key_len != 8 || r->val_len != 20 || r->val == NULL)
        return APFS_ERR_CORRUPT;
    paddr = apfs_jkey_id(apfs_le64(r->key));
    count = apfs_jkey_id(apfs_le64(r->val));
    if (apfs_jkey_type(apfs_le64(r->key)) != APFS_EXTENT || count == 0 ||
        count > vol->block_count || paddr > vol->block_count - count)
        return APFS_ERR_CORRUPT;
    if (apfs_jkey_type(apfs_le64(r->val)) != EXTENT_NEW || apfs_le32(r->val + 16) != 1)
        return APFS_ERR_UNSUPPORTED;
    return 0;
}

static void edit_free(struct apfs_edit *e)
{
    const struct apfs_host *host = e->c->device;
    const uint32_t bs = host->block_size;

    if (e->sb != NULL)
        host->free(e->sb, bs);
    if (e->val != NULL)
        host->free(e->val, bs);
    if (e->data != NULL)
        host->free(e->data, bs);
    host->free(e, sizeof(*e));
}

int apfs_volume_attach(struct apfs_container *c, uint64_t fs_oid, struct apfs_volume *vol)
{
    struct apfs_volume_survey survey;
    struct apfs_host *host;
    struct apfs_edit *e;
    uint32_t bs;
    int rc;

    if (c == NULL || vol == NULL)
        return APFS_ERR_INVAL;
    if (c->error != APFS_ERR_OK)
        return c->error;
    /* The volume is read as the last checkpoint has it. */
    if (apfs_container_changed(c))
        return APFS_ERR_AGAIN;
    for (e = c->volumes; e != NULL; e = e->next) {
        if (e->vol->fs_oid == fs_oid)
            return APFS_ERR_INVAL;
    }
    if (c->txn != NULL)
        apfs_txn_abort(c->txn);
    c->txn = NULL;
    host = apfs_cache_host(c->cache);
    bs = host->block_size;
    e = c->device->alloc(sizeof(*e));
    if (e == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(e, sizeof(*e));
    apfs_zero(vol, sizeof(*vol));
    e->c = c;
    e->tails = c->tails;
    e->vol = vol;
    e->sb = c->device->alloc(bs);
    e->val = c->device->alloc(bs);
    e->data = c->device->alloc(bs);
    if (e->sb == NULL || e->val == NULL || e->data == NULL) {
        edit_free(e);
        return APFS_ERR_NOMEM;
    }
    rc = read_superblock(c, e, fs_oid);
    if (rc == APFS_ERR_OK)
        rc = apfs_volume_open(host, apfs_writer_nx(c->w), fs_oid, vol);
    if (rc != APFS_ERR_OK) {
        edit_free(e);
        return rc;
    }
    vol->contents = c->device;
    if (!can_write(e->sb) || vol->omap.snap_count != 0)
        rc = APFS_ERR_UNSUPPORTED;
    if (rc == APFS_ERR_OK)
        rc = apfs_btree_open(host, bs, vol->block_count,
                             apfs_le64(e->sb + V(apfs_extentref_tree_oid)), APFS_TYPE_BLOCKREFTREE,
                             &e->extents);
    e->extents.max_xid = vol->xid;
    if (rc == APFS_ERR_OK)
        rc = apfs_volume_survey(vol, &survey);
    if (rc == APFS_ERR_OK && (survey.clones != 0 || survey.others != 0))
        rc = APFS_ERR_UNSUPPORTED;
    if (rc == APFS_ERR_OK)
        rc = apfs_btree_walk(&e->extents, extent_is_plain, vol);
    if (rc != APFS_ERR_OK) {
        apfs_volume_close(vol);
        edit_free(e);
        return rc;
    }
    e->next_id = apfs_le64(e->sb + V(apfs_next_obj_id));
    e->time = vol->info.modified_time;
    e->tree_nodes = tree_nodes(e);
    e->next = c->volumes;
    c->volumes = e;
    c->count++;
    vol->edit = e;
    return APFS_ERR_OK;
}

/* The newest entry comes first. It is renewed when it is ours already. */
static void sign(struct apfs_edit *e, uint64_t time)
{
    uint8_t *list = e->sb + V(apfs_modified_by);
    uint32_t same = 0;
    uint32_t i;

    while (same < APFS_MODIFIED_NAMELEN && list[same] == (uint8_t)e->c->name[same])
        same++;
    if (same < APFS_MODIFIED_NAMELEN) {
        for (i = (MODIFIED_ENTRIES - 1u) * MODIFIED_ENTRY; i-- > 0;)
            list[i + MODIFIED_ENTRY] = list[i];
        apfs_copy(list, e->c->name, APFS_MODIFIED_NAMELEN);
    }
    apfs_put_le64(list + APFS_MODIFIED_NAMELEN, time);
    apfs_put_le64(list + APFS_MODIFIED_NAMELEN + 8u, apfs_txn_xid(e->c->txn));
}

int apfs_volume_rest(struct apfs_volume *vol, uint64_t time)
{
    struct apfs_container *c;
    struct apfs_edit *e;
    int rc;

    if (vol == NULL || vol->edit == NULL)
        return APFS_ERR_INVAL;
    e = vol->edit;
    c = e->c;
    rc = c->error;
    if (rc == APFS_ERR_OK && e->touched) {
        rc = txn_open(c);
        if (rc == APFS_ERR_OK) {
            sign(e, time);
            apfs_put_le64(e->sb + V(apfs_unmount_time), time);
            e->time = time;
            e->changed = 1;
            rc = apfs_container_commit(c);
        }
        if (rc == APFS_ERR_OK)
            rc = apfs_writer_write_block0(c->w);
        c->error = rc;
        e->touched = 0;
    }
    /* An open transaction knows the volume's object map, so it ends here. */
    if (rc == APFS_ERR_OK && c->txn != NULL)
        rc = apfs_container_commit(c);
    return rc;
}

int apfs_volume_detach(struct apfs_volume *vol, uint64_t time)
{
    struct apfs_container *c;
    struct apfs_edit **p;
    struct apfs_edit *e;
    int rc;

    if (vol == NULL || vol->edit == NULL)
        return APFS_ERR_INVAL;
    e = vol->edit;
    c = e->c;
    rc = apfs_volume_rest(vol, time);
    if (c->txn != NULL)
        apfs_txn_abort(c->txn);
    c->txn = NULL;
    apfs_volume_unreserve(vol, e->reserved);
    for (p = &c->volumes; *p != e; p = &(*p)->next)
        ;
    *p = e->next;
    c->count--;
    vol->edit = NULL;
    apfs_volume_close(vol);
    edit_free(e);
    return rc;
}

int apfs_volume_set_name(struct apfs_volume *vol, const char *name, uint64_t time)
{
    const struct need need = {0};
    struct apfs_edit *e;
    uint32_t len = 0;
    uint32_t hash;
    uint32_t i;
    int rc = apfs_edit_of(vol, &e);

    if (rc != APFS_ERR_OK)
        return rc;
    while (len < sizeof(vol->info.name) && name[len] != '\0')
        len++;
    if (len == 0 || len == sizeof(vol->info.name))
        return len == 0 ? APFS_ERR_INVAL : APFS_ERR_NAMETOOLONG;
    rc = apfs_name_hash_utf8((const uint8_t *)name, len, 0, &hash);
    if (rc == APFS_ERR_OK)
        rc = apfs_edit_begin(e, &need);
    if (rc != APFS_ERR_OK)
        return rc;
    for (i = 0; i < sizeof(vol->info.name); i++) {
        vol->info.name[i] = i < len ? name[i] : '\0';
        e->sb[V(apfs_volname) + i] = (uint8_t)vol->info.name[i];
    }
    return apfs_edit_end(e, APFS_ERR_OK, time);
}
