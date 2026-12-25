/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LIBCC_KEXT_ECC_P521_PRIV_H
#define LIBCC_KEXT_ECC_P521_PRIV_H

#include <stdint.h>

#define CCP521_BASE_WINDOWS 33
#define CCP521_BASE_STRIDE 4
#define CCP521_BASE_ENTRIES 15

extern const uint64_t ccp521_base_table[CCP521_BASE_WINDOWS][CCP521_BASE_ENTRIES][18];

int ccp521_field_matches(const uint64_t a[9], const uint64_t b[9]);
int ccp521_base_matches(const unsigned char scalar[66]);

#endif /* LIBCC_KEXT_ECC_P521_PRIV_H */
