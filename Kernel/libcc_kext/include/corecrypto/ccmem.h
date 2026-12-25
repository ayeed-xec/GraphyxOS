/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Apple's corecrypto calls memcpy/memset/memmove/memcmp directly and gets them
 * from libkern inside the kernel, where the toolchain supplies <string.h>. This
 * tree has no kernel libc header set yet, and a kernel static library has no
 * business depending on one: the four names map onto clang's builtins, so the
 * header set the kernel compiles against stays closed and libkern still
 * supplies the out-of-line memcpy a builtin lowers to when the size is only
 * known at run time.
 *
 * The `cc_` spellings live here rather than in cc.h because that is whose they
 * are upstream: `cc_priv.h` defines them, and this file stands in for the
 * `ccmem.h` the pruned Apple tree does not carry. The guards let `cc_priv.h`'s
 * definitions win wherever the kernel includes it first.
 *
 * The mapping goes through macros rather than a function named memcpy: a
 * function of that name would capture the very call the builtin lowers to and
 * recurse. The guards leave the names alone if the platform's <string.h> was
 * already included, and a source file that wants the libc version can include
 * it before this header.
 */
#ifndef _CORECRYPTO_CCMEM_H_
#define _CORECRYPTO_CCMEM_H_

#include <corecrypto/cc.h>

#ifndef cc_memcpy
#define cc_memcpy(dst, src, n) __builtin_memcpy((dst), (src), (n))
#endif
#ifndef cc_memmove
#define cc_memmove(dst, src, n) __builtin_memmove((dst), (src), (n))
#endif
#ifndef cc_memset
#define cc_memset(dst, c, n) __builtin_memset((dst), (c), (n))
#endif
#ifndef cc_memcmp
#define cc_memcmp(a, b, n) __builtin_memcmp((a), (b), (n))
#endif
#ifndef cc_strlen
#define cc_strlen(s) __builtin_strlen((s))
#endif

#if !defined(_STRING_H_) && !defined(_STRING_H) && !defined(__STRING_H__)

#define memcpy(dst, src, n) cc_memcpy((dst), (src), (n))
#define memmove(dst, src, n) cc_memmove((dst), (src), (n))
#define memset(dst, c, n) cc_memset((dst), (c), (n))
#define memcmp(a, b, n) cc_memcmp((a), (b), (n))
#define strlen(s) cc_strlen((s))

#endif /* no <string.h> seen */

#endif /* _CORECRYPTO_CCMEM_H_ */
