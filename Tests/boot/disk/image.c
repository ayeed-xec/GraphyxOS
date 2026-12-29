/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The disk of Tests/boot/smoke-disk.sh, seen from outside the machine.
 *
 *   image create <new file>  an empty disk with two GPT partitions (UEFI 2.10, 5.3)
 *   image check <file>       whether it holds what disk.c writes, and nothing else changed
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "layout.h"

#define ENTRIES 128u

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = ~0u;

    while (n-- > 0) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = crc >> 1 ^ (0xedb88320u & -(crc & 1));
    }
    return ~crc;
}

static void put(uint8_t *p, uint64_t v, int n)
{
    for (int i = 0; i < n; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void entry(uint8_t *e, uint8_t id, uint64_t start, uint64_t count, const char *name)
{
    /* Linux filesystem data, 0FC63DAF-8483-4772-8E79-3D69D8477DE4: a type nothing mounts. */
    static const uint8_t type[16] = {0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47,
                                     0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4};
    memcpy(e, type, 16);
    memset(e + 16, id, 16);
    put(e + 32, start, 8);
    put(e + 40, start + count - 1, 8);
    for (int i = 0; name[i] != 0; i++)
        e[56 + 2 * i] = (uint8_t)name[i];
}

static void header(uint8_t *h, uint64_t mine, uint64_t other, uint64_t entries, uint32_t crc)
{
    memcpy(h, "EFI PART", 8);
    put(h + 8, 0x10000, 4);
    put(h + 12, 92, 4);
    put(h + 24, mine, 8);
    put(h + 32, other, 8);
    put(h + 40, 34, 8);
    put(h + 48, DISK_SECTORS - 34, 8);
    memset(h + 56, 0x47, 16);
    put(h + 72, entries, 8);
    put(h + 80, ENTRIES, 4);
    put(h + 84, 128, 4);
    put(h + 88, crc, 4);
    put(h + 16, crc32(h, 92), 4);
}

static void build(uint8_t *disk)
{
    uint8_t *entries = disk + 2 * SECTOR, *mbr = disk + 446;
    const uint64_t last = DISK_SECTORS - 1;
    uint32_t crc;

    mbr[1] = 0;
    mbr[2] = 2;
    mbr[4] = 0xee;
    mbr[5] = mbr[6] = mbr[7] = 0xff;
    put(mbr + 8, 1, 4);
    put(mbr + 12, last, 4);
    disk[510] = 0x55;
    disk[511] = 0xaa;
    entry(entries, 0x11, PART1_START, PART1_SECTORS, "Written");
    entry(entries + 128, 0x22, PART2_START, PART2_SECTORS, "Left alone");
    crc = crc32(entries, ENTRIES * 128);
    memcpy(disk + (last - 32) * SECTOR, entries, ENTRIES * 128);
    header(disk + SECTOR, 1, last, 2, crc);
    header(disk + last * SECTOR, last, 1, last - 32, crc);
}

static int check_area(const char *name, const uint8_t *part, uint64_t at, uint64_t size)
{
    uint64_t wrong = 0;

    for (uint64_t i = at; i < at + size; i += 8) {
        uint64_t word = 0;
        for (int b = 7; b >= 0; b--)
            word = word << 8 | part[i + (uint64_t)b];
        wrong += word != word_at(i);
    }
    printf("image: %s: %s (%llu words differ)\n", name, wrong == 0 ? "ok" : "FAILED",
           (unsigned long long)wrong);
    return wrong != 0;
}

int main(int argc, char **argv)
{
    uint8_t *disk = calloc(DISK_SECTORS, SECTOR), *now = calloc(DISK_SECTORS, SECTOR);
    const int create = argc == 3 && strcmp(argv[1], "create") == 0;
    FILE *f;
    int failed = 0;

    if (argc != 3 || (!create && strcmp(argv[1], "check") != 0) || !disk || !now) {
        fprintf(stderr, "usage: image create|check <file>\n");
        return 2;
    }
    build(disk);
    f = fopen(argv[2], create ? "wbx" : "rb");
    if (!f) {
        perror(argv[2]);
        return 1;
    }
    if (create) {
        failed = fwrite(disk, SECTOR, DISK_SECTORS, f) != DISK_SECTORS;
        failed |= fclose(f) != 0;
        return failed;
    }
    if (fread(now, SECTOR, DISK_SECTORS, f) != DISK_SECTORS) {
        fprintf(stderr, "%s: too short\n", argv[2]);
        return 1;
    }
    fclose(f);
    const uint8_t *part = now + PART1_START * SECTOR;
    failed += check_area("the stream", part, STREAM_AT, STREAM_SIZE);
    failed += check_area("the blocks at random", part, RANDOM_AT, RANDOM_SIZE);
    failed += check_area("from odd addresses", part, UNEVEN_AT, UNEVEN_SIZE);
    failed += check_area("through the buffer cache", part, BUFFERED_AT, BUFFERED_SIZE);
    failed += check_area("before the trimmed blocks", part, TRIMMED_AT, 4096);
    failed += check_area("after them", part, TRIMMED_AT + TRIMMED_SIZE - 4096, 4096);
    const uint64_t rest = (PART1_START + PART1_SECTORS) * SECTOR;
    int same = memcmp(disk, now, PART1_START * SECTOR) == 0 &&
               memcmp(disk + rest, now + rest, DISK_SECTORS * SECTOR - rest) == 0;
    printf("image: outside of the partition nothing changed: %s\n", same ? "ok" : "FAILED");
    failed += !same;
    return failed != 0;
}
