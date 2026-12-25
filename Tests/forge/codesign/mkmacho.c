/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Writes a minimal thin x86_64 Mach-O executable for the codesign tests: a
 * header, a __TEXT segment covering the whole file and an empty __LINKEDIT at
 * its end, with the page padding a real link leaves after the load commands.
 * This runs on the host as an ELF, and its own file doubles as the "not a
 * Mach-O" case.
 *
 *   mkmacho <path> <size>   write an image of <size> bytes, page-rounded
 *   mkmacho tamper <path> <offset>   flip one byte, to prove --verify notices
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MH_MAGIC_64 0xfeedfacf
#define CPU_TYPE_X86_64 0x01000007
#define MH_EXECUTE 2
#define LC_SEGMENT_64 0x19
#define SEGMENT_CMDSIZE 72

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void put64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void segment(uint8_t *cmd, const char *name, uint64_t vmaddr, uint64_t vmsize,
                    uint64_t fileoff, uint64_t filesize)
{
    put32(cmd, LC_SEGMENT_64);
    put32(cmd + 4, SEGMENT_CMDSIZE);
    strncpy((char *)cmd + 8, name, 16);
    put64(cmd + 24, vmaddr);
    put64(cmd + 32, vmsize);
    put64(cmd + 40, fileoff);
    put64(cmd + 48, filesize);
    put32(cmd + 56, 7);
    put32(cmd + 60, 5);
    put32(cmd + 64, 0);
    put32(cmd + 68, 0);
}

static int write_image(const char *path, unsigned long size)
{
    if (size < 0x200)
        size = 0x200;
    size = (size + 0xfff) & ~0xffful;

    uint8_t *image = calloc(1, size);
    if (image == NULL) {
        perror("calloc");
        return 1;
    }
    put32(image, MH_MAGIC_64);
    put32(image + 4, CPU_TYPE_X86_64);
    put32(image + 8, 3);
    put32(image + 12, MH_EXECUTE);
    put32(image + 16, 2);
    put32(image + 20, 2 * SEGMENT_CMDSIZE);
    put32(image + 24, 0x00200085);
    segment(image + 32, "__TEXT", 0x100000000, size, 0, size);
    segment(image + 32 + SEGMENT_CMDSIZE, "__LINKEDIT", 0x100000000 + size, 0, size, 0);
    /* Deterministic, non-zero content: the page hashes have something to cover. */
    for (unsigned long i = 32 + 2 * SEGMENT_CMDSIZE; i < size; i++)
        image[i] = (uint8_t)(0x90 + (i & 0xf));

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        perror(path);
        free(image);
        return 1;
    }
    int ok = fwrite(image, 1, size, file) == size;
    fclose(file);
    free(image);
    if (!ok) {
        fprintf(stderr, "%s: short write\n", path);
        return 1;
    }
    return 0;
}

static int tamper(const char *path, long offset)
{
    FILE *file = fopen(path, "r+b");
    if (file == NULL) {
        perror(path);
        return 1;
    }
    if (fseek(file, offset, SEEK_SET) != 0 || fgetc(file) == EOF ||
        fseek(file, offset, SEEK_SET) != 0) {
        fprintf(stderr, "%s: offset %ld is outside the file\n", path, offset);
        fclose(file);
        return 1;
    }
    if (fputc(0x41, file) == EOF) {
        perror(path);
        fclose(file);
        return 1;
    }
    fclose(file);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "tamper") == 0)
        return tamper(argv[2], strtol(argv[3], NULL, 0));
    if (argc == 3)
        return write_image(argv[1], strtoul(argv[2], NULL, 0));
    fprintf(stderr, "usage: %s <path> <size> | %s tamper <path> <offset>\n", argv[0], argv[0]);
    return 2;
}
