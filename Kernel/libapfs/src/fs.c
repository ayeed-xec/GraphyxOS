/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/fs.h>
#include <apfs/hash.h>
#include <apfs/inflate.h>
#include <apfs/lzfse.h>
#include <apfs/lzvn.h>

#define APFS_DECMPFS_CHUNK 65536u
#define APFS_DECMPFS_MAX_CHUNK_IN (2u * APFS_DECMPFS_CHUNK)

struct inode_slot {
    uint64_t ino;
    struct apfs_file_info info;
    int valid;
};

struct apfs_inode_cache {
    struct apfs_host *host;
    uint64_t fs_oid;
    uint64_t xid;
    struct inode_slot slot[APFS_INODE_CACHE_SLOTS];
};

struct chunk_slot {
    uint64_t fs_oid;
    uint64_t xid;
    uint64_t ino;
    uint64_t index;
    uint64_t len;
    int valid;
};

struct apfs_chunk_cache {
    struct apfs_host *host;
    uint32_t next;
    struct chunk_slot slot[APFS_CHUNK_CACHE_SLOTS];
    uint8_t data[APFS_CHUNK_CACHE_SLOTS][APFS_DECMPFS_CHUNK];
};

static size_t block_cache_bytes(uint32_t slots, uint32_t block_size);
static void block_cache_free(struct apfs_block_cache *c);
static struct apfs_block_cache *block_cache_new(struct apfs_host *host, uint32_t slots,
                                                uint32_t block_size);

struct walk_ctx {
    struct apfs_volume *vol;
    int (*cb)(const struct apfs_volume_entry *e, void *arg);
    void *arg;
};

static int fs_walk_leaf(const struct apfs_btree_entry *e, void *arg)
{
    struct walk_ctx *ctx = arg;
    struct apfs_volume_entry ve;
    uint64_t hdr;

    if (e->key_len < 8 || e->val_len == 0)
        return APFS_ERR_CORRUPT;
    hdr = apfs_le64(e->key);
    ve.obj_id = apfs_jkey_id(hdr);
    ve.type = (uint32_t)apfs_jkey_type(hdr);
    ve.key = e->key;
    ve.key_len = e->key_len;
    ve.val = e->val;
    ve.val_len = e->val_len;
    return ctx->cb(&ve, ctx->arg);
}

static int fs_resolve(const struct apfs_btree *tree, uint64_t oid, uint64_t *paddr)
{
    const struct apfs_volume *vol =
        (const struct apfs_volume *)(const void *)((const uint8_t *)tree -
                                                   offsetof(struct apfs_volume, tree));
    struct apfs_omap_val val;
    int err;

    err = apfs_omap_lookup(&vol->omap, oid, vol->xid, &val);
    if (err != APFS_ERR_OK)
        return err;
    if (val.ov_size != vol->block_size)
        return APFS_ERR_UNSUPPORTED;
    if (val.ov_paddr == 0 || val.ov_paddr >= vol->block_count)
        return APFS_ERR_BOUNDS;
    *paddr = val.ov_paddr;
    return APFS_ERR_OK;
}

int apfs_volume_open(struct apfs_host *host, const struct apfs_nx *nx, uint64_t fs_oid,
                     struct apfs_volume *vol)
{
    uint8_t *buf;
    uint32_t type;
    uint32_t tree_type;
    uint64_t omap_oid;
    uint64_t root_tree_oid;
    struct apfs_omap_val val;
    struct apfs_omap comap;
    uint64_t root_paddr;
    int err;
    int rc;

