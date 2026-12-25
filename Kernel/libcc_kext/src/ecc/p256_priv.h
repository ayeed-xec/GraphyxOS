/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LIBCC_KEXT_ECC_P256_PRIV_H
#define LIBCC_KEXT_ECC_P256_PRIV_H

#include <stdint.h>

#define CCP256_BASE_WINDOWS 64
#define CCP256_BASE_ENTRIES 15

extern const uint64_t ccp256_base_table[CCP256_BASE_WINDOWS][CCP256_BASE_ENTRIES][8];

int ccp256_field_matches(const uint64_t a[4], const uint64_t b[4]);

#endif /* LIBCC_KEXT_ECC_P256_PRIV_H */
