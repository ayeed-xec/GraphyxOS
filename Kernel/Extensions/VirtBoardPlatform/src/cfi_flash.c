/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "../include/cfi_flash.h"

/* Commands of the Intel command set (CFI vendor command set 0001h). */
#define CMD_READ_ARRAY 0xFFu
#define CMD_CFI_QUERY 0x98u
#define CMD_CLEAR_STATUS 0x50u
#define CMD_BLOCK_ERASE 0x20u
#define CMD_BUFFERED_PROGRAM 0xE8u
#define CMD_LOCK_SETUP 0x60u
#define CMD_CONFIRM 0xD0u /* erase, buffered program and unlock all end with it */

#define STATUS_READY 0x80u
#define STATUS_ERASE_ERROR 0x20u
#define STATUS_PROGRAM_ERROR 0x10u
#define STATUS_VOLTAGE_ERROR 0x08u
#define STATUS_LOCKED 0x02u
#define STATUS_ERRORS                                                                              \
    (STATUS_ERASE_ERROR | STATUS_PROGRAM_ERROR | STATUS_VOLTAGE_ERROR | STATUS_LOCKED)

/* Where the query structure is, in device words (JESD68.01, 4.3). */
#define CFI_QUERY_ADDRESS 0x55u
#define CFI_QRY 0x10u
#define CFI_COMMAND_SET 0x13u
#define CFI_DEVICE_SIZE 0x27u
#define CFI_BUFFER_SIZE 0x2Au
#define CFI_REGIONS 0x2Cu
#define CFI_REGION_FIRST 0x2Du
#define CFI_COMMAND_SET_INTEL 0x0001u

/* One buffered program carries this many bytes and stays inside a window of
 * this size: the smallest write buffer the command set allows a device. */
#define CHUNK 32u

/* How long a device may take, with room: a buffer program and a block erase
 * are specified in milliseconds and seconds. */
#define PROGRAM_TIMEOUT_US 2000000u
#define ERASE_TIMEOUT_US 30000000u
#define POLL_US 50u
#define POLL_MAX_US 12800u

static uint32_t every_device(const struct cfi_flash *flash, uint32_t value)
{
    switch (flash->lane) {
    case 1:
        return value * 0x01010101u;
    case 2:
        return value * 0x00010001u;
    default:
        return value;
    }
}

/* The region's words: offset counts from the start of the region. */
static uint32_t region_read(const struct cfi_flash *flash, uint64_t offset)
{
    return flash->io.read32(flash->io.context, flash->base + offset);
}

static void region_write(const struct cfi_flash *flash, uint64_t offset, uint32_t value)
{
    flash->io.write32(flash->io.context, flash->base + offset, value);
}

static void command(const struct cfi_flash *flash, uint64_t offset, uint32_t value)
{
    region_write(flash, offset, every_device(flash, value));
}

static uint32_t query_byte(const struct cfi_flash_io *io, uint32_t index)
{
    return io->read32(io->context, (uint64_t)index << 2) & 0xFFu;
}

