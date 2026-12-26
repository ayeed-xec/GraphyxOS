/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The 128-bit division routines GCC emits for `unsigned __int128` / and %.
 *
 * A kernel does not link libgcc, so the HE and polyzp code that reduces a
 * 128-bit product modulo a 64-bit modulus would leave __udivti3, __umodti3
 * and __modti3 undefined. These definitions are weak: a hosted link still
 * gets libgcc's (faster) versions, and a kernel gets these. They use only
 * 64-bit operations, so compiling this file does not itself emit a call to
 * the functions it defines.
 *
 * The restoring division loop is deliberately simple; it is reached only by
 * the homomorphic code, never by a primitive on a hot path.
 *
 * The corecrypto dylib uses libcompiler_rt's.
 */
#include <stdint.h>

#if !defined(CC_USERSPACE)

typedef unsigned __int128 cc_u128;
typedef __int128 cc_i128;

static cc_u128 cc_u128_divmod(cc_u128 n, cc_u128 d, cc_u128 *rem)
{
    cc_u128 q = 0;
    cc_u128 r = 0;
    int i;

    if (d == 0) {
        /* Division by zero is undefined in C; return without trapping so a
         * kernel caller cannot take a fault through a compiler helper. */
        if (rem != 0) {
            *rem = 0;
        }
        return 0;
    }

    /* With the top bit of d set the quotient is 0 or 1, and the shift below
     * would drop a bit out of r; answer that case before the loop. */
    if ((d >> 127) != 0) {
        if (n >= d) {
            if (rem != 0) {
                *rem = n - d;
            }
            return 1;
        }
        if (rem != 0) {
            *rem = n;
        }
        return 0;
    }

    for (i = 127; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) {
            r -= d;
            q |= (cc_u128)1 << i;
        }
    }
    if (rem != 0) {
        *rem = r;
    }
    return q;
}

__attribute__((weak)) cc_u128 __udivti3(cc_u128 n, cc_u128 d)
{
    return cc_u128_divmod(n, d, 0);
}

__attribute__((weak)) cc_u128 __umodti3(cc_u128 n, cc_u128 d)
{
    cc_u128 r = 0;

    (void)cc_u128_divmod(n, d, &r);
    return r;
}

/* C's % takes the sign of the dividend. */
__attribute__((weak)) cc_i128 __modti3(cc_i128 n, cc_i128 d)
{
    cc_u128 un = n < 0 ? (cc_u128)0 - (cc_u128)n : (cc_u128)n;
    cc_u128 ud = d < 0 ? (cc_u128)0 - (cc_u128)d : (cc_u128)d;
    cc_u128 r;

    (void)cc_u128_divmod(un, ud, &r);
    if (n < 0 && r != 0) {
        return (cc_i128)((cc_u128)0 - r);
    }
    return (cc_i128)r;
}

#endif /* !CC_USERSPACE */
