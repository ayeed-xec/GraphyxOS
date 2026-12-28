/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the tests of objc4 use of <simd/simd.h>. Apple does not publish that header, and the SDK has
 * none yet. A message has to carry vectors in registers, and that is what the tests want of it.
 */
#ifndef OBJC4_TESTS_SIMD_H
#define OBJC4_TESTS_SIMD_H

typedef __attribute__((__ext_vector_type__(2))) unsigned long vector_ulong2;
typedef __attribute__((__ext_vector_type__(2))) long vector_long2;

/* Whether every lane is true. A comparison sets all the bits of a lane, or none. */
static inline __attribute__((__always_inline__)) int vector_all(vector_long2 lanes)
{
    return (lanes[0] & lanes[1]) < 0;
}

#endif
