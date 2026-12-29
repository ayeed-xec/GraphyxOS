/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Changes the first volume of a container image as a file system would, for fsck and a mount to
 * judge: extended attributes of one of its files come and go. That splits and merges the nodes of
 * the file-system tree, moves them through the volume's object map, frees the blocks they had, and
 * gives the volume a new superblock through the container's object map.
 *
 *   volume_change grow <image> <file>      600 attributes, in 8 transactions
 *   volume_change shrink <image> <file>    all but every tenth goes, in 8 transactions
 *
 * Each step reads the volume back and compares it with what it should hold.
 */

#include "volume_edit.h"

#include <stdlib.h>

#define STEPS 8u

static int failures;
static int checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static int file_read(void *dev, uint64_t paddr, uint32_t count, void *buf)
{
    if (paddr > INT64_MAX / BLOCK || fseeko(dev, (off_t)(paddr * BLOCK), SEEK_SET) != 0)
        return 1;
    return fread(buf, BLOCK, count, dev) == count ? 0 : 1;
}

static int file_write(void *dev, uint64_t paddr, uint32_t count, const void *buf)
{
    if (paddr > INT64_MAX / BLOCK || fseeko(dev, (off_t)(paddr * BLOCK), SEEK_SET) != 0)
        return 1;
    return fwrite(buf, BLOCK, count, dev) == count ? 0 : 1;
}

static int file_barrier(void *dev)
{
    return fflush(dev) == 0 ? 0 : 1;
}

static void *heap_alloc(size_t n)
{
    return malloc(n);
}

static void heap_free(void *p, size_t n)
{
    (void)n;
    free(p);
}

/* The attributes that shrink leaves. */
static int stays(uint32_t i)
{
    return i % 10u == 0;
}

/* Content blocks that something refers to: those in the free queue are allocated, but let go. */
static uint64_t live_blocks(struct apfs_writer *w)
{
    struct apfs_sm_counts c = {0};

    CHECK(apfs_spaceman_counts(apfs_writer_spaceman(w), &c) == APFS_ERR_OK);
    return c.content_allocated - c.main_queue_blocks;
}

static void change(struct apfs_host *host, struct apfs_writer *w, uint64_t oid, uint64_t file,
                   int grow, uint32_t step)
{
    struct apfs_txn_virtual store;
    struct apfs_txn *t = NULL;
    struct volume v;
    const uint64_t live = live_blocks(w);
    uint64_t counted;
    uint64_t nodes;
    uint32_t i;
    int rc;

    memset(&v, 0, sizeof(v));
    v.oid = oid;
    CHECK(apfs_txn_begin(w, &t) == APFS_ERR_OK);
    if (t == NULL)
        return;
    rc = open_volume(host, w, &store, t, &v);
    CHECK(rc == APFS_ERR_OK);
    nodes = v.tree.node_count + v.omap.tree.node_count;
    counted = apfs_le64(v.sb + VOLUME(apfs_fs_alloc_count));
    /* The attributes of a step are spread over the whole range, not next to each other. */
    for (i = step; i < ATTRIBUTES && rc == APFS_ERR_OK; i += STEPS) {
        if (grow)
            rc = set_attribute(&v, &store, file, i, 0, 0);
        else if (!stays(i))
            rc = remove_attribute(&v, &store, file, i);
    }
    CHECK(rc == APFS_ERR_OK);
    if (rc == APFS_ERR_OK) {
        rc = close_volume(t, &v, nodes);
        CHECK(rc == APFS_ERR_OK);
    }
    CHECK(apfs_txn_error(t) == APFS_ERR_OK);
    if (rc == APFS_ERR_OK) {
        CHECK(apfs_txn_commit(t) == APFS_ERR_OK);
        /* Every block is in the volume's count or free: none leaked, none counted twice. */
        CHECK(live_blocks(w) - live == apfs_le64(v.sb + VOLUME(apfs_fs_alloc_count)) - counted);
    }
    else
        apfs_txn_abort(t);
    CHECK(apfs_spaceman_check(apfs_writer_spaceman(w)) == APFS_ERR_OK);
}

