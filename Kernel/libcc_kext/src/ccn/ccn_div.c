/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Division, greatest common divisor and modular inverse, none of which lets
 * a value show in its time.
 *
 * Division is Knuth's algorithm D (TAOCP volume 2, 4.3.1). The quotient digit
 * comes from the reciprocal of the divisor's top limb (Moeller and Granlund,
 * "Improved division by invariant integers", algorithm 4), so there is no
 * divide instruction, whose time depends on its operands; and it is at most
 * two too large, so two masked additions put every digit right.
 *
 * The inverse and the gcd are the binary algorithms (TAOCP 4.5.2), run for as
 * many steps as numbers of that length can need.
 */

#include "ccn_priv.h"

typedef unsigned __int128 wide;

cc_unit ccn_add_masked(cc_size n, cc_unit *a, const cc_unit *b, cc_unit mask)
{
    cc_unit carry = 0;

    for (cc_size i = 0; i < n; i++) {
        const wide sum = (wide)a[i] + (b[i] & mask) + carry;

        a[i] = (cc_unit)sum;
        carry = (cc_unit)(sum >> 64);
    }
    return carry;
}

cc_unit ccn_sub_masked(cc_size n, cc_unit *a, const cc_unit *b, cc_unit mask)
{
    cc_unit borrow = 0;

    for (cc_size i = 0; i < n; i++) {
        const wide diff = (wide)a[i] - (b[i] & mask) - borrow;

        a[i] = (cc_unit)diff;
        borrow = (cc_unit)(diff >> 64) & 1;
    }
    return borrow;
}

void ccn_shr1_masked(cc_size n, cc_unit *s, cc_unit top, cc_unit mask)
{
    for (cc_size i = 0; i < n; i++) {
        const cc_unit above = i + 1 < n ? s[i + 1] : top;
        const cc_unit half = (s[i] >> 1) | (above << 63);

        s[i] ^= (s[i] ^ half) & mask;
    }
}

size_t ccn_trailing_zeros(cc_size n, const cc_unit *s)
{
    size_t zeros = 0;
    cc_unit seen = 0;

    for (cc_size i = 0; i < n; i++) {
        const cc_unit here = ccn_mask_nonzero(s[i]) & ~seen;
        const size_t at = 64 * i + (size_t)__builtin_ctzll(s[i] | (cc_unit)1 << 63);

        zeros |= at & here;
        seen |= here;
    }
    return zeros;
}

void ccn_shr(cc_size n, cc_unit *s, size_t shift)
{
    for (unsigned bit = 0; ((size_t)1 << bit) < 64 * n; bit++) {
        const cc_unit mask = 0 - (cc_unit)((shift >> bit) & 1);
        const cc_size limbs = ((size_t)1 << bit) / 64;
        const unsigned bits = (unsigned)(((size_t)1 << bit) % 64);

        for (cc_size i = 0; i < n; i++) {
            const cc_unit low = i + limbs < n ? s[i + limbs] : 0;
            const cc_unit over = i + limbs + 1 < n ? s[i + limbs + 1] : 0;
            const cc_unit moved = (low >> bits) | ((over << 1) << (63 - bits));

            s[i] ^= (s[i] ^ moved) & mask;
        }
    }
}

/* floor((2^128 - 1) / d) - 2^64 for a d with its top bit set. */
static cc_unit reciprocal(cc_unit d)
{
    cc_unit rem = ~d;
    cc_unit q = 0;

    for (int i = 0; i < 64; i++) {
        const cc_unit out = rem >> 63;
        cc_unit fits;

        rem = (rem << 1) | 1;
        fits = out | (cc_unit)(rem >= d);
        rem -= d & (0 - fits);
        q = (q << 1) | fits;
    }
    return q;
}

/* min((u1:u0) / d, 2^64 - 1) for u1 <= d; v is the reciprocal of d. */
static cc_unit quotient_digit(cc_unit u1, cc_unit u0, cc_unit d, cc_unit v)
{
    const cc_unit full = 0 - (cc_unit)(u1 >= d);
    wide q = (wide)v * u1 + (((wide)u1 << 64) | u0);
    cc_unit digit = (cc_unit)(q >> 64) + 1;
    cc_unit rem = u0 - digit * d;
    const cc_unit over = 0 - (cc_unit)(rem > (cc_unit)q);

    digit += over;
    rem += d & over;
    digit += (cc_unit)(rem >= d);
    return digit | full;
}

/* a -= q b over n limbs; the limb to take from a[n] comes back. */
static cc_unit submul1(cc_size n, cc_unit *a, const cc_unit *b, cc_unit q)
{
    cc_unit carry = 0;

    for (cc_size i = 0; i < n; i++) {
        const wide p = (wide)b[i] * q + carry;
        const cc_unit low = (cc_unit)p;

        carry = (cc_unit)(p >> 64) + (cc_unit)(a[i] < low);
        a[i] -= low;
    }
    return carry;
}

