// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "memmap.h"

#define BELOW_4G 0xffffffffull
#define MEMORY_MAP_SLACK 8
#define EXIT_BOOT_ATTEMPTS 8

// Allocating the buffer adds descriptors to the map it is meant to hold, so it
// is sized with slack; a failed ExitBootServices may grow the map again, and
// by then the slack is all there is.
static efi_status memory_map_grow(struct efi_boot_services *bs, struct firmware_memory_map *map,
                                  efi_uintn needed)
{
    if (map->fixed)
        return EFI_BUFFER_TOO_SMALL;
    if (map->buf) {
        bs->free_pages((uint64_t)(uintptr_t)map->buf, EFI_SIZE_TO_PAGES(map->capacity));
        map->buf = 0;
        map->capacity = 0;
    }
    efi_uintn bytes = needed + map->descriptor_size * MEMORY_MAP_SLACK;
    uint64_t pages = EFI_SIZE_TO_PAGES(bytes);
    uint64_t addr = BELOW_4G;
    efi_status status =
        bs->allocate_pages(EFI_ALLOCATE_MAX_ADDRESS, EfiRuntimeServicesData, pages, &addr);
    if (status != EFI_SUCCESS)
        return status;
    map->buf = (struct efi_memory_descriptor *)(uintptr_t)addr;
    map->capacity = pages * EFI_PAGE_SIZE;
    return EFI_SUCCESS;
}

efi_status memory_map_read(struct efi_boot_services *bs, struct firmware_memory_map *map)
{
    for (int attempt = 0; attempt < EXIT_BOOT_ATTEMPTS; attempt++) {
        map->size = map->capacity;
        efi_status status = bs->get_memory_map(&map->size, map->buf, &map->key,
                                               &map->descriptor_size, &map->descriptor_version);
        if (status != EFI_BUFFER_TOO_SMALL)
            return status;
        status = memory_map_grow(bs, map, map->size);
        if (status != EFI_SUCCESS)
            return status;
    }
    return EFI_BUFFER_TOO_SMALL;
}

efi_status leave_boot_services(struct efi_boot_services *bs, efi_handle image,
                               struct firmware_memory_map *map)
{
    for (int attempt = 0; attempt < EXIT_BOOT_ATTEMPTS; attempt++) {
        map->size = map->capacity;
        efi_status status = bs->get_memory_map(&map->size, map->buf, &map->key,
                                               &map->descriptor_size, &map->descriptor_version);
        if (status == EFI_BUFFER_TOO_SMALL && !map->exit_called) {
            status = memory_map_grow(bs, map, map->size);
            if (status != EFI_SUCCESS)
                return status;
            continue;
        }
        if (status != EFI_SUCCESS)
            return status;
        status = bs->exit_boot_services(image, map->key);
        map->exit_called = 1;
        if (status != EFI_INVALID_PARAMETER)
            return status;
    }
    return EFI_INVALID_PARAMETER;
}

static int usable_memory_type(uint32_t type)
{
    switch (type) {
    case EfiConventionalMemory:
    case EfiLoaderCode:
    case EfiLoaderData:
    case EfiBootServicesCode:
    case EfiBootServicesData:
    case EfiRuntimeServicesCode:
    case EfiRuntimeServicesData:
    case EfiACPIReclaimMemory:
        return 1;
    default:
        return 0;
    }
}

uint64_t physical_memory_size(const struct firmware_memory_map *map)
{
    uint64_t total = 0;
    for (efi_uintn off = 0; off + map->descriptor_size <= map->size; off += map->descriptor_size) {
        const struct efi_memory_descriptor *d =
            (const struct efi_memory_descriptor *)(uintptr_t)((const uint8_t *)map->buf + off);
        // ACPI NVS and PAL code are RAM too; they are only kept out of the
        // span physical_memory_top() reports.
        if (usable_memory_type(d->type) || d->type == EfiACPIMemoryNVS || d->type == EfiPalCode)
            total += d->number_of_pages * EFI_PAGE_SIZE;
    }
    return total;
}

uint64_t physical_memory_top(const struct firmware_memory_map *map)
{
    uint64_t top = 0;
    for (efi_uintn off = 0; off + map->descriptor_size <= map->size; off += map->descriptor_size) {
        const struct efi_memory_descriptor *d =
            (const struct efi_memory_descriptor *)(uintptr_t)((const uint8_t *)map->buf + off);
        if (!usable_memory_type(d->type))
            continue;
        uint64_t end = d->physical_start + d->number_of_pages * EFI_PAGE_SIZE;
        if (end > top)
            top = end;
    }
    return top;
}
