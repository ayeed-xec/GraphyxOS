// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "nvram.h"

// What the firmware keeps at the start of the unit: its variable store, the
// working block and the spare of its fault-tolerant write, one erase block
// each (edk2 ArmVirtPkg/VarStore.fdf.inc). The banks must lie behind it.
#define FIRMWARE_BLOCKS 3u

// struct v3_store_header, packed, little-endian.
enum {
    AT_SIGNATURE = 0,
    AT_SIZE = 4,
    AT_GENERATION = 8,
    AT_STATE = 12,
    AT_FLAGS = 13,
    AT_VERSION = 14,
    AT_SYSTEM_SIZE = 16,
    AT_COMMON_SIZE = 20,
};

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

int nvram_region(uint64_t base, uint64_t size, uint64_t limit, uint64_t *banks)
{
    const uint64_t need = (uint64_t)NVRAM_BANK_SIZE * (FIRMWARE_BLOCKS + NVRAM_BANK_COUNT);

    *banks = 0;
    if (size < need || size % NVRAM_BANK_SIZE != 0 || base % NVRAM_BANK_SIZE != 0)
        return -1;
    if (base == 0 || base >= limit || size > limit - base)
        return -1;
    *banks = base + size - (uint64_t)NVRAM_BANK_SIZE * NVRAM_BANK_COUNT;
    return 0;
}

// xnu's valid_store_header.
static int is_store(const uint8_t *header)
{
    return le32(header + AT_SIGNATURE) == NVRAM_STORE_SIGNATURE &&
           header[AT_VERSION] == NVRAM_STORE_VERSION;
}

// What xnu takes on trust when it unserializes the image: it refuses a size
// that is not the bank's, and subtracts the header from common_size unchecked.
static int sizes_hold(const uint8_t *header)
{
    const uint32_t system = le32(header + AT_SYSTEM_SIZE);
    const uint32_t common = le32(header + AT_COMMON_SIZE);

    return le32(header + AT_SIZE) == NVRAM_BANK_SIZE && common >= NVRAM_STORE_HEADER &&
           common <= NVRAM_BANK_SIZE && system <= NVRAM_BANK_SIZE - common;
}

// The sizes of a store on this board: no system partition, all of it common.
static void put_sizes(uint8_t *header)
{
    put32(header + AT_SIZE, NVRAM_BANK_SIZE);
    put32(header + AT_SYSTEM_SIZE, 0);
    put32(header + AT_COMMON_SIZE, NVRAM_BANK_SIZE);
}

void nvram_choose(const uint8_t headers[NVRAM_BANK_COUNT][NVRAM_STORE_HEADER],
                  struct nvram_store *store)
{
    int found = 0;

    uint32_t highest = 0;

    store->current_bank = 0;
    for (uint32_t bank = 0; bank < NVRAM_BANK_COUNT; bank++) {
        const uint32_t generation = le32(headers[bank] + AT_GENERATION);

        if (is_store(headers[bank]) && generation >= highest) {
            store->current_bank = bank;
            highest = generation;
            found = 1;
        }
    }
    store->fresh = !found;
}

void nvram_image(const struct nvram_store *store, const uint8_t *bank, uint8_t *image)
{
    if (!store->fresh) {
        for (uint32_t i = 0; i < NVRAM_BANK_SIZE; i++)
            image[i] = bank[i];
        if (!sizes_hold(image))
            put_sizes(image);
        return;
    }
    // An erased bank with a header.
    for (uint32_t i = 0; i < NVRAM_BANK_SIZE; i++)
        image[i] = 0xff;
    put32(image + AT_SIGNATURE, NVRAM_STORE_SIGNATURE);
    put32(image + AT_GENERATION, 0);
    image[AT_STATE] = 0xfe;
    image[AT_FLAGS] = 0;
    image[AT_VERSION] = NVRAM_STORE_VERSION;
    image[15] = 0;
    put_sizes(image);
}
