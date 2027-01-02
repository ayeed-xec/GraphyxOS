// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_NVRAM_H
#define LOADER_NVRAM_H

#include <stdint.h>

/*
 * The VIRTBOARD board's NVRAM (Docs/design/platform-nvram.md, section 6). The
 * variables live in the board's second NOR flash unit, in the last
 * NVRAM_BANK_COUNT erase blocks, which the firmware's own variable store at
 * the start of that unit never reaches. Each block is one bank that holds one
 * store in the "V3" layout arm64 xnu reads and writes
 * (Kernel/xnu/iokit/Kernel/IONVRAMV3Handler.cpp). As iBoot does on Apple's
 * boards, the loader finds the current bank and hands the kernel a copy of it
 * in /chosen; the kernel's driver writes the flash from then on.
 *
 * Everything here works on bytes the caller read and touches no device, so a
 * host test feeds it hostile flash contents (Tests/boot/nvram-store.sh).
 */

#define NVRAM_BANK_SIZE 0x40000u // one erase block of QEMU virt's flash
#define NVRAM_BANK_COUNT 2u
#define NVRAM_STORE_HEADER 24u

// What xnu's V3 handler calls a store: "NVV3" as it reads in memory, version 1.
#define NVRAM_STORE_SIGNATURE 0x4e565633u
#define NVRAM_STORE_VERSION 1u

// Where the banks are in a flash unit at [base, base + size) that must lie
// below `limit` (the start of RAM). 0 and *banks, or -1 when the unit cannot
// hold them behind the firmware's part.
int nvram_region(uint64_t base, uint64_t size, uint64_t limit, uint64_t *banks);

struct nvram_store {
    uint32_t current_bank; // the bank the image is a copy of; 0 for a fresh store
    int fresh;             // 1: no bank holds a store, an empty one is handed over
};

/*
 * Chooses among the bank headers (NVRAM_STORE_HEADER bytes each, bank 0
 * first) the way the kernel does when it reloads from its driver: the
 * highest generation among those with the signature and version, the later
 * bank on a tie. The loader and the kernel must agree, or the kernel would
 * lay the variables of one bank over the other.
 */
void nvram_choose(const uint8_t headers[NVRAM_BANK_COUNT][NVRAM_STORE_HEADER],
                  struct nvram_store *store);

/*
 * Fills image (NVRAM_BANK_SIZE bytes) with what the kernel gets: a copy of
 * bank (NVRAM_BANK_SIZE bytes, the chosen one; not read for a fresh store)
 * or an empty store of generation 0. The kernel finds no store in the flash
 * behind a fresh one and writes it to the flash itself.
 *
 * xnu trusts the three sizes in the header. When they are not a store's of
 * this board the copy gets this board's, the variables stay as they are, and
 * the kernel writes the mended header at its next reclaim.
 *
 * xnu also trusts each variable's record: its sizes up to the end of the
 * bank, and that the name of a variable in use ends in a zero byte. The copy
 * keeps the records up to the first one that is not sound, or the first
 * bytes that are neither a record nor erased flash, and is erased flash from
 * there. The kernel then finds more in the flash than in its copy and moves
 * the variables it was given to the other bank. Returns NVRAM_BANK_SIZE, or
 * the offset the copy was cut at.
 */
uint32_t nvram_image(const struct nvram_store *store, const uint8_t *bank, uint8_t *image);

#endif
