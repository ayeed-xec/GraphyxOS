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

// dcfa911d-26eb-469f-a220-38b7dc461220 as the firmware stores it.
const uint8_t efi_memory_attributes_guid[16] = {0x1d, 0x91, 0xfa, 0xdc, 0xeb, 0x26, 0x9f, 0x46,
                                                0xa2, 0x20, 0x38, 0xb7, 0xdc, 0x46, 0x12, 0x20};

// More entries than any firmware has runtime image sections.
#define ATTRIBUTES_MAX 1024u
#define ATTRIBUTES_DESCRIPTOR_MAX 512u

const struct efi_memory_attributes_table *
runtime_attributes(const struct efi_configuration_table *tables, efi_uintn count)
{
    if (tables == 0)
        return 0;
    for (efi_uintn i = 0; i < count; i++) {
        efi_uintn same = 0;
        while (same < 16 && tables[i].guid[same] == efi_memory_attributes_guid[same])
            same++;
        if (same == 16)
            return (const struct efi_memory_attributes_table *)tables[i].table;
    }
    return 0;
}

static const struct efi_memory_descriptor *
attributes_at(const struct efi_memory_attributes_table *table, uint32_t index)
{
    return (const struct efi_memory_descriptor *)(uintptr_t)((const uint8_t *)(table + 1) +
                                                             (uint64_t)index *
                                                                 table->descriptor_size);
}

static int table_reads(const struct efi_memory_attributes_table *table)
{
    return table->number_of_entries != 0 && table->number_of_entries <= ATTRIBUTES_MAX &&
           table->descriptor_size >= sizeof(struct efi_memory_descriptor) &&
           table->descriptor_size <= ATTRIBUTES_DESCRIPTOR_MAX;
}

const struct efi_memory_descriptor *
runtime_attributes_entry(const struct efi_memory_attributes_table *table, uint32_t index)
{
    if (table == 0 || !table_reads(table) || index >= table->number_of_entries)
        return 0;
    return attributes_at(table, index);
}

// 1 when the descriptor is whole pages inside the address space.
static int well_formed(const struct efi_memory_descriptor *d)
{
    return (d->physical_start & (EFI_PAGE_SIZE - 1)) == 0 && d->number_of_pages != 0 &&
           d->number_of_pages <= MAX_PAGES &&
           d->physical_start / EFI_PAGE_SIZE + d->number_of_pages <= MAX_PAGES;
}

static uint64_t end_of(const struct efi_memory_descriptor *d)
{
    return d->physical_start + d->number_of_pages * EFI_PAGE_SIZE;
}

static int is_runtime_code(const struct efi_memory_descriptor *d)
{
    return is_runtime(d) && d->type == EfiRuntimeServicesCode;
}

// The piece of `d` that starts at `from`: its type and end. Pieces of one
// type that touch are one piece.
static enum runtime_split_result piece(const struct efi_memory_descriptor *d,
                                       const struct efi_memory_attributes_table *table,
                                       uint64_t from, uint32_t *type, uint64_t *end)
{
    const uint64_t limit = end_of(d);
    uint64_t at = from;
    uint32_t kind = 0;

    while (at < limit) {
        const struct efi_memory_descriptor *entry = 0;
        uint32_t entry_kind;

        for (uint32_t i = 0; i < table->number_of_entries && entry == 0; i++) {
            const struct efi_memory_descriptor *e = attributes_at(table, i);
            if (e->physical_start <= at && at < end_of(e))
                entry = e;
        }
        if (entry == 0)
            return RUNTIME_SPLIT_UNCOVERED;
        // Executed: only what the firmware itself holds read-only.
        if ((entry->attribute & (EFI_MEMORY_RO | EFI_MEMORY_XP)) == EFI_MEMORY_RO)
            entry_kind = EfiRuntimeServicesCode;
        else
            entry_kind = EfiRuntimeServicesData;
        if (kind == 0)
            kind = entry_kind;
        else if (kind != entry_kind)
            break;
        at = end_of(entry) < limit ? end_of(entry) : limit;
    }
    *type = kind;
    *end = at;
    return RUNTIME_SPLIT_OK;
}

