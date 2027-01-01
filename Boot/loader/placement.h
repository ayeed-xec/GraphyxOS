// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_PLACEMENT_H
#define LOADER_PLACEMENT_H

#include "efi.h"
#include "kernelimg.h"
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
 * The runtime window follows the memory map, so it stays where the kernel's
 * early map reaches however large the files are. The RAM disk and the static
 * trust cache (ADR-165) come last and are recorded in /chosen/memory-map; a
 * later stage that adds kext images puts them there too.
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
    uint64_t trust_cache;
    uint64_t trust_cache_pages;
    uint64_t runtime;
    uint64_t runtime_pages;
    uint64_t end;
    // Pages that carry content the loader writes: all but the window's.
    uint64_t content_pages;
};

// Lays the arena out from the sizes of its contents. Returns 0, or -1 when it
// would not end at or below 4 GB, where boot_args' 32-bit fields stop.
int arena_layout(uint64_t image_end, uint64_t device_tree_bytes, uint64_t memory_map_bytes,
                 uint64_t ramdisk_bytes, uint64_t trust_cache_bytes, uint64_t runtime_pages,
                 struct boot_arena *out);

// The same, with the RAM disk in whole pages of ramdisk_align bytes, a power
// of two of at least EFI_PAGE_SIZE: the kernel's page size, since XNU maps a
// RAMDisk root page by page (16 KiB on arm64). ramdisk_pages still counts
// EFI pages, and the trust cache follows the RAM disk. Returns -1 also for an
// alignment it cannot use.
int arena_layout_aligned(uint64_t image_end, uint64_t device_tree_bytes, uint64_t memory_map_bytes,
                         uint64_t ramdisk_bytes, uint64_t ramdisk_align, uint64_t trust_cache_bytes,
                         uint64_t runtime_pages, struct boot_arena *out);

/*
 * x86_64 xnu's early map of physical memory (osfmk/i386/i386_init.c,
 * Idle_PTs_init): NKPT (500) page tables of 4 KiB pages at the kernel's base,
 * so the first 1000 MiB, where a kernel address names the physical address
 * that is its offset from the base (ID_MAP_VTOP). xnu reads the firmware's
 * tables through it before it maps the runtime regions. This is the one
 * answer to "which physical page does the early map show at this address":
 * returns 0 and the physical address when [virt, virt + size) lies inside the
 * map, and -1 when it does not.
 */
#define STATIC_MAP_BASE KERNEL_BASE_X86_64
#define STATIC_MAP_BYTES (500ull << 21)
int static_map_physical(uint64_t virt, uint64_t size, uint64_t *phys);

/*
 * Where arm64's memory window ends (ADR-613). The kernel takes all of
 * [physBase, physBase + memSize) above its own data as free memory, whatever
 * the firmware's map says of it. A framebuffer the firmware made in that memory
 * is still being shown, and the panic region must outlive the kernel (ADR-615),
 * so the window ends below each of them, on a 16 KiB kernel page. floor is the
 * end of what the kernel already uses; kept 0 means that there is nothing.
 * Returns 0 when what is kept begins in the last page the kernel uses.
 */
uint64_t memory_window_end(uint64_t top, uint64_t floor, uint64_t kept);

#endif
