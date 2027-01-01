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

#include "gpt.h"
#include "layout.h"

static void build(uint8_t *disk)
{
    /* Linux filesystem data, 0FC63DAF-8483-4772-8E79-3D69D8477DE4: a type nothing mounts. */
#define NOT_MOUNTED                                                                                \
    {                                                                                              \
        0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47, 0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d,  \
            0xe4                                                                                   \
    }
    static const struct gpt_partition parts[] = {
        {NOT_MOUNTED, PART1_START, PART1_SECTORS, "Written"},
        {NOT_MOUNTED, PART2_START, PART2_SECTORS, "Left alone"},
    };

    gpt_build(disk, disk + (DISK_SECTORS - GPT_LAST_SECTORS) * SECTOR, DISK_SECTORS, parts, 2);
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