int cfi_flash_probe(struct cfi_flash *flash, const struct cfi_flash_io *io, uint64_t device_offset,
                    uint64_t size)
{
    uint32_t q, lane, devices, regions, log_size, log_buffer;
    uint64_t at = 0;
    int result = CFI_FLASH_GEOMETRY;

    flash->io = *io;
    flash->base = 0;
    flash->size = 0;
    flash->block_size = 0;
    flash->lane = 0;

    /* Before the width is known a command goes into every byte lane: a device
     * reads its command from its low byte whatever its width. */
    io->write32(io->context, 0, CMD_READ_ARRAY * 0x01010101u);
    io->write32(io->context, (uint64_t)CFI_QUERY_ADDRESS << 2, CMD_CFI_QUERY * 0x01010101u);
    q = io->read32(io->context, (uint64_t)CFI_QRY << 2);
    if (q == 0x51515151u)
        lane = 1;
    else if (q == 0x00510051u)
        lane = 2;
    else if (q == 0x00000051u)
        lane = 4;
    else
        lane = 0;
    if (lane == 0 || query_byte(io, CFI_QRY + 1) != 'R' || query_byte(io, CFI_QRY + 2) != 'Y' ||
        (query_byte(io, CFI_COMMAND_SET) | query_byte(io, CFI_COMMAND_SET + 1) << 8) !=
            CFI_COMMAND_SET_INTEL) {
        io->write32(io->context, 0, CMD_READ_ARRAY * 0x01010101u);
        return CFI_FLASH_NOT_CFI;
    }
    devices = 4 / lane;
    log_size = query_byte(io, CFI_DEVICE_SIZE);
    log_buffer = query_byte(io, CFI_BUFFER_SIZE) | query_byte(io, CFI_BUFFER_SIZE + 1) << 8;
    regions = query_byte(io, CFI_REGIONS);

    /* The regions are listed from the start of the device; find the one the
     * NVRAM region lies in. */
    if (log_size < 40 && log_buffer < 32 && ((uint64_t)devices << log_buffer) >= CHUNK) {
        const uint64_t device_size = (uint64_t)devices << log_size;

        for (uint32_t i = 0; i < regions && i < 8; i++) {
            const uint32_t base = CFI_REGION_FIRST + 4 * i;
            const uint64_t count = (query_byte(io, base) | query_byte(io, base + 1) << 8) + 1ull;
            uint64_t block = (query_byte(io, base + 2) | query_byte(io, base + 3) << 8) * 256ull;
            uint64_t end;

            if (block == 0)
                block = 128;
            block *= devices;
            end = at + count * block;
            if (end > device_size)
                break;
            if (device_offset >= at && device_offset < end) {
                if (size != 0 && size <= end - device_offset && (device_offset - at) % block == 0 &&
                    size % block == 0 && block % CHUNK == 0 && block <= 0x40000000ull) {
                    flash->base = device_offset;
                    flash->size = size;
                    flash->block_size = (uint32_t)block;
                    flash->lane = lane;
                    result = CFI_FLASH_OK;
                }
                break;
            }
            at = end;
        }
    }
    io->write32(io->context, 0, CMD_READ_ARRAY * 0x01010101u);
    return result;
}

static int in_range(const struct cfi_flash *flash, uint64_t offset, uint64_t length)
{
    return offset <= flash->size && length <= flash->size - offset;
}

int cfi_flash_read(const struct cfi_flash *flash, uint64_t offset, void *buffer, size_t length)
{
    uint8_t *out = (uint8_t *)buffer;
    uint32_t word = 0;

    if (!in_range(flash, offset, length))
        return CFI_FLASH_RANGE;
    for (size_t i = 0; i < length; i++) {
        const uint64_t at = offset + i;

        if (i == 0 || (at & 3) == 0)
            word = region_read(flash, at & ~3ull);
        out[i] = (uint8_t)(word >> (8 * (at & 3)));
    }
    return CFI_FLASH_OK;
}

/* The word at word_offset as it has to be after the write: the bytes the
 * write covers from the buffer, the others as they are now. */
static uint32_t merged_word(uint32_t now, uint64_t word_offset, uint64_t offset,
                            const uint8_t *bytes, size_t length)
{
    for (unsigned lane = 0; lane < 4; lane++) {
        const uint64_t at = word_offset + lane;

        if (at >= offset && at - offset < length) {
            now &= ~(0xFFu << (8 * lane));
            now |= (uint32_t)bytes[at - offset] << (8 * lane);
        }
    }
    return now;
}

/* Wait for every device to say it is ready. Returns the status word, or
 * CFI_FLASH_TIMEOUT, which is negative. */
static int64_t wait_ready(const struct cfi_flash *flash, uint64_t offset, uint32_t limit)
{
    const uint32_t ready = every_device(flash, STATUS_READY);

    uint32_t pause = POLL_US;

    for (uint32_t waited = 0;; waited += pause) {
        const uint32_t status = region_read(flash, offset);

        if ((status & ready) == ready)
            return status;
        if (waited >= limit)
            return CFI_FLASH_TIMEOUT;
        flash->io.delay(flash->io.context, pause);
        /* A program is done in microseconds, an erase in a second: ask often
         * at first and then rarely, so a long wait can be slept through. */
        if (pause < POLL_MAX_US)
            pause *= 2;
    }
}

/* Read the outcome of a program or an erase, clear it and go back to the array. */
static int finish(const struct cfi_flash *flash, uint64_t offset, uint32_t limit)
{
    const int64_t status = wait_ready(flash, offset, limit);
    int result = CFI_FLASH_OK;

    if (status < 0)
        result = CFI_FLASH_TIMEOUT;
    else if ((uint32_t)status & every_device(flash, STATUS_LOCKED))
        result = CFI_FLASH_LOCKED;
    else if ((uint32_t)status & every_device(flash, STATUS_ERRORS))
        result = CFI_FLASH_DEVICE;
    command(flash, offset, CMD_CLEAR_STATUS);
    command(flash, offset, CMD_READ_ARRAY);
    return result;
}

