/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_OMAP_H
#define APFS_OMAP_H

#include <apfs/btree.h>
#include <apfs/host.h>
#include <apfs/types.h>

struct apfs_omap {
    struct apfs_host *host;
    uint32_t block_size;
    uint64_t oid;
    uint64_t tree_oid;
    uint32_t flags;
    uint32_t tree_type;
    uint32_t snap_count;
    uint32_t snapshot_tree_type;
    uint64_t snapshot_tree_oid;
    uint64_t most_recent_snap;
    uint64_t pending_revert_min;
    uint64_t pending_revert_max;
    struct apfs_btree tree;
    int tree_open;
};

int apfs_omap_open(struct apfs_host *host, uint32_t block_size, uint64_t oid,
                   struct apfs_omap *omap);
int apfs_omap_lookup(const struct apfs_omap *omap, uint64_t oid, uint64_t xid,
                     struct apfs_omap_val *out);
/* Creates an object map (its physical object and an empty mapping tree) in
 * txn. The map's block address is left in out->oid. */
int apfs_omap_create(struct apfs_host *host, uint32_t block_size, uint32_t flags,
                     const struct apfs_btree_txn *txn, struct apfs_omap *out);
/* Inserts the mapping (oid, xid) -> (flags, size, paddr). Older versions of the
 * same oid stay in the tree for readers at older transactions. */
int apfs_omap_set(struct apfs_omap *omap, const struct apfs_btree_txn *txn, uint64_t oid,
                  uint64_t xid, uint32_t flags, uint32_t size, uint64_t paddr);
/* Writes a new copy of the omap_phys object for the tree's current root, frees
 * the previous copy and puts the new block address in *new_paddr. */
int apfs_omap_write_phys(struct apfs_omap *omap, const struct apfs_btree_txn *txn, uint64_t xid,
                         uint64_t *new_paddr);

#endif
