/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The contents of the test's files: what a byte is follows from its place, on either side. */

#ifndef PATTERN_H
#define PATTERN_H

#define PATTERN_LARGE 3145851ull
#define PATTERN_SMALL 5000ull
#define PATTERN_ENTRIES 3000

/* No two blocks are alike, and a run of zeros in each lets the file be compressed. */
static inline unsigned char pattern_byte(unsigned long long at)
{
    const unsigned long long word = (at / 8 + 1) * 0x9e3779b97f4a7c15ull;

    return at % 1024 < 256 ? 0 : (unsigned char)(word >> (at % 8 * 8));
}

#endif
