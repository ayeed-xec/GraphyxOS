/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host checks for the NOR flash code of NORNVRAMController. The flash here is
 * a model written from the Common Flash Interface (JESD68.01) and the Intel
 * command set, not from the code under test: it programs by clearing bits
 * only, answers with its status register until it is sent back to the array,
 * counts every step out of sequence, and has switches that make it fail.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfi_flash.h"
#include "nvram.h"
#include "nvram_flash.h"

static int checks;
static int failures;

static void check(int ok, const char *name)
{
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL %s\n", name);
    }
}

#define REGION 0x80000u /* the two erase blocks the model holds */
#define BLOCK 0x40000u
/* The model is the end of a 64 MiB flash: the query is answered at the start
 * of the flash and nowhere else, as QEMU's device does it. */
#define DEVICE_OFFSET ((1ull << 26) - REGION)
#define WINDOW 64u /* the model's write buffer, all devices together */

enum mode { ARRAY, STATUS, QUERY };
enum step { IDLE, ERASE_SETUP, LOCK_SETUP, BUFFER_COUNT, BUFFER_DATA, BUFFER_CONFIRM };

struct model {
    uint8_t *memory;
    uint8_t table[0x60];
    unsigned lane;
    enum mode mode;
    enum step step;
    uint8_t status;
    uint8_t locked[REGION / BLOCK];
    uint64_t buffer_base;
    uint32_t buffer_left;
    uint32_t pending[WINDOW / 4];
    uint64_t pending_at[WINDOW / 4];
    uint32_t pending_count;

    /* what went on */
    unsigned protocol_errors;
    unsigned programs;
    unsigned erases;
    uint64_t waited;

    /* switches */
    int fail_program;
    int fail_erase;
    int never_ready;
    int buffer_never_ready;
    int unlock_ignored;
    int stuck_bit;
    int erase_leaves_zero;

    /* The power: how many more words are programmed or pieces erased before
     * it goes, or -1. After that nothing is written any more. */
    long power;
    int off;
    uint32_t noise;
};

#define ERASE_PIECE 1024u /* bytes erased in one step of the power count */

static int powered(struct model *m)
{
    if (m->power == 0)
        m->off = 1;
    else if (m->power > 0)
        m->power--;
    return !m->off;
}

static uint32_t lanes(const struct model *m, uint32_t value)
{
    return m->lane == 1 ? value * 0x01010101u : m->lane == 2 ? value * 0x00010001u : value;
}

static uint32_t model_read(void *context, uint64_t offset)
{
    struct model *m = context;
    uint32_t word = 0;

    if (m->mode == QUERY)
        return (offset & 3) == 0 && (offset >> 2) < sizeof(m->table)
                   ? lanes(m, m->table[offset >> 2])
                   : 0;
    if ((offset & 3) != 0 || offset < DEVICE_OFFSET || offset - DEVICE_OFFSET >= REGION) {
        m->protocol_errors++;
        return 0;
    }
    offset -= DEVICE_OFFSET;
    switch (m->mode) {
    case ARRAY:
        memcpy(&word, m->memory + offset, 4);
        return word;
    case STATUS:
        return lanes(m, m->never_ready || (m->buffer_never_ready && m->step == BUFFER_COUNT)
                            ? (uint32_t)(m->status & 0x7F)
                            : m->status);
    case QUERY:
        return (offset >> 2) < sizeof(m->table) ? lanes(m, m->table[offset >> 2]) : 0;
    }
    return 0;
}

