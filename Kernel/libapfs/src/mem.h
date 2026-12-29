/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_MEM_H
#define APFS_MEM_H

#include <stddef.h>
#include <stdint.h>

/* The writer is built without a C library, in the kernel as well, so it brings these along. */

static inline void apfs_zero(void *p, size_t n)
{
    uint8_t *d = p;
    size_t i;

    for (i = 0; i < n; i++)
        d[i] = 0;
}

static inline void apfs_copy(void *to, const void *from, size_t n)
{
    uint8_t *d = to;
    const uint8_t *s = from;
    size_t i;

    for (i = 0; i < n; i++)
        d[i] = s[i];
}

#endif
