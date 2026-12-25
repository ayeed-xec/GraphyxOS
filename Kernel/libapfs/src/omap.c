/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/omap.h>

#define OMAP_PHYS_SIZE 104u
#define OMAP_FLAGS_MASK APFS_OMAP_MANUALLY_MANAGED

static int omap_open_tree(struct apfs_omap *omap)
{
    uint32_t storage;
    uint32_t type;
    int err;

    if (omap->tree_open)
        return APFS_ERR_OK;
    storage = omap->tree_type & APFS_OBJ_STORAGETYPE_MASK;
    type = omap->tree_type & APFS_OBJ_TYPE_MASK;
    if (type != APFS_TYPE_BTREE || storage != APFS_OBJ_PHYSICAL)
        return APFS_ERR_UNSUPPORTED;
    if (omap->tree_oid == 0)
        return APFS_ERR_CORRUPT;
    err =
        apfs_btree_open(omap->host, omap->block_size, omap->tree_oid, APFS_TYPE_OMAP, &omap->tree);
    if (err != APFS_ERR_OK)
        return err;
    if (!omap->tree.fixed || omap->tree.key_size != 16 || omap->tree.val_size != 16)
        return APFS_ERR_CORRUPT;
    omap->tree_open = 1;
    return APFS_ERR_OK;
}

int apfs_omap_open(struct apfs_host *host, uint32_t block_size, uint64_t oid,
                   struct apfs_omap *omap)
{
    uint8_t *buf;
    uint32_t type;
    uint32_t flags;
    uint32_t tree_type;
    uint64_t tree_oid;
    int err;
    int rc;

    if (omap == NULL)
        return APFS_ERR_INVAL;
    rc = apfs_host_check(host, 1);
    if (rc != APFS_ERR_OK)
        return rc;
    if (block_size != 4096 && block_size != 8192 && block_size != 16384 && block_size != 32768 &&
        block_size != 65536)
        return APFS_ERR_INVAL;
    if (oid == 0)
        return APFS_ERR_INVAL;
    buf = host->alloc(block_size);
    if (buf == NULL)
        return APFS_ERR_NOMEM;
    rc = host->read_blocks(host->dev, oid, 1, buf);
    if (rc != 0) {
        host->free(buf, block_size);
        return APFS_ERR_IO;
    }
    err = apfs_obj_verify(buf, block_size);
    if (err != APFS_ERR_OK) {
        host->free(buf, block_size);
        return err;
    }
    type = apfs_le32(buf + 24);
    if ((type & APFS_OBJ_TYPE_MASK) != APFS_TYPE_OMAP ||
        (type & APFS_OBJ_STORAGETYPE_MASK) != APFS_OBJ_PHYSICAL || (type & APFS_OBJ_NOHEADER) ||
        apfs_le64(buf + 8) != oid) {
        host->free(buf, block_size);
        return APFS_ERR_TYPE;
    }
    flags = apfs_le32(buf + APFS_OBJ_HDR_SIZE);
    if ((flags & ~OMAP_FLAGS_MASK) != 0) {
        host->free(buf, block_size);
        return APFS_ERR_UNSUPPORTED;
    }
    tree_type = apfs_le32(buf + APFS_OBJ_HDR_SIZE + 8);
    tree_oid = apfs_le64(buf + APFS_OBJ_HDR_SIZE + 16);
    if (tree_oid == 0) {
        host->free(buf, block_size);
        return APFS_ERR_CORRUPT;
    }
    omap->host = host;
    omap->block_size = block_size;
    omap->oid = oid;
    omap->tree_oid = tree_oid;
    omap->flags = flags;
    omap->tree_type = tree_type;
    omap->tree_open = 0;
    err = omap_open_tree(omap);
    host->free(buf, block_size);
    return err;
}

static int omap_key_cmp(const uint8_t *entry_key, uint32_t entry_len, const void *target,
                        uint32_t target_len)
{
    const uint8_t *t = target;
    uint64_t eoid;
    uint64_t exid;
    uint64_t toid;
    uint64_t txid;

    if (entry_len != 16 || target_len != 16)
        return entry_len < target_len ? -1 : (entry_len > target_len ? 1 : 0);
    eoid = apfs_le64(entry_key);
    exid = apfs_le64(entry_key + 8);
    toid = apfs_le64(t);
    txid = apfs_le64(t + 8);
    if (eoid != toid)
        return eoid < toid ? -1 : 1;
    if (exid != txid)
        return exid < txid ? -1 : 1;
    return 0;
}

int apfs_omap_lookup(const struct apfs_omap *omap, uint64_t oid, uint64_t xid,
                     struct apfs_omap_val *out)
{
    uint8_t target[16];
    uint8_t key[16];
    uint8_t val[16];
    struct apfs_btree_match m;
    struct apfs_omap *mut;
    int err;
    uint32_t flags;
    uint32_t size;
    uint64_t paddr;

    if (omap == NULL || out == NULL || oid == 0)
        return APFS_ERR_INVAL;
    mut = (struct apfs_omap *)omap;
    err = omap_open_tree(mut);
    if (err != APFS_ERR_OK)
        return err;
    {
        uint32_t i;
        for (i = 0; i < 8; i++) {
            target[i] = (uint8_t)(oid >> (8 * i));
            target[8 + i] = (uint8_t)(xid >> (8 * i));
        }
    }
    m.key = key;
    m.key_cap = sizeof key;
    m.key_len = 0;
    m.val = val;
    m.val_cap = sizeof val;
    m.val_len = 0;
    err = apfs_btree_find_le(&omap->tree, omap_key_cmp, target, sizeof target, &m);
    if (err != APFS_ERR_OK)
        return err;
    if (m.key_len != 16 || m.val_len != 16)
        return APFS_ERR_CORRUPT;
    if (apfs_le64(key) != oid)
        return APFS_ERR_NOTFOUND;
    flags = apfs_le32(val);
    size = apfs_le32(val + 4);
    paddr = apfs_le64(val + 8);
    if ((flags & ~APFS_OMAP_VAL_VALID_MASK) != 0)
        return APFS_ERR_CORRUPT;
    if (flags & APFS_OMAP_VAL_DELETED)
        return APFS_ERR_NOTFOUND;
    if ((flags & APFS_OMAP_VAL_NOHEADER) != 0)
        return APFS_ERR_UNSUPPORTED;
    if (paddr == 0 || size == 0)
        return APFS_ERR_CORRUPT;
    out->ov_flags = flags;
    out->ov_size = size;
    out->ov_paddr = paddr;
    return APFS_ERR_OK;
}
