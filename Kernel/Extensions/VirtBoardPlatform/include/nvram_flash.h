/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * How NORNVRAMController puts a bank of the NVRAM store into the flash so
 * that a power cut at any point leaves the machine with one whole store.
 *
 * xnu's V3 store has no checksum over a bank. A bank counts as a store when
 * its first word is the signature, and the one with the highest generation
 * is taken (findCurrentBank in iokit/Kernel/IONVRAMV3Handler.cpp, and the
 * loader's nvram_choose). When a bank is full the kernel erases the other
 * one and sends all of the new store, header first, in one write at offset
 * 0 (reclaim). Written in that order, a power cut in the middle would leave
 * the signature and the higher generation in front of half the variables.
 *
 * So the order here is:
 *   - a write that starts at the beginning of a bank programs everything
 *     behind the first word, and the first word, the signature, last;
 *   - before a bank is erased its first word is programmed to zero, so a
 *     half-erased block, whose bits are not defined, is no store either.
 *
 * Plain C over cfi_flash.h, with a host suite that cuts the power after
 * every step (Tests/host/cfi-flash).
 */
#ifndef NVRAM_FLASH_H
#define NVRAM_FLASH_H

#include "cfi_flash.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes of the word that makes a bank a store. */
#define NVRAM_FLASH_MARK 4u

/* Writes length bytes at offset of the bank that starts at bank (an offset
 * in the flash region). Returns a cfi_flash_error. */
int nvram_flash_write(const struct cfi_flash *flash, uint64_t bank, uint64_t offset,
                      const void *buffer, size_t length);

/* Makes the size bytes at bank blank. size is whole erase blocks. */
int nvram_flash_erase(const struct cfi_flash *flash, uint64_t bank, uint64_t size);

#ifdef __cplusplus
}
#endif

#endif
