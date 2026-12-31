/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * fuzz <image> <rounds> [seed]: changes fields in the metadata of an image, gives what it changed
 * a new checksum, and runs the checker of fsck_apfs over it, under the sanitizers.
 *
 * The checker must always come to an end, and what it calls clean the library must be able to
 * read: every record of every volume.
 */

#include <apfs/apfs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"

#define BLOCK 4096u
#define CHANGES 4u

static uint8_t *image;
static uint64_t blocks;
static uint64_t state;
static int library_error;

static uint32_t rnd(uint32_t below)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)((state >> 16) % below);
}

static int host_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    const size_t unit = ((const struct apfs_host *)dev)->block_size;
    const uint64_t all = blocks * BLOCK / unit;

    if (paddr >= all || count > all - paddr)
        return -1;
    memcpy(buf, image + paddr * unit, count * unit);
    return 0;
}

static void *host_alloc(size_t n)
{
    return malloc(n);
}

static void host_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

static struct apfs_host new_host(struct apfs_host *self)
{
    const struct apfs_host h = {.dev = self,
                                .block_size = BLOCK,
                                .read_blocks = host_read,
                                .alloc = host_alloc,
                                .free = host_free};

    return h;
}

static int see(const struct apfs_volume_entry *e, void *arg)
{
    (void)e;
    ++*(uint64_t *)arg;
    return APFS_ERR_OK;
}

/* Reads all that the checker called good, in its checkpoint. */
static int readable(uint64_t xid)
{
    struct apfs_host host = new_host(&host);
    struct apfs_nx nx;
    uint64_t records = 0;

    library_error = apfs_nx_open(&host, &nx);
    if (library_error != APFS_ERR_OK)
        return 0;
    if (nx.xid != xid)
        return 1; /* the reader is stricter about a checkpoint, and steps back (D.1) */
    for (uint32_t i = 0; i < APFS_NX_MAX_FILE_SYSTEMS; i++) {
        struct apfs_volume v;
        int rc;

        if (nx.fs_oid[i] == 0)
            continue;
        memset(&v, 0, sizeof(v));
        rc = apfs_volume_open(&host, &nx, nx.fs_oid[i], &v);
        if (rc == APFS_ERR_OK) {
            rc = apfs_volume_walk(&v, see, &records);
            apfs_volume_close(&v);
        }
        library_error = rc;
        if (rc != APFS_ERR_OK)
            return 0;
    }
    return 1;
}

/* A value that code tends to get wrong, or a bit, or anything. */
static void change(uint8_t *b)
{
    static const uint64_t edges[] = {
        0,          1,          0x7f,      0xff,       0x7fff,           0xffff,
        0x7fffffff, 0xffffffff, INT64_MAX, UINT64_MAX, UINT64_MAX - 4095};
    /* Most fields are in the first bytes, and the tree's own at the end. */
    const uint32_t kind = rnd(8);
    const uint32_t at = kind < 3 ? 8u + rnd(120) : kind == 3 ? BLOCK - 1u - rnd(48) : rnd(BLOCK);

    switch (rnd(4)) {
    case 0:
        b[at] ^= (uint8_t)(1u << rnd(8));
        break;
    case 1:
        b[at] = (uint8_t)rnd(256);
        break;
    default: {
        const uint32_t size = 1u << (1u + rnd(3));
        const uint32_t from = at / size * size;
        uint64_t v = 0;

        for (uint32_t i = size; i-- > 0;)
            v = v << 8 | b[from + i];
        v = rnd(2) == 0 ? edges[rnd(sizeof(edges) / sizeof(edges[0]))] : v + rnd(3) - 1u;
        for (uint32_t i = 0; i < size; i++, v >>= 8)
            b[from + i] = (uint8_t)v;
        break;
    }
    }
}

int main(int argc, char **argv)
{
    uint64_t *metadata;
    size_t n = 0;
    uint64_t codes[4] = {0, 0, 0, 0};
    unsigned long rounds;
    unsigned long seed;
    FILE *f;
    long size;

    if (argc < 3 || (f = fopen(argv[1], "rb")) == NULL)
        return 2;
    rounds = strtoul(argv[2], NULL, 10);
    seed = argc > 3 ? strtoul(argv[3], NULL, 10) : 0;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    blocks = (uint64_t)size / BLOCK;
    image = malloc((size_t)size);
    metadata = malloc((size_t)blocks * sizeof(*metadata));
    if (image == NULL || metadata == NULL || fread(image, 1, (size_t)size, f) != (size_t)size)
        return 2;
    fclose(f);
    for (uint64_t i = 0; i < blocks; i++) {
        if (apfs_le64(image + i * BLOCK) != 0 &&
            apfs_obj_verify(image + i * BLOCK, BLOCK) == APFS_ERR_OK)
            metadata[n++] = i;
    }
    if (n == 0)
        return 2;
    for (unsigned long round = 0; round < rounds; round++) {
        const struct apfs_check_options options = {
            .device = "disk", .volumes = "s", .bytes = blocks * BLOCK};
        struct apfs_check_result result;
        struct apfs_host host = new_host(&host);
        uint8_t before[CHANGES][BLOCK];
        uint64_t where[CHANGES];
        const uint32_t changed = round % 3 == 0 ? CHANGES : 1u;
        int code;

        state = (seed + 1u) * 0x9e3779b97f4a7c15u ^ (round + 1u) * 0xbf58476d1ce4e5b9u;
        for (uint32_t i = 0; i < changed; i++) {
            uint8_t *b;

            where[i] = metadata[rnd((uint32_t)n)];
            b = image + where[i] * BLOCK;
            memcpy(before[i], b, BLOCK);
            for (uint32_t k = 1u + rnd(3); k > 0; k--)
                change(b);
            apfs_put_le64(b, apfs_fletcher64(b, BLOCK));
        }
        code = apfs_check(&host, &options, &result);
        codes[code == APFS_CHECK_CLEAN ? 0 : code == APFS_CHECK_DAMAGED ? 1 : 2]++;
        if ((code != APFS_CHECK_CLEAN && code != APFS_CHECK_DAMAGED && code != APFS_CHECK_LOCKED &&
             code != APFS_CHECK_UNAVAILABLE) ||
            (code == APFS_CHECK_CLEAN && result.repairs == 0 && !readable(result.xid))) {
            fprintf(stderr, "fuzz: seed %lu round %lu: exit %d, and the library says %d\n", seed,
                    round, code, library_error);
            for (uint32_t i = 0; i < changed; i++) {
                const uint8_t *b = image + where[i] * BLOCK;

                fprintf(stderr,
                        "  block 0x%llx, type 0x%x, xid %llu:", (unsigned long long)where[i],
                        apfs_le32(before[i] + 24), (unsigned long long)apfs_le64(before[i] + 16));
                for (uint32_t k = 8; k < BLOCK; k++) {
                    if (b[k] != before[i][k])
                        fprintf(stderr, " +%u %02x>%02x", k, before[i][k], b[k]);
                }
                fputc('\n', stderr);
            }
            exit(1);
        }
        for (uint32_t i = changed; i-- > 0;)
            memcpy(image + where[i] * BLOCK, before[i], BLOCK);
    }
    printf("fuzz: %lu rounds: %llu clean, %llu damaged, %llu not checked whole\n", rounds,
           (unsigned long long)codes[0], (unsigned long long)codes[1],
           (unsigned long long)codes[2]);
    free(metadata);
    free(image);
    return 0;
}
