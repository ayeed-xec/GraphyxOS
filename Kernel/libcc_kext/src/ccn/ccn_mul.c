/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Multiplication of limb vectors. Everything rests on ccn_addmul1(), which on
 * x86_64 with BMI2 and ADX runs two carry chains side by side.
 */

#include "../cpu/cc_cpu.h"
#include "ccn_priv.h"

typedef unsigned __int128 wide;

static inline cc_unit addmul1_portable(cc_size n, cc_unit *r, const cc_unit *a, cc_unit b,
                                       cc_unit carry)
{
    for (cc_size i = 0; i < n; i++) {
        const wide p = (wide)a[i] * b + r[i] + carry;

        r[i] = (cc_unit)p;
        carry = (cc_unit)(p >> 64);
    }
    return carry;
}

#if defined(__x86_64__)

/* Eight limbs a turn. `carry` goes in below the first and comes out above the
   last; CF carries the high halves over and OF the old contents. */
static inline cc_unit addmul1_adx(cc_size n, cc_unit *r, const cc_unit *a, cc_unit b)
{
    const cc_size head = n & 7;
    cc_unit carry = addmul1_portable(head, r, a, b, 0);
    cc_size turns = n >> 3;
    cc_unit low;
    cc_unit high;

    if (turns == 0) {
        return carry;
    }
    a += head;
    r += head;
    /* clang-format off */
    __asm__ volatile(
        "xorl %k[low], %k[low]\n\t"
        "1:\n\t"
        "mulxq 0(%[a]), %[low], %[high]\n\t"
        "adcxq %[carry], %[low]\n\t"
        "adoxq 0(%[r]), %[low]\n\t"
        "movq %[low], 0(%[r])\n\t"
        "mulxq 8(%[a]), %[low], %[carry]\n\t"
        "adcxq %[high], %[low]\n\t"
        "adoxq 8(%[r]), %[low]\n\t"
        "movq %[low], 8(%[r])\n\t"
        "mulxq 16(%[a]), %[low], %[high]\n\t"
        "adcxq %[carry], %[low]\n\t"
        "adoxq 16(%[r]), %[low]\n\t"
        "movq %[low], 16(%[r])\n\t"
        "mulxq 24(%[a]), %[low], %[carry]\n\t"
        "adcxq %[high], %[low]\n\t"
        "adoxq 24(%[r]), %[low]\n\t"
        "movq %[low], 24(%[r])\n\t"
        "mulxq 32(%[a]), %[low], %[high]\n\t"
        "adcxq %[carry], %[low]\n\t"
        "adoxq 32(%[r]), %[low]\n\t"
        "movq %[low], 32(%[r])\n\t"
        "mulxq 40(%[a]), %[low], %[carry]\n\t"
        "adcxq %[high], %[low]\n\t"
        "adoxq 40(%[r]), %[low]\n\t"
        "movq %[low], 40(%[r])\n\t"
        "mulxq 48(%[a]), %[low], %[high]\n\t"
        "adcxq %[carry], %[low]\n\t"
        "adoxq 48(%[r]), %[low]\n\t"
        "movq %[low], 48(%[r])\n\t"
        "mulxq 56(%[a]), %[low], %[carry]\n\t"
        "adcxq %[high], %[low]\n\t"
        "adoxq 56(%[r]), %[low]\n\t"
        "movq %[low], 56(%[r])\n\t"
        "leaq 64(%[a]), %[a]\n\t"
        "leaq 64(%[r]), %[r]\n\t"
        "leaq -1(%%rcx), %%rcx\n\t"
        "jrcxz 2f\n\t"
        "jmp 1b\n\t"
        "2:\n\t"
        "movl $0, %k[low]\n\t"
        "adcxq %[low], %[carry]\n\t"
        "adoxq %[low], %[carry]\n\t"
        : [a] "+&r"(a), [r] "+&r"(r), [carry] "+&r"(carry), [low] "=&r"(low), [high] "=&r"(high),
          "+&c"(turns)
        : "d"(b)
        : "cc", "memory");
    /* clang-format on */
    return carry;
}

static inline int have_adx(void)
{
    return cc_cpu_has(CC_CPU_ADX);
}

#endif

cc_unit ccn_addmul1(cc_size n, cc_unit *r, const cc_unit *a, cc_unit b)
{
#if defined(__x86_64__)
    if (have_adx()) {
        return addmul1_adx(n, r, a, b);
    }
#endif
    return addmul1_portable(n, r, a, b, 0);
}

