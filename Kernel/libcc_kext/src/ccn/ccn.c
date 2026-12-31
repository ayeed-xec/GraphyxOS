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

_Static_assert(sizeof(cc_unit) == 8, "every target of this library is 64-bit");

cc_size ccn_n(cc_size n, const cc_unit *s)
{
    while (n > 0 && s[n - 1] == 0) {
        n--;
    }
    return n;
}

/* Two limbs, so that a carry or a borrow is a limb of the result. The overflow
   builtins would do, but MemorySanitizer cannot follow a secret through them. */
typedef unsigned __int128 wide;

cc_unit ccn_add(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *b)
{
    cc_unit carry = 0;

    for (cc_size i = 0; i < n; i++) {
        const wide sum = (wide)a[i] + b[i] + carry;

        r[i] = (cc_unit)sum;
        carry = (cc_unit)(sum >> 64);
    }
    return carry;
}

cc_unit ccn_sub(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *b)
{
    cc_unit borrow = 0;

    for (cc_size i = 0; i < n; i++) {
        const wide diff = (wide)a[i] - b[i] - borrow;

        r[i] = (cc_unit)diff;
        borrow = 0 - (cc_unit)(diff >> 64);
    }
    return borrow;
}

int ccn_cmpn(cc_size n, const cc_unit *a, cc_size m, const cc_unit *b)
{
    const cc_size top = n > m ? n : m;
    cc_unit less = 0;
    cc_unit differ = 0;

    for (cc_size i = 0; i < top; i++) {
        const cc_unit av = i < n ? a[i] : 0;
        const cc_unit bv = i < m ? b[i] : 0;
        const wide diff = (wide)av - bv - less;

        less = 0 - (cc_unit)(diff >> 64);
        differ |= av ^ bv;
    }
    differ = (differ | (0 - differ)) >> (8 * sizeof(cc_unit) - 1);
    return (int)differ - 2 * (int)less;
}

int ccn_cmp(cc_size n, const cc_unit *a, const cc_unit *b)
{
    return ccn_cmpn(n, a, n, b);
}

int ccn_zero(cc_size n, cc_unit *r)
{
    cc_unit any = 0;

    for (cc_size i = 0; i < n; i++) {
        any |= r[i];
    }
    return (int)(((any | (0 - any)) >> (8 * sizeof(cc_unit) - 1)) ^ 1);
}

void ccn_set(cc_size n, cc_unit *r, const cc_unit *s)
{
    /* A number of no limbs may have no address. */
    if (n != 0) {
        cc_memmove(r, s, n * sizeof(cc_unit));
    }
}

void ccn_seti(cc_size n, cc_unit *r, cc_unit v)
{
    for (cc_size i = 0; i < n; i++) {
        r[i] = i == 0 ? v : 0;
    }
}

size_t ccn_bitlen(cc_size n, const cc_unit *s)
{
    const size_t width = 8 * sizeof(cc_unit);
    size_t bits = 0;

    for (cc_size i = 0; i < n; i++) {
        const cc_unit set = (s[i] | (0 - s[i])) >> (width - 1);
        const size_t here = (i + 1) * width - (size_t)__builtin_clzll(s[i] | 1);

        bits ^= (bits ^ here) & (0 - (size_t)set);
    }
    return bits;
}

void ccn_swap(cc_size n, cc_unit *r)
{
    for (cc_size i = 0; i < n - i; i++) {
        const cc_unit low = r[i];

        r[i] = __builtin_bswap64(r[n - 1 - i]);
        r[n - 1 - i] = __builtin_bswap64(low);
    }
}

void ccn_clear(cc_size n, cc_unit *r)
{
    /* As in ccn_set(). */
    if (n != 0) {
        cc_clear(n * sizeof(cc_unit), r);
    }
}

int ccn_read_uint(cc_size n, cc_unit *r, size_t data_size, const uint8_t *data)
{
    if (data_size > n * sizeof(cc_unit)) {
        return -1;
    }
    if (n != 0) {
        cc_memset(r, 0, n * sizeof(cc_unit));
    }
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

void ccn_write_uint_padded(cc_size n, const cc_unit *s, size_t out_size, void *out)
{
    ccn_write_uint(n, s, out_size, out);
}

size_t ccn_write_uint_size(cc_size n, const cc_unit *s)
{
    return CC_BITLEN_TO_BYTELEN(ccn_bitlen(n, s));
}

size_t ccn_write_int_size(cc_size n, const cc_unit *s)
{
    return ccn_bitlen(n, s) / 8 + 1;
}

void ccn_write_int(cc_size n, const cc_unit *s, size_t out_size, void *out)
{
    ccn_write_uint(n, s, out_size, out);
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
