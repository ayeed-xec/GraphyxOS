/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Build-only compatibility header for FreeBSD msun on Darwin (ADR-121).
 * Force-included (-include) before each msun source. It supplies the
 * FreeBSD <sys/cdefs.h> names Darwin's header lacks and makes FreeBSD's
 * __weak_reference/__strong_reference emit Mach-O symbol aliases.
 */

#ifndef _MSUN_DARWIN_COMPAT_H_
#define _MSUN_DARWIN_COMPAT_H_

#include <complex.h>
#include <ctype.h>
#include <float.h>
#include <limits.h>
#include <stdint.h>
#include <strings.h>
#include <sys/cdefs.h>

/* msun's s_nan.c is the only bzero caller. On Darwin, clang turns a memset
 * to zero into a call to bzero on arm64, so keep the zeroing in a volatile
 * loop here: the library stays free of libc imports on both architectures. */
static __inline void __msun_bzero(void *p, unsigned long n)
{
    volatile unsigned char *q = (volatile unsigned char *)p;
    while (n-- > 0)
        *q++ = 0;
}
#define bzero(p, n) __msun_bzero((p), (n))

/* s_nan.c parses a hexadecimal payload with libc's ctype helpers; keep the
 * library free of libc imports with local inline versions. */
static __inline int __msun_digittoint(int c)
{
    if (c >= '0' && c <= '9')
        return (c - '0');
    if (c >= 'a' && c <= 'f')
        return (c - 'a' + 10);
    if (c >= 'A' && c <= 'F')
        return (c - 'A' + 10);
    return (0);
}

static __inline int __msun_isxdigit(int c)
{
    return ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
}

#define digittoint(c) __msun_digittoint(c)
#undef isxdigit
#define isxdigit(c) __msun_isxdigit(c)

/* FreeBSD <sys/cdefs.h> compiler hints Darwin's header does not spell. */
#ifndef __always_inline
#define __always_inline __attribute__((__always_inline__))
#endif
#ifndef __predict_true
#define __predict_true(exp) __builtin_expect((long)((exp) != 0), 1L)
#endif
#ifndef __predict_false
#define __predict_false(exp) __builtin_expect((long)((exp) != 0), 0L)
#endif

/* FreeBSD's __CONCAT expands its arguments before pasting (msun's
 * __CONCAT(0x1.8p, LDBL_MANT_DIG) needs LDBL_MANT_DIG to become 64). */
#undef __CONCAT
#define __MSUN_CAT1(x, y) x##y
#define __CONCAT(x, y) __MSUN_CAT1(x, y)

#ifndef __INT_MAX
#define __INT_MAX INT_MAX
#endif

/* FreeBSD's <math.h> spells the C99 float_t/double_t through these. */
#ifndef __MSUN_HAVE_FLOAT_T
typedef float __float_t;
typedef double __double_t;
#define __MSUN_HAVE_FLOAT_T 1
#endif

#ifndef __GNUC_PREREQ
#define __GNUC_PREREQ(maj, min) ((__GNUC__ << 16) + __GNUC_MINOR__ >= ((maj) << 16) + (min))
#endif
#ifndef __GNUC_PREREQ__
#define __GNUC_PREREQ__(maj, min) __GNUC_PREREQ(maj, min)
#endif

#ifndef __BSD_VISIBLE
#define __BSD_VISIBLE 1
#endif
#ifndef __ISO_C_VISIBLE
#define __ISO_C_VISIBLE 201112L
#endif

/*
 * FreeBSD's msun marks aliases with __weak_reference(sym, alias) and
 * __strong_reference(sym, alias). Mach-O has no .weak_reference directive
 * that creates a symbol, but `_alias = _sym` in a top-level asm statement
 * makes both names resolve to the same address and both are exported.
 */
#define __msun_darwin_alias(sym, alias) __asm__(".globl _" #alias "\n_" #alias " = _" #sym "\n")
#define __weak_reference(sym, alias) __msun_darwin_alias(sym, alias)
#define __strong_reference(sym, alias) __msun_darwin_alias(sym, alias)

/* FreeBSD's __pure2 is Darwin's __pure. */
#ifndef __pure2
#define __pure2 __pure
#endif

/* FreeBSD's __FBSDID expands to a string literal. */
#ifndef __FBSDID
#define __FBSDID(s) struct __hack
#endif

#endif /* _MSUN_DARWIN_COMPAT_H_ */
