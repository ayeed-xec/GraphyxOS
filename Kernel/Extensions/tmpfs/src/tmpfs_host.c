/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the core asks of its host, and the locks' group. */

#include <sys/param.h>

#include <sys/errno.h>
#include <sys/systm.h>

#include <IOKit/IOLib.h>
#include <kern/zalloc.h>
#include <mach/mach_vm.h>
#include <vm/vm_kern.h>

#include "tmpfs_vfs.h"

lck_grp_t *tmpfs_lock_group;

int tmpfs_locks_init(void)
{
    tmpfs_lock_group = lck_grp_alloc_init("tmpfs", LCK_GRP_ATTR_NULL);
    return tmpfs_lock_group == NULL ? ENOMEM : 0;
}

void tmpfs_locks_free(void)
{
    if (tmpfs_lock_group != NULL)
        lck_grp_free(tmpfs_lock_group);
    tmpfs_lock_group = NULL;
}

struct tmpfs_chunk *tmpfs_host_chunk_new(void)
{
    return IOMallocType(struct tmpfs_chunk);
}

void tmpfs_host_chunk_free(struct tmpfs_chunk *chunk)
{
    IOFreeType(chunk, struct tmpfs_chunk);
}

struct tmpfs_entry *tmpfs_host_entry_new(void)
{
    return IOMallocType(struct tmpfs_entry);
}

void tmpfs_host_entry_free(struct tmpfs_entry *entry)
{
    IOFreeType(entry, struct tmpfs_entry);
}

void *tmpfs_host_data_new(size_t size)
{
    return IOMallocZeroData(size);
}

void tmpfs_host_data_free(void *data, size_t size)
{
    IOFreeData(data, size);
}

void *tmpfs_host_pageable_new(size_t size)
{
    vm_offset_t address = 0;

    if (kmem_alloc_pageable(kernel_map, &address, size) != KERN_SUCCESS)
        return NULL;
    return (void *)address;
}

void tmpfs_host_pageable_free(void *memory, size_t size)
{
    kmem_free(kernel_map, (vm_offset_t)memory, size);
}
