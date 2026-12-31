/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_NX_H
#define APFS_NX_H

#include <apfs/host.h>
#include <apfs/types.h>

struct apfs_nx {
    struct apfs_host *host;
    uint32_t block_size;
    uint64_t block_count;
    uint64_t xid;
    uint64_t omap_oid;
    uint64_t spaceman_oid;
    uint32_t max_fs;
    uint64_t fs_oid[APFS_NX_MAX_FILE_SYSTEMS];
    uint64_t checkpoint_paddr;
    uint32_t checkpoint_count;
    uint64_t xp_desc_base;
    uint32_t xp_desc_blocks;
    uint64_t xp_data_base;
    uint32_t xp_data_blocks;
    uint64_t sb_paddr;  /* the checkpoint's superblock */
    uint32_t fallbacks; /* newer checkpoints that were damaged and passed over */
    int unread;         /* one of them only because of a read error */
};

int apfs_nx_open(struct apfs_host *host, struct apfs_nx *nx);
/* The same, but takes a checkpoint older than this transaction, 0 for any: the newer ones count as
 * damaged, for a caller that found them so. */
int apfs_nx_open_before(struct apfs_host *host, uint64_t before, struct apfs_nx *nx);
int apfs_nx_checkpoint_lookup(const struct apfs_nx *nx, uint64_t oid, uint64_t *paddr_out);
/* Finds any checkpoint object by oid, including ones larger than a block. */
int apfs_nx_checkpoint_lookup_size(const struct apfs_nx *nx, uint64_t oid, uint64_t *paddr_out,
                                   uint32_t *size_out);
/* The free blocks of the container, which its volumes share. */
int apfs_nx_free_blocks(const struct apfs_nx *nx, uint64_t *out);

#endif