static void model_write(void *context, uint64_t offset, uint32_t value)
{
    struct model *m = context;
    const uint32_t cmd = value & 0xFF;
    unsigned block;

    if (m->off)
        return;

    /* The two commands the probe sends to the start of the flash. */
    if (m->step == IDLE && offset < DEVICE_OFFSET && (offset & 3) == 0 &&
        (cmd == 0xFF || cmd == 0x98)) {
        if (cmd == 0x98 && offset >> 2 != 0x55)
            m->protocol_errors++;
        m->mode = cmd == 0xFF ? ARRAY : QUERY;
        return;
    }
    if ((offset & 3) != 0 || offset < DEVICE_OFFSET || offset - DEVICE_OFFSET >= REGION) {
        m->protocol_errors++;
        return;
    }
    offset -= DEVICE_OFFSET;
    block = (unsigned)(offset / BLOCK);
    switch (m->step) {
    case IDLE:
        /* A command must be in every device's lane. */
        if (value != lanes(m, cmd) && cmd != 0xFF && cmd != 0x98) {
            m->protocol_errors++;
            return;
        }
        switch (cmd) {
        case 0xFF:
            m->mode = ARRAY;
            break;
        case 0x98:
            if ((offset >> 2 & 0xFF) != 0x55)
                m->protocol_errors++;
            m->mode = QUERY;
            break;
        case 0x50:
            m->status = 0x80;
            break;
        case 0x70:
            m->mode = STATUS;
            break;
        case 0x20:
            m->mode = STATUS;
            m->step = ERASE_SETUP;
            break;
        case 0x60:
            m->mode = STATUS;
            m->step = LOCK_SETUP;
            break;
        case 0xE8:
            m->mode = STATUS;
            m->step = BUFFER_COUNT;
            m->buffer_base = offset & ~(uint64_t)(WINDOW - 1);
            break;
        default:
            m->protocol_errors++;
        }
        break;
    case ERASE_SETUP:
        m->step = IDLE;
        if (cmd != 0xD0) {
            m->status |= 0x30; /* a wrong sequence sets both error bits */
            m->protocol_errors++;
            break;
        }
        m->erases++;
        if (m->locked[block])
            m->status |= 0x22;
        else if (m->fail_erase)
            m->status |= 0x20;
        else {
            for (uint32_t at = 0; at < BLOCK; at += ERASE_PIECE) {
                uint8_t *piece = m->memory + block * BLOCK + at;

                if (!powered(m)) {
                    /* The piece the power went in: some bits are up, some not. */
                    for (uint32_t i = 0; i < ERASE_PIECE; i++) {
                        m->noise = m->noise * 1664525u + 1013904223u;
                        piece[i] |= (uint8_t)(m->noise >> 24);
                    }
                    break;
                }
                memset(piece, 0xFF, ERASE_PIECE);
            }
            if (m->erase_leaves_zero)
                m->memory[block * BLOCK + 0x1234] = 0xFE;
        }
        break;
    case LOCK_SETUP:
        m->step = IDLE;
        if (cmd == 0xD0) {
            if (!m->unlock_ignored)
                m->locked[block] = 0;
        }
        else if (cmd == 0x01)
            m->locked[block] = 1;
        else
            m->protocol_errors++;
        break;
    case BUFFER_COUNT: {
        const uint32_t count = (m->lane == 4 ? value : value & (m->lane == 2 ? 0xFFFFu : 0xFFu));

        if (value != lanes(m, count) || count >= WINDOW / 4) {
            m->protocol_errors++;
            m->step = IDLE;
            break;
        }
        m->buffer_left = count + 1;
        m->pending_count = 0;
        m->step = BUFFER_DATA;
        break;
    }
    case BUFFER_DATA:
        if (offset < m->buffer_base || offset >= m->buffer_base + WINDOW) {
            m->protocol_errors++;
            m->status |= 0x10;
            m->step = IDLE;
            break;
        }
        m->pending[m->pending_count] = value;
        m->pending_at[m->pending_count++] = offset;
        if (--m->buffer_left == 0)
            m->step = BUFFER_CONFIRM;
        break;
    case BUFFER_CONFIRM:
        m->step = IDLE;
        if (cmd != 0xD0) {
            m->status |= 0x30;
            m->protocol_errors++;
            break;
        }
        m->programs++;
        if (m->locked[block]) {
            m->status |= 0x12;
            break;
        }
        if (m->fail_program) {
            m->status |= 0x10;
            break;
        }
        for (uint32_t i = 0; i < m->pending_count && powered(m); i++) {
            uint32_t now;

            memcpy(&now, m->memory + m->pending_at[i], 4);
            now &= m->pending[i]; /* programming clears bits, never sets them */
            if (m->stuck_bit && i == 0)
                now |= 0x00000100u;
            memcpy(m->memory + m->pending_at[i], &now, 4);
        }
        break;
    }
}

