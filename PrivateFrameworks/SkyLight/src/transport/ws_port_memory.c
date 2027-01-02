// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_port_memory.h"
#include "ws_port_mapping.h"

#include <mach/mach_vm.h>
#include <mach_debug/ipc_info.h>
#include <stdlib.h>

struct ws_port_memory {
    mach_port_t right;
    mach_vm_address_t address; // 0 when it is not ours
    mach_vm_size_t size;
    size_t holders;
};

struct ws_port_memory *ws_port_memory_create_with_right(mach_port_t right)
{
    struct ws_port_memory *memory = calloc(1, sizeof *memory);
    if (memory == NULL) {
        mach_port_deallocate(mach_task_self(), right);
        return NULL;
    }
    memory->right = right;
    memory->holders = 1;
    return memory;
}

struct ws_port_memory *ws_port_memory_create(size_t size)
{
    const mach_vm_size_t whole = ws_port_mapping_size(size);
    memory_object_size_t made = whole;
    memory_object_size_t shared = whole;
    mach_port_t all = MACH_PORT_NULL;
    mach_port_t reading = MACH_PORT_NULL;
    mach_vm_address_t address = 0;
    if (whole == 0)
        return NULL;
    // One object however large it is, which memory of mach_vm_allocate would not be.
    if (mach_make_memory_entry_64(mach_task_self(), &made, 0,
                                  MAP_MEM_NAMED_CREATE | VM_PROT_READ | VM_PROT_WRITE, &all,
                                  MACH_PORT_NULL) != KERN_SUCCESS)
        return NULL;
    // The entry that is given away does not allow writing.
    bool ok = made == whole && mach_make_memory_entry_64(mach_task_self(), &shared, 0, VM_PROT_READ,
                                                         &reading, all) == KERN_SUCCESS;
    ok = ok && shared == whole &&
         mach_vm_map(mach_task_self(), &address, whole, 0, VM_FLAGS_ANYWHERE, all, 0, FALSE,
                     VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE,
                     VM_INHERIT_NONE) == KERN_SUCCESS;
    mach_port_deallocate(mach_task_self(), all);
    if (!ok) {
        if (reading != MACH_PORT_NULL)
            mach_port_deallocate(mach_task_self(), reading);
        return NULL;
    }
    struct ws_port_memory *memory = ws_port_memory_create_with_right(reading);
    if (memory == NULL) {
        mach_vm_deallocate(mach_task_self(), address, whole);
        return NULL;
    }
    memory->address = address;
    memory->size = whole;
    return memory;
}

void *ws_port_memory_address(const struct ws_port_memory *memory)
{
    return (void *)(uintptr_t)memory->address;
}

mach_port_t ws_port_memory_right(const struct ws_port_memory *memory)
{
    return memory->right;
}

void ws_port_memory_retain(struct ws_port_memory *memory)
{
    memory->holders++;
}

void ws_port_memory_release(struct ws_port_memory *memory)
{
    if (memory == NULL || --memory->holders > 0)
        return;
    if (memory->address != 0)
        mach_vm_deallocate(mach_task_self(), memory->address, memory->size);
    mach_port_deallocate(mach_task_self(), memory->right);
    free(memory);
}

// ---- in the server ----

mach_vm_size_t ws_port_mapping_size(uint64_t size)
{
    return size > UINT64_MAX - vm_page_size ? 0 : mach_vm_round_page(size);
}

// An entry can also stand for a range of a map (MAP_MEM_VM_SHARE), of as many pieces as its maker
// likes. Each would be a piece of the server's map, and the time for them is everybody's. So the
// kernel is asked before anything is mapped: this changes nothing, and is refused for such a range.
static bool is_one_object(mach_port_t entry)
{
    memory_object_size_t size = 0;
    mach_port_t none = MACH_PORT_NULL;
    return mach_make_memory_entry_64(mach_task_self(), &size, 0, MAP_MEM_ONLY | MAP_MEM_NOOP, &none,
                                     entry) == KERN_SUCCESS;
}

// Nothing that the program does later can make a read of this memory fail: it is all there, the
// kernel's own, and cannot be emptied. Memory that is none of these two cannot become one. One
// object is one region.
static bool mapping_lasts(const struct ws_port_mapping *mapping)
{
    mach_vm_address_t start = mapping->address;
    mach_vm_size_t size = 0;
    natural_t depth = 0;
    vm_region_submap_short_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_SUBMAP_SHORT_INFO_COUNT_64;
    int state = 0;
    return mach_vm_region_recurse(mach_task_self(), &start, &size, &depth,
                                  (vm_region_recurse_info_t)&info, &count) == KERN_SUCCESS &&
           start <= mapping->address && size >= mapping->address - start + mapping->size &&
           !info.is_submap && !info.external_pager && (info.protection & VM_PROT_READ) != 0 &&
           mach_vm_purgable_control(mach_task_self(), mapping->address, VM_PURGABLE_GET_STATE,
                                    &state) == KERN_INVALID_ARGUMENT;
}

bool ws_port_map(mach_port_t right, uint64_t size, struct ws_port_mapping *out)
{
    natural_t object = IPC_OTYPE_NONE;
    mach_vm_address_t hidden = 0;
    if (!MACH_PORT_VALID(right) ||
        mach_port_kobject(mach_task_self(), right, &object, &hidden) != KERN_SUCCESS ||
        object != IPC_OTYPE_NAMED_ENTRY || !is_one_object(right))
        return false;
    struct ws_port_mapping mapping = {.size = ws_port_mapping_size(size)};
    // The kernel compares `size` with the entry's.
    if (mapping.size == 0 ||
        mach_vm_map(mach_task_self(), &mapping.address, size, 0, VM_FLAGS_ANYWHERE, right, 0, FALSE,
                    VM_PROT_READ, VM_PROT_READ, VM_INHERIT_NONE) != KERN_SUCCESS)
        return false;
    if (!mapping_lasts(&mapping)) {
        ws_port_unmap(&mapping);
        return false;
    }
    mapping.pixels = mapping.address;
    *out = mapping;
    return true;
}

void ws_port_unmap(const struct ws_port_mapping *mapping)
{
    mach_vm_deallocate(mach_task_self(), mapping->address, mapping->size);
}
