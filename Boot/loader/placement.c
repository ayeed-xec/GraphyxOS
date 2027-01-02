// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "placement.h"

#define PLACEMENT_4G 0x100000000ull

static const struct efi_memory_descriptor *descriptor_of(const struct firmware_memory_map *map,
                                                         uint64_t addr)
{
    efi_uintn count = memory_map_count(map);
    for (efi_uintn i = 0; i < count; i++) {
        const struct efi_memory_descriptor *d = memory_map_at(map, i);
        if (addr < d->physical_start)
            continue;
        if ((addr - d->physical_start) / EFI_PAGE_SIZE < d->number_of_pages)
            return d;
    }
    return 0;
}

void placement_check(const struct firmware_memory_map *map, uint64_t start, uint64_t end,
                     struct kernel_placement *out)
{
    out->kind = PLACEMENT_FREE;
    out->free_pages = 0;
    out->reclaim_pages = 0;
    out->blocked_at = 0;
    out->blocked_type = 0;

    uint64_t at = start;
    while (at < end) {
        const struct efi_memory_descriptor *d = descriptor_of(map, at);
        int free = 0;
        int reclaim = 0;
        if (d != 0 && (d->attribute & EFI_MEMORY_RUNTIME) == 0) {
            free = d->type == EfiConventionalMemory;
            reclaim = d->type == EfiLoaderCode || d->type == EfiLoaderData ||
                      d->type == EfiBootServicesCode || d->type == EfiBootServicesData;
        }
        if (!free && !reclaim) {
            out->kind = PLACEMENT_BLOCKED;
            out->blocked_at = at;
            out->blocked_type = d != 0 ? d->type : PLACEMENT_NO_DESCRIPTOR;
            return;
        }
        uint64_t d_end = d->physical_start + d->number_of_pages * EFI_PAGE_SIZE;
        uint64_t stop = d_end < end ? d_end : end;
        uint64_t pages = (stop - at) / EFI_PAGE_SIZE;
        if (free)
            out->free_pages += pages;
        else
            out->reclaim_pages += pages;
        at = stop;
    }
    if (out->reclaim_pages != 0)
        out->kind = PLACEMENT_RECLAIM;
}

int arena_layout(uint64_t image_end, uint64_t device_tree_bytes, uint64_t memory_map_bytes,
                 uint64_t ramdisk_bytes, uint64_t trust_cache_bytes, uint64_t runtime_pages,
                 struct boot_arena *out)
{
    return arena_layout_aligned(image_end, device_tree_bytes, memory_map_bytes, ramdisk_bytes,
                                EFI_PAGE_SIZE, trust_cache_bytes, runtime_pages, out);
}

int arena_layout_aligned(uint64_t image_end, uint64_t device_tree_bytes, uint64_t memory_map_bytes,
                         uint64_t ramdisk_bytes, uint64_t ramdisk_align, uint64_t trust_cache_bytes,
                         uint64_t runtime_pages, struct boot_arena *out)
{
    if (image_end > PLACEMENT_4G || device_tree_bytes > PLACEMENT_4G ||
        memory_map_bytes > PLACEMENT_4G || ramdisk_bytes > PLACEMENT_4G ||
        trust_cache_bytes > PLACEMENT_4G || runtime_pages > PLACEMENT_4G / EFI_PAGE_SIZE)
        return -1;
    if (ramdisk_align < EFI_PAGE_SIZE || ramdisk_align > PLACEMENT_4G ||
        (ramdisk_align & (ramdisk_align - 1)) != 0)
        return -1;
    uint64_t rd_mask = ramdisk_align - 1;
    out->base = (image_end + EFI_PAGE_SIZE - 1) & ~(uint64_t)(EFI_PAGE_SIZE - 1);
    out->boot_args = out->base;
    out->device_tree = out->boot_args + EFI_PAGE_SIZE;
    out->device_tree_pages = EFI_SIZE_TO_PAGES(device_tree_bytes);
    out->memory_map = out->device_tree + out->device_tree_pages * EFI_PAGE_SIZE;
    out->memory_map_pages = EFI_SIZE_TO_PAGES(memory_map_bytes);
    // The window comes before the RAM disk: its place must not depend on the
    // size of a file, because the kernel reaches it through its early map.
    out->runtime = out->memory_map + out->memory_map_pages * EFI_PAGE_SIZE;
    out->runtime_pages = runtime_pages;
    out->ramdisk = (out->runtime + runtime_pages * EFI_PAGE_SIZE + rd_mask) & ~rd_mask;
    out->ramdisk_pages = ((ramdisk_bytes + rd_mask) & ~rd_mask) / EFI_PAGE_SIZE;
    out->trust_cache = out->ramdisk + out->ramdisk_pages * EFI_PAGE_SIZE;
    out->trust_cache_pages = EFI_SIZE_TO_PAGES(trust_cache_bytes);
    out->end = out->trust_cache + out->trust_cache_pages * EFI_PAGE_SIZE;
    out->content_pages = (out->end - out->base) / EFI_PAGE_SIZE - runtime_pages;
    if (out->end > PLACEMENT_4G)
        return -1;
    return 0;
}

int static_map_physical(uint64_t virt, uint64_t size, uint64_t *phys)
{
    if (virt < STATIC_MAP_BASE)
        return -1;
    uint64_t offset = virt - STATIC_MAP_BASE;
    if (offset > STATIC_MAP_BYTES || size > STATIC_MAP_BYTES - offset)
        return -1;
    *phys = offset;
    return 0;
}

uint64_t memory_window_end(uint64_t top, uint64_t floor, uint64_t kept)
{
    if (kept < floor || kept >= top)
        return top;
    kept &= ~0x3fffull;
    return kept < floor ? 0 : kept;
}
