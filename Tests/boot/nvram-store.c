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

// One record as xnu writes it; returns the offset behind it. A name_size of
// 0 takes the name with its zero byte.
static uint32_t record(uint8_t *bank, uint32_t at, uint8_t state, const char *name,
                       uint32_t name_size, uint32_t data_size)
{
    const uint32_t real = (uint32_t)strlen(name) + 1;
    uint8_t *r = bank + at;

    if (name_size == 0)
        name_size = real;
    memset(r, 0, 36);
    r[0] = 0xaa;
    r[1] = 0x55;
    r[2] = state;
    put32(r + 8, name_size);
    put32(r + 12, data_size);
    memset(r + 16, 0x7c, 16);
    if ((uint64_t)at + 36 + name_size + data_size <= NVRAM_BANK_SIZE) {
        memset(r + 36, 'n', name_size);
        memcpy(r + 36, name, real < name_size ? real : name_size);
        memset(r + 36 + name_size, 0xd0, data_size);
        return at + 36 + name_size + data_size;
    }
    return NVRAM_BANK_SIZE;
}

// A store with four variables, one of them deleted; returns where they end.
static uint32_t sound(uint8_t *bank)
{
    uint32_t at = NVRAM_STORE_HEADER;

    memset(bank, 0xff, NVRAM_BANK_SIZE);
    header(bank, 3, NVRAM_BANK_SIZE, 0, NVRAM_BANK_SIZE);
    at = record(bank, at, 0x7f, "boot-args", 0, 40);
    at = record(bank, at, 0x7c, "gone", 0, 300);
    at = record(bank, at, 0x7f, "a", 0, 0);
    return record(bank, at, 0x7f, "csr-active-config", 0, 4);
}

