/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "../include/efi_memory_store.h"

/*
 * A record: attributes (4 bytes), name bytes with the terminator (4), value
 * bytes (4), the GUID (16), the name in UCS-2, the value. Records are packed;
 * removing one moves those behind it down.
 */
#define RECORD_HEADER 28u

static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void write32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void copy(uint8_t *to, const uint8_t *from, uint64_t count)
{
    /* Upwards: also right for moving records down over a removed one. */
    for (uint64_t i = 0; i < count; i++)
        to[i] = from[i];
}

static int same(const uint8_t *a, const uint8_t *b, uint64_t count)
{
    for (uint64_t i = 0; i < count; i++) {
        if (a[i] != b[i])
            return 0;
    }
    return 1;
}

/* The bytes of a name with its terminator, or 0 for one that is empty or
 * longer than a name may be. */
static uint32_t name_bytes(const uint16_t *name)
{
    uint32_t units = 0;

    while (units < EFI_VAR_NAME_UNITS && name[units] != 0)
        units++;
    return units == 0 || units == EFI_VAR_NAME_UNITS ? 0 : 2 * (units + 1);
}

static uint64_t record_size(const uint8_t *record)
{
    return (uint64_t)RECORD_HEADER + read32(record + 4) + read32(record + 8);
}

/* The record of a variable, or the end of the records. */
static uint64_t find(const struct efi_memory_store *store, const uint16_t *name, uint32_t bytes,
                     const struct efi_guid *guid)
{
    uint64_t at = 0;

    while (at < store->used) {
        const uint8_t *record = store->bytes + at;

        if (read32(record + 4) == bytes && same(record + 12, guid->bytes, 16) &&
            same(record + RECORD_HEADER, (const uint8_t *)name, bytes))
            return at;
        at += record_size(record);
    }
    return store->used;
}

static uint64_t store_get(void *context, const uint16_t *name, const struct efi_guid *guid,
                          uint32_t *attributes, uint64_t *size, void *data)
{
    const struct efi_memory_store *store = (const struct efi_memory_store *)context;
    const uint32_t bytes = name ? name_bytes(name) : 0;
    const uint8_t *record;
    uint64_t at;
    uint32_t length;

    if (bytes == 0 || guid == NULL || size == NULL)
        return EFI_VAR_INVALID_PARAMETER;
    at = find(store, name, bytes, guid);
    if (at == store->used)
        return EFI_VAR_NOT_FOUND;
    record = store->bytes + at;
    length = read32(record + 8);
    if (attributes)
        *attributes = read32(record);
    if (*size < length || data == NULL) {
        *size = length;
        return EFI_VAR_BUFFER_TOO_SMALL;
    }
    copy((uint8_t *)data, record + RECORD_HEADER + bytes, length);
    *size = length;
    return EFI_VAR_SUCCESS;
}

static uint64_t store_next(void *context, uint64_t *name_size, uint16_t *name,
                           struct efi_guid *guid)
{
    const struct efi_memory_store *store = (const struct efi_memory_store *)context;
    const uint8_t *record;
    uint64_t at = 0;
    uint32_t bytes;

    if (name_size == NULL || name == NULL || guid == NULL || *name_size < 2)
        return EFI_VAR_INVALID_PARAMETER;
    if (name[0] != 0) {
        /* The name given has to end inside the buffer it came in. */
        uint64_t units = 0;

        while (units < *name_size / 2 && name[units] != 0)
            units++;
        bytes = units < *name_size / 2 ? name_bytes(name) : 0;
        if (bytes == 0)
            return EFI_VAR_INVALID_PARAMETER;
        at = find(store, name, bytes, guid);
        if (at == store->used)
            return EFI_VAR_INVALID_PARAMETER;
        at += record_size(store->bytes + at);
    }
    if (at >= store->used)
        return EFI_VAR_NOT_FOUND;
    record = store->bytes + at;
    bytes = read32(record + 4);
    if (*name_size < bytes) {
        *name_size = bytes;
        return EFI_VAR_BUFFER_TOO_SMALL;
    }
    copy((uint8_t *)name, record + RECORD_HEADER, bytes);
    copy(guid->bytes, record + 12, 16);
    *name_size = bytes;
    return EFI_VAR_SUCCESS;
}

static uint64_t store_set(void *context, const uint16_t *name, const struct efi_guid *guid,
                          uint32_t attributes, uint64_t size, const void *data)
{
    struct efi_memory_store *store = (struct efi_memory_store *)context;
    const uint32_t bytes = name ? name_bytes(name) : 0;
    uint64_t at, old = 0, need;
    uint8_t *record;

    if (bytes == 0 || guid == NULL || (size != 0 && data == NULL))
        return EFI_VAR_INVALID_PARAMETER;
    if (size > EFI_VAR_DATA_MAX)
        return EFI_VAR_OUT_OF_RESOURCES;
    at = find(store, name, bytes, guid);
    if (at != store->used) {
        record = store->bytes + at;
        /* UEFI 2.10, 8.2.3: a variable keeps the attributes it was made with. */
        if (size != 0 && read32(record) != attributes)
            return EFI_VAR_INVALID_PARAMETER;
        old = record_size(record);
    }
    else if (size == 0) {
        return EFI_VAR_NOT_FOUND;
    }
    need = size != 0 ? RECORD_HEADER + bytes + size : 0;
    if (need > store->capacity - (store->used - old))
        return EFI_VAR_OUT_OF_RESOURCES;
    if (old != 0) {
        copy(store->bytes + at, store->bytes + at + old, store->used - at - old);
        store->used -= old;
    }
    if (size == 0)
        return EFI_VAR_SUCCESS;
    record = store->bytes + store->used;
    write32(record, attributes);
    write32(record + 4, bytes);
    write32(record + 8, (uint32_t)size);
    copy(record + 12, guid->bytes, 16);
    copy(record + RECORD_HEADER, (const uint8_t *)name, bytes);
    copy(record + RECORD_HEADER + bytes, (const uint8_t *)data, size);
    store->used += need;
    return EFI_VAR_SUCCESS;
}

static uint64_t store_query(void *context, uint32_t attributes, uint64_t *total,
                            uint64_t *remaining, uint64_t *largest)
{
    const struct efi_memory_store *store = (const struct efi_memory_store *)context;

    (void)attributes;
    if (total == NULL || remaining == NULL || largest == NULL)
        return EFI_VAR_INVALID_PARAMETER;
    *total = store->capacity;
    *remaining = store->capacity - store->used;
    *largest = *remaining > RECORD_HEADER ? *remaining - RECORD_HEADER : 0;
    if (*largest > EFI_VAR_DATA_MAX)
        *largest = EFI_VAR_DATA_MAX;
    return EFI_VAR_SUCCESS;
}

void efi_memory_store_init(struct efi_memory_store *store, uint8_t *bytes, uint64_t capacity)
{
    store->bytes = bytes;
    store->capacity = capacity;
    store->used = 0;
}

void efi_memory_store_services(struct efi_memory_store *store,
                               struct efi_variable_services *services)
{
    services->context = store;
    services->get = store_get;
    services->next = store_next;
    services->set = store_set;
    services->query = store_query;
}
