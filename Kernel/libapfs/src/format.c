/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/format.h>

#include "mem.h"

#define CHECKPOINTS 4u       /* that the two rings have room for */
#define VOLUME_TREES 8u      /* structures of a volume that a checkpoint may have to hold */
#define NEW_VOLUME_BLOCKS 5u /* the object map, its tree, and the three trees of the volume */
#define VOLUME_NODES 8u      /* the most blocks of one of them */
#define VOLUME_BYTES (512ull << 20) /* one volume for each */
#define SMALLEST_BYTES (1ull << 20)

#define ROOT_PARENT 1u
#define ROOT_INODE 2u
#define PRIVATE_INODE 3u
#define FIRST_INODE 16u
/* A system volume numbers its own files from here on, beside those of its data volume (K.9). */
#define SYSTEM_FIRST_INODE 0x0fffffff00000010ull
#define ROLE_SYSTEM 0x1u
#define FEATURE_HARDLINK_MAP 0x2u
#define FEATURE_SYSTEM_INODES 0x10u
#define FIRST_DOCUMENT 3u
#define INODE_NO_RSRC_FORK 0x8000u
#define FIELD_NAME 4u
#define FIELD_DO_NOT_COPY 2u
#define MODE_DIRECTORY 0040000u
#define TYPE_DIRECTORY 4u

#define V(field) offsetof(struct apfs_apfs_superblock, field)
#define I(field) offsetof(struct apfs_inode_val, field)

