/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Compiler support declarations, not a libc.
 *
 * GCC's <mm_malloc.h>, included unconditionally by <xmmintrin.h> and its
 * relatives, includes <stdlib.h> for the declarations its unused static
 * inline helpers need. The kernel never calls those helpers; this file only
 * lets the intrinsic headers parse with -nostdinc. A unit that starts to call
 * malloc or free still fails the link gate, which rejects every symbol
 * outside Tools/ci/freestanding-symbols.txt.
 */
#ifndef _CC_FREESTANDING_STDLIB_H
#define _CC_FREESTANDING_STDLIB_H

#include <stddef.h>

void *malloc(size_t n);
void free(void *p);
int posix_memalign(void **p, size_t alignment, size_t n);

#endif /* _CC_FREESTANDING_STDLIB_H */