/* r = s << shift for a shift below 64; the bits pushed out come back. */
static cc_unit shift_left(cc_size n, cc_unit *r, const cc_unit *s, unsigned shift)
{
    cc_unit out = 0;

    for (cc_size i = 0; i < n; i++) {
        const cc_unit limb = s[i];

        r[i] = (limb << shift) | out;
        out = (limb >> 1) >> (63 - shift);
    }
    return out;
}

void ccn_divmod(cc_size na, cc_unit *q, const cc_unit *a, cc_size nd, cc_unit *r, const cc_unit *d,
                cc_unit *ws)
{
    cc_unit *u = ws;
    cc_unit *divisor = ws + na + 1;
    const unsigned shift = (unsigned)__builtin_clzll(d[nd - 1]);
    cc_unit v;

    if (na < nd) {
        if (r != NULL) {
            for (cc_size i = 0; i < nd; i++) {
                r[i] = i < na ? a[i] : 0;
            }
        }
        if (q != NULL) {
            ccn_seti(na, q, 0);
        }
        return;
    }
    (void)shift_left(nd, divisor, d, shift);
    u[na] = shift_left(na, u, a, shift);
    v = reciprocal(divisor[nd - 1]);
    if (q != NULL) {
        for (cc_size i = na - nd + 1; i < na; i++) {
            q[i] = 0;
        }
    }
    for (cc_size i = na - nd + 1; i-- > 0;) {
        cc_unit digit = quotient_digit(u[i + nd], u[i + nd - 1], divisor[nd - 1], v);
        cc_unit top = u[i + nd] - submul1(nd, u + i, divisor, digit);

        for (int fix = 0; fix < 2; fix++) {
            const cc_unit negative = ccn_mask_nonzero(top);

            top += ccn_add_masked(nd, u + i, divisor, negative);
            digit += negative;
        }
        u[i + nd] = top;
        if (q != NULL) {
            q[i] = digit;
        }
    }
    if (r != NULL) {
        for (cc_size i = 0; i < nd; i++) {
            r[i] = (u[i] >> shift) | ((u[i + 1] << 1) << (63 - shift));
        }
        /* The limb above the remainder is zero by now, so the top is right. */
    }
}

void ccn_div_slow(cc_size na, cc_unit *q, const cc_unit *a, cc_size nd, const cc_unit *d,
                  cc_unit *ws)
{
    cc_unit *rem = ws;
    cc_unit *diff = ws + nd + 1;

    ccn_seti(nd + 1, rem, 0);
    for (cc_size i = na; i-- > 0;) {
        const cc_unit limb = a[i];
        cc_unit digit = 0;

        for (int bit = 63; bit >= 0; bit--) {
            cc_unit fits;

            (void)shift_left(nd + 1, rem, rem, 1);
            rem[0] |= (limb >> bit) & 1;
            fits = ccn_sub(nd, diff, rem, d);
            fits = ~ccn_mask_nonzero((cc_unit)(rem[nd] < fits));
            rem[nd] -= ccn_sub_masked(nd, rem, d, fits);
            digit = (digit << 1) | (fits & 1);
        }
        q[i] = digit;
    }
}

void ccn_gcd(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *b, cc_unit *ws)
{
    cc_unit *u = ws;
    cc_unit *v = ws + n;
    size_t twos = 0;

    ccn_set(n, u, a);
    ccn_set(n, v, b);
    /* Each step halves u, v or both, and one of them reaches zero within the
       bits of the two together. */
    for (size_t step = 0; step < 2 * 64 * n; step++) {
        const cc_unit u_odd = 0 - (u[0] & 1);
        const cc_unit v_odd = 0 - (v[0] & 1);
        const cc_unit both = u_odd & v_odd;
        const cc_unit v_less = 0 - (cc_unit)((unsigned)ccn_cmp(n, v, u) >> 31);
        cc_unit u_even;
        cc_unit v_even;

        (void)ccn_sub_masked(n, u, v, both & v_less);
        (void)ccn_sub_masked(n, v, u, both & ~v_less);
        u_even = ~(0 - (u[0] & 1));
        v_even = ~(0 - (v[0] & 1));
        twos += (size_t)(u_even & v_even & ccn_mask_zero((cc_unit)ccn_zero(n, u)) &
                         ccn_mask_zero((cc_unit)ccn_zero(n, v)) & 1);
        ccn_shr1_masked(n, u, 0, u_even);
        ccn_shr1_masked(n, v, 0, v_even);
    }
    for (cc_size i = 0; i < n; i++) {
        r[i] = u[i] | v[i];
    }
    /* r <<= twos, one bit of `twos` at a time. */
    for (unsigned bit = 0; ((size_t)1 << bit) < 64 * n; bit++) {
        const cc_unit mask = 0 - (cc_unit)((twos >> bit) & 1);
        const size_t shift = (size_t)1 << bit;

        for (cc_size i = n; i-- > 0;) {
            const cc_size limbs = shift / 64;
            const unsigned bits = (unsigned)(shift % 64);
            const cc_unit low = i >= limbs ? r[i - limbs] : 0;
            const cc_unit under = i >= limbs + 1 ? r[i - limbs - 1] : 0;
            const cc_unit moved = (low << bits) | ((under >> 1) >> (63 - bits));

            r[i] ^= (r[i] ^ moved) & mask;
        }
    }
}

