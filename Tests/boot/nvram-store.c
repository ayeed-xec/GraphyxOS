// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host-side tests for the loader's NVRAM store code (Boot/loader/nvram.c): the
// bank headers come from a flash anything may have written, and what the
// loader makes of them goes into the kernel, whose V3 handler trusts the
// header's sizes (Kernel/xnu/iokit/Kernel/IONVRAMV3Handler.cpp,
// unserializeImage). So every answer is checked against what that handler
// would do with it.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvram.h"

static int failures, passes;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("not ok: %s\n", what);
        failures++;
    }
    else {
        passes++;
    }
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void header(uint8_t *h, uint32_t generation, uint32_t size, uint32_t system, uint32_t common)
{
    memcpy(h, "3VVN", 4); // 'NVV3' little-endian
    put32(h + 4, size);
    put32(h + 8, generation);
    h[12] = 0xfe;
    h[13] = 0;
    h[14] = 1;
    h[15] = 0;
    put32(h + 16, system);
    put32(h + 20, common);
}

// What xnu's unserializeImage needs to take the image and stay in bounds.
static int kernel_takes(const uint8_t *image)
{
    return le32(image) == 0x4e565633u && image[14] == 1 && le32(image + 4) == NVRAM_BANK_SIZE &&
           le32(image + 20) >= NVRAM_STORE_HEADER && le32(image + 20) <= NVRAM_BANK_SIZE &&
           le32(image + 16) <= NVRAM_BANK_SIZE - le32(image + 20);
}

// xnu's findCurrentBank, word for word, on the same headers.
static uint32_t kernel_bank(const uint8_t h[NVRAM_BANK_COUNT][NVRAM_STORE_HEADER])
{
    uint32_t max = 0, current = 0;
    for (uint32_t i = 0; i < NVRAM_BANK_COUNT; i++) {
        uint32_t generation = le32(h[i] + 8);
        if (le32(h[i]) == 0x4e565633u && h[i][14] == 1 && generation >= max) {
            current = i;
            max = generation;
        }
    }
    return current;
}

static uint32_t seed = 0x2545f491u;

