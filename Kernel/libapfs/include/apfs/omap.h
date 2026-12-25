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
    struct apfs_btree tree;
    int tree_open;
};

int apfs_omap_open(struct apfs_host *host, uint32_t block_size, uint64_t oid,
                   struct apfs_omap *omap);
int apfs_omap_lookup(const struct apfs_omap *omap, uint64_t oid, uint64_t xid,
                     struct apfs_omap_val *out);

#endif
