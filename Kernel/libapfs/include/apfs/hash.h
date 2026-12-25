/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_HASH_H
#define APFS_HASH_H

#include <apfs/unicode.h>
#include <stddef.h>
#include <stdint.h>

uint32_t apfs_crc32c(const void *data, size_t len);
int apfs_name_hash_utf8(const uint8_t *name, size_t len, int case_insensitive, uint32_t *hash_out);

#endif
