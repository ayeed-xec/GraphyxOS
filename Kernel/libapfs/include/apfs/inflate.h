/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_INFLATE_H
#define APFS_INFLATE_H

#include <apfs/types.h>

int apfs_inflate_raw(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len,
                     size_t *out_len, size_t *used);
int apfs_zlib_decode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len,
                     size_t *out_len);

#endif
