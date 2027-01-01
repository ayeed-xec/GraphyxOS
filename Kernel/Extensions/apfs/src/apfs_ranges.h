/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A set of ranges of a file, in bytes. Ranges that touch are one. It uses nothing of the kernel but
 * memory, so that it is tested outside of it. The caller locks.
 */

#ifndef APFS_RANGES_H
#define APFS_RANGES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <libkern/tree.h>

struct apfs_range {
    RB_ENTRY(apfs_range) link;
    uint64_t start;
    uint64_t end; /* the first byte that is not in it */
};
RB_HEAD(apfs_range_tree, apfs_range);

struct apfs_ranges {
    struct apfs_range_tree tree;
    uint32_t count;
    uint64_t bytes;
};

void apfs_ranges_init(struct apfs_ranges *r);
void apfs_ranges_add(struct apfs_ranges *r, uint64_t start, uint64_t end);
void apfs_ranges_remove(struct apfs_ranges *r, uint64_t start, uint64_t end);
/* How many bytes from here on, up to an end, are all in the set or all not in it. */
uint64_t apfs_ranges_run(const struct apfs_ranges *r, uint64_t at, uint64_t end, bool *in);
/* The first range with something at or after an offset. */
bool apfs_ranges_next(const struct apfs_ranges *r, uint64_t from, uint64_t *start, uint64_t *end);

/* What the set needs of its host: memory for a range, which it always gets. */
struct apfs_range *apfs_range_new(void);
void apfs_range_free(struct apfs_range *range);

#endif
