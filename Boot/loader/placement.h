// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_PLACEMENT_H
#define LOADER_PLACEMENT_H

#include "efi.h"
#include "memmap.h"

/*
 * Where the kernel and the loader's hand-off data go (Docs/BootArgs.md).
 *
 * x86_64 XNU runs at the physical address its link address implies and with
 * kslide 0 the loader may not move it, so [kaddr, kaddr + ksize) is a fixed
 * range. What the firmware keeps there decides whether the kernel can be
 * loaded at all:
 *
 *  - free memory can be claimed before ExitBootServices;
 *  - boot-services and loader memory is the firmware's until
 *    ExitBootServices and nobody's afterwards, so the range can be filled
 *    once boot services are gone;
 *  - anything else (runtime services, ACPI, reserved, memory-mapped I/O, or
 *    an address the map does not describe) stays the firmware's for good.
 */
enum placement_kind {
    PLACEMENT_FREE = 0,    // every page is conventional memory
    PLACEMENT_RECLAIM = 1, // usable, but some pages only after ExitBootServices
    PLACEMENT_BLOCKED = 2  // some page can never be the kernel's
};

#define PLACEMENT_NO_DESCRIPTOR 0xffffffffu

struct kernel_placement {
    enum placement_kind kind;
    uint64_t free_pages;
    uint64_t reclaim_pages;
    // For PLACEMENT_BLOCKED: the first page that is in the way and the
    // type of its descriptor, or PLACEMENT_NO_DESCRIPTOR.
    uint64_t blocked_at;
    uint32_t blocked_type;
};

// Classifies [start, end), both page aligned, against the map.
void placement_check(const struct firmware_memory_map *map, uint64_t start, uint64_t end,
                     struct kernel_placement *out);

/*
 * The arena: everything the kernel reads from the loader, directly above the
 * kernel image and inside ksize, so XNU's static map covers it and
 * pmap_bootstrap never hands it out (BUG-25). Each part owns whole pages:
 * XNU frees the device tree's pages once IOKit has copied it
 * (IODTFreeLoaderInfo), and repoints the runtime window's addresses at the
 * firmware's runtime regions (runtime.h).
 *
 * A later stage that adds a RAM disk or kext images puts them between the
 * memory map and the runtime window, where the static map also covers them,
 * and records them in /chosen/memory-map.
 */
struct boot_arena {
    uint64_t base; // == boot_args
    uint64_t boot_args;
    uint64_t device_tree;
    uint64_t device_tree_pages;
    uint64_t memory_map;
    uint64_t memory_map_pages;
    uint64_t ramdisk;
    uint64_t ramdisk_pages;
    uint64_t runtime;
    uint64_t runtime_pages;
    uint64_t end;
    // Pages that carry content the loader writes: everything below runtime.
    uint64_t content_pages;
};

// Lays the arena out from the sizes of its contents. Returns 0, or -1 when it
// would not end at or below 4 GB, where boot_args' 32-bit fields stop.
int arena_layout(uint64_t image_end, uint64_t device_tree_bytes, uint64_t memory_map_bytes,
                 uint64_t ramdisk_bytes, uint64_t runtime_pages, struct boot_arena *out);

#endif