enum runtime_split_result runtime_split(struct firmware_memory_map *map,
                                        const struct efi_memory_attributes_table *table,
                                        uint64_t *code, uint64_t *data)
{
    efi_uintn count = memory_map_count(map);
    efi_uintn extra = 0;

    *code = 0;
    *data = 0;
    if (table == 0)
        return RUNTIME_SPLIT_NO_TABLE;
    if (map->descriptor_size < sizeof(struct efi_memory_descriptor) || !table_reads(table))
        return RUNTIME_SPLIT_MALFORMED;
    for (uint32_t i = 0; i < table->number_of_entries; i++) {
        const struct efi_memory_descriptor *e = attributes_at(table, i);
        if (!well_formed(e))
            return RUNTIME_SPLIT_MALFORMED;
        // Two entries for one page could say two things about it.
        for (uint32_t j = 0; j < i; j++) {
            const struct efi_memory_descriptor *o = attributes_at(table, j);
            if (e->physical_start < end_of(o) && o->physical_start < end_of(e))
                return RUNTIME_SPLIT_MALFORMED;
        }
    }

    // First what it takes, so that a refusal leaves the map as it was.
    for (efi_uintn i = 0; i < count; i++) {
        const struct efi_memory_descriptor *d = memory_map_at(map, i);
        uint64_t at;
        efi_uintn pieces = 0;

        if (!is_runtime_code(d))
            continue;
        if (!well_formed(d))
            return RUNTIME_SPLIT_MALFORMED;
        for (at = d->physical_start; at < end_of(d);) {
            uint32_t type;
            uint64_t end;
            enum runtime_split_result result = piece(d, table, at, &type, &end);

            if (result != RUNTIME_SPLIT_OK)
                return result;
            at = end;
            pieces++;
        }
        extra += pieces - 1;
    }
    if (extra > (map->capacity - map->size) / map->descriptor_size)
        return RUNTIME_SPLIT_NO_ROOM;

    for (efi_uintn i = 0; i < memory_map_count(map); i++) {
        struct efi_memory_descriptor *d = memory_map_at(map, i);
        struct efi_memory_descriptor whole;
        uint64_t at;

        if (!is_runtime_code(d))
            continue;
        whole = *d;
        for (at = whole.physical_start; at < end_of(&whole);) {
            uint32_t type = 0;
            uint64_t end = 0;
            uint8_t *here = (uint8_t *)memory_map_at(map, i);

            (void)piece(&whole, table, at, &type, &end);
            if (at != whole.physical_start) {
                // Make room for one more descriptor and start it as a copy.
                uint8_t *last = (uint8_t *)map->buf + map->size;
                while (last != here) {
                    last--;
                    last[map->descriptor_size] = last[0];
                }
                map->size += map->descriptor_size;
                // Every byte the firmware put in the descriptor stays with its pieces.
                for (efi_uintn k = 0; k < map->descriptor_size; k++)
                    here[k] = (here - map->descriptor_size)[k];
            }
            d = (struct efi_memory_descriptor *)(void *)here;
            d->type = type;
            d->physical_start = at;
            d->virtual_start = whole.virtual_start + (at - whole.physical_start);
            d->number_of_pages = (end - at) / EFI_PAGE_SIZE;
            if (type == EfiRuntimeServicesCode)
                *code += d->number_of_pages;
            else
                *data += d->number_of_pages;
            at = end;
            if (at < end_of(&whole))
                i++;
        }
    }
    return RUNTIME_SPLIT_OK;
}

uint32_t efi_crc32(const void *data, efi_uintn length)
{
    const uint8_t *bytes = data;
    uint32_t crc = 0xffffffffu;

    for (efi_uintn i = 0; i < length; i++) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void runtime_withhold(struct efi_system_table *st)
{
    st->runtime_services = 0;
    st->hdr.crc32 = 0;
    // A header size that is not a system table's leaves a table the kernel
    // does not take at all, which withholds the services as well.
    if (st->hdr.header_size >= sizeof(st->hdr) && st->hdr.header_size <= EFI_PAGE_SIZE)
        st->hdr.crc32 = efi_crc32(st, st->hdr.header_size);
}