static void model_delay(void *context, uint32_t microseconds)
{
    ((struct model *)context)->waited += microseconds;
}

/*
 * The query structure of a flash of `devices` chips side by side, each of
 * 2^25 bytes (the board's 64 MiB bank is two of them), with one erase region
 * or, for `top_boot`, the layout of a top-parameter device: the last block
 * split into four.
 */
static void model_init(struct model *m, unsigned lane, int top_boot)
{
    const unsigned devices = 4 / lane;
    const unsigned device_block = BLOCK / devices;
    const unsigned blocks = (1u << 26) / BLOCK;

    memset(m, 0, sizeof(*m));
    m->memory = malloc(REGION);
    memset(m->memory, 0, REGION);
    m->lane = lane;
    m->power = -1;
    m->status = 0x80;
    m->table[0x10] = 'Q';
    m->table[0x11] = 'R';
    m->table[0x12] = 'Y';
    m->table[0x13] = 0x01;
    m->table[0x27] = (uint8_t)(lane == 1 ? 24 : lane == 2 ? 25 : 26);
    m->table[0x2A] = 6; /* 64 bytes for each device */
    if (!top_boot) {
        m->table[0x2C] = 1;
        m->table[0x2D] = (uint8_t)(blocks - 1);
        m->table[0x2E] = (uint8_t)((blocks - 1) >> 8);
        m->table[0x2F] = (uint8_t)(device_block / 256);
        m->table[0x30] = (uint8_t)(device_block / 256 >> 8);
    }
    else {
        m->table[0x2C] = 2;
        m->table[0x2D] = (uint8_t)(blocks - 2);
        m->table[0x2E] = (uint8_t)((blocks - 2) >> 8);
        m->table[0x2F] = (uint8_t)(device_block / 256);
        m->table[0x30] = (uint8_t)(device_block / 256 >> 8);
        m->table[0x31] = 3;
        m->table[0x32] = 0;
        m->table[0x33] = (uint8_t)(device_block / 4 / 256);
        m->table[0x34] = (uint8_t)(device_block / 4 / 256 >> 8);
    }
}

static struct cfi_flash_io io_of(struct model *m)
{
    struct cfi_flash_io io = {m, model_read, model_write, model_delay};
    return io;
}

/* The NVRAM region: the last two blocks of the 64 MiB flash. */

static int probe(struct model *m, struct cfi_flash *flash)
{
    struct cfi_flash_io io = io_of(m);
    return cfi_flash_probe(flash, &io, DEVICE_OFFSET, REGION);
}

