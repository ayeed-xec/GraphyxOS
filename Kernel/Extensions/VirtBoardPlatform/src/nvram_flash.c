/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "../include/nvram_flash.h"

int nvram_flash_write(const struct cfi_flash *flash, uint64_t bank, uint64_t offset,
                      const void *buffer, size_t length)
{
    const uint8_t *bytes = buffer;
    int error;

    if (offset != 0 || length <= NVRAM_FLASH_MARK)
        return cfi_flash_program(flash, bank + offset, bytes, length);
    error = cfi_flash_program(flash, bank + NVRAM_FLASH_MARK, bytes + NVRAM_FLASH_MARK,
                              length - NVRAM_FLASH_MARK);
    if (error != CFI_FLASH_OK)
        return error;
    return cfi_flash_program(flash, bank, bytes, NVRAM_FLASH_MARK);
}

int nvram_flash_erase(const struct cfi_flash *flash, uint64_t bank, uint64_t size)
{
    static const uint8_t none[NVRAM_FLASH_MARK];
    int error;

    if (flash->block_size == 0 || size % flash->block_size != 0)
        return CFI_FLASH_RANGE;
    error = cfi_flash_program(flash, bank, none, sizeof(none));
    for (uint64_t at = 0; at < size && error == CFI_FLASH_OK; at += flash->block_size)
        error = cfi_flash_erase_block(flash, bank + at);
    return error;
}
