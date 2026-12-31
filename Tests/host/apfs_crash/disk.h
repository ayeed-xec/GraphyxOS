/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef DISK_H
#define DISK_H

/*
 * A disk in memory that can log every write and barrier, so that it can be put together again as a
 * power cut leaves it; and the counting of checks. For the programs that test power cuts.
 */

#include <apfs/host.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTORS 8u
#define SECTOR (BLOCK / SECTORS)
#define WHOLE 0xffu
#ifndef BLOCK
#define BLOCK 4096u
#endif

static int failures;
static long checks;
static uint64_t g_seed = 0x9e3779b97f4a7c15u;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            if (failures < 20)                                                                     \
                fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
        }                                                                                          \
    } while (0)

static inline uint32_t rnd(uint32_t below)
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 7;
    g_seed ^= g_seed << 17;
    return (uint32_t)((g_seed >> 32) % below);
}

/* ---- the disk ---- */

struct write {
    uint64_t paddr;
    uint64_t epoch; /* barriers before it */
    uint8_t data[BLOCK];
};

struct disk {
    uint8_t *image;
    uint64_t blocks;
    struct write *log; /* NULL: not logging */
    size_t n;
    size_t cap;
    uint64_t epoch;
    uint64_t early;   /* blocks written before the first barrier */
    int fail;         /* the write or barrier that fails, counted from 1; 0: none */
    int fail_barrier; /* the same, but only barriers count */
};

static inline int disk_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    const struct disk *d = dev;

    if (paddr > d->blocks || count > d->blocks - paddr)
        return 1;
    memcpy(buf, d->image + paddr * BLOCK, (size_t)count * BLOCK);
    return 0;
}

static inline int disk_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    struct disk *d = dev;
    uint32_t i;

    if (paddr > d->blocks || count > d->blocks - paddr || (d->fail > 0 && --d->fail == 0))
        return 1;
    memcpy(d->image + paddr * BLOCK, buf, (size_t)count * BLOCK);
    if (d->epoch == 0)
        d->early += count;
    for (i = 0; i < count && d->log != NULL; i++) {
        if (d->n == d->cap) {
            d->cap *= 2;
            d->log = realloc(d->log, d->cap * sizeof(*d->log));
            if (d->log == NULL)
                exit(2);
        }
        d->log[d->n].paddr = paddr + i;
        d->log[d->n].epoch = d->epoch;
        memcpy(d->log[d->n].data, (const uint8_t *)buf + (size_t)i * BLOCK, BLOCK);
        d->n++;
    }
    return 0;
}

static inline int disk_barrier(void *dev)
{
    struct disk *d = dev;

    if ((d->fail > 0 && --d->fail == 0) || (d->fail_barrier > 0 && --d->fail_barrier == 0))
        return 1;
    d->epoch++;
    return 0;
}

static inline void log_start(struct disk *d)
{
    if (d->log == NULL) {
        d->cap = 256;
        d->log = malloc(d->cap * sizeof(*d->log));
        if (d->log == NULL)
            exit(2);
    }
    d->n = 0;
    d->epoch = 0;
    d->early = 0;
}

static inline void *heap_alloc(size_t n)
{
    void *p = malloc(n);

    if (p != NULL)
        memset(p, 0xa5, n);
    return p;
}

static inline void heap_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static inline struct apfs_host host_on(struct disk *d)
{
    struct apfs_host h;

    memset(&h, 0, sizeof(h));
    h.dev = d;
    h.block_size = BLOCK;
    h.read_blocks = disk_read;
    h.write_blocks = disk_write;
    h.barrier = disk_barrier;
    h.alloc = heap_alloc;
    h.free = heap_free;
    return h;
}

static inline struct disk disk_load(const char *path)
{
    struct disk d;
    FILE *f = fopen(path, "rb");
    off_t size;

    memset(&d, 0, sizeof(d));
    if (f == NULL || fseeko(f, 0, SEEK_END) != 0 || (size = ftello(f)) < (off_t)BLOCK) {
        perror(path);
        exit(2);
    }
    rewind(f);
    d.blocks = (uint64_t)size / BLOCK;
    d.image = malloc((size_t)size);
    if (d.image == NULL || fread(d.image, 1, (size_t)size, f) != (size_t)size)
        exit(2);
    fclose(f);
    return d;
}

static inline struct disk disk_copy(const struct disk *from)
{
    struct disk d;

    memset(&d, 0, sizeof(d));
    d.blocks = from->blocks;
    d.image = malloc((size_t)d.blocks * BLOCK);
    if (d.image == NULL)
        exit(2);
    memcpy(d.image, from->image, (size_t)d.blocks * BLOCK);
    return d;
}

static inline void disk_free(struct disk *d)
{
    free(d->image);
    free(d->log);
    memset(d, 0, sizeof(*d));
}

/* Zeros become holes. */
static inline void disk_save(const struct disk *d, const char *path)
{
    static const uint8_t zeros[BLOCK];
    FILE *f = fopen(path, "wbx");
    uint64_t i;

    if (f == NULL) {
        perror(path);
        exit(2);
    }
    for (i = 0; i < d->blocks; i++) {
        const uint8_t *b = d->image + i * BLOCK;

        if (memcmp(b, zeros, BLOCK) == 0 && i + 1u < d->blocks)
            continue;
        if (fseeko(f, (off_t)(i * BLOCK), SEEK_SET) != 0 || fwrite(b, BLOCK, 1, f) != 1)
            exit(2);
    }
    if (fclose(f) != 0)
        exit(2);
}

/* ---- what a cut leaves ---- */

enum loss { LOST = 0, JUNK = 1 }; /* what the sectors that did not make it hold */

/* Writes the sectors of the mask, and perhaps junk in one of the others. */
static inline void apply(struct disk *d, const struct write *e, uint32_t mask, enum loss loss)
{
    uint8_t *b = d->image + e->paddr * BLOCK;
    uint32_t i;

    for (i = 0; i < SECTORS; i++) {
        if ((mask >> i & 1u) != 0)
            memcpy(b + i * SECTOR, e->data + i * SECTOR, SECTOR);
        else if (loss == JUNK) {
            uint32_t k;

            for (k = 0; k < SECTOR; k++)
                b[i * SECTOR + k] = (uint8_t)rnd(256);
            loss = LOST;
        }
    }
}

#endif
