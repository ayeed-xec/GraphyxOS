/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_UNICODE_H
#define APFS_UNICODE_H

#include <stddef.h>
#include <stdint.h>

#define APFS_UNICODE_VERSION "17.0.0"

struct apfs_unicode_seq {
    const uint32_t *cp;
    uint32_t len;
};

uint8_t apfs_unicode_ccc(uint32_t cp);
int apfs_unicode_nfd(uint32_t cp, struct apfs_unicode_seq *out);
int apfs_unicode_fold(uint32_t cp, struct apfs_unicode_seq *out);

#endif
