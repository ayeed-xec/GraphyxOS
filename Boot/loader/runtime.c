// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "runtime.h"

// A descriptor cannot describe more pages than a 64-bit address space holds.
#define MAX_PAGES (1ull << 52)

static int is_runtime(const struct efi_memory_descriptor *d)
{
    return (d->attribute & EFI_MEMORY_RUNTIME) != 0;
}

uint64_t count_runtime_pages(const struct firmware_memory_map *map)
{
    uint64_t pages = 0;
    efi_uintn count = memory_map_count(map);
    for (efi_uintn i = 0; i < count; i++) {
        const struct efi_memory_descriptor *d = memory_map_at(map, i);
        if (!is_runtime(d))
            continue;
        if (d->number_of_pages > MAX_PAGES || pages + d->number_of_pages > MAX_PAGES)
            return MAX_PAGES;
        pages += d->number_of_pages;
    }
    return pages;
}

int runtime_assign(struct firmware_memory_map *map, struct runtime_window *window)
{
    efi_uintn count = memory_map_count(map);
    if (count_runtime_pages(map) > window->pages)
        return -1;
    if ((window->virt & (EFI_PAGE_SIZE - 1)) != 0 || (window->phys & (EFI_PAGE_SIZE - 1)) != 0)
        return -1;
    if (window->pages > MAX_PAGES || window->virt + window->pages * EFI_PAGE_SIZE < window->virt)
        return -1;

    uint64_t used = 0;
    uint32_t regions = 0;
    for (efi_uintn i = 0; i < count; i++) {
        struct efi_memory_descriptor *d = memory_map_at(map, i);
        if (!is_runtime(d)) {
            d->virtual_start = 0;
            continue;
        }
        d->virtual_start = window->virt + used * EFI_PAGE_SIZE;
        used += d->number_of_pages;
        regions++;
    }
    window->used = used;
    window->regions = regions;
    return 0;
}

uint64_t runtime_virtual(const struct firmware_memory_map *map, uint64_t phys)
{
    efi_uintn count = memory_map_count(map);
    for (efi_uintn i = 0; i < count; i++) {
        const struct efi_memory_descriptor *d = memory_map_at(map, i);
        if (!is_runtime(d) || d->virtual_start == 0 || phys < d->physical_start)
            continue;
        uint64_t offset = phys - d->physical_start;
        if (offset / EFI_PAGE_SIZE < d->number_of_pages)
            return d->virtual_start + offset;
    }
    return 0;
}

efi_status apply_virtual_address_map(struct efi_runtime_services *rt,
                                     struct firmware_memory_map *map)
{
    if (rt == 0 || rt->set_virtual_address_map == 0 || map->size == 0 ||
        map->descriptor_size < sizeof(struct efi_memory_descriptor))
        return EFI_INVALID_PARAMETER;
    return rt->set_virtual_address_map(map->size, map->descriptor_size, map->descriptor_version,
                                       map->buf);
}
