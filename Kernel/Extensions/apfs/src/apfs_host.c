/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the core asks of its host: blocks, memory and a log. The blocks come straight from the
 * device, in runs: the core has a cache of its own for metadata (read-write.md, section 2).
 */

#include <sys/param.h>

#include <sys/buf.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <sys/time.h>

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
    case APFS_ERR_EXIST:
        return EEXIST;
    case APFS_ERR_NOTDIR:
        return ENOTDIR;
    case APFS_ERR_ISDIR:
        return EISDIR;
    case APFS_ERR_NOTEMPTY:
        return ENOTEMPTY;
    case APFS_ERR_PERM:
        return EPERM;
    case APFS_ERR_LINKS:
        return EMLINK;
    case APFS_ERR_TOOBIG:
        return EFBIG;
    case APFS_ERR_RANGE:
        return ERANGE;
    default:
        return EIO;
    }
}

uint64_t apfs_now(void)
{
    struct timespec now;

    nanotime(&now);
    return (uint64_t)now.tv_sec * NSEC_PER_SEC + (uint64_t)now.tv_nsec;
}

static int transfer(struct apfs_mounted *m, uint64_t paddr, uint32_t count, uint8_t *memory,
                    int direction)
{
    const uint32_t size = m->host.block_size;
    const uint64_t ratio = size / m->device_block;
    const uint32_t most = APFS_SPAN / size;

    if (paddr > (uint64_t)INT64_MAX / ratio - count)
        return APFS_ERR_BOUNDS;
    while (count != 0) {
        const uint32_t n = MIN(count, most);
        buf_t bp = buf_alloc(m->device);
        errno_t error;

        buf_setflags(bp, direction);
        buf_setlblkno(bp, (daddr64_t)(paddr * ratio));
        buf_setblkno(bp, (daddr64_t)(paddr * ratio));
        buf_setdataptr(bp, (uintptr_t)memory);
        buf_setsize(bp, n * size);
        buf_setcount(bp, n * size);
        if (direction == B_WRITE)
            vnode_startwrite(m->device);
        /* What it returns is also in the buffer. */
        (void)VNOP_STRATEGY(bp);
        error = buf_biowait(bp);
        if (error == 0 && buf_resid(bp) != 0)
            error = EIO; /* the device ends inside the run */
        buf_free(bp);
        if (error != 0)
            return APFS_ERR_IO;
        paddr += n;
        memory += (size_t)n * size;
        count -= n;
    }
    return APFS_ERR_OK;
}

static int host_read(void *dev, uint64_t paddr, uint32_t count, void *into)
{
    return transfer(dev, paddr, count, into, B_READ);
}

static int host_write(void *dev, uint64_t paddr, uint32_t count, const void *from)
{
    return transfer(dev, paddr, count, __DECONST(uint8_t *, from), B_WRITE);
}

/* Everything written is on the disk, not in a cache of it, when this returns. */
static int host_barrier(void *dev)
{
    const struct apfs_mounted *m = dev;
    dk_synchronize_t all;

    memset(&all, 0, sizeof(all));
    return VNOP_IOCTL(m->device, DKIOCSYNCHRONIZE, (caddr_t)&all, 0, vfs_context_kernel()) == 0
               ? APFS_ERR_OK
               : APFS_ERR_IO;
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

void apfs_host_init(struct apfs_mounted *m, bool writing)
{
    memset(&m->host, 0, sizeof(m->host));
    m->host.dev = m;
    m->host.read_blocks = host_read;
    m->host.write_blocks = writing ? host_write : NULL;
    m->host.barrier = writing ? host_barrier : NULL;
    m->host.alloc = host_alloc;
    m->host.free = host_free;
    m->host.log = host_log;
    m->host.log_arg = m;
}
