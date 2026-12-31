/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef INSPECT_H
#define INSPECT_H

#include <stdint.h>

/*
 * Reads a container image on its own, without the readers of the library, so that a mistake there
 * is not made twice. It takes the newest superblock with a good checksum and accepts nothing but a
 * whole checkpoint below it: there is no fallback here.
 *
 * It finds every block that the checkpoint refers to (metadata, file extents, the free queues) and
 * wants them to be just the blocks that the space manager's bitmaps call allocated, each referred
 * to once. The digest covers all that was read: two images with the same digest hold the same
 * container. The second one leaves out what the files hold: that may be written over in place.
 *
 * It knows what this suite makes: 4096-byte blocks, no CABs, no snapshots, no encryption.
 */
struct inspection {
    uint64_t xid;
    uint64_t digest;
    uint64_t metadata;
    uint64_t blocks;   /* allocated and referred to */
    char problem[160]; /* the first thing wrong, empty when nothing is */
};

struct inspector;
struct inspector *inspector_new(uint64_t blocks);
void inspector_free(struct inspector *s);
/* Whether the image is sound. */
int inspect(struct inspector *s, const uint8_t *image, struct inspection *out);

#endif
