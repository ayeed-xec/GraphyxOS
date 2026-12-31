/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_CACHE_H
#define APFS_CACHE_H

#include <apfs/host.h>

/*
 * A block cache for metadata: a host in front of another one, the device. What is written stays in
 * memory until the next barrier, which writes it in the order of the addresses, in long runs, and
 * then calls the device's barrier. When too much is waiting it is written earlier; that is safe
 * because a transaction writes only blocks that no checkpoint refers to (ADR-214, ADR-216).
 *
 * After a write or a barrier that failed every later barrier fails too, and what could not be
 * written stays readable. The calls on one cache are serialised by the caller.
 */

struct apfs_cache;

#define APFS_CACHE_BLOCKS_MIN 64u

/* Keeps up to `blocks` blocks of the block size that the device has now. The memory for them is
 * taken when it is needed. In front of a device that cannot write, it only reads. */
int apfs_cache_create(struct apfs_host *device, uint32_t blocks, struct apfs_cache **out);
/* What waits to be written is lost. */
void apfs_cache_destroy(struct apfs_cache *c);
struct apfs_host *apfs_cache_host(struct apfs_cache *c);

struct apfs_cache_stats {
    uint32_t blocks; /* in memory */
    uint32_t dirty;  /* waiting to be written */
    uint64_t hits;
    uint64_t misses;
    uint64_t written; /* blocks given to the device */
    uint64_t writes;  /* in this many calls */
};
void apfs_cache_stats(const struct apfs_cache *c, struct apfs_cache_stats *out);

#endif
