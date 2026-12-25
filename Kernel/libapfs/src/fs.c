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
    err = apfs_omap_open(host, nx->block_size, nx->omap_oid, &comap);
    if (err != APFS_ERR_OK)
        return err;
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
    if (apfs_le32(buf + offsetof(struct apfs_apfs_superblock, apfs_magic)) != APFS_FS_MAGIC_DISK) {
        host->free(buf, nx->block_size);
        return APFS_ERR_MAGIC;
    }
    tree_type = apfs_le32(buf + offsetof(struct apfs_apfs_superblock, apfs_root_tree_type));
    omap_oid = apfs_le64(buf + offsetof(struct apfs_apfs_superblock, apfs_omap_oid));
    root_tree_oid = apfs_le64(buf + offsetof(struct apfs_apfs_superblock, apfs_root_tree_oid));
    vol->incompat_flags = (uint32_t)apfs_le64(
        buf + offsetof(struct apfs_apfs_superblock, apfs_incompatible_features));
    host->free(buf, nx->block_size);
    if (omap_oid == 0 || omap_oid >= nx->block_count || root_tree_oid == 0)
        return APFS_ERR_CORRUPT;
    if ((tree_type & APFS_OBJ_TYPE_MASK) != APFS_TYPE_BTREE || (tree_type & APFS_OBJ_NOHEADER))
        return APFS_ERR_UNSUPPORTED;
    err = apfs_omap_open(host, nx->block_size, omap_oid, &vol->omap);
    if (err != APFS_ERR_OK)
        return err;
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
        err = apfs_btree_open_at(host, nx->block_size, root_tree_oid, root_paddr, APFS_TYPE_FSTREE,
                                 &vol->tree);
    else
        err = apfs_btree_open(host, nx->block_size, root_tree_oid, APFS_TYPE_FSTREE, &vol->tree);
    if (err != APFS_ERR_OK)
        return err;
    if (vol->tree.fixed)
        return APFS_ERR_CORRUPT;
    vol->host = host;
    vol->block_size = nx->block_size;
    vol->block_count = nx->block_count;
    vol->xid = nx->xid;
    vol->fs_oid = fs_oid;
    vol->omap_oid = omap_oid;
    vol->root_tree_oid = root_tree_oid;
    vol->tree.resolve = fs_resolve;
    apfs_btree_cache_init(&vol->omap.tree, APFS_NODE_CACHE_SLOTS, vol->xid);
    apfs_btree_cache_init(&vol->tree, APFS_NODE_CACHE_SLOTS, vol->xid);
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
    uint64_t offset;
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
    if (type == APFS_FILE_EXTENT) {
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

struct lookup_ctx {
    uint64_t dir_id;
    const uint8_t *name;
    size_t name_len;
    uint32_t hash;
    int case_insensitive;
    int found;
    struct apfs_drec drec;
    int err;
};

static int drec_key_parse(const uint8_t *key, uint32_t key_len, uint64_t *obj_id, uint32_t *nlh_out,
                          const uint8_t **name_out, uint32_t *name_len_out)
{
    uint64_t hdr;
    uint32_t nlh;
    uint32_t nlen;

    if (key_len < 12)
        return APFS_ERR_CORRUPT;
    hdr = apfs_le64(key);
    if ((uint32_t)apfs_jkey_type(hdr) != APFS_DIR_REC)
        return APFS_ERR_NOTFOUND;
    nlh = apfs_le32(key + 8);
    nlen = nlh & APFS_DREC_LEN_MASK;
    if (nlen == 0 || (uint64_t)12 + nlen > key_len)
        return APFS_ERR_CORRUPT;
    *obj_id = apfs_jkey_id(hdr);
    *nlh_out = nlh;
    *name_out = key + 12;
    *name_len_out = nlen;
    return APFS_ERR_OK;
}

static int fs_lookup_entry(const struct apfs_volume_entry *e, void *arg)
{
    struct lookup_ctx *ctx = arg;
    uint64_t obj_id;
    uint32_t nlh;
    uint32_t hash;
    const uint8_t *sname;
    uint32_t slen;
    int err;

    if (e->type != APFS_DIR_REC)
        return 0;
    err = drec_key_parse(e->key, e->key_len, &obj_id, &nlh, &sname, &slen);
    if (err == APFS_ERR_CORRUPT) {
        ctx->err = err;
        return err;
    }
    if (err != APFS_ERR_OK)
        return 0;
    if (obj_id != ctx->dir_id)
        return 0;
    hash = (nlh & APFS_DREC_HASH_MASK) >> APFS_DREC_HASH_SHIFT;
    if (hash != ctx->hash)
        return 0;
    if (slen > 0 && sname[slen - 1] == 0)
        slen--;
    if (!ctx->case_insensitive) {
        if (slen != ctx->name_len)
            return 0;
        {
            size_t i;
            for (i = 0; i < ctx->name_len; i++) {
                if (sname[i] != ctx->name[i])
                    return 0;
            }
        }
    }
    else {
        if (slen == 0)
            return 0;
    }
    if (e->val_len < sizeof(struct apfs_drec_val)) {
        ctx->err = APFS_ERR_CORRUPT;
        return APFS_ERR_CORRUPT;
    }
    ctx->drec.file_id = apfs_le64(e->val);
    ctx->drec.date_added = apfs_le64(e->val + 8);
    ctx->drec.flags = apfs_le16(e->val + 16);
    ctx->drec.name_hash = hash;
    ctx->drec.name_len = slen;
    ctx->found = 1;
    return 1;
}

int apfs_volume_lookup(const struct apfs_volume *vol, uint64_t dir_id, const uint8_t *name,
                       size_t name_len, struct apfs_drec *out)
{
    struct lookup_ctx ctx;
    uint32_t hash;
    int err;

    if (vol == NULL || vol->host == NULL || name == NULL || name_len == 0 || out == NULL ||
        dir_id == 0)
        return APFS_ERR_INVAL;
    if (name_len >= (1u << APFS_DREC_HASH_SHIFT))
        return APFS_ERR_INVAL;
    ctx.dir_id = dir_id;
    ctx.name = name;
    ctx.name_len = name_len;
    ctx.case_insensitive = (vol->incompat_flags & APFS_INCOMPAT_CASE_INSENSITIVE) != 0;
    ctx.found = 0;
    ctx.err = APFS_ERR_OK;
    err = apfs_name_hash_utf8(name, name_len, ctx.case_insensitive, &hash);
    if (err != APFS_ERR_OK)
        return err;
    ctx.hash = hash;
    {
        struct walk_ctx wctx;
        int rc;
        wctx.vol = (struct apfs_volume *)vol;
        wctx.cb = fs_lookup_entry;
        wctx.arg = &ctx;
        rc = apfs_btree_walk(&vol->tree, fs_walk_leaf, &wctx);
        if (ctx.err != APFS_ERR_OK)
            return ctx.err;
        if (rc < 0)
            return rc;
        if (rc == 0)
            return APFS_ERR_NOTFOUND;
    }
    if (!ctx.found)
        return APFS_ERR_NOTFOUND;
    *out = ctx.drec;
    return APFS_ERR_OK;
}

#define APFS_FILE_EXTENT_LEN_MASK 0x00ffffffffffffffull
#define APFS_XF_TYPE_DSTREAM 8u

struct listdir_ctx {
    uint64_t dir_id;
    apfs_dir_entry_cb cb;
    void *arg;
};

static int fs_listdir_entry(const struct apfs_volume_entry *e, void *arg)
{
    struct listdir_ctx *ctx = arg;
    uint64_t obj_id;
    uint32_t nlh;
    const uint8_t *sname;
    uint32_t slen;
    uint32_t name_len;
    struct apfs_drec drec;
    int err;
    int rc;

    if (e->type != APFS_DIR_REC)
        return 0;
    err = drec_key_parse(e->key, e->key_len, &obj_id, &nlh, &sname, &slen);
    if (err == APFS_ERR_CORRUPT)
        return APFS_ERR_CORRUPT;
    if (err != APFS_ERR_OK || obj_id != ctx->dir_id)
        return 0;
    if (e->val_len < sizeof(struct apfs_drec_val) || slen == 0 || sname[slen - 1] != 0)
        return APFS_ERR_CORRUPT;
    name_len = slen - 1;
    drec.file_id = apfs_le64(e->val + offsetof(struct apfs_drec_val, file_id));
    drec.date_added = apfs_le64(e->val + offsetof(struct apfs_drec_val, date_added));
    drec.flags = apfs_le16(e->val + offsetof(struct apfs_drec_val, flags));
    drec.name_hash = nlh >> APFS_DREC_HASH_SHIFT;
    drec.name_len = name_len;
    rc = ctx->cb(sname, name_len, &drec, ctx->arg);
    if (rc < 0)
        return rc;
    if (rc != 0)
        return 1;
    return 0;
}

int apfs_volume_listdir(const struct apfs_volume *vol, uint64_t dir_id, apfs_dir_entry_cb cb,
                        void *arg)
{
    struct listdir_ctx ctx;
    int rc;

    if (vol == NULL || vol->host == NULL || cb == NULL || dir_id == 0)
        return APFS_ERR_INVAL;
    ctx.dir_id = dir_id;
    ctx.cb = cb;
    ctx.arg = arg;
    rc = apfs_volume_walk(vol, fs_listdir_entry, &ctx);
    if (rc < 0)
        return rc;
    return APFS_ERR_OK;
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
    ctx->info.mode = apfs_le16(e->val + offsetof(struct apfs_inode_val, mode));
    ctx->info.bsd_flags = apfs_le32(e->val + offsetof(struct apfs_inode_val, bsd_flags));
    ctx->info.size = 0;
    err = xfield_find(e->val, e->val_len, (uint32_t)sizeof(struct apfs_inode_val),
                      APFS_XF_TYPE_DSTREAM, &data, &size);
    if (err == APFS_ERR_OK) {
        if (size < 8)
            return APFS_ERR_CORRUPT;
        ctx->info.size = apfs_le64(data);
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
    ctx.info.size = 0;
    ctx.info.parent_id = 0;
    ctx.info.private_id = 0;
    ctx.info.mode = 0;
    ctx.info.bsd_flags = 0;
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
        *err =
            vol->host->read_blocks(vol->host->dev, pb, 1, scratch) != 0 ? APFS_ERR_IO : APFS_ERR_OK;
        return scratch;
    }
    i = (uint32_t)(pb % c->slots);
    slot = c->data + (size_t)i * c->block_size;
    if (c->tag[i] == pb + 1) {
        *err = APFS_ERR_OK;
        return slot;
    }
    c->tag[i] = 0;
    if (vol->host->read_blocks(vol->host->dev, pb, 1, slot) != 0) {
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

struct read_ctx {
    const struct apfs_volume *vol;
    const struct apfs_host *host;
    uint64_t stream_id;
    uint64_t start;
    uint64_t end;
    uint64_t block_count;
    uint32_t block_size;
    uint8_t *dst;
    int err;
};

static int fs_read_entry(const struct apfs_volume_entry *e, void *arg)
{
    struct read_ctx *ctx = arg;
    uint64_t logical;
    uint64_t length;
    uint64_t paddr;
    uint64_t seg_start;
    uint64_t seg_end;
    uint64_t pos;
    uint8_t *block;
    const uint8_t *src;
    int err;
    int rc;

    if (e->type != APFS_FILE_EXTENT || e->obj_id != ctx->stream_id)
        return 0;
    if (e->key_len < 16 || e->val_len < 24)
        return APFS_ERR_CORRUPT;
    logical = apfs_le64(e->key + 8);
    length = apfs_le64(e->val) & APFS_FILE_EXTENT_LEN_MASK;
    paddr = apfs_le64(e->val + 8);
    if (length == 0 || length > UINT64_MAX - logical)
        return APFS_ERR_CORRUPT;
    seg_start = logical > ctx->start ? logical : ctx->start;
    seg_end = logical + length < ctx->end ? logical + length : ctx->end;
    if (seg_start >= seg_end || paddr == 0)
        return 0;
    block = NULL;
    if (ctx->vol->blocks == NULL || ctx->vol->blocks->block_size != ctx->block_size) {
        block = ctx->host->alloc(ctx->block_size);
        if (block == NULL)
            return APFS_ERR_NOMEM;
    }
    err = APFS_ERR_OK;
    pos = seg_start;
    while (pos < seg_end) {
        uint64_t rel = pos - logical;
        uint64_t blk_index = rel / ctx->block_size;
        uint32_t in_blk = (uint32_t)(rel % ctx->block_size);
        uint64_t pb;
        uint64_t rem;
        uint32_t chunk;
        uint8_t *d;
        uint32_t j;

        if (blk_index > UINT64_MAX - paddr) {
            err = APFS_ERR_BOUNDS;
            break;
        }
        pb = paddr + blk_index;
        if (pb >= ctx->block_count) {
            err = APFS_ERR_BOUNDS;
            break;
        }
        src = block_get(ctx->vol, pb, block, &rc);
        if (rc != APFS_ERR_OK) {
            err = APFS_ERR_IO;
            break;
        }
        chunk = ctx->block_size - in_blk;
        rem = seg_end - pos;
        if ((uint64_t)chunk > rem)
            chunk = (uint32_t)rem;
        d = ctx->dst + (size_t)(pos - ctx->start);
        for (j = 0; j < chunk; j++)
            d[j] = src[in_blk + j];
        pos += chunk;
    }
    if (block != NULL)
        ctx->host->free(block, ctx->block_size);
    if (err != APFS_ERR_OK) {
        ctx->err = err;
        return err;
    }
    return 0;
}

static int read_stream(const struct apfs_volume *vol, uint64_t stream_id, uint64_t start,
                       uint64_t n, uint8_t *dst)
{
    struct read_ctx ctx;
    uint64_t i;
    uint64_t pos;
    int rc;

    if (n > UINT64_MAX - start)
        return APFS_ERR_BOUNDS;
    for (i = 0; i < n; i++)
        dst[i] = 0;
    ctx.vol = vol;
    ctx.host = vol->host;
    ctx.stream_id = stream_id;
    ctx.start = start;
    ctx.end = start + n;
    ctx.block_count = vol->block_count;
    ctx.block_size = vol->block_size;
    ctx.dst = dst;
    ctx.err = APFS_ERR_OK;
    pos = start;
    while (pos < start + n) {
        struct fs_key k;
        struct fs_found fd;
        uint64_t logical;
        uint64_t length;

        k.id = stream_id;
        k.type = APFS_FILE_EXTENT;
        k.name = NULL;
        k.name_len = 0;
        k.offset = pos;
        rc = fs_find(vol, &k, &fd);
        if (rc == APFS_ERR_NOTFOUND)
            break;
        if (rc != APFS_ERR_OK)
            return rc;
        if (fd.e.obj_id != stream_id || fd.e.type != APFS_FILE_EXTENT || fd.e.key_len < 16 ||
            fd.e.val_len < 24) {
            fs_found_free(vol, &fd);
            break;
        }
        logical = apfs_le64(fd.e.key + 8);
        length = apfs_le64(fd.e.val) & APFS_FILE_EXTENT_LEN_MASK;
        if (length == 0 || length > UINT64_MAX - logical || logical + length <= pos) {
            fs_found_free(vol, &fd);
            break;
        }
        rc = fs_read_entry(&fd.e, &ctx);
        fs_found_free(vol, &fd);
        if (rc < 0)
            return rc;
        pos = logical + length;
    }
    if (pos < start + n) {
        ctx.start = pos;
        ctx.dst = dst + (pos - start);
        rc = apfs_volume_walk(vol, fs_read_entry, &ctx);
        if (ctx.err != APFS_ERR_OK)
            return ctx.err;
        if (rc < 0)
            return rc;
    }
    return APFS_ERR_OK;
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

int apfs_volume_getxattr(const struct apfs_volume *vol, uint64_t ino, const char *name,
                         size_t name_len, void *buf, size_t cap, size_t *len)
{
    uint8_t *x;
    uint32_t xl;
    uint16_t xf;
    uint64_t size;
    uint32_t i;
    int rc;

    if (vol == NULL || vol->host == NULL || name == NULL || name_len == 0 || name_len > 255 ||
        len == NULL || ino == 0 || (buf == NULL && cap != 0))
        return APFS_ERR_INVAL;
    *len = 0;
    rc = xattr_get(vol, ino, name, (uint32_t)name_len, &xf, &x, &xl);
    if (rc != APFS_ERR_OK)
        return rc;
    if (xf & APFS_XATTR_DATA_STREAM) {
        uint64_t obj_id;

        if (xl < 16) {
            vol->host->free(x, xl ? xl : 1);
            return APFS_ERR_CORRUPT;
        }
        obj_id = apfs_le64(x);
        size = apfs_le64(x + 8);
        vol->host->free(x, xl ? xl : 1);
        if (size > vol->block_count * (uint64_t)vol->block_size)
            return APFS_ERR_CORRUPT;
        *len = (size_t)size;
        if (buf == NULL)
            return APFS_ERR_OK;
        if (size > cap)
            return APFS_ERR_OVERFLOW;
        return read_stream(vol, obj_id, 0, size, buf);
    }
    *len = xl;
    if (buf != NULL) {
        if (xl > cap)
            rc = APFS_ERR_OVERFLOW;
        else
            for (i = 0; i < xl; i++)
                ((uint8_t *)buf)[i] = x[i];
    }
    vol->host->free(x, xl ? xl : 1);
    return rc;
}
