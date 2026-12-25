/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_BYTEORDER_H
#define APFS_BYTEORDER_H

#include <stdint.h>

static inline uint16_t apfs_le16(const void *p)
{
    const unsigned char *b = p;
    return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}

static inline uint32_t apfs_le32(const void *p)
{
    const unsigned char *b = p;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static inline uint64_t apfs_le64(const void *p)
{
    const unsigned char *b = p;
    return (uint64_t)apfs_le32(b) | ((uint64_t)apfs_le32(b + 4) << 32);
}

#endif
