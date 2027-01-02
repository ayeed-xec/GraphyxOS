/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The only way this library looks at a byte of a font. A read outside the
 * range fails and gives no value. Offsets are 64 bits wide and made from file
 * values of 32 bits at most, so adding and multiplying a few of them does not wrap.
 */

#ifndef FONTPARSER_READER_H
#define FONTPARSER_READER_H

#include <stdbool.h>
#include <stdint.h>

struct bytes {
    const uint8_t *at;
    uint64_t length;
};

static inline bool has(struct bytes b, uint64_t offset, uint64_t length)
{
    return offset <= b.length && length <= b.length - offset;
}

static inline bool part(struct bytes b, uint64_t offset, uint64_t length, struct bytes *out)
{
    if (!has(b, offset, length))
        return false;
    out->at = b.at + offset;
    out->length = length;
    return true;
}

/* From offset to the end. */
static inline bool rest(struct bytes b, uint64_t offset, struct bytes *out)
{
    return offset <= b.length && part(b, offset, b.length - offset, out);
}

static inline bool read_u8(struct bytes b, uint64_t offset, uint32_t *value)
{
    if (!has(b, offset, 1))
        return false;
    *value = b.at[offset];
    return true;
}

static inline bool read_u16(struct bytes b, uint64_t offset, uint32_t *value)
{
    if (!has(b, offset, 2))
        return false;
    *value = (uint32_t)b.at[offset] << 8 | b.at[offset + 1];
    return true;
}

static inline bool read_u24(struct bytes b, uint64_t offset, uint32_t *value)
{
    if (!has(b, offset, 3))
        return false;
    *value =
        (uint32_t)b.at[offset] << 16 | (uint32_t)b.at[offset + 1] << 8 | (uint32_t)b.at[offset + 2];
    return true;
}

static inline bool read_u32(struct bytes b, uint64_t offset, uint32_t *value)
{
    if (!has(b, offset, 4))
        return false;
    *value = (uint32_t)b.at[offset] << 24 | (uint32_t)b.at[offset + 1] << 16 |
             (uint32_t)b.at[offset + 2] << 8 | (uint32_t)b.at[offset + 3];
    return true;
}

static inline int32_t signed16(uint32_t value)
{
    return (int32_t)(value & 0xFFFF) - ((value & 0x8000) != 0 ? 0x10000 : 0);
}

static inline int32_t signed8(uint32_t value)
{
    return (int32_t)(value & 0xFF) - ((value & 0x80) != 0 ? 0x100 : 0);
}

static inline int64_t signed32(uint32_t value)
{
    return (int64_t)value - ((value & 0x80000000) != 0 ? INT64_C(0x100000000) : 0);
}

static inline bool read_s8(struct bytes b, uint64_t offset, int32_t *value)
{
    uint32_t raw;
    if (!read_u8(b, offset, &raw))
        return false;
    *value = signed8(raw);
    return true;
}

static inline bool read_s16(struct bytes b, uint64_t offset, int32_t *value)
{
    uint32_t raw;
    if (!read_u16(b, offset, &raw))
        return false;
    *value = signed16(raw);
    return true;
}

/* 16.16 */
static inline bool read_fixed(struct bytes b, uint64_t offset, double *value)
{
    uint32_t raw;
    if (!read_u32(b, offset, &raw))
        return false;
    *value = (double)signed32(raw) / 65536.0;
    return true;
}

#endif