/* The rest is written once over the row function, and built for each. */
typedef cc_unit (*row_fn)(cc_size n, cc_unit *r, const cc_unit *a, cc_unit b);

static cc_unit row_portable(cc_size n, cc_unit *r, const cc_unit *a, cc_unit b)
{
    return addmul1_portable(n, r, a, b, 0);
}

__attribute__((always_inline)) static inline void
mul_with(row_fn row, cc_size na, cc_unit *r, const cc_unit *a, cc_size nb, const cc_unit *b)
{
    for (cc_size i = 0; i < na; i++) {
        r[i] = 0;
    }
    for (cc_size i = 0; i < nb; i++) {
        r[na + i] = row(na, r + i, a, b[i]);
    }
}

/* Each product of two different limbs once, doubled, and the squares added. */
__attribute__((always_inline)) static inline void sqr_with(row_fn row, cc_size n, cc_unit *r,
                                                           const cc_unit *a)
{
    cc_unit shifted = 0;
    cc_unit carry = 0;

    for (cc_size i = 0; i < n; i++) {
        r[i] = 0;
    }
    for (cc_size i = 0; i + 1 < n; i++) {
        r[n + i] = row(n - 1 - i, r + 2 * i + 1, a + i + 1, a[i]);
    }
    if (n != 0) {
        r[2 * n - 1] = 0;
    }
    for (cc_size i = 0; i < n; i++) {
        const wide square = (wide)a[i] * a[i];
        const cc_unit lo = (r[2 * i] << 1) | shifted;
        const cc_unit hi = (r[2 * i + 1] << 1) | (r[2 * i] >> 63);
        wide sum = (wide)lo + (cc_unit)square + carry;

        shifted = r[2 * i + 1] >> 63;
        r[2 * i] = (cc_unit)sum;
        sum = (wide)hi + (cc_unit)(square >> 64) + (cc_unit)(sum >> 64);
        r[2 * i + 1] = (cc_unit)sum;
        carry = (cc_unit)(sum >> 64);
    }
}

/* r = t - p when that is not negative or a limb stood above t, else t. */
static inline void reduce_once(cc_size n, cc_unit *r, const cc_unit *t, cc_unit top,
                               const cc_unit *p, cc_unit *scratch)
{
    const cc_unit borrow = ccn_sub(n, scratch, t, p);

    ccn_select(n, r, ccn_mask_nonzero(top | (borrow ^ 1)), scratch, t);
}

__attribute__((always_inline)) static inline void redc_with(row_fn row, cczp_const_t zp, cc_unit *r,
                                                            cc_unit *t)
{
    const cc_size n = cczp_n(zp);
    const cc_unit *p = cczp_prime(zp);
    const cc_unit n0 = zp->n0;
    cc_unit top = 0;

    for (cc_size i = 0; i < n; i++) {
        const cc_unit carry = row(n, t + i, p, t[i] * n0);
        const wide sum = (wide)t[n + i] + carry + top;

        t[n + i] = (cc_unit)sum;
        top = (cc_unit)(sum >> 64);
    }
    reduce_once(n, r, t + n, top, p, t);
}

#if defined(__x86_64__)
static void mul_adx(cc_size na, cc_unit *r, const cc_unit *a, cc_size nb, const cc_unit *b)
{
    mul_with(addmul1_adx, na, r, a, nb, b);
}

static void sqr_adx(cc_size n, cc_unit *r, const cc_unit *a)
{
    sqr_with(addmul1_adx, n, r, a);
}

static void redc_adx(cczp_const_t zp, cc_unit *r, cc_unit *t)
{
    redc_with(addmul1_adx, zp, r, t);
}
#endif

void ccn_mul(cc_size na, cc_unit *r, const cc_unit *a, cc_size nb, const cc_unit *b)
{
#if defined(__x86_64__)
    if (have_adx()) {
        mul_adx(na, r, a, nb, b);
        return;
    }
#endif
    mul_with(row_portable, na, r, a, nb, b);
}

void ccn_sqr(cc_size n, cc_unit *r, const cc_unit *a)
{
#if defined(__x86_64__)
    if (have_adx()) {
        sqr_adx(n, r, a);
        return;
    }
#endif
    sqr_with(row_portable, n, r, a);
}

void cczp_redc(cczp_const_t zp, cc_unit *r, cc_unit *t)
{
#if defined(__x86_64__)
    if (have_adx()) {
        redc_adx(zp, r, t);
        return;
    }
#endif
    redc_with(row_portable, zp, r, t);
}
