/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * When each path last became another directory, or none. It has a fixed size: what it forgets it
 * counts as changed at the time of the latest change it forgot, so an answer may be later than the
 * truth and never earlier. Kernel-free.
 */

#ifndef FSEVENTSD_CHANGES_H
#define FSEVENTSD_CHANGES_H

#include <stddef.h>
#include <stdint.h>

#define CHANGES_ROWS 4096
#define CHANGES_ROW 4

/* All zero is an empty one. */
struct changes {
    uint64_t everywhere; /* a change at a place that is not known */
    uint64_t forgotten[CHANGES_ROWS];
    struct change {
        uint64_t hash;
        uint64_t id; /* of the event; 0: unused */
    } row[CHANGES_ROWS][CHANGES_ROW];
};

/* The path ends with 0. Numbers of events only grow. */
void changes_note(struct changes *changes, const char *path, uint64_t id);

/*
 * Whether the directory, or one above it, changed after the event `since`. If so, *top is the
 * length of the path of the directory that holds the highest one that did. The path is written to
 * in between.
 */
int changes_since(const struct changes *changes, char *path, size_t length, uint64_t since,
                  size_t *top);

#endif
