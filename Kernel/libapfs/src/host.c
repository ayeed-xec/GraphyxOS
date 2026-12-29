/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>

int apfs_host_check(const struct apfs_host *host, int read_only)
{
    if (host == NULL)
        return APFS_ERR_INVAL;
    if (host->read_blocks == NULL || host->alloc == NULL || host->free == NULL)
        return APFS_ERR_INVAL;
    if (!read_only && host->write_blocks == NULL)
        return APFS_ERR_INVAL;
    /* A write host without a barrier cannot honour checkpoint ordering: a
     * commit must be able to flush its data before the superblock points at
     * it, so refuse to open for writing. */
    if (!read_only && host->barrier == NULL)
        return APFS_ERR_INVAL;
    return APFS_ERR_OK;
}
