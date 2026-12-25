// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_MEMMAP_H
#define LOADER_MEMMAP_H

#include "efi.h"

// The UEFI memory map the kernel receives: the exact map whose key
// ExitBootServices accepted, in a buffer below 4 GB that outlives boot
// services (boot_args.MemoryMap is a 32-bit physical address).
struct firmware_memory_map {
    struct efi_memory_descriptor *buf;
    efi_uintn capacity;
    efi_uintn size;
    efi_uintn key;
    efi_uintn descriptor_size;
    uint32_t descriptor_version;
    // The map may be preset by the loader into an arena it owns (BUG-25), in
    // which case it is fixed: the buffer is inside ksize and must not move.
    int fixed;
    // Set once ExitBootServices has been called, successfully or not. From
    // then on only GetMemoryMap may be called (UEFI 2.10, 7.4), so a failure
    // must not return into the firmware.
    int exit_called;
};

// The firmware's descriptors may be longer than the structure this loader
// knows (UEFI 2.10, 7.2: step by DescriptorSize), so they are reached by index.
static inline efi_uintn memory_map_count(const struct firmware_memory_map *map)
{
    return map->descriptor_size == 0 ? 0 : map->size / map->descriptor_size;
}

static inline struct efi_memory_descriptor *memory_map_at(const struct firmware_memory_map *map,
                                                          efi_uintn index)
{
    return (struct efi_memory_descriptor *)(uintptr_t)((uint8_t *)map->buf +
                                                       index * map->descriptor_size);
}

// Reads the current map into map->buf without exiting boot services, growing
// the buffer when the map is not fixed. The loader sizes its arena and decides
// where the kernel can go from this snapshot.
efi_status memory_map_read(struct efi_boot_services *bs, struct firmware_memory_map *map);

efi_status leave_boot_services(struct efi_boot_services *bs, efi_handle image,
                               struct firmware_memory_map *map);

// boot_args.PhysicalMemorySize: every byte the firmware describes as RAM,
// summed from the map that was handed to the kernel. The types are the ones
// XNU itself counts as RAM (osfmk/i386/i386_vm_init.c, sane_size).
uint64_t physical_memory_size(const struct firmware_memory_map *map);

// End of the same memory: arm64's memSize is the span from physBase up to it.
uint64_t physical_memory_top(const struct firmware_memory_map *map);

#endif
