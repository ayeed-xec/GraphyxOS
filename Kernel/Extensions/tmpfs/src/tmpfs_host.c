/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the core asks of its host, and the locks' group. */

#include <sys/param.h>

#include <sys/errno.h>
#include <sys/systm.h>

#include <IOKit/IOLib.h>
#include <ipc/ipc_port.h>
#include <kern/zalloc.h>
#include <mach/mach_vm.h>
#include <mach/memory_object_types.h>
#include <mach/vm_map.h>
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

/*
 * The contents of a chunk are in an object of the VM system that no address space holds, as the
 * memory of shm_open(2) is. The system compresses or swaps its pages like those of any program,
 * and the kernel's own address space has a part of it only while that part is copied.
 */
void *tmpfs_host_backing_new(size_t size)
{
    memory_object_size_t got = size;
    ipc_port_t entry = IPC_PORT_NULL;

    if (mach_make_memory_entry_64(VM_MAP_NULL, &got, 0, MAP_MEM_NAMED_CREATE | VM_PROT_DEFAULT,
                                  &entry, IPC_PORT_NULL) != KERN_SUCCESS)
        return NULL;
    return entry;
}

void tmpfs_host_backing_free(void *backing)
{
    ipc_port_release_send((ipc_port_t)backing);
}

void *tmpfs_host_backing_map(void *backing, size_t offset, size_t length)
{
    mach_vm_offset_t address = 0;

    if (mach_vm_map(kernel_map, &address, length, 0,
                    VM_FLAGS_ANYWHERE | VM_MAKE_TAG(VM_KERN_MEMORY_FILE), (ipc_port_t)backing,
                    offset, FALSE, VM_PROT_DEFAULT, VM_PROT_DEFAULT,
                    VM_INHERIT_NONE) != KERN_SUCCESS)
        return NULL;
    return (void *)address;
}

void tmpfs_host_backing_unmap(void *address, size_t length)
{
    (void)mach_vm_deallocate(kernel_map, (mach_vm_offset_t)address, length);
}
