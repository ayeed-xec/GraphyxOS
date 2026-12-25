/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/lzvn.h>

int apfs_lzvn_decode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len,
                     size_t *out_len)
{
    size_t s = 0;
    size_t d = 0;
    size_t dist = 0;

    if (src == NULL || out_len == NULL || (dst == NULL && dst_len != 0))
        return APFS_ERR_INVAL;
    *out_len = 0;
    for (;;) {
        uint8_t op;
        size_t lit = 0;
        size_t match = 0;
        size_t ilen;
        size_t i;

        if (s >= src_len)
            return APFS_ERR_CORRUPT;
        op = src[s];
        if (op == 0x06)
            break;
        if (op == 0x0e || op == 0x16) {
            s++;
            continue;
        }
        if (op >= 0xf0) {
            if (op == 0xf0) {
                if (src_len - s < 2)
                    return APFS_ERR_CORRUPT;
                match = (size_t)src[s + 1] + 16;
                ilen = 2;
            }
            else {
                match = op & 0xfu;
                ilen = 1;
            }
        }
        else if (op >= 0xe0) {
            if (op == 0xe0) {
                if (src_len - s < 2)
                    return APFS_ERR_CORRUPT;
                lit = (size_t)src[s + 1] + 16;
                ilen = 2;
            }
            else {
                lit = op & 0xfu;
                ilen = 1;
            }
        }
        else if (op >= 0xd0 || (op & 0xf0) == 0x70) {
            return APFS_ERR_CORRUPT;
        }
        else if (op >= 0xa0 && op < 0xc0) {
            if (src_len - s < 3)
                return APFS_ERR_CORRUPT;
            lit = (op >> 3) & 3u;
            match = ((((size_t)op & 7u) << 2) | (src[s + 1] & 3u)) + 3;
            dist = ((size_t)src[s + 1] | ((size_t)src[s + 2] << 8)) >> 2;
            ilen = 3;
        }
        else {
            lit = op >> 6;
            match = (((size_t)op >> 3) & 7u) + 3;
            if ((op & 7u) == 6) {
                if (lit == 0)
                    return APFS_ERR_CORRUPT;
                ilen = 1;
            }
            else if ((op & 7u) == 7) {
                if (src_len - s < 3)
                    return APFS_ERR_CORRUPT;
                dist = (size_t)src[s + 1] | ((size_t)src[s + 2] << 8);
                ilen = 3;
            }
            else {
                if (src_len - s < 2)
                    return APFS_ERR_CORRUPT;
                dist = (((size_t)op & 7u) << 8) | src[s + 1];
                ilen = 2;
            }
        }
        s += ilen;
        if (lit > src_len - s || lit > dst_len - d)
            return APFS_ERR_CORRUPT;
        for (i = 0; i < lit; i++)
            dst[d + i] = src[s + i];
        s += lit;
        d += lit;
        if (match != 0) {
            if (dist == 0 || dist > d || match > dst_len - d)
                return APFS_ERR_CORRUPT;
            for (i = 0; i < match; i++)
                dst[d + i] = dst[d - dist + i];
            d += match;
        }
    }
    *out_len = d;
    return APFS_ERR_OK;
}
