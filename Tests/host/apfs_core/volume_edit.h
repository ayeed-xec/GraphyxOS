/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef VOLUME_EDIT_H
#define VOLUME_EDIT_H

/*
 * Changes a volume through the transaction writer as a file system would, by extended attributes
 * of one of its files: for the tests, until there is a file system that writes.
 */

#include <apfs/apfs.h>
#include <apfs/txn.h>

#include <stdio.h>
#include <string.h>

#define BLOCK 4096u
#define ATTRIBUTES 600u
#define XATTR_EMBEDDED 2u
#define VOLUME(field) offsetof(struct apfs_apfs_superblock, field)

/* ---- the attributes ---- */

static uint32_t attribute_name(uint32_t i, char name[64])
{
    /* Names of several lengths, so that keys are not all alike. */
    return (uint32_t)snprintf(name, 64, "org.example.%03u%.*s", i, (int)(i % 17u),
                              ".abcdefghijklmno");
}

/* An attribute can have several values, one after the other. */
static uint32_t attribute_value(uint32_t i, uint32_t version, uint8_t value[1024])
{
    const uint32_t len = (i * 37u + version * 101u) % 700u + 1u;
    uint32_t k;

    for (k = 0; k < len; k++)
        value[k] = (uint8_t)(i * 7u + version * 13u + k);
    return len;
}

/* The order of the file-system tree: object, record type, and for attributes the name. */
static int compare(const uint8_t *entry, uint32_t entry_len, const void *target, uint32_t len)
{
    const uint8_t *key = target;
    const uint64_t a = apfs_le64(entry);
    const uint64_t b = apfs_le64(key);
    uint32_t i;

    (void)len;
    if (apfs_jkey_id(a) != apfs_jkey_id(b))
        return apfs_jkey_id(a) < apfs_jkey_id(b) ? -1 : 1;
    if (apfs_jkey_type(a) != apfs_jkey_type(b))
        return apfs_jkey_type(a) < apfs_jkey_type(b) ? -1 : 1;
    for (i = 10; i < entry_len; i++) {
        if (entry[i] != key[i])
            return entry[i] < key[i] ? -1 : 1;
        if (key[i] == 0)
            break;
    }
    return 0;
}

static uint32_t make_key(uint8_t key[128], uint64_t file, uint32_t i)
{
    char name[64];
    const uint32_t n = attribute_name(i, name) + 1u;

    apfs_put_le64(key, file | (uint64_t)APFS_XATTR << 60);
    apfs_put_le16(key + 8, (uint16_t)n);
    memcpy(key + 10, name, n);
    return 10u + n;
}

/* ---- one transaction on the volume ---- */

struct volume {
    uint64_t oid;
    uint8_t sb[BLOCK];
    struct apfs_omap omap;
    struct apfs_btree tree;
};

static int open_volume(struct apfs_host *host, struct apfs_writer *w,
                       struct apfs_txn_virtual *store, struct apfs_txn *t, struct volume *v)
{
    struct apfs_omap_val val;
    int rc = apfs_omap_lookup(apfs_writer_omap(w), v->oid, UINT64_MAX, &val);

    if (rc == APFS_ERR_OK && host->read_blocks(host->dev, val.ov_paddr, 1, v->sb) != 0)
        rc = APFS_ERR_IO;
    if (rc == APFS_ERR_OK)
        rc = apfs_obj_verify(v->sb, BLOCK);
    if (rc == APFS_ERR_OK)
        rc = apfs_omap_open(host, BLOCK, UINT64_MAX, apfs_le64(v->sb + VOLUME(apfs_omap_oid)),
                            &v->omap);
    if (rc == APFS_ERR_OK)
        rc = apfs_txn_virtual_init(store, t, &v->omap);
    if (rc == APFS_ERR_OK)
        rc = apfs_omap_lookup(&v->omap, apfs_le64(v->sb + VOLUME(apfs_root_tree_oid)), UINT64_MAX,
                              &val);
    if (rc == APFS_ERR_OK)
        rc = apfs_btree_open_at(host, BLOCK, UINT64_MAX,
                                apfs_le64(v->sb + VOLUME(apfs_root_tree_oid)), val.ov_paddr,
                                APFS_TYPE_FSTREE, &v->tree);
    v->tree.resolve = apfs_txn_virtual_resolve;
    v->tree.resolve_ctx = store;
    return rc;
}

/* Gives the volume its new object map and superblock. */
static int close_volume(struct apfs_txn *t, struct volume *v, uint64_t nodes)
{
    const uint64_t now = v->tree.node_count + v->omap.tree.node_count;
    uint64_t blocks = apfs_le64(v->sb + VOLUME(apfs_fs_alloc_count));
    uint64_t paddr = 0;
    int rc = apfs_omap_write_phys(&v->omap, apfs_txn_physical(t), &paddr);

    if (rc != APFS_ERR_OK)
        return rc;
    blocks = blocks + now - nodes;
    apfs_put_le64(v->sb + VOLUME(apfs_fs_alloc_count), blocks);
    if (now > nodes)
        apfs_put_le64(v->sb + VOLUME(apfs_total_blocks_alloced),
                      apfs_le64(v->sb + VOLUME(apfs_total_blocks_alloced)) + now - nodes);
    else
        apfs_put_le64(v->sb + VOLUME(apfs_total_blocks_freed),
                      apfs_le64(v->sb + VOLUME(apfs_total_blocks_freed)) + nodes - now);
    apfs_put_le64(v->sb + VOLUME(apfs_omap_oid), paddr);
    apfs_put_le64(v->sb + 16, apfs_txn_xid(t));
    apfs_put_le64(v->sb, apfs_fletcher64(v->sb, BLOCK));
    return apfs_txn_set_object(t, v->oid, BLOCK, v->sb, NULL);
}

/* Gives the attribute this value, whether it is there or not. */
static int set_attribute(struct volume *v, const struct apfs_txn_virtual *store, uint64_t file,
                         uint32_t i, uint32_t version, uint32_t flags)
{
    uint8_t key[128];
    uint8_t val[1028];
    const uint32_t n = make_key(key, file, i);
    const uint32_t len = attribute_value(i, version, val + 4);

    apfs_put_le16(val, XATTR_EMBEDDED);
    apfs_put_le16(val + 2, (uint16_t)len);
    return apfs_btree_insert(&v->tree, &store->nodes, compare, key, n, val, len + 4u, flags);
}

static int remove_attribute(struct volume *v, const struct apfs_txn_virtual *store, uint64_t file,
                            uint32_t i)
{
    uint8_t key[128];
    const uint32_t n = make_key(key, file, i);

    return apfs_btree_delete(&v->tree, &store->nodes, compare, key, n);
}

static uint64_t find_file(struct apfs_host *host, const char *name, uint64_t *volume)
{
    struct apfs_volume vol;
    struct apfs_drec entry;
    struct apfs_nx nx;
    uint64_t file = 0;

    memset(&vol, 0, sizeof(vol));
    memset(&nx, 0, sizeof(nx));
    if (apfs_nx_open(host, &nx) != APFS_ERR_OK ||
        apfs_volume_open(host, &nx, nx.fs_oid[0], &vol) != APFS_ERR_OK)
        return 0;
    if (apfs_volume_lookup(&vol, 2, (const uint8_t *)name, (uint32_t)strlen(name), &entry) ==
        APFS_ERR_OK)
        file = entry.file_id;
    *volume = nx.fs_oid[0];
    apfs_volume_close(&vol);
    return file;
}

#endif