/* ---- reading back ---- */

/* The volume through the reader; whether each attribute is there and right. */
static void check_volume(struct apfs_host *host, uint64_t file, int grow, uint32_t steps)
{
    struct apfs_volume vol;
    struct apfs_nx nx;
    uint32_t i;

    memset(&vol, 0, sizeof(vol));
    memset(&nx, 0, sizeof(nx));
    CHECK(apfs_nx_open(host, &nx) == APFS_ERR_OK);
    CHECK(nx.fallbacks == 0);
    if (apfs_volume_open(host, &nx, nx.fs_oid[0], &vol) != APFS_ERR_OK) {
        CHECK(0);
        return;
    }
    for (i = 0; i < ATTRIBUTES; i++) {
        const int done = i % STEPS < steps;
        const int there = grow ? done : !done || stays(i);
        uint8_t want[1024];
        uint8_t got[1024];
        char name[64];
        const uint32_t n = attribute_name(i, name);
        const uint32_t len = attribute_value(i, 0, want);
        size_t got_len = 0;
        const int rc = apfs_volume_getxattr(&vol, file, name, n, got, sizeof(got), &got_len);

        CHECK(rc == (there ? APFS_ERR_OK : APFS_ERR_NOTFOUND));
        if (there && rc == APFS_ERR_OK)
            CHECK(got_len == len && memcmp(got, want, len) == 0);
    }
    apfs_volume_close(&vol);
}

int main(int argc, char **argv)
{
    struct apfs_writer_stats before = {0};
    struct apfs_writer_stats after = {0};
    struct apfs_writer *w = NULL;
    struct apfs_host host;
    uint64_t volume = 0;
    uint64_t file;
    uint32_t step;
    FILE *f;
    int grow;

    if (argc != 4 || (strcmp(argv[1], "grow") != 0 && strcmp(argv[1], "shrink") != 0)) {
        fprintf(stderr, "usage: %s grow|shrink <image> <file>\n", argv[0]);
        return 2;
    }
    grow = strcmp(argv[1], "grow") == 0;
    f = fopen(argv[2], "r+b");
    if (f == NULL) {
        perror(argv[2]);
        return 2;
    }
    memset(&host, 0, sizeof(host));
    host.dev = f;
    host.block_size = BLOCK;
    host.read_blocks = file_read;
    host.write_blocks = file_write;
    host.barrier = file_barrier;
    host.alloc = heap_alloc;
    host.free = heap_free;
    file = find_file(&host, argv[3], &volume);
    CHECK(file != 0);
    if (file != 0)
        CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
    if (w != NULL) {
        CHECK(apfs_writer_stats(w, &before) == APFS_ERR_OK);
        for (step = 0; step < STEPS && failures == 0; step++) {
            change(&host, w, volume, file, grow, step);
            check_volume(&host, file, grow, step + 1u);
        }
        CHECK(apfs_writer_stats(w, &after) == APFS_ERR_OK);
        CHECK(after.xid == before.xid + STEPS);
        apfs_writer_close(w);
        w = NULL;
        CHECK(apfs_writer_open(&host, &w) == APFS_ERR_OK);
        if (w != NULL)
            CHECK(apfs_spaceman_check(apfs_writer_spaceman(w)) == APFS_ERR_OK);
        apfs_writer_close(w);
    }
    if (fclose(f) != 0)
        failures++;
    printf("volume_change %s: xid %llu to %llu, free blocks %llu to %llu: %d passed, %d failed\n",
           argv[1], (unsigned long long)before.xid, (unsigned long long)after.xid,
           (unsigned long long)before.free_blocks, (unsigned long long)after.free_blocks,
           checks - failures, failures);
    return failures == 0 ? 0 : 1;
}
