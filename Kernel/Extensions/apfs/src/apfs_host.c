/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the core asks of its host: blocks through the buffer cache, memory and a log. */

#include <sys/param.h>

#include <sys/buf.h>
#include <sys/errno.h>
#include <sys/systm.h>

#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

#include "apfs_vfs.h"

lck_grp_t *apfs_lock_group;

int apfs_locks_init(void)
{
    apfs_lock_group = lck_grp_alloc_init("apfs", LCK_GRP_ATTR_NULL);
    return apfs_lock_group == NULL ? ENOMEM : 0;
}

void apfs_locks_free(void)
{
    if (apfs_lock_group != NULL)
        lck_grp_free(apfs_lock_group);
    apfs_lock_group = NULL;
}

int apfs_errno(int error)
{
    switch (error) {
    case APFS_ERR_OK:
        return 0;
    case APFS_ERR_INVAL:
        return EINVAL;
    case APFS_ERR_NOMEM:
        return ENOMEM;
    case APFS_ERR_NOTFOUND:
        return ENOENT;
    case APFS_ERR_UNSUPPORTED:
        return ENOTSUP;
    case APFS_ERR_MAGIC:
        return EINVAL; /* another file system's device, which the VFS goes on to offer to others */
    case APFS_ERR_OVERFLOW:
        return ERANGE;
    case APFS_ERR_NOSPACE:
        return ENOSPC;
    case APFS_ERR_NAMETOOLONG:
        return ENAMETOOLONG;
    default:
        return EIO;
    }
}

static int host_read(void *dev, uint64_t paddr, uint32_t count, void *into)
{
    struct apfs_mounted *m = dev;
    const uint32_t size = m->host.block_size;
    const uint64_t ratio = size / m->device_block;
    uint8_t *p = into;

    if (paddr > (uint64_t)INT64_MAX / ratio - count)
        return APFS_ERR_BOUNDS;
    for (uint32_t i = 0; i < count; i++, p += size) {
        buf_t bp = NULL;
        errno_t error;

        error = buf_meta_bread(m->device, (daddr64_t)((paddr + i) * ratio), (int)size, NOCRED, &bp);
        if (error == 0 && buf_resid(bp) != 0)
            error = EIO; /* the device ends inside the block */
        if (error == 0)
            memcpy(p, (const void *)buf_dataptr(bp), size);
        if (bp != NULL) {
            /* The probe reads block 0 in a size of its own, and so may the next file system. */
            if (paddr == 0)
                buf_markinvalid(bp);
            buf_brelse(bp);
        }
        if (error != 0)
            return APFS_ERR_IO;
    }
    return APFS_ERR_OK;
}

static void *host_alloc(size_t n)
{
    return IOMallocZeroData(n);
}

static void host_free(void *p, size_t n)
{
    if (p != NULL)
        IOFreeData(p, n);
}

static void host_log(int level, const char *what, void *arg)
{
    const struct apfs_mounted *m = arg;

    (void)level;
    printf("apfs: %s: %s\n", m->mp != NULL ? vfs_statfs(m->mp)->f_mntfromname : "?", what);
}

void apfs_host_init(struct apfs_mounted *m)
{
    m->host.dev = m;
    m->host.read_blocks = host_read;
    m->host.alloc = host_alloc;
    m->host.free = host_free;
    m->host.log = host_log;
    m->host.log_arg = m;
}
