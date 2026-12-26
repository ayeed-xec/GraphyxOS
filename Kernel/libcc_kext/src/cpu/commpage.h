/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CC_COMMPAGE_H
#define CC_COMMPAGE_H

/*
 * The CPU capabilities XNU publishes to every arm64 process, in the page it
 * maps read-only at a fixed address (xnu, osfmk/arm/cpu_capabilities.h). EL0
 * may not read the ID registers there, and this takes one load instead of a
 * system call for each feature, so dyld can use it before libSystem exists.
 */
#if defined(__aarch64__) && defined(__APPLE__) && !defined(KERNEL) && !defined(__KERNEL__)
#define CC_HAVE_COMMPAGE 1

#include <stdint.h>

#define CC_COMMPAGE_CAPABILITIES 0x0000000FFFFFC010ull

#define CC_COMMPAGE_ADVSIMD (1ull << 8)
/* AES, PMULL, SHA-1 and SHA-256 together. */
#define CC_COMMPAGE_CRYPTO (1ull << 24)
#define CC_COMMPAGE_SHA512 (1ull << 31)
#define CC_COMMPAGE_SHA3 (1ull << 32)
#define CC_COMMPAGE_DIT (1ull << 57)

static inline uint64_t cc_commpage_capabilities(void)
{
    return *(const volatile uint64_t *)CC_COMMPAGE_CAPABILITIES;
}
#endif

#endif /* CC_COMMPAGE_H */
