/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The thread that reads /dev/fsevents and does nothing else, so that the kernel's queue stays
 * short while the daemon is busy. What it read waits in a ring of fixed size; over that it is
 * dropped, and the daemon is told.
 */

#ifndef FSEVENTSD_READER_H
#define FSEVENTSD_READER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Opens the device and starts the thread. wake is called on it, and must not wait. Returns 0 or
 * errno. */
int reader_start(void (*wake)(void));

/*
 * The oldest records that were not taken yet, or NULL. They stay until reader_done. *more: the
 * kernel had more at that moment than there was room for.
 */
const void *reader_take(size_t *length, bool *more);
void reader_done(void);

/* The time of the latest event that the kernel has, read or not: mach_absolute_time. */
uint64_t reader_latest(void);

/* Whether records were dropped since the last call. */
bool reader_dropped(void);

/* The ring holds no more than so many at a time. */
#define READER_BUFFERS 128U /* a power of 2 */

#endif
