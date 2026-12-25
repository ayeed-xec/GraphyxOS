/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_LZFSE_H
#define APFS_LZFSE_H

#include <apfs/types.h>

size_t apfs_lzfse_scratch_size(void);
int apfs_lzfse_decode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len,
                      size_t *out_len, void *scratch);

#endif
