/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* A GUID partition table (UEFI 2.10, chapter 5.3) for the disk images of the boot tests. */

#ifndef GPT_H
#define GPT_H

#include <stdint.h>
#include <string.h>

#define GPT_SECTOR 512ull
#define GPT_ENTRIES 128u
#define GPT_FIRST_SECTORS 34ull /* protective MBR, header, entries */
#define GPT_LAST_SECTORS 33ull  /* entries, header */

struct gpt_partition {
    uint8_t type[16]; /* as it is on the disk */
    uint64_t start;   /* in sectors */
    uint64_t sectors;
    const char *name;
};

static uint32_t gpt_crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = ~0u;

    while (n-- > 0) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = crc >> 1 ^ (0xedb88320u & -(crc & 1));
    }
    return ~crc;
}

static void gpt_put(uint8_t *p, uint64_t v, int n)
{
    for (int i = 0; i < n; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void gpt_header(uint8_t *h, uint64_t mine, uint64_t other, uint64_t entries,
                       uint64_t sectors, uint32_t crc)
{
    memcpy(h, "EFI PART", 8);
    gpt_put(h + 8, 0x10000, 4);
    gpt_put(h + 12, 92, 4);
    gpt_put(h + 24, mine, 8);
    gpt_put(h + 32, other, 8);
    gpt_put(h + 40, GPT_FIRST_SECTORS, 8);
    gpt_put(h + 48, sectors - GPT_LAST_SECTORS - 1, 8);
    memset(h + 56, 0x47, 16);
    gpt_put(h + 72, entries, 8);
    gpt_put(h + 80, GPT_ENTRIES, 4);
    gpt_put(h + 84, 128, 4);
    gpt_put(h + 88, crc, 4);
    gpt_put(h + 16, gpt_crc32(h, 92), 4);
}

/* Into the first and the last sectors of a disk, which are zeros. */
static void gpt_build(uint8_t *first, uint8_t *last, uint64_t sectors,
                      const struct gpt_partition *part, uint32_t count)
{
    uint8_t *entries = first + 2 * GPT_SECTOR;
    uint8_t *mbr = first + 446;
    uint32_t crc;

    mbr[2] = 2;
    mbr[4] = 0xee;
    mbr[5] = mbr[6] = mbr[7] = 0xff;
    gpt_put(mbr + 8, 1, 4);
    gpt_put(mbr + 12, sectors - 1, 4);
    first[510] = 0x55;
    first[511] = 0xaa;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t *e = entries + i * 128;

        memcpy(e, part[i].type, 16);
        memset(e + 16, (int)(0x11 * (i + 1)), 16);
        gpt_put(e + 32, part[i].start, 8);
        gpt_put(e + 40, part[i].start + part[i].sectors - 1, 8);
        for (int c = 0; part[i].name[c] != 0; c++)
            e[56 + 2 * c] = (uint8_t)part[i].name[c];
    }
    crc = gpt_crc32(entries, GPT_ENTRIES * 128);
    memcpy(last, entries, GPT_ENTRIES * 128);
    gpt_header(first + GPT_SECTOR, 1, sectors - 1, 2, sectors, crc);
    gpt_header(last + 32 * GPT_SECTOR, sectors - 1, 1, sectors - GPT_LAST_SECTORS, sectors, crc);
}

#endif
