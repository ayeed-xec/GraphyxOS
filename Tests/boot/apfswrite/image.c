/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The disk of Tests/boot/smoke-apfs-write.sh: three APFS containers in partitions. The third is
 * one that the machine cannot mount, and split leaves it out.
 *
 *   image join <new disk> <container> <container> <container>
 *   image split <disk> <new container> <new container>
 *
 * Blocks of zeros become holes in what is written.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../disk/gpt.h"

#define SPAN 1048576ull /* what the partitions are aligned to */
#define BLOCK 4096u
#define PARTS 3

static void die(const char *what)
{
    fprintf(stderr, "image: %s: %s\n", what, errno != 0 ? strerror(errno) : "not such a disk");
    exit(1);
}

static void copy(const char *what, int from, uint64_t at, int to, uint64_t to_at, uint64_t size)
{
    static const uint8_t zeros[BLOCK];
    static uint8_t buffer[SPAN];

    while (size > 0) {
        const size_t n = size < SPAN ? (size_t)size : SPAN;

        if (pread(from, buffer, n, (off_t)at) != (ssize_t)n)
            die(what);
        for (size_t i = 0; i < n; i += BLOCK) {
            const size_t part = n - i < BLOCK ? n - i : BLOCK;

            if (memcmp(buffer + i, zeros, part) != 0 &&
                pwrite(to, buffer + i, part, (off_t)(to_at + i)) != (ssize_t)part)
                die(what);
        }
        at += n;
        to_at += n;
        size -= n;
    }
}

static int open_new(const char *name)
{
    const int fd = open(name, O_RDWR | O_CREAT | O_EXCL, 0644);

    if (fd < 0)
        die(name);
    return fd;
}

static void join(const char *disk, char **container)
{
    /* APFS, 7C3457EF-0000-11AA-AA11-00306543ECAC */
    struct gpt_partition part[PARTS] = {
        {{0xef, 0x57, 0x34, 0x7c, 0, 0, 0xaa, 0x11, 0xaa, 0x11, 0, 0x30, 0x65, 0x43, 0xec, 0xac},
         0,
         0,
         "Root"},
    };
    static uint8_t first[GPT_FIRST_SECTORS * GPT_SECTOR];
    static uint8_t last[GPT_LAST_SECTORS * GPT_SECTOR];
    const int to = open_new(disk);
    uint64_t at = SPAN;

    part[1] = part[2] = part[0];
    part[1].name = "Written";
    part[2].name = "Short";
    for (int i = 0; i < PARTS; i++) {
        const int from = open(container[i], O_RDONLY);
        struct stat st;

        if (from < 0 || fstat(from, &st) != 0)
            die(container[i]);
        copy(container[i], from, 0, to, at, (uint64_t)st.st_size);
        close(from);
        part[i].start = at / GPT_SECTOR;
        part[i].sectors = (uint64_t)st.st_size / GPT_SECTOR;
        at += ((uint64_t)st.st_size + SPAN - 1) / SPAN * SPAN;
    }
    gpt_build(first, last, (at + SPAN) / GPT_SECTOR, part, PARTS);
    if (pwrite(to, first, sizeof(first), 0) != (ssize_t)sizeof(first) ||
        pwrite(to, last, sizeof(last), (off_t)(at + SPAN - sizeof(last))) !=
            (ssize_t)sizeof(last) ||
        close(to) != 0)
        die(disk);
}

static uint64_t get(const uint8_t *p)
{
    uint64_t v = 0;

    for (int i = 7; i >= 0; i--)
        v = v << 8 | p[i];
    return v;
}

static void split(const char *disk, char **container)
{
    uint8_t entry[2 * 128];
    const int from = open(disk, O_RDONLY);

    if (from < 0 || pread(from, entry, sizeof(entry), 2 * GPT_SECTOR) != (ssize_t)sizeof(entry))
        die(disk);
    for (int i = 0; i < 2; i++) {
        const uint64_t start = get(entry + i * 128 + 32);
        const uint64_t size = (get(entry + i * 128 + 40) + 1 - start) * GPT_SECTOR;
        const int to = open_new(container[i]);

        if (ftruncate(to, (off_t)size) != 0)
            die(container[i]);
        copy(disk, from, start * GPT_SECTOR, to, 0, size);
        if (close(to) != 0)
            die(container[i]);
    }
}

int main(int argc, char **argv)
{
    if (argc == 3 + PARTS && strcmp(argv[1], "join") == 0) {
        join(argv[2], argv + 3);
        return 0;
    }
    if (argc == 5 && strcmp(argv[1], "split") == 0) {
        split(argv[2], argv + 3);
        return 0;
    }
    fprintf(stderr, "usage: image join <disk> <container> <container> <container>\n"
                    "       image split <disk> <container> <container>\n");
    return 2;
}
