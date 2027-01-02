/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The numbers of events (Docs/spec/coreservices.md, "File events"). They only go up, over restarts
 * too: a block of them is reserved on disk before its first is used. Who writes to the disk is the
 * caller; taking a number never waits for it. Kernel-free.
 */

#ifndef FSEVENTSD_IDS_H
#define FSEVENTSD_IDS_H

#include <stdbool.h>
#include <stdint.h>

#define IDS_BLOCK (1ull << 20)
/* Programs keep the numbers as floating point, which is exact below this. */
#define IDS_LIMIT (1ull << 53)

struct ids {
    uint64_t next;
    uint64_t reserved; /* numbers below it are reserved on disk */
    bool unsaved;      /* a number was given that is not: FSEventsCopyUUIDForDevice says NULL */
};

/*
 * Starts a session. saved is the end of the last block on disk, 0 without one; seconds is the clock
 * since 1970. Returns false when what was saved cannot be true: the session then starts from
 * the clock, and nobody may keep its numbers.
 */
bool ids_start(struct ids *ids, uint64_t saved, uint64_t seconds);

/* The next number. */
uint64_t ids_take(struct ids *ids);

/* The end to write to the disk now, or 0 while half a block is left. */
uint64_t ids_wanted(const struct ids *ids);

/* The end is on the disk, and will be there after a power cut. */
void ids_reserved(struct ids *ids, uint64_t end);

#endif