int apfs_container_layout(uint32_t block_size, uint64_t blocks, struct apfs_container_layout *out)
{
    struct apfs_sm_geom g;
    uint64_t volumes;
    uint32_t most;
    uint32_t objects;
    int rc;

    if (out == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_sm_geometry(block_size, blocks, &g);
    if (rc != APFS_ERR_OK)
        return rc;
    if (blocks < SMALLEST_BYTES / block_size || blocks > UINT64_MAX / block_size)
        return APFS_ERR_INVAL;
    volumes = (blocks + VOLUME_BYTES / block_size - 1u) / (VOLUME_BYTES / block_size);
    out->max_volumes =
        volumes < APFS_NX_MAX_FILE_SYSTEMS ? (uint32_t)volumes : APFS_NX_MAX_FILE_SYSTEMS;
    out->volume_nodes = g.main_node_limit < VOLUME_NODES ? g.main_node_limit : VOLUME_NODES;
    /* The superblock, the space manager and the reaper, the queues, and the volumes' own. */
    objects = 3u + g.main_node_limit + g.pool_node_limit +
              VOLUME_TREES * out->volume_nodes * out->max_volumes;
    most = (block_size - (uint32_t)sizeof(struct apfs_checkpoint_map_phys)) /
           (uint32_t)sizeof(struct apfs_checkpoint_mapping);
    out->data_blocks = CHECKPOINTS * objects;
    out->desc_blocks = CHECKPOINTS * ((objects + most - 1u) / most + 1u);
    return APFS_ERR_OK;
}

/* ---- records ---- */

static uint32_t text_length(const char *s, uint32_t most)
{
    uint32_t n = 0;

    while (n < most && s[n] != '\0')
        n++;
    return n;
}

static int compare_u32(uint32_t a, uint32_t b)
{
    return a < b ? -1 : a > b;
}

/* Enough of the order of file-system records for those of a new volume. */
static int record_order(const uint8_t *a, uint32_t a_len, const void *target, uint32_t b_len)
{
    const uint8_t *b = target;
    const uint64_t x = apfs_le64(a);
    const uint64_t y = apfs_le64(b);

    if (apfs_jkey_id(x) != apfs_jkey_id(y))
        return apfs_jkey_id(x) < apfs_jkey_id(y) ? -1 : 1;
    if (x != y)
        return x < y ? -1 : 1;
    if (a_len < 12u || b_len < 12u)
        return compare_u32(a_len, b_len);
    return compare_u32(apfs_le32(a + 8), apfs_le32(b + 8));
}

static uint64_t record_key(uint64_t id, uint64_t type)
{
    return id | type << APFS_JKEY_TYPE_SHIFT;
}

static int add_directory(struct apfs_btree *tree, const struct apfs_btree_txn *nodes,
                         const struct apfs_volume_options *o, uint64_t id, const char *name)
{
    const uint32_t name_len = text_length(name, 64u) + 1u;
    const int root = id == ROOT_INODE;
    uint8_t key[8 + 4 + 64];
    uint8_t val[sizeof(struct apfs_inode_val) + 8 + 64];
    uint32_t hash;
    uint32_t len = sizeof(struct apfs_inode_val);
    int rc = apfs_name_hash_utf8((const uint8_t *)name, name_len - 1u, !o->case_sensitive, &hash);

    if (rc != APFS_ERR_OK)
        return rc;
    apfs_put_le64(key, record_key(ROOT_PARENT, APFS_DIR_REC));
    apfs_put_le32(key + 8, name_len | hash << APFS_DREC_HASH_SHIFT);
    apfs_copy(key + 12, name, name_len);
    apfs_put_le64(val, id);
    apfs_put_le64(val + 8, o->time);
    apfs_put_le16(val + 16, TYPE_DIRECTORY);
    rc = apfs_btree_insert(tree, nodes, record_order, key, 12u + name_len, val, 18u, 0);
    if (rc != APFS_ERR_OK)
        return rc;

    apfs_zero(val, sizeof(val));
    apfs_put_le64(val + I(parent_id), ROOT_PARENT);
    apfs_put_le64(val + I(private_id), id);
    apfs_put_le64(val + I(create_time), o->time);
    apfs_put_le64(val + I(mod_time), o->time);
    apfs_put_le64(val + I(change_time), o->time);
    apfs_put_le64(val + I(access_time), o->time);
    apfs_put_le64(val + I(internal_flags), INODE_NO_RSRC_FORK);
    apfs_put_le32(val + I(write_generation_counter), 1u);
    if (root) {
        apfs_put_le32(val + I(owner), o->owner);
        apfs_put_le32(val + I(group), o->group);
    }
    apfs_put_le16(val + I(mode), (uint16_t)(MODE_DIRECTORY | (root ? o->mode & 07777u : 0700u)));
    /* One extended field, the name, filled up to 8 bytes. */
    apfs_put_le16(val + len, 1u);
    apfs_put_le16(val + len + 2, (uint16_t)((name_len + 7u) & ~7u));
    val[len + 4] = FIELD_NAME;
    val[len + 5] = FIELD_DO_NOT_COPY;
    apfs_put_le16(val + len + 6, (uint16_t)name_len);
    apfs_copy(val + len + 8, name, name_len);
    len += 8u + ((name_len + 7u) & ~7u);
    apfs_put_le64(key, record_key(id, APFS_INODE));
    return apfs_btree_insert(tree, nodes, record_order, key, 8u, val, len, 0);
}

/* ---- a volume ---- */

struct new_volume {
    struct apfs_omap omap;
    uint64_t root_oid;
    uint64_t extents;
    uint64_t snapshots;
};

static int make_trees(struct apfs_txn *t, struct apfs_host *host, uint32_t bs,
                      const struct apfs_volume_options *o, struct new_volume *v)
{
    const struct apfs_btree_txn *phys = apfs_txn_physical(t);
    struct apfs_txn_virtual files;
    struct apfs_btree tree;
    int rc = apfs_omap_create(host, bs, 0, phys, &v->omap);

    if (rc == APFS_ERR_OK)
        rc = apfs_txn_new_oid(t, &v->root_oid);
    if (rc == APFS_ERR_OK)
        rc = apfs_txn_virtual_init(&files, t, &v->omap);
    if (rc == APFS_ERR_OK)
        rc = apfs_btree_create(host, bs, APFS_OBJ_VIRTUAL, APFS_TYPE_FSTREE,
                               APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_KV_NONALIGNED, 0, 0,
                               v->root_oid, &files.nodes, &tree);
    if (rc != APFS_ERR_OK)
        return rc;
    tree.resolve = apfs_txn_virtual_resolve;
    tree.resolve_ctx = &files;
    rc = add_directory(&tree, &files.nodes, o, ROOT_INODE, "root");
    if (rc == APFS_ERR_OK)
        rc = add_directory(&tree, &files.nodes, o, PRIVATE_INODE, "private-dir");
    if (rc == APFS_ERR_OK)
        rc = apfs_btree_create(host, bs, APFS_OBJ_PHYSICAL, APFS_TYPE_BLOCKREFTREE,
                               APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_PHYSICAL |
                                   APFS_BTREE_KV_NONALIGNED,
                               0, 0, 0, phys, &tree);
    v->extents = tree.root_paddr;
    if (rc == APFS_ERR_OK)
        rc = apfs_btree_create(host, bs, APFS_OBJ_PHYSICAL, APFS_TYPE_SNAPMETATREE,
                               APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_PHYSICAL |
                                   APFS_BTREE_KV_NONALIGNED,
                               0, 0, 0, phys, &tree);
    v->snapshots = tree.root_paddr;
    if (rc == APFS_ERR_OK)
        rc = apfs_omap_write_phys(&v->omap, phys, &v->omap.oid);
    return rc;
}

static void put_superblock(uint8_t *b, uint32_t bs, const struct apfs_volume_options *o,
                           const struct new_volume *v, uint64_t oid, uint64_t xid, uint32_t index)
{
    /* wrapped_meta_crypto_state_t of a volume without protection: version 5 of the structure, the
       class 6, and the version of the system that Apple's own images have. */
    static const uint8_t no_protection[20] = {5, 0, 0, 0,    0, 0,    0,    0, 6,
                                              0, 0, 0, 0x7d, 0, 0x44, 0x19, 1};
    const int system = (o->role & ROLE_SYSTEM) != 0;

    apfs_zero(b, bs);
    apfs_put_le64(b + 8, oid);
    apfs_put_le64(b + 16, xid);
    apfs_put_le32(b + 24, APFS_OBJ_VIRTUAL | APFS_TYPE_FS);
    apfs_put_le32(b + V(apfs_magic), APFS_FS_MAGIC_DISK);
    apfs_put_le32(b + V(apfs_fs_index), index);
    apfs_put_le64(b + V(apfs_features),
                  FEATURE_HARDLINK_MAP | (system ? FEATURE_SYSTEM_INODES : 0u));
    apfs_put_le64(b + V(apfs_incompatible_features), o->case_sensitive
                                                         ? APFS_INCOMPAT_NORMALIZATION_INSENSITIVE
                                                         : APFS_INCOMPAT_CASE_INSENSITIVE);
    apfs_put_le64(b + V(apfs_fs_reserve_block_count), o->reserve);
    apfs_put_le64(b + V(apfs_fs_quota_block_count), o->quota);
    apfs_put_le64(b + V(apfs_fs_alloc_count), NEW_VOLUME_BLOCKS);
    apfs_copy(b + V(apfs_meta_crypto), no_protection, sizeof(no_protection));
    apfs_put_le32(b + V(apfs_root_tree_type), APFS_OBJ_VIRTUAL | APFS_TYPE_BTREE);
    apfs_put_le32(b + V(apfs_extentref_tree_type), APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE);
    apfs_put_le32(b + V(apfs_snap_meta_tree_type), APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE);
    apfs_put_le64(b + V(apfs_omap_oid), v->omap.oid);
    apfs_put_le64(b + V(apfs_root_tree_oid), v->root_oid);
    apfs_put_le64(b + V(apfs_extentref_tree_oid), v->extents);
    apfs_put_le64(b + V(apfs_snap_meta_tree_oid), v->snapshots);
    apfs_put_le64(b + V(apfs_next_obj_id), system ? SYSTEM_FIRST_INODE : FIRST_INODE);
    apfs_copy(b + V(apfs_vol_uuid), o->uuid, sizeof(o->uuid));
    apfs_put_le64(b + V(apfs_last_mod_time), o->time);
    apfs_put_le64(b + V(apfs_fs_flags), APFS_FS_UNENCRYPTED);
    apfs_copy(b + V(apfs_formatted_by), o->formatted_by,
              text_length(o->formatted_by, APFS_MODIFIED_NAMELEN - 1u));
    apfs_put_le64(b + V(apfs_formatted_by) + APFS_MODIFIED_NAMELEN, o->time);
    apfs_put_le64(b + V(apfs_formatted_by) + APFS_MODIFIED_NAMELEN + 8u, xid);
    apfs_copy(b + V(apfs_volname), o->name, text_length(o->name, APFS_VOLUME_NAME_BYTES - 1u));
    apfs_put_le32(b + V(apfs_next_doc_id), FIRST_DOCUMENT);
    apfs_put_le16(b + V(apfs_role), o->role);
    apfs_put_le64(b, apfs_fletcher64(b, bs));
}

int apfs_volume_create(struct apfs_txn *t, const struct apfs_volume_options *o, uint32_t *index)
{
    struct apfs_host *host = apfs_txn_host(t);
    struct new_volume v;
    uint64_t oid = 0;
    uint32_t bs;
    uint32_t len;
    uint8_t *b;
    int rc;

    if (host == NULL || o == NULL || index == NULL || o->name == NULL || o->formatted_by == NULL)
        return APFS_ERR_INVAL;
    len = text_length(o->name, APFS_VOLUME_NAME_BYTES);
    if (len == 0 || len == APFS_VOLUME_NAME_BYTES)
        return len == 0 ? APFS_ERR_INVAL : APFS_ERR_NAMETOOLONG;
    if (o->quota != 0 && o->reserve > o->quota)
        return APFS_ERR_INVAL;
    bs = host->block_size;
    b = host->alloc(bs);
    if (b == NULL)
        return APFS_ERR_NOMEM;
    apfs_zero(&v, sizeof(v));
    rc = apfs_txn_new_oid(t, &oid);
    if (rc == APFS_ERR_OK)
        rc = apfs_txn_add_volume(t, oid, o->reserve, NEW_VOLUME_BLOCKS, index);
    if (rc == APFS_ERR_OK)
        rc = make_trees(t, host, bs, o, &v);
    if (rc == APFS_ERR_OK) {
        put_superblock(b, bs, o, &v, oid, apfs_txn_xid(t), *index);
        rc = apfs_txn_set_object(t, oid, bs, b, NULL);
    }
    host->free(b, bs);
    return rc;
}
