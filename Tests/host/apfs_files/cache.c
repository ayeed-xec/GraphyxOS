/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * The metadata cache (apfs/cache.h) against a plain copy of the disk: what is read is what was
 * written last, a barrier leaves the device with all of it, and after a write that failed no
 * barrier says otherwise.
 */

#include "../apfs_crash/disk.h"

#include <apfs/apfs.h>
#include <apfs/cache.h>

#define BLOCKS 2048u
#define MOST 24u

static void ordered(const struct disk *d)
{
    size_t i;

    /* Between two barriers the writes go up, unless there was no room to wait. */
    for (i = 1; i < d->n; i++) {
        if (d->log[i].epoch == d->log[i - 1u].epoch && d->log[i].paddr < d->log[i - 1u].paddr)
            break;
    }
    CHECK(i >= d->n);
}

static void test_cache(uint32_t blocks, int fail, int early)
{
    static uint8_t buf[MOST * BLOCK];
    struct disk d = {.blocks = BLOCKS, .image = calloc(BLOCKS, BLOCK)};
    uint8_t *want = calloc(BLOCKS, BLOCK);
    struct apfs_host device = host_on(&d);
    struct apfs_cache_stats stats;
    struct apfs_cache *c = NULL;
    struct apfs_host *h;
    int failed = 0;
    long i;

    if (d.image == NULL || want == NULL)
        exit(2);
    CHECK(apfs_cache_create(&device, blocks, &c) == APFS_ERR_OK);
    h = apfs_cache_host(c);
    log_start(&d);
    for (i = 0; i < 20000 && failures < 20; i++) {
        const uint32_t n = rnd(4) == 0 ? rnd(MOST) + 1u : 1u;
        const uint64_t at = rnd(2) ? rnd(BLOCKS - n) : rnd(blocks / 2u);
        const uint32_t kind = rnd(100);

        if (i == 10000)
            d.fail = fail;
        if (kind < 40) {
            const int rc = h->read_blocks(h->dev, at, n, buf);

            CHECK(rc == 0 && memcmp(buf, want + at * BLOCK, (size_t)n * BLOCK) == 0);
        }
        else if (kind < 40 + (early ? 58u : 10u)) {
            memset(buf, (int)rnd(256), (size_t)n * BLOCK);
            if (h->write_blocks(h->dev, at, n, buf) == 0)
                memcpy(want + at * BLOCK, buf, (size_t)n * BLOCK);
            else
                failed = 1;
            CHECK(!failed || (fail != 0 && d.fail == 0));
            if (failed)
                break; /* which of the blocks are new is not said */
        }
        else if (kind == 99) {
            const int rc = h->barrier(h->dev);

            if (fail != 0 && i >= 10000 && d.fail == 0)
                failed = 1;
            CHECK((rc != 0) == failed);
            if (!failed)
                CHECK(memcmp(d.image, want, (size_t)BLOCKS * BLOCK) == 0);
            if (!early && !failed && blocks >= 1000u)
                ordered(&d);
            d.n = 0;
        }
        apfs_cache_stats(c, &stats);
        CHECK(stats.blocks <= blocks || stats.dirty >= blocks / 2u);
    }
    CHECK(fail == 0 || failed);
    CHECK(!failed || h->barrier(h->dev) != 0);
    CHECK(h->read_blocks(h->dev, BLOCKS, 1, buf) != 0);
    apfs_cache_destroy(c);
    printf("cache of %u blocks%s: %llu hits, %llu misses, %llu blocks in %llu writes\n", blocks,
           fail ? ", a write fails" : "", (unsigned long long)stats.hits,
           (unsigned long long)stats.misses, (unsigned long long)stats.written,
           (unsigned long long)stats.writes);
    free(want);
    disk_free(&d);
}

/* In front of a device that cannot be written. */
static void test_reading(void)
{
    struct disk d = {.blocks = 256, .image = calloc(256, BLOCK)};
    struct apfs_host device = host_on(&d);
    struct apfs_cache *c = NULL;
    uint8_t b[BLOCK];
    struct apfs_host *h;

    device.write_blocks = NULL;
    device.barrier = NULL;
    CHECK(apfs_cache_create(&device, APFS_CACHE_BLOCKS_MIN - 1u, &c) == APFS_ERR_INVAL);
    CHECK(apfs_cache_create(&device, 64, &c) == APFS_ERR_OK);
    h = apfs_cache_host(c);
    d.image[5 * BLOCK] = 7;
    CHECK(h->read_blocks(h->dev, 5, 1, b) == 0 && b[0] == 7);
    CHECK(h->write_blocks == NULL || h->write_blocks(h->dev, 5, 1, b) != 0);
    apfs_cache_destroy(c);
    disk_free(&d);
}

int main(void)
{
    uint32_t i;

    test_reading();
    test_cache(64, 0, 0);
    test_cache(64, 0, 1);
    test_cache(4000, 0, 0);
    test_cache(4000, 0, 1);
    for (i = 0; i < 6; i++)
        test_cache(64u << i % 3u, (int)rnd(40) + 1, (int)i / 3);
    printf("cache: %ld checks passed, %d failed\n", checks - failures, failures);
    return failures != 0;
}