    if (vol == NULL || nx == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_host_check(host, 1);
    if (rc != APFS_ERR_OK)
        return rc;
    if (nx->block_size < 4096 || nx->block_size > 65536 || nx->block_count == 0 || fs_oid == 0 ||
        nx->xid == 0 || nx->omap_oid == 0 || nx->omap_oid >= nx->block_count)
        return APFS_ERR_INVAL;
    err = apfs_omap_open(host, nx->block_size, nx->block_count, nx->omap_oid, &comap);
    if (err != APFS_ERR_OK)
        return err;
    /* After a fallback, blocks of this checkpoint can hold valid objects of a later one. */
    if (comap.xid > nx->xid)
        return APFS_ERR_CORRUPT;
    comap.tree.max_xid = nx->xid;
    err = apfs_omap_lookup(&comap, fs_oid, nx->xid, &val);
    if (err != APFS_ERR_OK)
        return err;
    if (val.ov_size != nx->block_size)
        return APFS_ERR_UNSUPPORTED;
    if (val.ov_paddr == 0 || val.ov_paddr >= nx->block_count)
        return APFS_ERR_BOUNDS;
    buf = host->alloc(nx->block_size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    rc = host->read_blocks(host->dev, val.ov_paddr, 1, buf);
    if (rc != 0) {
        host->free(buf, nx->block_size);
        return APFS_ERR_IO;
    }
    err = apfs_obj_verify(buf, nx->block_size);
    if (err != APFS_ERR_OK) {
        host->free(buf, nx->block_size);
        return err;
    }
    type = apfs_le32(buf + 24);
    if ((type & APFS_OBJ_TYPE_MASK) != APFS_TYPE_FS ||
        (type & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_VIRTUAL || (type & APFS_OBJ_NOHEADER) ||
        apfs_le64(buf + 8) != fs_oid) {
        host->free(buf, nx->block_size);
        return APFS_ERR_TYPE;
    }
    if (apfs_le64(buf + 16) > nx->xid) {
        host->free(buf, nx->block_size);
        return APFS_ERR_CORRUPT;
    }
    if (apfs_le32(buf + offsetof(struct apfs_apfs_superblock, apfs_magic)) != APFS_FS_MAGIC_DISK) {
        host->free(buf, nx->block_size);
        return APFS_ERR_MAGIC;
    }
    tree_type = apfs_le32(buf + offsetof(struct apfs_apfs_superblock, apfs_root_tree_type));
    omap_oid = apfs_le64(buf + offsetof(struct apfs_apfs_superblock, apfs_omap_oid));
    root_tree_oid = apfs_le64(buf + offsetof(struct apfs_apfs_superblock, apfs_root_tree_oid));
    vol->incompat_flags = (uint32_t)apfs_le64(
        buf + offsetof(struct apfs_apfs_superblock, apfs_incompatible_features));
#define SB(f) (buf + offsetof(struct apfs_apfs_superblock, f))
    vol->info.fs_flags = apfs_le64(SB(apfs_fs_flags));
    vol->info.incompatible_features = apfs_le64(SB(apfs_incompatible_features));
    vol->info.alloc_count = apfs_le64(SB(apfs_fs_alloc_count));
    vol->info.reserve_count = apfs_le64(SB(apfs_fs_reserve_block_count));
    vol->info.quota_count = apfs_le64(SB(apfs_fs_quota_block_count));
    vol->info.files = apfs_le64(SB(apfs_num_files));
    vol->info.directories = apfs_le64(SB(apfs_num_directories));
    vol->info.symlinks = apfs_le64(SB(apfs_num_symlinks));
    vol->info.others = apfs_le64(SB(apfs_num_other_fsobjects));
    vol->info.formatted_time = apfs_le64(SB(apfs_formatted_by) + APFS_MODIFIED_NAMELEN);
    vol->info.modified_time = apfs_le64(SB(apfs_last_mod_time));
    vol->info.role = apfs_le16(SB(apfs_role));
    {
        uint32_t i;

        for (i = 0; i < sizeof(vol->info.uuid); i++)
            vol->info.uuid[i] = SB(apfs_vol_uuid)[i];
        for (i = 0; i + 1 < sizeof(vol->info.name); i++)
            vol->info.name[i] = (char)SB(apfs_volname)[i];
        vol->info.name[i] = 0;
    }
#undef SB
    host->free(buf, nx->block_size);
    /*
     * A bit nobody here knows, or one whose format the reader does not have, refuses the volume:
     * a sealed volume keeps its extents in another tree, and an encrypted one needs its keys.
     */
    if ((vol->info.incompatible_features & ~(uint64_t)APFS_INCOMPAT_READABLE) != 0 ||
        !(vol->info.fs_flags & APFS_FS_UNENCRYPTED))
        return APFS_ERR_UNSUPPORTED;
    if (omap_oid == 0 || omap_oid >= nx->block_count || root_tree_oid == 0)
        return APFS_ERR_CORRUPT;
    if ((tree_type & APFS_OBJ_TYPE_MASK) != APFS_TYPE_BTREE || (tree_type & APFS_OBJ_NOHEADER))
        return APFS_ERR_UNSUPPORTED;
    err = apfs_omap_open(host, nx->block_size, nx->block_count, omap_oid, &vol->omap);
    if (err != APFS_ERR_OK)
        return err;
    if (vol->omap.xid > nx->xid)
        return APFS_ERR_CORRUPT;
    vol->omap.tree.max_xid = nx->xid;
    if ((tree_type & APFS_OBJ_STORAGETYPE_MASK) == APFS_OBJ_VIRTUAL) {
        err = apfs_omap_lookup(&vol->omap, root_tree_oid, nx->xid, &val);
        if (err != APFS_ERR_OK)
            return err;
        if (val.ov_size != nx->block_size)
            return APFS_ERR_UNSUPPORTED;
        root_paddr = val.ov_paddr;
        if (root_paddr == 0 || root_paddr >= nx->block_count)
            return APFS_ERR_BOUNDS;
    }
    else if ((tree_type & APFS_OBJ_STORAGETYPE_MASK) == APFS_OBJ_PHYSICAL) {
        root_paddr = root_tree_oid;
        if (root_paddr >= nx->block_count)
            return APFS_ERR_BOUNDS;
    }
    else {
        return APFS_ERR_UNSUPPORTED;
    }
    if ((tree_type & APFS_OBJ_STORAGETYPE_MASK) == APFS_OBJ_VIRTUAL)
        err = apfs_btree_open_at(host, nx->block_size, nx->block_count, root_tree_oid, root_paddr,
                                 APFS_TYPE_FSTREE, &vol->tree);
    else
        err = apfs_btree_open(host, nx->block_size, nx->block_count, root_tree_oid,
                              APFS_TYPE_FSTREE, &vol->tree);
    if (err != APFS_ERR_OK)
        return err;
    if (vol->tree.fixed)
        return APFS_ERR_CORRUPT;
    vol->host = host;
    vol->contents = host;
    vol->edit = NULL;
    vol->block_size = nx->block_size;
    vol->block_count = nx->block_count;
    vol->xid = nx->xid;
    vol->fs_oid = fs_oid;
    vol->omap_oid = omap_oid;
    vol->root_tree_oid = root_tree_oid;
    vol->tree.resolve = fs_resolve;
    vol->tree.max_xid = nx->xid;
    if (host->borrow == NULL) {
        apfs_btree_cache_init(&vol->omap.tree, APFS_NODE_CACHE_SLOTS, vol->xid);
        apfs_btree_cache_init(&vol->tree, APFS_NODE_CACHE_SLOTS, vol->xid);
    }
    vol->chunks = host->alloc(sizeof(struct apfs_chunk_cache));
    if (vol->chunks != NULL) {
        uint32_t s;
        vol->chunks->host = host;
        vol->chunks->next = 0;
        for (s = 0; s < APFS_CHUNK_CACHE_SLOTS; s++)
            vol->chunks->slot[s].valid = 0;
    }
    vol->blocks = block_cache_new(host, APFS_DATA_CACHE_SLOTS, vol->block_size);
    vol->inodes = host->alloc(sizeof(struct apfs_inode_cache));
    if (vol->inodes != NULL) {
        uint32_t s;
        vol->inodes->host = host;
        vol->inodes->fs_oid = vol->fs_oid;
        vol->inodes->xid = vol->xid;
        for (s = 0; s < APFS_INODE_CACHE_SLOTS; s++)
            vol->inodes->slot[s].valid = 0;
    }
    return APFS_ERR_OK;
}

void apfs_volume_close(struct apfs_volume *vol)
{
    if (vol == NULL)
        return;
    apfs_btree_cache_free(&vol->omap.tree);
    apfs_btree_cache_free(&vol->tree);
    if (vol->chunks != NULL) {
        vol->chunks->host->free(vol->chunks, sizeof(struct apfs_chunk_cache));
        vol->chunks = NULL;
    }
    block_cache_free(vol->blocks);
    vol->blocks = NULL;
    if (vol->inodes != NULL) {
        vol->inodes->host->free(vol->inodes, sizeof(struct apfs_inode_cache));
        vol->inodes = NULL;
    }
}

int apfs_volume_walk(const struct apfs_volume *vol,
                     int (*cb)(const struct apfs_volume_entry *e, void *arg), void *arg)
{
    struct walk_ctx ctx;

    if (vol == NULL || cb == NULL || vol->host == NULL)
        return APFS_ERR_INVAL;
    ctx.vol = (struct apfs_volume *)vol;
    ctx.cb = cb;
    ctx.arg = arg;
    return apfs_btree_walk(&vol->tree, fs_walk_leaf, &ctx);
}

struct fs_key {
    uint64_t id;
    uint32_t type;
    const uint8_t *name;
    uint32_t name_len;
    uint64_t offset; /* a file extent's file offset, or a directory record's length and hash */
};

static int fs_key_cmp(const uint8_t *ek, uint32_t el, const void *target, uint32_t target_len)
{
    const struct fs_key *t = target;
    uint64_t hdr;
    uint64_t id;
    uint32_t type;

    if (target_len != sizeof(*t) || el < 8)
        return -1;
    hdr = apfs_le64(ek);
    id = apfs_jkey_id(hdr);
    type = (uint32_t)apfs_jkey_type(hdr);
    if (id != t->id)
        return id < t->id ? -1 : 1;
    if (type != t->type)
        return type < t->type ? -1 : 1;
    if (type == APFS_XATTR) {
        uint32_t nlen;
        uint32_t i;
        uint32_t n;

        if (el < 10)
            return -1;
        nlen = apfs_le16(ek + 8);
        if (10u + nlen > el)
            return -1;
        if (nlen > 0 && ek[10 + nlen - 1] == 0)
            nlen--;
        n = nlen < t->name_len ? nlen : t->name_len;
        for (i = 0; i < n; i++) {
            if (ek[10 + i] != t->name[i])
                return ek[10 + i] < t->name[i] ? -1 : 1;
        }
        if (nlen != t->name_len)
            return nlen < t->name_len ? -1 : 1;
        return 0;
    }
    if (type == APFS_DIR_REC) {
        uint64_t nlh;

        if (el < 12)
            return -1;
        nlh = apfs_le32(ek + 8);
        if (nlh != t->offset)
            return nlh < t->offset ? -1 : 1;
    }
    if (type == APFS_FILE_EXTENT || type == APFS_SIBLING_LINK) {
        uint64_t off;

        if (el < 16)
            return -1;
        off = apfs_le64(ek + 8);
        if (off != t->offset)
            return off < t->offset ? -1 : 1;
    }
    return 0;
}

#define FS_FOUND_INLINE 512u

struct fs_found {
    uint8_t *key;
    uint8_t *val;
    uint32_t cap;
    int heap;
    struct apfs_volume_entry e;
    uint8_t kbuf[FS_FOUND_INLINE];
    uint8_t vbuf[FS_FOUND_INLINE];
};

static void fs_found_free(const struct apfs_volume *vol, struct fs_found *f)
{
    if (f->heap && f->key != NULL)
        vol->host->free(f->key, f->cap);
    if (f->heap && f->val != NULL)
        vol->host->free(f->val, f->cap);
    f->key = NULL;
    f->val = NULL;
    f->heap = 0;
}

static int fs_find(const struct apfs_volume *vol, const struct fs_key *k, struct fs_found *f)
{
    struct apfs_btree_match m;
    int rc;

    f->heap = 0;
    f->cap = FS_FOUND_INLINE;
    f->key = f->kbuf;
    f->val = f->vbuf;
    m.key = f->key;
    m.key_cap = f->cap;
    m.key_len = 0;
    m.val = f->val;
    m.val_cap = f->cap;
    m.val_len = 0;
    rc = apfs_btree_find_le(&vol->tree, fs_key_cmp, k, (uint32_t)sizeof(*k), &m);
    if (rc == APFS_ERR_OVERFLOW) {
        f->heap = 1;
        f->cap = vol->tree.node_size;
        f->key = vol->host->alloc(f->cap);
        f->val = vol->host->alloc(f->cap);
        if (f->key == NULL || f->val == NULL) {
            fs_found_free(vol, f);
            return APFS_ERR_NOMEM;
        }
        m.key = f->key;
        m.key_cap = f->cap;
        m.key_len = 0;
        m.val = f->val;
        m.val_cap = f->cap;
        m.val_len = 0;
        rc = apfs_btree_find_le(&vol->tree, fs_key_cmp, k, (uint32_t)sizeof(*k), &m);
    }
    if (rc != APFS_ERR_OK) {
        fs_found_free(vol, f);
        return rc;
    }
    if (m.key_len < 8) {
        fs_found_free(vol, f);
        return APFS_ERR_CORRUPT;
    }
    f->e.obj_id = apfs_jkey_id(apfs_le64(f->key));
    f->e.type = (uint32_t)apfs_jkey_type(apfs_le64(f->key));
    f->e.key = f->key;
    f->e.key_len = m.key_len;
    f->e.val = f->val;
    f->e.val_len = m.val_len;
    return APFS_ERR_OK;
}

/* The records from the first one that is not below the key; the callback ends the walk. */
static int fs_walk_from(const struct apfs_volume *vol, const struct fs_key *k,
                        int (*cb)(const struct apfs_volume_entry *e, void *arg), void *arg)
{
    struct walk_ctx ctx;

    ctx.vol = (struct apfs_volume *)vol;
    ctx.cb = cb;
    ctx.arg = arg;
    return apfs_btree_walk_from(&vol->tree, fs_key_cmp, k, (uint32_t)sizeof(*k), fs_walk_leaf,
                                &ctx);
}

#define APFS_XF_TYPE_LINK 1u /* of a directory entry */

struct lookup_ctx {
    uint64_t dir_id;
    const uint8_t *name;
    size_t name_len;
    uint32_t hash;
    int case_insensitive;
    int found;
    struct apfs_drec drec;
    uint8_t *stored;
    size_t stored_cap;
};

static int xfield_find(const uint8_t *val, uint32_t val_len, uint32_t base, uint8_t want,
                       const uint8_t **data, uint32_t *size);

/* A name is a part of a path: with a '/' or a NUL in it, it would be read as another. */
static int name_sound(const uint8_t *name, uint32_t len)
{
    uint32_t i;

    for (i = 0; i < len; i++) {
        if (name[i] == '/' || name[i] == 0)
            return 0;
    }
    return 1;
}

/* Parses a directory record; the name comes back without its NUL. */
static int drec_parse(const struct apfs_volume_entry *e, struct apfs_drec *drec, uint32_t *nlh_out,
                      const uint8_t **name)
{
    uint32_t nlh;
    uint32_t nlen;

    if (e->key_len < 12 || e->val_len < sizeof(struct apfs_drec_val))
        return APFS_ERR_CORRUPT;
    nlh = apfs_le32(e->key + 8);
    nlen = nlh & APFS_DREC_LEN_MASK;
    if (nlen < 2 || nlen > e->key_len - 12 || e->key[12 + nlen - 1] != 0)
        return APFS_ERR_CORRUPT;
    if (!name_sound(e->key + 12, nlen - 1))
        return APFS_ERR_CORRUPT;
    drec->file_id = apfs_le64(e->val + offsetof(struct apfs_drec_val, file_id));
    drec->date_added = apfs_le64(e->val + offsetof(struct apfs_drec_val, date_added));
    drec->flags = apfs_le16(e->val + offsetof(struct apfs_drec_val, flags));
    drec->name_hash = nlh >> APFS_DREC_HASH_SHIFT;
    drec->name_len = nlen - 1;
    drec->next = 0;
    drec->link = 0;
    *nlh_out = nlh;
    *name = e->key + 12;
    return APFS_ERR_OK;
}

static int fs_lookup_entry(const struct apfs_volume_entry *e, void *arg)
{
    struct lookup_ctx *ctx = arg;
    struct apfs_drec drec;
    const uint8_t *name;
    const uint8_t *link;
    uint32_t size;
    uint32_t nlh;
    int err;

    if (e->type != APFS_DIR_REC || e->obj_id != ctx->dir_id)
        return 1;
    err = drec_parse(e, &drec, &nlh, &name);
    if (err != APFS_ERR_OK)
        return err;
    if (drec.name_hash != ctx->hash)
        return 1;
    if (!apfs_name_equal(name, drec.name_len, ctx->name, ctx->name_len, ctx->case_insensitive))
        return 0;
    if (ctx->stored != NULL) {
        uint32_t i;

        if (drec.name_len > ctx->stored_cap)
            return APFS_ERR_OVERFLOW;
        for (i = 0; i < drec.name_len; i++)
            ctx->stored[i] = name[i];
    }
    /* With damage there the name still leads to its file. */
    if (xfield_find(e->val, e->val_len, (uint32_t)sizeof(struct apfs_drec_val), APFS_XF_TYPE_LINK,
                    &link, &size) == APFS_ERR_OK &&
        size == 8)
        drec.link = apfs_le64(link);
    ctx->drec = drec;
    ctx->found = 1;
    return 1;
}

int apfs_volume_lookup(const struct apfs_volume *vol, uint64_t dir_id, const uint8_t *name,
                       size_t name_len, struct apfs_drec *out)
{
    return apfs_volume_lookup_name(vol, dir_id, name, name_len, out, NULL, 0);
}

int apfs_volume_lookup_name(const struct apfs_volume *vol, uint64_t dir_id, const uint8_t *name,
                            size_t name_len, struct apfs_drec *out, uint8_t *stored,
                            size_t stored_cap)
{
    struct lookup_ctx ctx;
    struct fs_key k;
    int rc;

    if (vol == NULL || vol->host == NULL || name == NULL || name_len == 0 || out == NULL ||
        dir_id == 0)
        return APFS_ERR_INVAL;
    if (name_len >= APFS_DREC_LEN_MASK)
        return APFS_ERR_INVAL;
    ctx.dir_id = dir_id;
    ctx.name = name;
    ctx.name_len = name_len;
    ctx.case_insensitive = (vol->incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0;
    ctx.found = 0;
    ctx.stored = stored;
    ctx.stored_cap = stored_cap;
    rc = apfs_name_hash_utf8(name, name_len, ctx.case_insensitive, &ctx.hash);
    if (rc != APFS_ERR_OK)
        return rc;
    k.id = dir_id;
    k.type = APFS_DIR_REC;
    k.name = NULL;
    k.name_len = 0;
    k.offset = (uint64_t)ctx.hash << APFS_DREC_HASH_SHIFT;
    rc = fs_walk_from(vol, &k, fs_lookup_entry, &ctx);
    if (rc < 0)
        return rc;
    if (!ctx.found)
        return APFS_ERR_NOTFOUND;
    *out = ctx.drec;
    return APFS_ERR_OK;
}

#define APFS_FILE_EXTENT_LEN_MASK 0x00ffffffffffffffull
#define APFS_XF_TYPE_NAME 4u /* of an inode */
#define APFS_XF_TYPE_DSTREAM 8u
#define APFS_XF_TYPE_SPARSE_BYTES 13u
#define APFS_XF_TYPE_RDEV 14u

/*
 * A directory position is the record's length-and-hash word, then a count among records that share
 * it: it names a place in the order on disk, so it stays good while the directory is not read.
 */
#define READDIR_DUP_BITS 16

struct readdir_ctx {
    uint64_t dir_id;
    uint64_t from;
    uint64_t next;
    uint32_t nlh;
    uint32_t dup;
    int any;
    apfs_dir_entry_cb cb;
    void *arg;
};

static int fs_readdir_entry(const struct apfs_volume_entry *e, void *arg)
{
    struct readdir_ctx *ctx = arg;
    struct apfs_drec drec;
    const uint8_t *name;
    uint32_t nlh;
    uint64_t at;
    int rc;

    if (e->type != APFS_DIR_REC || e->obj_id != ctx->dir_id)
        return 1;
    rc = drec_parse(e, &drec, &nlh, &name);
    if (rc != APFS_ERR_OK)
        return rc;
    ctx->dup = ctx->any && nlh == ctx->nlh ? ctx->dup + 1 : 0;
    if (ctx->dup >> READDIR_DUP_BITS)
        return APFS_ERR_CORRUPT;
    ctx->any = 1;
    ctx->nlh = nlh;
    at = ((uint64_t)nlh << READDIR_DUP_BITS) | ctx->dup;
    if (at < ctx->from)
        return 0;
    drec.next = at + 1;
    rc = ctx->cb(name, drec.name_len, &drec, ctx->arg);
    if (rc == 0)
        ctx->next = drec.next;
    return rc;
}

int apfs_volume_readdir(const struct apfs_volume *vol, uint64_t dir_id, uint64_t *position,
                        apfs_dir_entry_cb cb, void *arg)
{
    struct readdir_ctx ctx;
    struct fs_key k;
    int rc;

    if (vol == NULL || vol->host == NULL || cb == NULL || dir_id == 0 || position == NULL)
        return APFS_ERR_INVAL;
    if (*position >> (32 + READDIR_DUP_BITS))
        return *position == APFS_READDIR_END ? APFS_ERR_OK : APFS_ERR_INVAL;
    ctx.dir_id = dir_id;
    ctx.from = *position;
    ctx.next = *position;
    ctx.nlh = 0;
    ctx.dup = 0;
    ctx.any = 0;
    ctx.cb = cb;
    ctx.arg = arg;
    k.id = dir_id;
    k.type = APFS_DIR_REC;
    k.name = NULL;
    k.name_len = 0;
    k.offset = *position >> READDIR_DUP_BITS;
    rc = fs_walk_from(vol, &k, fs_readdir_entry, &ctx);
    *position = ctx.next;
    return rc < 0 ? rc : APFS_ERR_OK;
}

int apfs_volume_listdir(const struct apfs_volume *vol, uint64_t dir_id, apfs_dir_entry_cb cb,
                        void *arg)
{
    uint64_t position = 0;

    return apfs_volume_readdir(vol, dir_id, &position, cb, arg);
}

#define APFS_UF_COMPRESSED 0x20u
#define APFS_XATTR_DATA_STREAM 0x1u
#define APFS_DECMPFS_MAGIC 0x636d7066u
#define DECMPFS_NAME "com.apple.decmpfs"
#define RSRC_NAME "com.apple.ResourceFork"

struct xattr_ctx {
    uint64_t ino;
    const char *name;
    uint32_t name_len;
    const struct apfs_host *host;
    uint8_t *data;
    uint32_t len;
    uint16_t flags;
    int found;
};

static int fs_xattr_entry(const struct apfs_volume_entry *e, void *arg)
{
    struct xattr_ctx *ctx = arg;
    uint32_t nlen;
    uint32_t xlen;
    uint32_t i;

    if (e->type != APFS_XATTR || e->obj_id != ctx->ino)
        return 0;
    if (e->key_len < 10 || e->val_len < 4)
        return APFS_ERR_CORRUPT;
    nlen = apfs_le16(e->key + 8);
    if (10u + nlen > e->key_len)
        return APFS_ERR_CORRUPT;
    if (nlen != ctx->name_len + 1 || e->key[10 + ctx->name_len] != 0)
        return 0;
    for (i = 0; i < ctx->name_len; i++) {
        if (e->key[10 + i] != (uint8_t)ctx->name[i])
            return 0;
    }
    xlen = apfs_le16(e->val + 2);
    if (4u + xlen > e->val_len)
        return APFS_ERR_CORRUPT;
    ctx->data = ctx->host->alloc(xlen ? xlen : 1);
    if (ctx->data == NULL)
        return APFS_ERR_NOMEM;
    for (i = 0; i < xlen; i++)
        ctx->data[i] = e->val[4 + i];
    ctx->len = xlen;
    ctx->flags = apfs_le16(e->val);
    ctx->found = 1;
    return 1;
}

static int xattr_get(const struct apfs_volume *vol, uint64_t ino, const char *name,
                     uint32_t name_len, uint16_t *flags, uint8_t **data, uint32_t *len)
{
    struct xattr_ctx ctx;
    int rc;

    ctx.ino = ino;
    ctx.name = name;
    ctx.name_len = name_len;
    ctx.host = vol->host;
    ctx.data = NULL;
    ctx.len = 0;
    ctx.flags = 0;
    ctx.found = 0;
    {
        struct fs_key k;
        struct fs_found fd;

        k.id = ino;
        k.type = APFS_XATTR;
        k.name = (const uint8_t *)name;
        k.name_len = name_len;
        k.offset = 0;
        rc = fs_find(vol, &k, &fd);
        if (rc == APFS_ERR_NOTFOUND)
            return rc;
        if (rc != APFS_ERR_OK)
            return rc;
        rc = fs_xattr_entry(&fd.e, &ctx);
        fs_found_free(vol, &fd);
    }
    if (rc < 0) {
        if (ctx.data != NULL)
            vol->host->free(ctx.data, ctx.len ? ctx.len : 1);
        return rc;
    }
    if (!ctx.found)
        return APFS_ERR_NOTFOUND;
    *flags = ctx.flags;
    *data = ctx.data;
    *len = ctx.len;
    return APFS_ERR_OK;
}

struct stat_ctx {
    uint64_t ino;
    int found;
    struct apfs_file_info info;
};

static int xfield_find(const uint8_t *val, uint32_t val_len, uint32_t base, uint8_t want,
                       const uint8_t **data, uint32_t *size)
{
    uint32_t num;
    uint32_t i;
    uint64_t off;
    const uint8_t *arr;

    if (val_len < base)
        return APFS_ERR_CORRUPT;
    if (val_len == base)
        return APFS_ERR_NOTFOUND;
    if (val_len - base < 4)
        return APFS_ERR_CORRUPT;
    num = apfs_le16(val + base);
    if (num == 0 || num > (val_len - base - 4) / 4)
        return APFS_ERR_CORRUPT;
    arr = val + base + 4;
    off = (uint64_t)base + 4 + (uint64_t)num * 4;
    if (off > val_len)
        return APFS_ERR_CORRUPT;
    for (i = 0; i < num; i++) {
        uint32_t fsize = apfs_le16(arr + 4u * i + 2);

        if (off > val_len || (uint64_t)fsize > (uint64_t)val_len - off)
            return APFS_ERR_CORRUPT;
        if (arr[4u * i] == want) {
            *data = val + off;
            *size = fsize;
            return APFS_ERR_OK;
        }
        off += ((uint64_t)fsize + 7) & ~(uint64_t)7;
    }
    return APFS_ERR_NOTFOUND;
}

static int fs_stat_entry(const struct apfs_volume_entry *e, void *arg)
{
    const uint32_t base = (uint32_t)sizeof(struct apfs_inode_val);
    struct stat_ctx *ctx = arg;
    const uint8_t *data;
    uint32_t size;
    int err;

    if (e->type != APFS_INODE || e->obj_id != ctx->ino)
        return 0;
    if (e->val_len < sizeof(struct apfs_inode_val))
        return APFS_ERR_CORRUPT;
    ctx->info.parent_id = apfs_le64(e->val + offsetof(struct apfs_inode_val, parent_id));
    ctx->info.private_id = apfs_le64(e->val + offsetof(struct apfs_inode_val, private_id));
    ctx->info.create_time = apfs_le64(e->val + offsetof(struct apfs_inode_val, create_time));
    ctx->info.mod_time = apfs_le64(e->val + offsetof(struct apfs_inode_val, mod_time));
    ctx->info.change_time = apfs_le64(e->val + offsetof(struct apfs_inode_val, change_time));
    ctx->info.access_time = apfs_le64(e->val + offsetof(struct apfs_inode_val, access_time));
    ctx->info.internal_flags = apfs_le64(e->val + offsetof(struct apfs_inode_val, internal_flags));
    ctx->info.links = apfs_le32(e->val + offsetof(struct apfs_inode_val, nchildren));
    ctx->info.generation =
        apfs_le32(e->val + offsetof(struct apfs_inode_val, write_generation_counter));
    ctx->info.bsd_flags = apfs_le32(e->val + offsetof(struct apfs_inode_val, bsd_flags));
    ctx->info.owner = apfs_le32(e->val + offsetof(struct apfs_inode_val, owner));
    ctx->info.group = apfs_le32(e->val + offsetof(struct apfs_inode_val, group));
    ctx->info.mode = apfs_le16(e->val + offsetof(struct apfs_inode_val, mode));
    ctx->info.size = 0;
    ctx->info.allocated = 0;
    ctx->info.rdev = 0;
    err = xfield_find(e->val, e->val_len, base, APFS_XF_TYPE_DSTREAM, &data, &size);
    if (err == APFS_ERR_OK) {
        if (size < 16)
            return APFS_ERR_CORRUPT;
        ctx->info.size = apfs_le64(data);
        ctx->info.allocated = apfs_le64(data + 8);
        err = xfield_find(e->val, e->val_len, base, APFS_XF_TYPE_SPARSE_BYTES, &data, &size);
        if (err == APFS_ERR_OK) {
            uint64_t sparse;

            if (size < 8)
                return APFS_ERR_CORRUPT;
            sparse = apfs_le64(data);
            if (sparse > ctx->info.allocated)
                return APFS_ERR_CORRUPT;
            ctx->info.allocated -= sparse;
        }
    }
    if (err != APFS_ERR_OK && err != APFS_ERR_NOTFOUND)
        return err;
    err = xfield_find(e->val, e->val_len, base, APFS_XF_TYPE_RDEV, &data, &size);
    if (err == APFS_ERR_OK) {
        if (size < 4)
            return APFS_ERR_CORRUPT;
        ctx->info.rdev = apfs_le32(data);
    }
    else if (err != APFS_ERR_NOTFOUND) {
        return err;
    }
    ctx->found = 1;
    return 1;
}

int apfs_volume_stat(const struct apfs_volume *vol, uint64_t ino, struct apfs_file_info *out)
{
    struct stat_ctx ctx;
    int rc;

    if (vol == NULL || vol->host == NULL || out == NULL || ino == 0)
        return APFS_ERR_INVAL;
    ctx.ino = ino;
    ctx.found = 0;
    {
        struct fs_key k;
        struct fs_found fd;

        k.id = ino;
        k.type = APFS_INODE;
        k.name = NULL;
        k.name_len = 0;
        k.offset = 0;
        rc = fs_find(vol, &k, &fd);
        if (rc != APFS_ERR_OK)
            return rc;
        rc = fs_stat_entry(&fd.e, &ctx);
        fs_found_free(vol, &fd);
    }
    if (rc < 0)
        return rc;
    if (!ctx.found)
        return APFS_ERR_NOTFOUND;
    if (ctx.info.bsd_flags & APFS_UF_COMPRESSED) {
        uint8_t *x;
        uint32_t xl;
        uint16_t xf;

        rc = xattr_get(vol, ino, DECMPFS_NAME, sizeof(DECMPFS_NAME) - 1, &xf, &x, &xl);
        if (rc != APFS_ERR_OK)
            return rc;
        if (xl < 16 || apfs_le32(x) != APFS_DECMPFS_MAGIC)
            rc = APFS_ERR_CORRUPT;
        else
            ctx.info.size = apfs_le64(x + 8);
        vol->host->free(x, xl ? xl : 1);
        if (rc != APFS_ERR_OK)
            return rc;
    }
    *out = ctx.info;
    return APFS_ERR_OK;
}

struct apfs_block_cache {
    struct apfs_host *host;
    uint32_t block_size;
    uint32_t slots;
    uint64_t *tag;
    uint8_t *data;
};

static size_t block_cache_bytes(uint32_t slots, uint32_t block_size)
{
    return sizeof(struct apfs_block_cache) + (size_t)slots * (sizeof(uint64_t) + block_size);
}

static struct apfs_block_cache *block_cache_new(struct apfs_host *host, uint32_t slots,
                                                uint32_t block_size)
{
    struct apfs_block_cache *c = host->alloc(block_cache_bytes(slots, block_size));
    uint32_t i;

    if (c == NULL)
        return NULL;
    c->host = host;
    c->block_size = block_size;
    c->slots = slots;
    c->tag = (uint64_t *)(void *)(c + 1);
    c->data = (uint8_t *)(c->tag + slots);
    for (i = 0; i < slots; i++)
        c->tag[i] = 0;
    return c;
}

static const uint8_t *block_get(const struct apfs_volume *vol, uint64_t pb, uint8_t *scratch,
                                int *err)
{
    struct apfs_block_cache *c = vol->blocks;
    uint8_t *slot;
    uint32_t i;

    if (c == NULL || c->block_size != vol->block_size) {
        *err = vol->contents->read_blocks(vol->contents->dev, pb, 1, scratch) != 0 ? APFS_ERR_IO
                                                                                   : APFS_ERR_OK;
        return scratch;
    }
    i = (uint32_t)(pb % c->slots);
    slot = c->data + (size_t)i * c->block_size;
    if (c->tag[i] == pb + 1) {
        *err = APFS_ERR_OK;
        return slot;
    }
    c->tag[i] = 0;
    if (vol->contents->read_blocks(vol->contents->dev, pb, 1, slot) != 0) {
        *err = APFS_ERR_IO;
        return slot;
    }
    c->tag[i] = pb + 1;
    *err = APFS_ERR_OK;
    return slot;
}

static void block_cache_free(struct apfs_block_cache *c)
{
    if (c != NULL)
        c->host->free(c, block_cache_bytes(c->slots, c->block_size));
}

void apfs_volume_forget(const struct apfs_volume *vol, uint64_t paddr, uint64_t count)
{
    struct apfs_block_cache *c = vol->blocks;
    uint32_t i;

    if (c == NULL)
        return;
    for (i = 0; i < c->slots; i++) {
        if (c->tag[i] > paddr && c->tag[i] - 1u - paddr < count)
            c->tag[i] = 0;
    }
}

void apfs_volume_changed(const struct apfs_volume *vol, uint64_t ino)
{
    uint32_t i;

    if (vol->inodes != NULL)
        vol->inodes->slot[ino % APFS_INODE_CACHE_SLOTS].valid = 0;
    for (i = 0; vol->chunks != NULL && i < APFS_CHUNK_CACHE_SLOTS; i++) {
        if (vol->chunks->slot[i].ino == ino)
            vol->chunks->slot[i].valid = 0;
    }
}

/* What is in the caches stays good: apfs_volume_changed took out the rest. */
void apfs_volume_advance(struct apfs_volume *vol, uint64_t xid)
{
    uint32_t i;

    vol->xid = xid;
    vol->tree.max_xid = xid;
    vol->omap.tree.max_xid = xid;
    if (vol->inodes != NULL)
        vol->inodes->xid = xid;
    for (i = 0; vol->chunks != NULL && i < APFS_CHUNK_CACHE_SLOTS; i++)
        vol->chunks->slot[i].xid = xid;
}

/* The first extent of a stream that starts at or after an offset. */
struct next_extent_ctx {
    uint64_t stream_id;
    uint64_t offset;
    int found;
};

static int fs_next_extent(const struct apfs_volume_entry *e, void *arg)
{
    struct next_extent_ctx *ctx = arg;

    if (e->type == APFS_FILE_EXTENT && e->obj_id == ctx->stream_id) {
        if (e->key_len < 16)
            return APFS_ERR_CORRUPT;
        ctx->offset = apfs_le64(e->key + 8);
        ctx->found = 1;
    }
    return 1;
}

int apfs_volume_extent(const struct apfs_volume *vol, uint64_t stream_id, uint64_t offset,
                       struct apfs_extent *out)
{
    struct next_extent_ctx next;
    struct fs_found fd;
    struct fs_key k;
    uint64_t hole = 0;
    int rc;

    if (vol == NULL || vol->host == NULL || out == NULL || stream_id == 0)
        return APFS_ERR_INVAL;
    k.id = stream_id;
    k.type = APFS_FILE_EXTENT;
    k.name = NULL;
    k.name_len = 0;
    k.offset = offset;
    rc = fs_find(vol, &k, &fd);
    if (rc != APFS_ERR_OK && rc != APFS_ERR_NOTFOUND)
        return rc;
    if (rc == APFS_ERR_OK) {
        int ours = fd.e.obj_id == stream_id && fd.e.type == APFS_FILE_EXTENT;

        if (ours && (fd.e.key_len < 16 || fd.e.val_len < sizeof(struct apfs_file_extent_val))) {
            fs_found_free(vol, &fd);
            return APFS_ERR_CORRUPT;
        }
        if (ours) {
            out->offset = apfs_le64(fd.e.key + 8);
            out->length = apfs_le64(fd.e.val) & APFS_FILE_EXTENT_LEN_MASK;
            out->paddr = apfs_le64(fd.e.val + 8);
        }
        fs_found_free(vol, &fd);
        if (ours) {
            uint64_t blocks = out->length / vol->block_size;

            if (out->length == 0 || out->length % vol->block_size != 0 ||
                out->offset % vol->block_size != 0 || out->length > UINT64_MAX - out->offset)
                return APFS_ERR_CORRUPT;
            if (out->paddr != 0 &&
                (blocks > vol->block_count || out->paddr > vol->block_count - blocks))
                return APFS_ERR_BOUNDS;
            if (offset - out->offset < out->length)
                return APFS_ERR_OK;
            hole = out->offset + out->length;
        }
    }
    next.stream_id = stream_id;
    next.offset = UINT64_MAX;
    next.found = 0;
    rc = fs_walk_from(vol, &k, fs_next_extent, &next);
    if (rc < 0)
        return rc;
    if (next.found && next.offset <= offset)
        return APFS_ERR_CORRUPT;
    out->offset = hole;
    out->length = next.offset - hole;
    out->paddr = 0;
    return APFS_ERR_OK;
}

/* Runs this long go straight to the caller's memory; shorter ones share the block cache. */
#define READ_DIRECT_BLOCKS 8u

static int read_run(const struct apfs_volume *vol, uint64_t paddr, uint64_t skip, uint64_t n,
                    uint8_t *dst, uint8_t *scratch)
{
    const struct apfs_host *host = vol->contents;
    uint32_t bs = vol->block_size;

    paddr += skip / bs;
    skip %= bs;
    while (n > 0) {
        const uint8_t *src;
        uint64_t chunk;
        uint64_t j;
        int err;

        if (skip == 0 && n / bs >= READ_DIRECT_BLOCKS) {
            uint32_t count = n / bs > UINT32_MAX / bs ? UINT32_MAX / bs : (uint32_t)(n / bs);

            if (host->read_blocks(host->dev, paddr, count, dst) != 0)
                return APFS_ERR_IO;
            paddr += count;
            dst += (size_t)count * bs;
            n -= (uint64_t)count * bs;
            continue;
        }
        src = block_get(vol, paddr, scratch, &err);
        if (err != APFS_ERR_OK)
            return err;
        chunk = bs - skip < n ? bs - skip : n;
        for (j = 0; j < chunk; j++)
            dst[j] = src[skip + j];
        paddr++;
        skip = 0;
        dst += chunk;
        n -= chunk;
    }
    return APFS_ERR_OK;
}

static int read_stream(const struct apfs_volume *vol, uint64_t stream_id, uint64_t start,
                       uint64_t n, uint8_t *dst)
{
    uint8_t *scratch = NULL;
    int rc = APFS_ERR_OK;

    if (n > UINT64_MAX - start)
        return APFS_ERR_BOUNDS;
    if (vol->blocks == NULL || vol->blocks->block_size != vol->block_size) {
        scratch = vol->host->alloc(vol->block_size);
        if (scratch == NULL)
            return APFS_ERR_NOMEM;
    }
    while (n > 0) {
        struct apfs_extent x;
        uint64_t skip;
        uint64_t part;
        uint64_t i;

        rc = apfs_volume_extent(vol, stream_id, start, &x);
        if (rc != APFS_ERR_OK)
            break;
        skip = start - x.offset;
        part = x.length - skip < n ? x.length - skip : n;
        if (x.paddr == 0)
            for (i = 0; i < part; i++)
                dst[i] = 0;
        else
            rc = read_run(vol, x.paddr, skip, part, dst, scratch);
        if (rc != APFS_ERR_OK)
            break;
        start += part;
        dst += part;
        n -= part;
    }
    if (scratch != NULL)
        vol->host->free(scratch, vol->block_size);
    return rc;
}

static int decode_chunk(uint32_t type, const uint8_t *src, size_t src_len, uint8_t *dst,
                        size_t want, void *scratch)
{
    size_t got = 0;
    size_t i;
    int raw;
    int rc;

    if (src_len == 0)
        return want == 0 ? APFS_ERR_OK : APFS_ERR_CORRUPT;
    if (type == 3 || type == 4)
        raw = (src[0] & 0x0f) == 0x0f;
    else
        raw = src[0] == 0x06;
    if (raw) {
        if (src_len - 1 < want)
            return APFS_ERR_CORRUPT;
        for (i = 0; i < want; i++)
            dst[i] = src[1 + i];
        return APFS_ERR_OK;
    }
    switch (type) {
    case 3:
    case 4:
        rc = apfs_zlib_decode(src, src_len, dst, want, &got);
        break;
    case 7:
    case 8:
        rc = apfs_lzvn_decode(src, src_len, dst, want, &got);
        break;
    case 11:
    case 12:
        rc = apfs_lzfse_decode(src, src_len, dst, want, &got, scratch);
        break;
    default:
        return APFS_ERR_UNSUPPORTED;
    }
    if (rc != APFS_ERR_OK)
        return rc;
    return got == want ? APFS_ERR_OK : APFS_ERR_CORRUPT;
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

struct rsrc {
    uint64_t obj_id;
    uint64_t size;
};

static int rsrc_open(const struct apfs_volume *vol, uint64_t ino, struct rsrc *r)
{
    uint8_t *x;
    uint32_t xl;
    uint16_t xf;
    int rc;

    rc = xattr_get(vol, ino, RSRC_NAME, sizeof(RSRC_NAME) - 1, &xf, &x, &xl);
    if (rc != APFS_ERR_OK)
        return rc == APFS_ERR_NOTFOUND ? APFS_ERR_CORRUPT : rc;
    if (!(xf & APFS_XATTR_DATA_STREAM) || xl < 16) {
        vol->host->free(x, xl ? xl : 1);
        return APFS_ERR_CORRUPT;
    }
    r->obj_id = apfs_le64(x);
    r->size = apfs_le64(x + 8);
    vol->host->free(x, xl ? xl : 1);
    if (r->size > vol->block_count * (uint64_t)vol->block_size)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

static int rsrc_bytes(const struct apfs_volume *vol, const struct rsrc *r, uint64_t off, uint64_t n,
                      uint8_t *dst)
{
    if (off > r->size || n > r->size - off)
        return APFS_ERR_CORRUPT;
    return read_stream(vol, r->obj_id, off, n, dst);
}

static int rsrc_chunk_range(const struct apfs_volume *vol, const struct rsrc *r, uint32_t type,
                            uint64_t nch, uint64_t i, uint64_t *a, uint64_t *len)
{
    uint8_t t[8];
    int rc;

    if (type == 4) {
        uint64_t base;
        uint8_t h[4];

        rc = rsrc_bytes(vol, r, 0, 4, h);
        if (rc != APFS_ERR_OK)
            return rc;
        base = (uint64_t)be32(h) + 4;
        rc = rsrc_bytes(vol, r, base, 4, h);
        if (rc != APFS_ERR_OK)
            return rc;
        if (apfs_le32(h) != nch)
            return APFS_ERR_CORRUPT;
        rc = rsrc_bytes(vol, r, base + 4 + 8 * i, 8, t);
        if (rc != APFS_ERR_OK)
            return rc;
        *a = base + apfs_le32(t);
        *len = apfs_le32(t + 4);
    }
    else {
        uint8_t h[4];
        uint64_t b;

        rc = rsrc_bytes(vol, r, 0, 4, h);
        if (rc != APFS_ERR_OK)
            return rc;
        if (apfs_le32(h) != 4 * (nch + 1))
            return APFS_ERR_CORRUPT;
        rc = rsrc_bytes(vol, r, 4 * i, 8, t);
        if (rc != APFS_ERR_OK)
            return rc;
        *a = apfs_le32(t);
        b = apfs_le32(t + 4);
        if (*a < 4 * (nch + 1) || b < *a)
            return APFS_ERR_CORRUPT;
        *len = b - *a;
    }
    if (*a > r->size || *len > r->size - *a || *len > APFS_DECMPFS_MAX_CHUNK_IN)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

static uint8_t *chunk_hit(const struct apfs_volume *vol, uint64_t ino, uint64_t index, uint64_t len)
{
    struct apfs_chunk_cache *c = vol->chunks;
    uint32_t s;

    if (c == NULL)
        return NULL;
    for (s = 0; s < APFS_CHUNK_CACHE_SLOTS; s++) {
        const struct chunk_slot *e = &c->slot[s];
        if (e->valid && e->fs_oid == vol->fs_oid && e->xid == vol->xid && e->ino == ino &&
            e->index == index && e->len == len)
            return c->data[s];
    }
    return NULL;
}

static uint8_t *chunk_target(const struct apfs_volume *vol, uint8_t *fallback)
{
    struct apfs_chunk_cache *c = vol->chunks;

    if (c == NULL)
        return fallback;
    c->slot[c->next].valid = 0;
    return c->data[c->next];
}

static void chunk_keep(const struct apfs_volume *vol, uint64_t ino, uint64_t index, uint64_t len)
{
    struct apfs_chunk_cache *c = vol->chunks;

    struct chunk_slot *e;

    if (c == NULL)
        return;
    e = &c->slot[c->next];
    e->fs_oid = vol->fs_oid;
    e->xid = vol->xid;
    e->ino = ino;
    e->index = index;
    e->len = len;
    e->valid = 1;
    c->next = (c->next + 1) % APFS_CHUNK_CACHE_SLOTS;
}

static int decmpfs_read(const struct apfs_volume *vol, uint64_t ino, uint64_t size, uint64_t offset,
                        uint8_t *dst, uint64_t n)
{
    const struct apfs_host *host = vol->host;
    uint8_t *x;
    uint8_t *out;
    uint8_t *out_used;
    uint8_t *cached;
    uint8_t *in = NULL;
    void *scratch = NULL;
    uint32_t xl;
    uint16_t xf;
    uint32_t type;
    uint64_t i;
    int rc;

    rc = xattr_get(vol, ino, DECMPFS_NAME, sizeof(DECMPFS_NAME) - 1, &xf, &x, &xl);
    if (rc != APFS_ERR_OK)
        return rc;
    if (xl < 16 || apfs_le32(x) != APFS_DECMPFS_MAGIC) {
        host->free(x, xl ? xl : 1);
        return APFS_ERR_CORRUPT;
    }
    type = apfs_le32(x + 4);
    if (type == 11 || type == 12) {
        scratch = host->alloc(apfs_lzfse_scratch_size());
        if (scratch == NULL) {
            host->free(x, xl ? xl : 1);
            return APFS_ERR_NOMEM;
        }
    }
    out = host->alloc(APFS_DECMPFS_CHUNK);
    out_used = out;
    if (out == NULL) {
        if (scratch != NULL)
            host->free(scratch, apfs_lzfse_scratch_size());
        host->free(x, xl ? xl : 1);
        return APFS_ERR_NOMEM;
    }
    if (type == 1 || type == 3 || type == 7 || type == 11) {
        if (size > APFS_DECMPFS_CHUNK) {
            rc = APFS_ERR_CORRUPT;
        }
        else if (type == 1) {
            if (xl - 16u < size)
                rc = APFS_ERR_CORRUPT;
            else
                for (i = 0; i < size; i++)
                    out[i] = x[16 + i];
        }
        else if ((cached = chunk_hit(vol, ino, 0, size)) != NULL) {
            out_used = cached;
        }
        else {
            out_used = chunk_target(vol, out);
            rc = decode_chunk(type, x + 16, xl - 16u, out_used, (size_t)size, scratch);
            if (rc == APFS_ERR_OK && out_used != out)
                chunk_keep(vol, ino, 0, size);
        }
        if (rc == APFS_ERR_OK)
            for (i = 0; i < n; i++)
                dst[i] = out_used[offset + i];
    }
    else if (type == 4 || type == 8 || type == 12) {
        struct rsrc r;
        uint64_t nch = (size + APFS_DECMPFS_CHUNK - 1) / APFS_DECMPFS_CHUNK;
        uint64_t first = offset / APFS_DECMPFS_CHUNK;
        uint64_t last = (offset + n - 1) / APFS_DECMPFS_CHUNK;

        rc = rsrc_open(vol, ino, &r);
        if (rc == APFS_ERR_OK && nch > r.size / 4)
            rc = APFS_ERR_CORRUPT;
        if (rc == APFS_ERR_OK) {
            in = host->alloc(APFS_DECMPFS_MAX_CHUNK_IN);
            if (in == NULL)
                rc = APFS_ERR_NOMEM;
        }
        for (i = first; rc == APFS_ERR_OK && n > 0 && i <= last; i++) {
            uint64_t a;
            uint64_t len;
            uint64_t want = size - i * APFS_DECMPFS_CHUNK;
            uint64_t lo;
            uint64_t hi;
            uint64_t j;

            if (want > APFS_DECMPFS_CHUNK)
                want = APFS_DECMPFS_CHUNK;
            out_used = chunk_hit(vol, ino, i, want);
            if (out_used == NULL) {
                out_used = chunk_target(vol, out);
                rc = rsrc_chunk_range(vol, &r, type, nch, i, &a, &len);
                if (rc == APFS_ERR_OK)
                    rc = rsrc_bytes(vol, &r, a, len, in);
                if (rc == APFS_ERR_OK)
                    rc = decode_chunk(type, in, (size_t)len, out_used, (size_t)want, scratch);
                if (rc == APFS_ERR_OK && out_used != out)
                    chunk_keep(vol, ino, i, want);
            }
            if (rc != APFS_ERR_OK)
                break;
            lo = i * APFS_DECMPFS_CHUNK;
            hi = lo + want;
            for (j = (offset > lo ? offset : lo); j < hi && j < offset + n; j++)
                dst[j - offset] = out_used[j - lo];
        }
        if (in != NULL)
            host->free(in, APFS_DECMPFS_MAX_CHUNK_IN);
    }
    else {
        rc = APFS_ERR_UNSUPPORTED;
    }
    host->free(out, APFS_DECMPFS_CHUNK);
    if (scratch != NULL)
        host->free(scratch, apfs_lzfse_scratch_size());
    host->free(x, xl ? xl : 1);
    return rc;
}

static int stat_cached(const struct apfs_volume *vol, uint64_t ino, struct apfs_file_info *out)
{
    struct apfs_inode_cache *c = vol->inodes;
    struct inode_slot *e;
    int rc;

    if (c == NULL || c->fs_oid != vol->fs_oid || c->xid != vol->xid)
        return apfs_volume_stat(vol, ino, out);
    e = &c->slot[ino % APFS_INODE_CACHE_SLOTS];
    if (e->valid && e->ino == ino) {
        *out = e->info;
        return APFS_ERR_OK;
    }
    rc = apfs_volume_stat(vol, ino, out);
    if (rc != APFS_ERR_OK)
        return rc;
    e->ino = ino;
    e->info = *out;
    e->valid = 1;
    return APFS_ERR_OK;
}

int apfs_volume_read(const struct apfs_volume *vol, uint64_t file_id, uint64_t offset, void *buf,
                     size_t len, size_t *out_len)
{
    struct apfs_file_info info;
    uint64_t n;
    uint8_t *dst = buf;
    int rc;

    if (vol == NULL || vol->host == NULL || buf == NULL || out_len == NULL || file_id == 0)
        return APFS_ERR_INVAL;
    *out_len = 0;
    rc = stat_cached(vol, file_id, &info);
    if (rc != APFS_ERR_OK)
        return rc;
    if (len == 0 || offset >= info.size)
        return APFS_ERR_OK;
    n = info.size - offset;
    if ((uint64_t)len < n)
        n = len;
    if (info.bsd_flags & APFS_UF_COMPRESSED) {
        rc = decmpfs_read(vol, file_id, info.size, offset, dst, n);
        if (rc != APFS_ERR_OK)
            return rc;
        *out_len = (size_t)n;
        return APFS_ERR_OK;
    }
    rc = read_stream(vol, info.private_id, offset, n, dst);
    if (rc != APFS_ERR_OK)
        return rc;
    *out_len = (size_t)n;
    return APFS_ERR_OK;
}

int apfs_volume_readxattr(const struct apfs_volume *vol, uint64_t ino, const char *name,
                          size_t name_len, uint64_t offset, void *buf, size_t cap, size_t *len,
                          uint64_t *size)
{
    uint8_t *x;
    uint8_t *dst = buf;
    uint32_t xl;
    uint16_t xf;
    uint64_t n;
    uint64_t i;
    int rc;

    if (vol == NULL || vol->host == NULL || name == NULL || name_len == 0 || name_len > 255 ||
        len == NULL || size == NULL || ino == 0 || (buf == NULL && cap != 0))
        return APFS_ERR_INVAL;
    *len = 0;
    *size = 0;
    rc = xattr_get(vol, ino, name, (uint32_t)name_len, &xf, &x, &xl);
    if (rc != APFS_ERR_OK)
        return rc;
    if (xf & APFS_XATTR_DATA_STREAM) {
        uint64_t obj_id = 0;

        if (xl < 16) {
            rc = APFS_ERR_CORRUPT;
        }
        else {
            obj_id = apfs_le64(x);
            *size = apfs_le64(x + 8);
            if (*size > vol->block_count * (uint64_t)vol->block_size)
                rc = APFS_ERR_CORRUPT;
        }
        vol->host->free(x, xl ? xl : 1);
        if (rc != APFS_ERR_OK || offset >= *size)
            return rc;
        n = *size - offset < cap ? *size - offset : cap;
        if (n != 0)
            rc = read_stream(vol, obj_id, offset, n, dst);
        if (rc == APFS_ERR_OK)
            *len = (size_t)n;
        return rc;
    }
    *size = xl;
    if (offset < xl) {
        n = xl - offset < cap ? xl - offset : cap;
        for (i = 0; i < n; i++)
            dst[i] = x[offset + i];
        *len = (size_t)n;
    }
    vol->host->free(x, xl ? xl : 1);
    return APFS_ERR_OK;
}

int apfs_volume_getxattr(const struct apfs_volume *vol, uint64_t ino, const char *name,
                         size_t name_len, void *buf, size_t cap, size_t *len)
{
    uint64_t size;
    size_t got;
    int rc;

    if (len == NULL)
        return APFS_ERR_INVAL;
    *len = 0;
    rc = apfs_volume_readxattr(vol, ino, name, name_len, 0, buf, cap, &got, &size);
    if (rc != APFS_ERR_OK)
        return rc;
    *len = (size_t)size;
    return buf != NULL && size > cap ? APFS_ERR_OVERFLOW : APFS_ERR_OK;
}

int apfs_volume_name(const struct apfs_volume *vol, uint64_t ino, uint8_t *name, size_t cap,
                     size_t *len)
{
    struct fs_key k;
    struct fs_found fd;
    const uint8_t *data;
    uint32_t size;
    uint32_t i;
    int rc;

    if (vol == NULL || vol->host == NULL || name == NULL || len == NULL || ino == 0)
        return APFS_ERR_INVAL;
    *len = 0;
    k.id = ino;
    k.type = APFS_INODE;
    k.name = NULL;
    k.name_len = 0;
    k.offset = 0;
    rc = fs_find(vol, &k, &fd);
    if (rc != APFS_ERR_OK)
        return rc;
    if (fd.e.type != APFS_INODE || fd.e.obj_id != ino)
        rc = APFS_ERR_NOTFOUND;
    else
        rc = xfield_find(fd.e.val, fd.e.val_len, (uint32_t)sizeof(struct apfs_inode_val),
                         APFS_XF_TYPE_NAME, &data, &size);
    if (rc == APFS_ERR_OK) {
        if (size < 2 || data[size - 1] != 0 || !name_sound(data, size - 1))
            rc = APFS_ERR_CORRUPT;
        else if (size - 1 > cap)
            rc = APFS_ERR_OVERFLOW;
    }
    if (rc == APFS_ERR_OK) {
        for (i = 0; i < size - 1; i++)
            name[i] = data[i];
        *len = size - 1;
    }
    fs_found_free(vol, &fd);
    return rc;
}

int apfs_volume_link_file(const struct apfs_volume *vol, uint64_t link, uint64_t *ino)
{
    struct fs_key k = {.id = link, .type = APFS_SIBLING_MAP};
    struct fs_found fd;
    int rc;

    if (vol == NULL || vol->host == NULL || ino == NULL || link == 0)
        return APFS_ERR_INVAL;
    rc = fs_find(vol, &k, &fd);
    if (rc != APFS_ERR_OK)
        return rc;
    if (fd.e.type != APFS_SIBLING_MAP || fd.e.obj_id != link)
        rc = APFS_ERR_NOTFOUND;
    else if (fd.e.val_len < 8)
        rc = APFS_ERR_CORRUPT;
    else
        *ino = apfs_le64(fd.e.val);
    fs_found_free(vol, &fd);
    return rc;
}

struct link_ctx {
    uint64_t ino;
    struct apfs_link *out;
    uint8_t *name;
    size_t cap;
    int found;
};

static int fs_link_entry(const struct apfs_volume_entry *e, void *arg)
{
    struct link_ctx *ctx = arg;
    uint32_t len;
    uint32_t i;

    if (e->type != APFS_SIBLING_LINK || e->obj_id != ctx->ino)
        return 1;
    /* The folder, the length with the NUL, and the name. */
    if (e->key_len < 16 || e->val_len < 12)
        return APFS_ERR_CORRUPT;
    len = apfs_le16(e->val + 8);
    if (len < 2 || len > e->val_len - 10 || e->val[10 + len - 1] != 0 ||
        !name_sound(e->val + 10, len - 1))
        return APFS_ERR_CORRUPT;
    if (len - 1 > ctx->cap)
        return APFS_ERR_OVERFLOW;
    ctx->out->id = apfs_le64(e->key + 8);
    ctx->out->parent_id = apfs_le64(e->val);
    ctx->out->name_len = len - 1;
    for (i = 0; i < len - 1; i++)
        ctx->name[i] = e->val[10 + i];
    ctx->found = 1;
    return 1;
}

int apfs_volume_link_from(const struct apfs_volume *vol, uint64_t ino, uint64_t from,
                          struct apfs_link *out, uint8_t *name, size_t cap)
{
    struct link_ctx ctx = {.ino = ino, .out = out, .name = name, .cap = cap};
    struct fs_key k = {.id = ino, .type = APFS_SIBLING_LINK, .offset = from};
    int rc;

    if (vol == NULL || vol->host == NULL || out == NULL || name == NULL || ino == 0)
        return APFS_ERR_INVAL;
    rc = fs_walk_from(vol, &k, fs_link_entry, &ctx);
    if (rc < 0)
        return rc;
    return ctx.found ? APFS_ERR_OK : APFS_ERR_NOTFOUND;
}

struct listxattr_ctx {
    uint64_t ino;
    apfs_xattr_cb cb;
    void *arg;
};

static int fs_listxattr_entry(const struct apfs_volume_entry *e, void *arg)
{
    struct listxattr_ctx *ctx = arg;
    uint32_t nlen;

    if (e->type != APFS_XATTR || e->obj_id != ctx->ino)
        return 1;
    if (e->key_len < 10)
        return APFS_ERR_CORRUPT;
    nlen = apfs_le16(e->key + 8);
    if (nlen < 2 || nlen > e->key_len - 10 || e->key[10 + nlen - 1] != 0)
        return APFS_ERR_CORRUPT;
    return ctx->cb((const char *)e->key + 10, nlen - 1, ctx->arg);
}

int apfs_volume_listxattr(const struct apfs_volume *vol, uint64_t ino, apfs_xattr_cb cb, void *arg)
{
    struct listxattr_ctx ctx;
    struct fs_key k;
    int rc;

    if (vol == NULL || vol->host == NULL || cb == NULL || ino == 0)
        return APFS_ERR_INVAL;
    ctx.ino = ino;
    ctx.cb = cb;
    ctx.arg = arg;
    k.id = ino;
    k.type = APFS_XATTR;
    k.name = NULL;
    k.name_len = 0;
    k.offset = 0;
    rc = fs_walk_from(vol, &k, fs_listxattr_entry, &ctx);
    return rc < 0 ? rc : APFS_ERR_OK;
}