static void probes(void)
{
    struct model m;
    struct cfi_flash flash;
    struct cfi_flash_io io;

    for (unsigned lane = 1; lane <= 4; lane *= 2) {
        char name[64];

        model_init(&m, lane, 0);
        snprintf(name, sizeof(name), "probe: %u-byte devices", lane);
        check(probe(&m, &flash) == CFI_FLASH_OK && flash.lane == lane &&
                  flash.block_size == BLOCK && flash.size == REGION && m.mode == ARRAY &&
                  m.protocol_errors == 0,
              name);
        free(m.memory);
    }

    model_init(&m, 2, 0);
    m.table[0x10] = 'X';
    check(probe(&m, &flash) == CFI_FLASH_NOT_CFI && m.mode == ARRAY, "probe: no QRY");
    m.table[0x10] = 'Q';
    m.table[0x12] = 'Z';
    check(probe(&m, &flash) == CFI_FLASH_NOT_CFI, "probe: QRZ");
    m.table[0x12] = 'Y';
    m.table[0x13] = 0x02;
    check(probe(&m, &flash) == CFI_FLASH_NOT_CFI && m.mode == ARRAY,
          "probe: the AMD command set is not ours");
    m.table[0x13] = 0x01;

    io = io_of(&m);
    check(cfi_flash_probe(&flash, &io, DEVICE_OFFSET + 0x1000, BLOCK) == CFI_FLASH_GEOMETRY,
          "probe: a region that does not start on a block");
    check(cfi_flash_probe(&flash, &io, DEVICE_OFFSET, BLOCK + 0x1000) == CFI_FLASH_GEOMETRY,
          "probe: a region that is not whole blocks");
    check(cfi_flash_probe(&flash, &io, DEVICE_OFFSET, REGION + BLOCK) == CFI_FLASH_GEOMETRY,
          "probe: a region that ends after the flash");
    check(cfi_flash_probe(&flash, &io, 1ull << 26, BLOCK) == CFI_FLASH_GEOMETRY,
          "probe: a region that starts after the flash");
    check(cfi_flash_probe(&flash, &io, DEVICE_OFFSET, 0) == CFI_FLASH_GEOMETRY,
          "probe: an empty region");
    check(cfi_flash_probe(&flash, &io, ~0ull - 3, BLOCK) == CFI_FLASH_GEOMETRY,
          "probe: an offset at the end of the address space");
    m.table[0x27] = 200;
    check(probe(&m, &flash) == CFI_FLASH_GEOMETRY && m.mode == ARRAY,
          "probe: a device of 2^200 bytes");
    m.table[0x27] = 25;
    m.table[0x2A] = 1;
    check(probe(&m, &flash) == CFI_FLASH_GEOMETRY, "probe: a write buffer of 2 bytes");
    m.table[0x2A] = 6;
    m.table[0x2C] = 0;
    check(probe(&m, &flash) == CFI_FLASH_GEOMETRY, "probe: no erase regions");
    m.table[0x2C] = 1;
    m.table[0x2D] = 0xFF;
    m.table[0x2E] = 0xFF;
    check(probe(&m, &flash) == CFI_FLASH_GEOMETRY,
          "probe: a region with more blocks than the device holds");
    free(m.memory);

    /* A top-parameter device: the last 256 KiB are four blocks of 64 KiB. */
    model_init(&m, 2, 1);
    io = io_of(&m);
    check(cfi_flash_probe(&flash, &io, DEVICE_OFFSET, REGION) == CFI_FLASH_GEOMETRY,
          "probe: a region across blocks of two sizes");
    check(cfi_flash_probe(&flash, &io, DEVICE_OFFSET + BLOCK, BLOCK) == CFI_FLASH_OK &&
              flash.block_size == BLOCK / 4,
          "probe: a region of parameter blocks");
    free(m.memory);
}

static void reads(void)
{
    struct model m;
    struct cfi_flash flash;
    uint8_t out[16];

    model_init(&m, 2, 0);
    probe(&m, &flash);
    for (unsigned i = 0; i < 64; i++)
        m.memory[i] = (uint8_t)(0xA0 + i);
    check(cfi_flash_read(&flash, 0, out, 8) == CFI_FLASH_OK && memcmp(out, m.memory, 8) == 0,
          "read: aligned");
    check(cfi_flash_read(&flash, 3, out, 7) == CFI_FLASH_OK && memcmp(out, m.memory + 3, 7) == 0,
          "read: from the last byte of a word");
    check(cfi_flash_read(&flash, 5, out, 1) == CFI_FLASH_OK && out[0] == 0xA5, "read: one byte");
    m.memory[REGION - 1] = 0x5A;
    check(cfi_flash_read(&flash, REGION - 1, out, 1) == CFI_FLASH_OK && out[0] == 0x5A,
          "read: the last byte");
    check(cfi_flash_read(&flash, REGION, out, 0) == CFI_FLASH_OK, "read: nothing at the end");
    check(cfi_flash_read(&flash, REGION - 1, out, 2) == CFI_FLASH_RANGE, "read: past the end");
    check(cfi_flash_read(&flash, ~0ull, out, 2) == CFI_FLASH_RANGE,
          "read: an offset that wraps with the length");
    check(m.protocol_errors == 0, "read: no step out of sequence");
    free(m.memory);
}

