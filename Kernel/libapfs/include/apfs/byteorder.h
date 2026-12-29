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

static inline void apfs_put_le16(void *p, uint16_t v)
{
    unsigned char *b = p;
    b[0] = (unsigned char)(v & 0xffu);
    b[1] = (unsigned char)(v >> 8);
}

static inline void apfs_put_le32(void *p, uint32_t v)
{
    unsigned char *b = p;
    b[0] = (unsigned char)(v & 0xffu);
    b[1] = (unsigned char)((v >> 8) & 0xffu);
    b[2] = (unsigned char)((v >> 16) & 0xffu);
    b[3] = (unsigned char)(v >> 24);
}

static inline void apfs_put_le64(void *p, uint64_t v)
{
    unsigned char *b = p;
    apfs_put_le32(b, (uint32_t)(v & 0xffffffffu));
    apfs_put_le32(b + 4, (uint32_t)(v >> 32));
}

#endif
