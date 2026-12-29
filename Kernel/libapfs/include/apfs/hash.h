/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_HASH_H
#define APFS_HASH_H

#include <apfs/unicode.h>
#include <stddef.h>
#include <stdint.h>

uint32_t apfs_crc32c(const void *data, size_t len);
int apfs_name_hash_utf8(const uint8_t *name, size_t len, int case_insensitive, uint32_t *hash_out);

/* Whether a volume takes the two names for the same one. A malformed name equals nothing. */
int apfs_name_equal(const uint8_t *a, size_t a_len, const uint8_t *b, size_t b_len,
                    int case_insensitive);

/* Checks a name before a new entry is made from it. It must be UTF-8, every character must be
   assigned in Unicode 16.0 and outside the private-use planes 15 and 16, and the name as given
   may have at most 255 UTF-16 units. Returns APFS_ERR_OK, APFS_ERR_INVAL (EILSEQ) or
   APFS_ERR_NAMETOOLONG. Looking up a name does not check it, so older disks still read. */
int apfs_name_create_check(const uint8_t *name, size_t len);

#endif