static void programs(void)
{
    struct model m;
    struct cfi_flash flash;
    uint8_t data[300];
    uint8_t want[REGION / 1024];
    unsigned before;

    model_init(&m, 2, 0);
    memset(m.locked, 1, sizeof(m.locked)); /* as the devices are after power-up */
    probe(&m, &flash);
    memset(m.memory, 0xFF, REGION);
    for (unsigned i = 0; i < sizeof(data); i++)
        data[i] = (uint8_t)(i * 7 + 1);

    check(cfi_flash_program(&flash, 0, data, 24) == CFI_FLASH_OK &&
              memcmp(m.memory, data, 24) == 0 && m.memory[24] == 0xFF && m.mode == ARRAY,
          "program: a header into an erased block, which was locked");
    check(cfi_flash_program(&flash, 0x101, data, 1) == CFI_FLASH_OK && m.memory[0x101] == data[0] &&
              m.memory[0x100] == 0xFF && m.memory[0x102] == 0xFF && m.memory[0x103] == 0xFF,
          "program: one byte leaves the rest of its word alone");
    /* 300 bytes from an odd offset cross five buffer windows of the model. */
    check(cfi_flash_program(&flash, 0x1003, data, sizeof(data)) == CFI_FLASH_OK &&
              memcmp(m.memory + 0x1003, data, sizeof(data)) == 0 && m.memory[0x1002] == 0xFF &&
              m.memory[0x1003 + sizeof(data)] == 0xFF,
          "program: unaligned, across buffer windows");
    check(cfi_flash_program(&flash, BLOCK - 10, data, 20) == CFI_FLASH_OK &&
              memcmp(m.memory + BLOCK - 10, data, 20) == 0,
          "program: across two erase blocks");
    check(cfi_flash_program(&flash, REGION - 4, data, 4) == CFI_FLASH_OK &&
              memcmp(m.memory + REGION - 4, data, 4) == 0,
          "program: the last word");

    /* What the NVRAM format does to retire a record: clear bits of one byte. */
    m.memory[0x2002] = 0x7F;
    data[0] = 0x7D;
    check(cfi_flash_program(&flash, 0x2002, data, 1) == CFI_FLASH_OK && m.memory[0x2002] == 0x7D,
          "program: clearing one more bit of a written byte");

    before = m.programs;
    data[0] = 0x7F;
    memcpy(want, m.memory + 0x2000, 8);
    check(cfi_flash_program(&flash, 0x2002, data, 1) == CFI_FLASH_NEEDS_ERASE &&
              m.programs == before && memcmp(want, m.memory + 0x2000, 8) == 0,
          "program: a bit that would have to be set is refused, and nothing is sent");
    data[0] = 0x00;
    data[1] = 0x00;
    data[2] = 0xFF; /* needs 0x7D to become 0xFF */
    check(cfi_flash_program(&flash, 0x2000, data, 3) == CFI_FLASH_NEEDS_ERASE &&
              m.programs == before && m.memory[0x2000] == 0xFF,
          "program: refused as a whole when its last byte cannot be written");
    data[0] = 0x7D;
    check(cfi_flash_program(&flash, 0x2002, data, 1) == CFI_FLASH_OK && m.programs == before,
          "program: what is already there is not written again");
    check(cfi_flash_program(&flash, 0x3000, data, 0) == CFI_FLASH_OK && m.programs == before,
          "program: nothing");
    check(cfi_flash_program(&flash, REGION - 2, data, 4) == CFI_FLASH_RANGE,
          "program: past the end");
    check(cfi_flash_program(&flash, ~0ull - 1, data, 4) == CFI_FLASH_RANGE,
          "program: an offset that wraps");
    check(m.protocol_errors == 0, "program: no step out of sequence");

    data[0] = 0x11;
    m.fail_program = 1;
    check(cfi_flash_program(&flash, 0x4000, data, 4) == CFI_FLASH_DEVICE && m.mode == ARRAY &&
              m.status == 0x80,
          "program: the device's error is reported and cleared");
    m.fail_program = 0;
    m.stuck_bit = 1;
    check(cfi_flash_program(&flash, 0x4000, data, 4) == CFI_FLASH_VERIFY && m.mode == ARRAY,
          "program: a bit that did not take is found by reading back");
    m.stuck_bit = 0;
    memset(m.locked, 1, sizeof(m.locked));
    m.unlock_ignored = 1;
    check(cfi_flash_program(&flash, 0x5000, data, 4) == CFI_FLASH_LOCKED && m.mode == ARRAY &&
              m.memory[0x5000] == 0xFF,
          "program: a block that stays locked");
    m.unlock_ignored = 0;
    m.waited = 0;
    m.buffer_never_ready = 1;
    check(cfi_flash_program(&flash, 0x5000, data, 4) == CFI_FLASH_TIMEOUT && m.waited >= 1000000 &&
              m.waited < 60000000 && m.memory[0x5000] == 0xFF,
          "program: a buffer that never becomes free ends in a timeout");
    m.buffer_never_ready = 0;
    m.step = IDLE;
    m.mode = ARRAY;
    m.waited = 0;
    m.never_ready = 1;
    check(cfi_flash_program(&flash, 0x5000, data, 4) == CFI_FLASH_TIMEOUT && m.waited >= 1000000 &&
              m.waited < 60000000,
          "program: a device that never becomes ready ends in a timeout");
    free(m.memory);

    /* One device as wide as the bus, and four narrow ones. */
    for (unsigned lane = 1; lane <= 4; lane += 3) {
        model_init(&m, lane, 0);
        probe(&m, &flash);
        memset(m.memory, 0xFF, REGION);
        for (unsigned i = 0; i < sizeof(data); i++)
            data[i] = (uint8_t)(i * 13 + 5);
        check(cfi_flash_program(&flash, 0x7, data, sizeof(data)) == CFI_FLASH_OK &&
                  memcmp(m.memory + 0x7, data, sizeof(data)) == 0 && m.protocol_errors == 0,
              lane == 1 ? "program: four 8-bit devices" : "program: one 32-bit device");
        free(m.memory);
    }
}

