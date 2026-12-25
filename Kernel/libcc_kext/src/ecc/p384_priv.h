/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LIBCC_KEXT_ECC_P384_PRIV_H
#define LIBCC_KEXT_ECC_P384_PRIV_H

#include <stdint.h>

#define CCP384_BASE_WINDOWS 24
#define CCP384_BASE_STRIDE 4
#define CCP384_BASE_ENTRIES 15

extern const uint64_t ccp384_base_table[CCP384_BASE_WINDOWS][CCP384_BASE_ENTRIES][12];

int ccp384_field_matches(const uint64_t a[6], const uint64_t b[6]);
int ccp384_base_matches(const unsigned char scalar[48]);

#endif /* LIBCC_KEXT_ECC_P384_PRIV_H */
