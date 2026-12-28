/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/omap.h>

#include <string.h>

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
    omap->snap_count = apfs_le32(buf + APFS_OBJ_HDR_SIZE + 4);
    omap->snapshot_tree_type = apfs_le32(buf + APFS_OBJ_HDR_SIZE + 12);
    omap->snapshot_tree_oid = apfs_le64(buf + APFS_OBJ_HDR_SIZE + 24);
    omap->most_recent_snap = apfs_le64(buf + APFS_OBJ_HDR_SIZE + 32);
    omap->pending_revert_min = apfs_le64(buf + APFS_OBJ_HDR_SIZE + 40);
    omap->pending_revert_max = apfs_le64(buf + APFS_OBJ_HDR_SIZE + 48);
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

int apfs_omap_set(struct apfs_omap *omap, const struct apfs_btree_txn *txn, uint64_t oid,
                  uint64_t xid, uint32_t flags, uint32_t size, uint64_t paddr)
{
    uint8_t key[16];
    uint8_t val[16];
    int err;

    if (omap == NULL || txn == NULL || oid == 0 || xid == 0 || size == 0 || paddr == 0 ||
        xid != txn->xid || (flags & ~APFS_OMAP_VAL_VALID_MASK) != 0)
        return APFS_ERR_INVAL;
    err = omap_open_tree(omap);
    if (err != APFS_ERR_OK)
        return err;
    if ((omap->tree.flags & APFS_BTREE_PHYSICAL) == 0)
        return APFS_ERR_UNSUPPORTED;
    apfs_put_le64(key, oid);
    apfs_put_le64(key + 8, xid);
    apfs_put_le32(val, flags);
    apfs_put_le32(val + 4, size);
    apfs_put_le64(val + 8, paddr);
    err = apfs_btree_insert(&omap->tree, txn, omap_key_cmp, key, sizeof key, val, sizeof val, 0);
    if (err != APFS_ERR_OK)
        return err;
    omap->tree_oid = omap->tree.root_paddr;
    return APFS_ERR_OK;
}

int apfs_omap_write_phys(struct apfs_omap *omap, const struct apfs_btree_txn *txn, uint64_t xid,
                         uint64_t *new_paddr)
{
    uint8_t *buf;
    uint64_t oid = 0;
    uint64_t paddr = 0;
    uint64_t old;
    int err;

    if (omap == NULL || txn == NULL || new_paddr == NULL || xid == 0 || xid != txn->xid ||
        omap->block_size < OMAP_PHYS_SIZE)
        return APFS_ERR_INVAL;
    if ((omap->flags & ~OMAP_FLAGS_MASK) != 0)
        return APFS_ERR_UNSUPPORTED;
    err = omap_open_tree(omap);
    if (err != APFS_ERR_OK)
        return err;
    if (omap->tree.root_paddr == 0)
        return APFS_ERR_CORRUPT;
    err = txn->alloc_node(txn->ctx, &oid, &paddr);
    if (err != APFS_ERR_OK)
        return err;
    if (oid != paddr || paddr == 0) {
        txn->free_node(txn->ctx, oid, paddr);
        return APFS_ERR_INVAL;
    }
    buf = omap->host->alloc(omap->block_size);
    if (buf == NULL) {
        txn->free_node(txn->ctx, oid, paddr);
        return APFS_ERR_NOMEM;
    }
    memset(buf, 0, omap->block_size);
    apfs_put_le64(buf + 8, paddr);
    apfs_put_le64(buf + 16, xid);
    apfs_put_le32(buf + 24, APFS_OBJ_PHYSICAL | APFS_TYPE_OMAP);
    apfs_put_le32(buf + 28, 0);
    apfs_put_le32(buf + 32, omap->flags);
    apfs_put_le32(buf + 36, omap->snap_count);
    apfs_put_le32(buf + 40, omap->tree_type);
    apfs_put_le32(buf + 44, omap->snapshot_tree_type);
    apfs_put_le64(buf + 48, omap->tree.root_paddr);
    apfs_put_le64(buf + 56, omap->snapshot_tree_oid);
    apfs_put_le64(buf + 64, omap->most_recent_snap);
    apfs_put_le64(buf + 72, omap->pending_revert_min);
    apfs_put_le64(buf + 80, omap->pending_revert_max);
    apfs_put_le64(buf, apfs_fletcher64(buf, omap->block_size));
    err = omap->host->write_blocks(omap->host->dev, paddr, 1, buf);
    omap->host->free(buf, omap->block_size);
    if (err != 0) {
        txn->free_node(txn->ctx, oid, paddr);
        return APFS_ERR_IO;
    }
    old = omap->oid;
    omap->oid = paddr;
    omap->tree_oid = omap->tree.root_paddr;
    if (old != 0 && old != paddr)
        txn->free_node(txn->ctx, old, old);
    *new_paddr = paddr;
    return APFS_ERR_OK;
}

int apfs_omap_create(struct apfs_host *host, uint32_t block_size, uint32_t flags,
                     const struct apfs_btree_txn *txn, struct apfs_omap *out)
{
    uint64_t addr = 0;
    int err;

    if (out == NULL || txn == NULL)
        return APFS_ERR_INVAL;
    if ((flags & ~OMAP_FLAGS_MASK) != 0)
        return APFS_ERR_UNSUPPORTED;
    if (block_size < OMAP_PHYS_SIZE)
        return APFS_ERR_INVAL;
    memset(out, 0, sizeof(*out));
    out->host = host;
    out->block_size = block_size;
    out->flags = flags;
    out->tree_type = APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE;
    out->snapshot_tree_type = APFS_OBJ_PHYSICAL | APFS_TYPE_BTREE;
    err = apfs_btree_create(host, block_size, APFS_OBJ_PHYSICAL, APFS_TYPE_OMAP,
                            APFS_BTREE_SEQUENTIAL_INSERT | APFS_BTREE_PHYSICAL, 16, 16, 0, txn,
                            &out->tree);
    if (err != APFS_ERR_OK)
        return err;
    out->tree_open = 1;
    out->tree_oid = out->tree.root_paddr;
    err = apfs_omap_write_phys(out, txn, txn->xid, &addr);
    if (err != APFS_ERR_OK) {
        out->tree_open = 0;
        return err;
    }
    return APFS_ERR_OK;
}
