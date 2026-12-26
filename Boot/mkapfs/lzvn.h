/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LZVN_H
#define LZVN_H

#include <stddef.h>

/* The most that is compressed at once; a match reaches no further back. */
#define LZVN_CHUNK 65536u

/* Compresses a chunk. Returns the length of the stream, or 0 if it is longer than the room. */
size_t lzvn_encode(const unsigned char *from, size_t length, unsigned char *to, size_t room);

#endif