static uint32_t next(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

int main(void)
{
    uint8_t h[NVRAM_BANK_COUNT][NVRAM_STORE_HEADER];
    struct nvram_store store;
    uint8_t *bank = malloc(NVRAM_BANK_SIZE);
    uint8_t *image = malloc(NVRAM_BANK_SIZE);
    uint64_t banks = 1;
    const uint64_t ram = 0x40000000ull;

    if (bank == NULL || image == NULL)
        return 2;

    // Where the banks are.
    check(nvram_region(0x04000000ull, 0x04000000ull, ram, &banks) == 0 && banks == 0x07f80000ull,
          "the banks are the last two blocks of QEMU virt's second flash unit");
    check(nvram_region(0x04000000ull, 5u * NVRAM_BANK_SIZE, ram, &banks) == 0 &&
              banks == 0x04000000ull + 3u * NVRAM_BANK_SIZE,
          "the smallest unit holds the firmware's three blocks and the banks");
    check(nvram_region(0x04000000ull, 4u * NVRAM_BANK_SIZE, ram, &banks) == -1 && banks == 0,
          "a unit with no room behind the firmware's part is refused");
    check(nvram_region(0x04000000ull, 0, ram, &banks) == -1, "an empty unit is refused");
    check(nvram_region(0x04000000ull, 0x04000100ull, ram, &banks) == -1,
          "a size that is not whole blocks is refused");
    check(nvram_region(0x04000100ull, 0x04000000ull, ram, &banks) == -1,
          "a base that is not on a block is refused");
    check(nvram_region(0, 0x04000000ull, ram, &banks) == -1, "a unit at address 0 is refused");
    check(nvram_region(0x3c000000ull, 0x04000000ull, ram, &banks) == 0,
          "a unit that ends where RAM starts is taken");
    check(nvram_region(0x3c040000ull, 0x04000000ull, ram, &banks) == -1,
          "a unit that reaches into RAM is refused");
    check(nvram_region(ram, 0x04000000ull, ram, &banks) == -1, "a unit in RAM is refused");
    check(nvram_region(0xffffffffffc00000ull, 0x04000000ull, ~0ull, &banks) == -1,
          "a unit that wraps the address space is refused");
    check(nvram_region(0x04000000ull, 0xfffffffffffc0000ull, ram, &banks) == -1,
          "a size near 2^64 is refused");

    // A blank flash.
    memset(h, 0xff, sizeof(h));
    nvram_choose(h, &store);
    check(store.fresh == 1 && store.current_bank == 0, "an erased flash gives a fresh store");
    memset(image, 0, NVRAM_BANK_SIZE);
    nvram_image(&store, NULL, image);
    check(kernel_takes(image), "the kernel takes the fresh store");
    check(le32(image + 8) == 0, "the fresh store has generation 0");
    check(le32(image + 16) == 0 && le32(image + 20) == NVRAM_BANK_SIZE,
          "the fresh store is all common partition");
    int erased = 1;
    for (uint32_t i = NVRAM_STORE_HEADER; i < NVRAM_BANK_SIZE; i++)
        erased &= image[i] == 0xff;
    check(erased, "the fresh store is erased behind its header");
    memset(h, 0, sizeof(h));
    nvram_choose(h, &store);
    check(store.fresh == 1, "a zeroed flash gives a fresh store");

    // One store, two stores.
    memset(h, 0xff, sizeof(h));
    header(h[0], 7, NVRAM_BANK_SIZE, 0, NVRAM_BANK_SIZE);
    nvram_choose(h, &store);
    check(!store.fresh && store.current_bank == 0, "the only store is chosen (bank 0)");
    memset(h, 0xff, sizeof(h));
    header(h[1], 0, NVRAM_BANK_SIZE, 0, NVRAM_BANK_SIZE);
    nvram_choose(h, &store);
    check(!store.fresh && store.current_bank == 1,
          "the only store is chosen (bank 1, generation 0)");
    header(h[0], 9, NVRAM_BANK_SIZE, 0, NVRAM_BANK_SIZE);
    header(h[1], 8, NVRAM_BANK_SIZE, 0, NVRAM_BANK_SIZE);
    nvram_choose(h, &store);
    check(store.current_bank == 0, "the higher generation wins (bank 0)");
    header(h[1], 10, NVRAM_BANK_SIZE, 0, NVRAM_BANK_SIZE);
    nvram_choose(h, &store);
    check(store.current_bank == 1, "the higher generation wins (bank 1)");
    header(h[0], 10, NVRAM_BANK_SIZE, 0, NVRAM_BANK_SIZE);
    nvram_choose(h, &store);
    check(store.current_bank == 1, "the later bank wins a tie, as in the kernel");
    header(h[0], 0xffffffffu, NVRAM_BANK_SIZE, 0, NVRAM_BANK_SIZE);
    nvram_choose(h, &store);
    check(store.current_bank == 0, "the generation is compared unsigned");
    h[0][14] = 2;
    nvram_choose(h, &store);
    check(!store.fresh && store.current_bank == 1, "a store of another version is not a store");
    h[1][0] ^= 1;
    nvram_choose(h, &store);
    check(store.fresh == 1, "a damaged signature is not a store");

    // The copy.
    for (uint32_t i = 0; i < NVRAM_BANK_SIZE; i++)
        bank[i] = (uint8_t)next();
    header(bank, 3, NVRAM_BANK_SIZE, 0x2000, 0x3e000);
    store.fresh = 0;
    store.current_bank = 1;
    memset(image, 0, NVRAM_BANK_SIZE);
    nvram_image(&store, bank, image);
    check(memcmp(image, bank, NVRAM_BANK_SIZE) == 0, "a sound store is copied byte for byte");

    static const struct {
        uint32_t size, system, common;
        const char *what;
    } bad[] = {
        {0, 0, NVRAM_BANK_SIZE, "a size of 0"},
        {NVRAM_BANK_SIZE - 1, 0, NVRAM_BANK_SIZE, "a size one short"},
        {0xffffffffu, 0, NVRAM_BANK_SIZE, "a size of 2^32-1"},
        {NVRAM_BANK_SIZE, 0, 0, "a common size of 0"},
        {NVRAM_BANK_SIZE, 0, NVRAM_STORE_HEADER - 1, "a common size below the header"},
        {NVRAM_BANK_SIZE, 0, NVRAM_BANK_SIZE + 1, "a common size above the bank"},
        {NVRAM_BANK_SIZE, 1, NVRAM_BANK_SIZE, "partitions one byte above the bank"},
        {NVRAM_BANK_SIZE, 0xffffffffu, NVRAM_STORE_HEADER, "a system size of 2^32-1"},
        {NVRAM_BANK_SIZE, 0xfffffff0u, 0x20, "sizes whose sum wraps"},
    };
    for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char what[96];
        header(bank, 3, bad[i].size, bad[i].system, bad[i].common);
        nvram_image(&store, bank, image);
        snprintf(what, sizeof(what), "%s is mended", bad[i].what);
        check(kernel_takes(image) && le32(image + 8) == 3 &&
                  memcmp(image + NVRAM_STORE_HEADER, bank + NVRAM_STORE_HEADER,
                         NVRAM_BANK_SIZE - NVRAM_STORE_HEADER) == 0,
              what);
    }
    header(bank, 3, NVRAM_BANK_SIZE, 0, NVRAM_STORE_HEADER);
    nvram_image(&store, bank, image);
    check(memcmp(image, bank, NVRAM_BANK_SIZE) == 0, "the smallest common size is left alone");

    // Any two headers: the choice is the kernel's, and the kernel takes the image.
    int agree = 1, taken = 1;
    for (uint32_t round = 0; round < 200000; round++) {
        for (uint32_t b = 0; b < NVRAM_BANK_COUNT; b++) {
            for (uint32_t i = 0; i < NVRAM_STORE_HEADER; i++)
                h[b][i] = (uint8_t)next();
            if (next() % 4 != 0)
                memcpy(h[b], "3VVN", 4);
            if (next() % 4 != 0)
                h[b][14] = 1;
            if (next() % 2 == 0)
                put32(h[b] + 8, next() % 3);
        }
        nvram_choose(h, &store);
        if (store.fresh) {
            agree &= le32(h[0]) != 0x4e565633u || h[0][14] != 1;
            agree &= le32(h[1]) != 0x4e565633u || h[1][14] != 1;
            agree &= store.current_bank == 0;
        }
        else {
            agree &= store.current_bank == kernel_bank(h);
        }
        if (round % 1000 == 0) {
            memcpy(bank, h[store.current_bank], NVRAM_STORE_HEADER);
            nvram_image(&store, bank, image);
            taken &= kernel_takes(image);
        }
    }
    check(agree, "200000 random header pairs: the loader chooses the kernel's bank");
    check(taken, "200 random chosen headers: the kernel takes the image");

    free(bank);
    free(image);
    printf("nvram-store: %d passed, %d failed\n", passes, failures);
    return failures != 0;
}