static int all_ff(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (p[i] != 0xFF)
            return 0;
    return 1;
}

static void erases(void)
{
    struct model m;
    struct cfi_flash flash;

    model_init(&m, 2, 0);
    memset(m.locked, 1, sizeof(m.locked));
    probe(&m, &flash);
    /* A flash file that was never written reads as zeros. */
    check(cfi_flash_erase_block(&flash, BLOCK) == CFI_FLASH_OK && all_ff(m.memory + BLOCK, BLOCK) &&
              m.memory[BLOCK - 1] == 0 && m.mode == ARRAY && m.erases == 1,
          "erase: the second block, and only it");
    check(cfi_flash_erase_block(&flash, 0) == CFI_FLASH_OK && all_ff(m.memory, REGION),
          "erase: the first block");
    check(cfi_flash_erase_block(&flash, 0x1000) == CFI_FLASH_RANGE && m.erases == 2,
          "erase: an offset inside a block");
    check(cfi_flash_erase_block(&flash, REGION) == CFI_FLASH_RANGE, "erase: past the end");
    check(cfi_flash_erase_block(&flash, ~0ull - BLOCK + 1) == CFI_FLASH_RANGE,
          "erase: an offset that wraps");
    check(m.protocol_errors == 0, "erase: no step out of sequence");

    m.memory[5] = 0;
    m.fail_erase = 1;
    check(cfi_flash_erase_block(&flash, 0) == CFI_FLASH_DEVICE && m.mode == ARRAY &&
              m.status == 0x80 && m.memory[5] == 0,
          "erase: the device's error is reported and cleared");
    m.fail_erase = 0;
    m.erase_leaves_zero = 1;
    check(cfi_flash_erase_block(&flash, 0) == CFI_FLASH_VERIFY,
          "erase: a bit that did not erase is found by reading back");
    m.erase_leaves_zero = 0;
    memset(m.locked, 1, sizeof(m.locked));
    m.unlock_ignored = 1;
    m.memory[5] = 0;
    check(cfi_flash_erase_block(&flash, 0) == CFI_FLASH_LOCKED && m.memory[5] == 0,
          "erase: a block that stays locked");
    m.unlock_ignored = 0;
    m.never_ready = 1;
    m.waited = 0;
    check(cfi_flash_erase_block(&flash, 0) == CFI_FLASH_TIMEOUT && m.waited >= 10000000 &&
              m.waited < 300000000,
          "erase: a device that never becomes ready ends in a timeout");
    free(m.memory);
}

