// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "memory.h"

#include <mach/mach_vm.h>
#include <stdlib.h>
#include <sys/mman.h>

#include "port.h"

struct shared {
    struct shared *next;
    mach_vm_address_t address;
    mach_vm_size_t size;
    mach_port_t right;
};
static struct shared *all; // only the control thread

void *memory_make(size_t size, bool programs_write)
{
    const mach_port_t self = mach_task_self();
    struct shared *new = calloc(1, sizeof *new);
    if (new == NULL || size == 0) {
        free(new);
        return NULL;
    }
    new->size = mach_vm_round_page(size);
    memory_object_size_t made = new->size;
    mach_port_t whole = MACH_PORT_NULL;
    bool good = mach_make_memory_entry_64(self, &made, 0,
                                          MAP_MEM_NAMED_CREATE | VM_PROT_READ | VM_PROT_WRITE,
                                          &whole, MACH_PORT_NULL) == KERN_SUCCESS;
    good = good && made ==
                       new->size &&mach_vm_map(self, &new->address, new->size, 0, VM_FLAGS_ANYWHERE,
                                               whole, 0, FALSE, VM_PROT_READ | VM_PROT_WRITE,
                                               VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_NONE) ==
                       KERN_SUCCESS;
    if (good && !programs_write) {
        made = new->size;
        good = mach_make_memory_entry_64(self, &made, 0, VM_PROT_READ, &new->right, whole) ==
                   KERN_SUCCESS &&
               made == new->size;
        audio_port_release(whole);
    }
    else {
        new->right = whole;
    }
    if (!good) {
        if (new->address != 0) {
            mach_vm_deallocate(self, new->address, new->size);
        }
        audio_port_release(new->right);
        free(new);
        return NULL;
    }
    // The threads of the cards must not wait for a page. Without the right to keep them in, they
    // are at least there now.
    (void)mlock((void *)(uintptr_t) new->address, new->size);
    new->next = all;
    all = new;
    return (void *)(uintptr_t) new->address;
}

static struct shared **find(const void *memory)
{
    struct shared **place = &all;
    while (*place != NULL && (*place)->address != (mach_vm_address_t)(uintptr_t)memory) {
        place = &(*place)->next;
    }
    return place;
}

void memory_end(void *memory)
{
    struct shared **place = find(memory);
    struct shared *one = *place;
    if (one == NULL) {
        return;
    }
    *place = one->next;
    mach_vm_deallocate(mach_task_self(), one->address, one->size);
    audio_port_release(one->right);
    free(one);
}

mach_port_t memory_right(const void *memory)
{
    const struct shared *one = *find(memory);
    return one == NULL ? MACH_PORT_NULL : one->right;
}
