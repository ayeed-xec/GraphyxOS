/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What image.c, which makes and reads the disk on the host, and disk.c share. */

#ifndef DISK_LAYOUT_H
#define DISK_LAYOUT_H

#define SECTOR 512ull
#define DISK_SECTORS 196608ull /* 96 MiB */

/* The partition the test writes, 64 MiB, and a second one that it leaves alone. */
#define PART1_START 2048ull
#define PART1_SECTORS 131072ull
#define PART2_START 133120ull
#define PART2_SECTORS 32768ull

/* Areas of the first partition, in bytes. Each eight bytes name themselves. */
#define MARK_AT 0ull
#define MARK 0x6b7369642064656bull
#define STREAM_AT 0x100000ull /* in requests of 1 MiB */
#define STREAM_SIZE 0x2000000ull
#define RANDOM_AT 0x2100000ull /* in blocks of 4 KiB, by several processes */
#define RANDOM_SIZE 0x800000ull
#define UNEVEN_AT 0x2a00000ull /* from memory at odd addresses */
#define UNEVEN_SIZE 0x100000ull
#define BUFFERED_AT 0x2b00000ull /* through /dev/disk0s1, at odd offsets */
#define BUFFERED_SIZE 0x100000ull
#define TRIMMED_AT 0x2c00000ull /* between two blocks that stay */
#define TRIMMED_SIZE 0x100000ull

/* The word at byte `at` of the partition. */
static inline unsigned long long word_at(unsigned long long at)
{
    unsigned long long x = at / 8 + 0x9e3779b97f4a7c15ull;

    x = (x ^ x >> 30) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ x >> 27) * 0x94d049bb133111ebull;
    return x ^ x >> 31;
}

#endif