// xnu's unserializeVariables as far as it touches memory: the walk, the step
// over a header it does not take, and the name of a variable in use read as
// a C string. 1 when every such name ends inside its record.
static int kernel_reads_safely(const uint8_t *image)
{
    uint32_t at = NVRAM_STORE_HEADER;

    while (at + 36 < NVRAM_BANK_SIZE) {
        const uint8_t *r = image + at;
        const uint64_t name = le32(r + 8);
        const uint64_t length = 36 + name + le32(r + 12);
        uint32_t i = 0;

        while (i < 36 && (r[i] == 0 || r[i] == 0xff))
            i++;
        if (i == 36)
            break;
        if (r[0] != 0xaa || r[1] != 0x55 || length > NVRAM_BANK_SIZE - at) {
            at += 36;
            continue;
        }
        if (r[2] == 0x7f && memchr(r + 36, 0, (size_t)name) == NULL)
            return 0;
        at += (uint32_t)length;
    }
    return 1;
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
    const uint32_t end = sound(bank);
    header(bank, 3, NVRAM_BANK_SIZE, 0x2000, 0x3e000);
    store.fresh = 0;
    store.current_bank = 1;
    memset(image, 0, NVRAM_BANK_SIZE);
    check(nvram_image(&store, bank, image) == NVRAM_BANK_SIZE &&
              memcmp(image, bank, NVRAM_BANK_SIZE) == 0,
          "a sound store is copied byte for byte");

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

    // The records. Whatever the flash holds, the kernel must be able to read
    // its copy, and what was sound before the damage is kept.
    uint32_t cut;

    (void)sound(bank);
    record(bank, end, 0x7f, "last", 0, NVRAM_BANK_SIZE - end - 36 - 5);
    check(nvram_image(&store, bank, image) == NVRAM_BANK_SIZE &&
              memcmp(image, bank, NVRAM_BANK_SIZE) == 0,
          "a record that ends with the bank is kept");

    static const struct {
        uint8_t state;
        uint32_t name_size, data_size;
        int kept;
        const char *what;
    } records[] = {
        {0x7f, 3, 8, 0, "a name without its zero byte"},
        {0x7f, 0xffffffffu, 0, 0, "a name size of 2^32-1"},
        {0x7f, 0, 0xffffffffu, 0, "a value size of 2^32-1"},
        {0x7f, 0xfffffff0u, 0x40, 0, "sizes whose sum wraps 32 bits"},
        {0x7f, 0, NVRAM_BANK_SIZE, 0, "a value one bank long"},
        {0x7c, 3, 8, 1, "a deleted record, whose name is not read"},
    };
    for (uint32_t i = 0; i < sizeof(records) / sizeof(records[0]); i++) {
        char what[96];
        uint32_t after;

        (void)sound(bank);
        after =
            record(bank, end, records[i].state, "name", records[i].name_size, records[i].data_size);
        if (records[i].name_size == 3 && records[i].state == 0x7f)
            memset(bank + after, 0x41, 64); // nothing ends the name behind it either
        cut = nvram_image(&store, bank, image);
        snprintf(what, sizeof(what), "%s: %s", records[i].what,
                 records[i].kept ? "kept" : "the copy ends before it");
        check(kernel_reads_safely(image) && memcmp(image, bank, end) == 0 &&
                  (records[i].kept
                       ? cut == NVRAM_BANK_SIZE
                       : cut == end && image[end] == 0xff && image[NVRAM_BANK_SIZE - 1] == 0xff),
              what);
    }
    (void)sound(bank);
    const uint32_t filled = record(bank, end, 0x7f, "fill", 0, NVRAM_BANK_SIZE - 42 - end - 41);
    memset(bank + NVRAM_BANK_SIZE - 36 - 6, 'x', 36 + 6);
    bank[NVRAM_BANK_SIZE - 42] = 0xaa;
    bank[NVRAM_BANK_SIZE - 41] = 0x55;
    bank[NVRAM_BANK_SIZE - 40] = 0x7f;
    put32(bank + NVRAM_BANK_SIZE - 34, 6);
    put32(bank + NVRAM_BANK_SIZE - 30, 0);
    cut = nvram_image(&store, bank, image);
    check(filled == NVRAM_BANK_SIZE - 42 && cut == filled && kernel_reads_safely(image) &&
              !kernel_reads_safely(bank),
          "an unterminated name at the very end of the bank does not reach the kernel");
    (void)sound(bank);
    bank[end + 1000] = 0;
    check(nvram_image(&store, bank, image) == end && image[end + 1000] == 0xff,
          "a stray byte in the erased part is not handed on");
    (void)sound(bank);
    memset(bank + end, 0, NVRAM_BANK_SIZE - end);
    check(nvram_image(&store, bank, image) == end, "a zeroed tail is not handed on");
    memset(bank + NVRAM_STORE_HEADER, 0xff, NVRAM_BANK_SIZE - NVRAM_STORE_HEADER);
    check(nvram_image(&store, bank, image) == NVRAM_BANK_SIZE, "an empty store is whole");

    int safe = 1, prefix = 1;
    for (uint32_t round = 0; round < 3000; round++) {
        const uint32_t hits = 1 + next() % 6;

        (void)sound(bank);
        if (round % 3 == 0)
            for (uint32_t i = end; i < NVRAM_BANK_SIZE; i++)
                bank[i] = (uint8_t)next();
        for (uint32_t i = 0; i < hits; i++) {
            const uint32_t at = NVRAM_STORE_HEADER + next() % (round % 2 ? end + 64 : 600);
            bank[at] = (uint8_t)next();
        }
        cut = nvram_image(&store, bank, image);
        safe &= kernel_reads_safely(image);
        prefix &=
            cut >= NVRAM_STORE_HEADER &&
            (cut == NVRAM_BANK_SIZE || cut <= end + 64 || round % 3 == 0) &&
            memcmp(image + NVRAM_STORE_HEADER, bank + NVRAM_STORE_HEADER,
                   (cut == NVRAM_BANK_SIZE ? NVRAM_BANK_SIZE : cut) - NVRAM_STORE_HEADER) == 0;
    }
    check(safe, "3000 damaged stores: the kernel reads every copy safely");
    check(prefix, "3000 damaged stores: what is handed on is the flash up to the cut");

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