int ccn_invmod(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *m, cc_unit *ws)
{
    cc_unit *u = ws;
    cc_unit *v = ws + n;
    cc_unit *ua = ws + 2 * n; /* u = ua a - ub m, both not negative */
    cc_unit *ub = ws + 3 * n;
    cc_unit *va = ws + 4 * n; /* v = vb m - va a */
    cc_unit *vb = ws + 5 * n;
    cc_unit odd_one = (a[0] | m[0]) & 1;

    cc_declassify(sizeof(odd_one), &odd_one);
    if (odd_one == 0) {
        return CCERR_PARAMETER;
    }
    ccn_set(n, u, a);
    ccn_set(n, v, m);
    ccn_seti(n, ua, 1);
    ccn_seti(n, ub, 0);
    ccn_seti(n, va, 0);
    ccn_seti(n, vb, 1);

    /* One of u and v is always odd, so each step halves exactly one. */
    for (size_t step = 0; step < 2 * 64 * n; step++) {
        const cc_unit both = 0 - (u[0] & v[0] & 1);
        const cc_unit v_less = 0 - (cc_unit)((unsigned)ccn_cmp(n, v, u) >> 31);
        const cc_unit from_u = both & v_less;
        const cc_unit from_v = both & ~v_less;
        cc_unit carry;
        cc_unit mask;
        cc_unit odd;

        (void)ccn_sub_masked(n, u, v, from_u);
        (void)ccn_sub_masked(n, v, u, from_v);
        /* Both pairs take the sum ua + va below m and ub + vb below a: the two
           wrap together, because u and v stay between 0 and m. */
        for (int pair = 0; pair < 2; pair++) {
            cc_unit *x = pair == 0 ? ua : va;
            cc_unit *y = pair == 0 ? va : ua;
            const cc_unit take = pair == 0 ? from_u : from_v;
            cc_unit wrapped;

            carry = ccn_add_masked(n, x, y, take);
            wrapped = ccn_mask_nonzero(carry) | ~(0 - (cc_unit)((unsigned)ccn_cmp(n, x, m) >> 31));
            (void)ccn_sub_masked(n, x, m, wrapped & take);
            x = pair == 0 ? ub : vb;
            y = pair == 0 ? vb : ub;
            (void)ccn_add_masked(n, x, y, take);
            (void)ccn_sub_masked(n, x, a, wrapped & take);
        }

        mask = ~(0 - (u[0] & 1));
        odd = mask & (0 - ((ua[0] | ub[0]) & 1));
        ccn_shr1_masked(n, u, 0, mask);
        carry = ccn_add_masked(n, ua, m, odd);
        ccn_shr1_masked(n, ua, carry, mask);
        carry = ccn_add_masked(n, ub, a, odd);
        ccn_shr1_masked(n, ub, carry, mask);

        mask = ~(0 - (v[0] & 1));
        odd = mask & (0 - ((va[0] | vb[0]) & 1));
        ccn_shr1_masked(n, v, 0, mask);
        carry = ccn_add_masked(n, va, m, odd);
        ccn_shr1_masked(n, va, carry, mask);
        carry = ccn_add_masked(n, vb, a, odd);
        ccn_shr1_masked(n, vb, carry, mask);
    }
    /* One of them is zero now and the other the gcd. When a is 1, u can be the
       zero one: then v = 1 = vb m - va a, and the inverse is m - va. */
    {
        const cc_unit u_is_zero = 0 - (cc_unit)ccn_zero(n, u);
        cc_unit rest = 0;

        (void)ccn_sub(n, vb, m, va);
        for (cc_size i = 0; i < n; i++) {
            rest |= (u[i] | v[i]) ^ (cc_unit)(i == 0);
        }
        cc_declassify(sizeof(rest), &rest);
        if (rest != 0) {
            return CCERR_PARAMETER;
        }
        ccn_select(n, r, u_is_zero, vb, ua);
    }
    return CCERR_OK;
}