/*
 * The kernel moves the store to the other bank (reclaim in
 * IONVRAMV3Handler.cpp): erase it, then one write of the whole new store at
 * offset 0. Whenever the power goes, what the loader then chooses must be
 * all of the old store or all of the new one.
 */

static void store(uint8_t *bank, uint32_t generation, size_t length, uint32_t salt)
{
    const uint32_t words[3] = {NVRAM_STORE_SIGNATURE, NVRAM_BANK_SIZE, generation};
    const uint32_t sizes[2] = {0, NVRAM_BANK_SIZE};

    memset(bank, 0xFF, BLOCK);
    memcpy(bank, words, sizeof(words));
    bank[12] = 0xFE;
    bank[13] = 0;
    bank[14] = NVRAM_STORE_VERSION;
    bank[15] = 0;
    memcpy(bank + 16, sizes, sizeof(sizes));
    for (size_t i = NVRAM_STORE_HEADER; i < length; i++)
        bank[i] = (uint8_t)(i * 37u + (i >> 7) + salt);
}

static void power_cuts(void)
{
    enum { OLD = 6000, STALE = 5000, NEW = 7001 };
    static uint8_t before[REGION], fresh[BLOCK];
    struct model m;
    struct cfi_flash flash;
    int broken = 0, kept_old = 0, took_new = 0, finished = 0;
    long steps;

    _Static_assert(BLOCK == NVRAM_BANK_SIZE, "a bank is one erase block");
    store(before, 5, OLD, 1);           /* bank 0: the store in use */
    store(before + BLOCK, 4, STALE, 2); /* bank 1: what the move before it left */
    store(fresh, 6, NEW, 3);
    for (steps = 0; !finished && steps < 100000; steps++) {
        uint8_t headers[NVRAM_BANK_COUNT][NVRAM_STORE_HEADER];
        struct nvram_store chosen;
        int error;

        model_init(&m, 2, 0);
        memcpy(m.memory, before, REGION);
        m.noise = (uint32_t)steps;
        if (probe(&m, &flash) != CFI_FLASH_OK) {
            broken++;
            free(m.memory);
            break;
        }
        m.power = steps;
        error = nvram_flash_erase(&flash, BLOCK, BLOCK);
        if (error == CFI_FLASH_OK)
            error = nvram_flash_write(&flash, BLOCK, 0, fresh, NEW);
        finished = !m.off;
        if (finished != (error == CFI_FLASH_OK))
            broken++; /* a cut that was not noticed, or an error with the power on */

        memcpy(headers[0], m.memory, NVRAM_STORE_HEADER);
        memcpy(headers[1], m.memory + BLOCK, NVRAM_STORE_HEADER);
        nvram_choose(headers, &chosen);
        if (chosen.fresh)
            broken++;
        else if (chosen.current_bank == 0) {
            kept_old++;
            if (memcmp(m.memory, before, BLOCK) != 0 || finished)
                broken++;
        }
        else {
            took_new++;
            if (memcmp(m.memory + BLOCK, fresh, BLOCK) != 0)
                broken++;
        }
        free(m.memory);
    }
    check(finished && broken == 0,
          "power cut: the loader finds all of the old store or all of the new");
    check(kept_old > (int)(BLOCK / ERASE_PIECE) + NEW / 4 && took_new >= 1,
          "power cut: the power went at every step of the erase and of the write");
    check(took_new <= 2, "power cut: the new store counts only once its last word is in");
}

int main(void)
{
    probes();
    reads();
    programs();
    erases();
    power_cuts();
    printf("cfi-flash: %d passed, %d failed\n", checks - failures, failures);
    return failures != 0;
}
