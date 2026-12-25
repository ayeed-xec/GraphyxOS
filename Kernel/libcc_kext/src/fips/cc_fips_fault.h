/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Test-only seam for the FIPS self-tests: with CCFIPS_FAULT_INJECTION defined
 * cc_fips.c counts its expected-output comparisons and can make the n-th one
 * report a mismatch, so the coverage suite reaches every failure branch. A
 * library build never defines the macro, and none of this is then compiled.
 */

#ifndef CC_FIPS_FAULT_H
#define CC_FIPS_FAULT_H

#include <stdbool.h>
#include <stddef.h>

/* True when this comparison is the one the test asked to break; counts every
 * comparison the POST makes. */
bool ccfips_fault(void);

/* Restart the count and break the comparison with this 1-based index, 0 for
 * none. */
void ccfips_fault_reset(int target);

/* Comparisons counted since the last reset. */
int ccfips_fault_sites(void);

/* The two verdict helpers, so their malformed-input paths are testable. */
int ccfips_test_decode_hex(char *out, const char *hex, size_t n);
int ccfips_test_matches_hex(const void *got, const char *hex);

#endif