static void unlock_block(const struct cfi_flash *flash, uint64_t block)
{
    command(flash, block, CMD_LOCK_SETUP);
    command(flash, block, CMD_CONFIRM);
    command(flash, block, CMD_CLEAR_STATUS);
    command(flash, block, CMD_READ_ARRAY);
}

/* One buffered program of the words [first, end), inside one CHUNK window. */
static int program_window(const struct cfi_flash *flash, uint64_t first, uint64_t end,
                          uint64_t offset, const uint8_t *bytes, size_t length)
{
    uint32_t words[CHUNK / 4];
    const uint32_t count = (uint32_t)((end - first) / 4);
    int changed = 0;
    int result;

    for (uint32_t i = 0; i < count; i++) {
        const uint32_t now = region_read(flash, first + 4ull * i);

        words[i] = merged_word(now, first + 4ull * i, offset, bytes, length);
        if (words[i] != now)
            changed = 1;
    }
    if (!changed)
        return CFI_FLASH_OK;

    command(flash, first, CMD_BUFFERED_PROGRAM);
    if (wait_ready(flash, first, PROGRAM_TIMEOUT_US) < 0) {
        command(flash, first, CMD_READ_ARRAY);
        return CFI_FLASH_TIMEOUT;
    }
    /* Each 32-bit write gives every device one word of its own, so each is
     * told the same count, less one. */
    command(flash, first, count - 1);
    for (uint32_t i = 0; i < count; i++)
        region_write(flash, first + 4ull * i, words[i]);
    command(flash, first, CMD_CONFIRM);
    result = finish(flash, first, PROGRAM_TIMEOUT_US);
    if (result != CFI_FLASH_OK)
        return result;
    for (uint32_t i = 0; i < count; i++)
        if (region_read(flash, first + 4ull * i) != words[i])
            return CFI_FLASH_VERIFY;
    return CFI_FLASH_OK;
}

int cfi_flash_program(const struct cfi_flash *flash, uint64_t offset, const void *buffer,
                      size_t length)
{
    const uint8_t *bytes = (const uint8_t *)buffer;
    uint64_t first, last, at;
    uint64_t unlocked = ~0ull;

    if (!in_range(flash, offset, length))
        return CFI_FLASH_RANGE;
    if (length == 0)
        return CFI_FLASH_OK;
    first = offset & ~3ull;
    last = (offset + length + 3) & ~3ull;

    /* Nothing is written unless all of it can be: programming clears bits only. */
    for (at = first; at < last; at += 4) {
        const uint32_t now = region_read(flash, at);
        const uint32_t want = merged_word(now, at, offset, bytes, length);

        if ((now & want) != want)
            return CFI_FLASH_NEEDS_ERASE;
    }
    for (at = first; at < last;) {
        uint64_t end = (at & ~(uint64_t)(CHUNK - 1)) + CHUNK;
        const uint64_t block = at - at % flash->block_size;
        int result;

        if (end > last)
            end = last;
        if (block != unlocked) {
            unlock_block(flash, block);
            unlocked = block;
        }
        result = program_window(flash, at, end, offset, bytes, length);
        if (result != CFI_FLASH_OK)
            return result;
        at = end;
    }
    return CFI_FLASH_OK;
}

int cfi_flash_erase_block(const struct cfi_flash *flash, uint64_t offset)
{
    int result;

    if (flash->block_size == 0 || offset % flash->block_size != 0 ||
        !in_range(flash, offset, flash->block_size))
        return CFI_FLASH_RANGE;
    unlock_block(flash, offset);
    command(flash, offset, CMD_BLOCK_ERASE);
    command(flash, offset, CMD_CONFIRM);
    result = finish(flash, offset, ERASE_TIMEOUT_US);
    if (result != CFI_FLASH_OK)
        return result;
    for (uint64_t at = offset; at < offset + flash->block_size; at += 4)
        if (region_read(flash, at) != 0xFFFFFFFFu)
            return CFI_FLASH_VERIFY;
    return CFI_FLASH_OK;
}
