/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NOR flash with the Common Flash Interface and the Intel command set, as
 * NORNVRAMController writes it (JEDEC JESD68.01, Common Flash Interface;
 * Intel/Micron "basic command set", CFI vendor command set 0001h). The board's
 * flash is 32 bits wide and made of one, two or four devices side by side;
 * a command goes to all of them at once and each answers in its own byte
 * lanes.
 *
 * Plain C with no kernel header: the device is reached through function
 * pointers, so a host suite runs this against a model of the flash that can
 * fail every step (Tests/host/cfi-flash).
 *
 * What the code relies on, all from the specifications above:
 *   - programming can only turn a 1 bit into 0; erasing a block turns every
 *     bit of it into 1;
 *   - after a command the device answers reads with its status register
 *     until it is put back into read-array mode (FFh);
 *   - status bit 7 is "ready"; bits 5, 4, 3 and 1 are erase, program, voltage
 *     and lock errors, and stay set until cleared (50h).
 */
#ifndef CFI_FLASH_H
#define CFI_FLASH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum cfi_flash_error {
    CFI_FLASH_OK = 0,
    CFI_FLASH_NOT_CFI = -1,     /* no "QRY", or not the Intel command set */
    CFI_FLASH_GEOMETRY = -2,    /* the region is not whole erase blocks of one size */
    CFI_FLASH_RANGE = -3,       /* outside the region */
    CFI_FLASH_NEEDS_ERASE = -4, /* the write would have to turn a 0 bit into 1 */
    CFI_FLASH_TIMEOUT = -5,     /* the device did not become ready */
    CFI_FLASH_LOCKED = -6,      /* the block is locked and did not unlock */
    CFI_FLASH_DEVICE = -7,      /* the device reported a program or erase error */
    CFI_FLASH_VERIFY = -8,      /* what was read back is not what was written */
};

/* The device. offset counts bytes from the start of the flash and is a
 * multiple of 4. delay waits at least that many microseconds. */
struct cfi_flash_io {
    void *context;
    uint32_t (*read32)(void *context, uint64_t offset);
    void (*write32)(void *context, uint64_t offset, uint32_t value);
    void (*delay)(void *context, uint32_t microseconds);
};

struct cfi_flash {
    struct cfi_flash_io io;
    uint64_t base;       /* where the region starts in the flash */
    uint64_t size;       /* bytes of the region */
    uint32_t block_size; /* bytes of one erase block, all devices together */
    uint32_t lane;       /* bytes of one device in the 32-bit word: 1, 2 or 4 */
};

/*
 * Find out what the flash is, by the query it answers at its start. The
 * region, the only part read, programmed and erased afterwards, is size bytes
 * that start device_offset bytes into the flash, and must be whole erase
 * blocks of one size. Leaves the flash in read-array mode.
 */
int cfi_flash_probe(struct cfi_flash *flash, const struct cfi_flash_io *io, uint64_t device_offset,
                    uint64_t size);

/* In all three, offset counts from the start of the region. */
int cfi_flash_read(const struct cfi_flash *flash, uint64_t offset, void *buffer, size_t length);

/*
 * Program length bytes at offset, any alignment. Refuses, before touching the
 * device, a write that needs a bit turned from 0 to 1. Reads back what it
 * wrote.
 */
int cfi_flash_program(const struct cfi_flash *flash, uint64_t offset, const void *buffer,
                      size_t length);

/* Erase the block that starts at offset; every byte of it reads FFh after. */
int cfi_flash_erase_block(const struct cfi_flash *flash, uint64_t offset);

#ifdef __cplusplus
}
#endif

#endif
