/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Fixed-width bignum arithmetic on little-endian `cc_unit` limbs. Every
 * operation works modulo 2**(n * 8 * sizeof(cc_unit)); the carry out of an
 * addition and the borrow out of a subtraction are dropped, as in corecrypto.
 * No allocation, no input is trusted.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccn.h>

cc_size ccn_n(cc_size n, const cc_unit *s)
{
    while (n > 0 && s[n - 1] == 0) {
        n--;
    }
    return n;
}

void ccn_add(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *b)
{
    cc_unit carry = 0;

    for (cc_size i = 0; i < n; i++) {
        cc_unit sum;
        cc_unit total;
        unsigned c1 = __builtin_add_overflow(a[i], b[i], &sum);
        unsigned c2 = __builtin_add_overflow(sum, carry, &total);

        r[i] = total;
        carry = (cc_unit)(c1 | c2);
    }
}

void ccn_sub(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *b)
{
    cc_unit borrow = 0;

    for (cc_size i = 0; i < n; i++) {
        cc_unit diff;
        cc_unit total;
        unsigned b1 = __builtin_sub_overflow(a[i], b[i], &diff);
        unsigned b2 = __builtin_sub_overflow(diff, borrow, &total);

        r[i] = total;
        borrow = (cc_unit)(b1 | b2);
    }
}

int ccn_cmp(cc_size n, const cc_unit *a, const cc_unit *b)
{
    for (cc_size i = n; i > 0; i--) {
        if (a[i - 1] != b[i - 1]) {
            return a[i - 1] < b[i - 1] ? -1 : 1;
        }
    }
    return 0;
}

int ccn_cmpn(cc_size n, const cc_unit *a, cc_size m, const cc_unit *b)
{
    cc_size i = n > m ? n : m;

    while (i > 0) {
        cc_unit av;
        cc_unit bv;

        i--;
        av = i < n ? a[i] : 0;
        bv = i < m ? b[i] : 0;
        if (av != bv) {
            return av < bv ? -1 : 1;
        }
    }
    return 0;
}

int ccn_zero(cc_size n, cc_unit *r)
{
    int zero = 1;

    for (cc_size i = 0; i < n; i++) {
        zero &= r[i] == 0;
    }
    return zero;
}

void ccn_clear(cc_size n, cc_unit *r)
{
    cc_clear(n * sizeof(cc_unit), r);
}

int ccn_read_uint(cc_size n, cc_unit *r, size_t data_size, const uint8_t *data)
{
    if (data_size > n * sizeof(cc_unit)) {
        return -1;
    }
    cc_memset(r, 0, n * sizeof(cc_unit));
    for (size_t i = 0; i < data_size; i++) {
        size_t j = data_size - 1 - i; /* byte position from the least significant end */
        size_t limb = j / sizeof(cc_unit);
        size_t shift = (j % sizeof(cc_unit)) * 8;

        r[limb] |= (cc_unit)data[i] << shift;
    }
    return 0;
}

void ccn_write_uint(cc_size n, const cc_unit *s, size_t out_size, void *out)
{
    uint8_t *dst = (uint8_t *)out;
    size_t width = n * sizeof(cc_unit);

    for (size_t i = 0; i < out_size; i++) {
        size_t j = out_size - 1 - i; /* byte position from the least significant end */

        if (j < width) {
            size_t limb = j / sizeof(cc_unit);
            size_t shift = (j % sizeof(cc_unit)) * 8;

            dst[i] = (uint8_t)(s[limb] >> shift);
        }
        else {
            dst[i] = 0;
        }
    }
}

cc_size ccn_nof_size(size_t nbytes)
{
    return nbytes / sizeof(cc_unit) + (cc_size)(nbytes % sizeof(cc_unit) != 0);
}

cc_size ccn_nof_sizeof(size_t nbytes)
{
    return ccn_nof_size(ccn_sizeof_size(nbytes));
}

void ccn_set_bit(cc_unit *s, size_t i)
{
    s[i / (8 * sizeof(cc_unit))] |= (cc_unit)1 << (i % (8 * sizeof(cc_unit)));
}
