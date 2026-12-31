/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Probable primes: division by the primes below 1620, Miller-Rabin, and random
 * candidates.
 *
 * A candidate for a key is a secret once it is accepted, so for a number that
 * turns out prime the work depends on its length alone. A number that turns
 * out composite is thrown away, and the time may say where it failed.
 */

#include "ccn_priv.h"

#include <corecrypto/ccprime.h>

/* The first fourteen of these after 2 are also the fixed bases, which settle
   every number below 3.3e24 (Sorenson and Webster, 2015). */
static const uint16_t small_primes[] = {
    3,    5,    7,    11,   13,   17,   19,   23,   29,   31,   37,   41,   43,   47,   53,   59,
    61,   67,   71,   73,   79,   83,   89,   97,   101,  103,  107,  109,  113,  127,  131,  137,
    139,  149,  151,  157,  163,  167,  173,  179,  181,  191,  193,  197,  199,  211,  223,  227,
    229,  233,  239,  241,  251,  257,  263,  269,  271,  277,  281,  283,  293,  307,  311,  313,
    317,  331,  337,  347,  349,  353,  359,  367,  373,  379,  383,  389,  397,  401,  409,  419,
    421,  431,  433,  439,  443,  449,  457,  461,  463,  467,  479,  487,  491,  499,  503,  509,
    521,  523,  541,  547,  557,  563,  569,  571,  577,  587,  593,  599,  601,  607,  613,  617,
    619,  631,  641,  643,  647,  653,  659,  661,  673,  677,  683,  691,  701,  709,  719,  727,
    733,  739,  743,  751,  757,  761,  769,  773,  787,  797,  809,  811,  821,  823,  827,  829,
    839,  853,  857,  859,  863,  877,  881,  883,  887,  907,  911,  919,  929,  937,  941,  947,
    953,  967,  971,  977,  983,  991,  997,  1009, 1013, 1019, 1021, 1031, 1033, 1039, 1049, 1051,
    1061, 1063, 1069, 1087, 1091, 1093, 1097, 1103, 1109, 1117, 1123, 1129, 1151, 1153, 1163, 1171,
    1181, 1187, 1193, 1201, 1213, 1217, 1223, 1229, 1231, 1237, 1249, 1259, 1277, 1279, 1283, 1289,
    1291, 1297, 1301, 1303, 1307, 1319, 1321, 1327, 1361, 1367, 1373, 1381, 1399, 1409, 1423, 1427,
    1429, 1433, 1439, 1447, 1451, 1453, 1459, 1471, 1481, 1483, 1487, 1489, 1493, 1499, 1511, 1523,
    1531, 1543, 1549, 1553, 1559, 1567, 1571, 1579, 1583, 1597, 1601, 1607, 1609, 1613, 1619,
};

#define SMALL_PRIMES (sizeof(small_primes) / sizeof(small_primes[0]))
#define FIXED_BASES 14
#define RANDOM_TRIES 128

/* p / 2^(64 n) mod m times a unit: zero exactly when m divides p. */
static cc_unit fold(cc_size n, const cc_unit *p, cc_unit m)
{
    const cc_unit inverse = ccn_inv64(m);
    cc_unit carry = 0;

    /* p + k m is a multiple of 2^64 at every limb; what is carried out stays
       at or below m. */
    for (cc_size i = 0; i < n; i++) {
        const cc_unit limb = p[i];
        const cc_unit diff = limb - carry;
        const cc_unit borrow = (cc_unit)(limb < carry);
        const cc_unit q = diff * inverse;

        carry = (cc_unit)(((unsigned __int128)q * m) >> 64) + borrow;
    }
    return carry;
}

int ccprime_trial_division(cc_size n, const cc_unit *p)
{
    cc_unit above = 0;
    cc_unit even = (p[0] & 1) ^ 1;

    for (cc_size i = 1; i < n; i++) {
        above |= p[i];
    }
    cc_declassify(sizeof(even), &even);
    if (even != 0) {
        return above == 0 && p[0] == 2;
    }
    for (size_t first = 0; first < SMALL_PRIMES;) {
        cc_unit product = 1;
        cc_unit next = small_primes[first];
        size_t end = first;
        cc_unit rest;

        while (end < SMALL_PRIMES && !__builtin_mul_overflow(product, small_primes[end], &next)) {
            product = next;
            end++;
        }
        rest = fold(n, p, product);
        for (; first < end; first++) {
            const cc_unit prime = small_primes[first];

            /* A multiple of an odd number, times its inverse, is the quotient;
               anything else lands above every quotient there is, and then its
               product with the prime does not fit a limb. In halves, for a
               compiler may turn the 128-bit product into a test of overflow. */
            const cc_unit quotient = rest * ccn_inv64(prime);
            const cc_unit low = (quotient & 0xffffffff) * prime;
            const cc_unit high = ((quotient >> 32) * prime + (low >> 32)) >> 32;
            int divides = high == 0;

            /* Never for a prime that is kept. */
            cc_declassify(sizeof(divides), &divides);
            if (divides) {
                return above == 0 && p[0] == prime;
            }
        }
    }
    return 1;
}

int ccn_random_bits(size_t bits, cc_unit *r, struct ccrng_state *rng)
{
    const cc_size n = ccn_nof(bits);
    int status;

    if (n == 0) {
        return CCERR_PARAMETER;
    }
    status = ccrng_generate(rng, ccn_sizeof_n(n), r);
    if (status != 0) {
        ccn_clear(n, r);
        return status < 0 ? status : CCERR_INTERNAL;
    }
    r[n - 1] &= ~(cc_unit)0 >> (64 * n - bits);
    return CCERR_OK;
}

int ccn_random_below(cc_size n, cc_unit *r, const cc_unit *bound, struct ccrng_state *rng)
{
    const size_t bits = ccn_bitlen(n, bound);

    for (cc_size i = ccn_nof(bits); i < n; i++) {
        r[i] = 0;
    }
    /* Half the draws or more are good, so running out means the generator is
       stuck. */
    for (int i = 0; i < RANDOM_TRIES; i++) {
        const int status = ccn_random_bits(bits, r, rng);
        int good;

        if (status != CCERR_OK) {
            return status;
        }
        /* Turning a draw away says nothing about the one that is kept. */
        good = ccn_zero(n, r) == 0;
        good &= ccn_cmp(n, r, bound) < 0;
        cc_declassify(sizeof(good), &good);
        if (good) {
            return CCERR_OK;
        }
    }
    ccn_clear(n, r);
    return CCERR_INTERNAL;
}

size_t ccprime_rounds(size_t bits)
{
    return bits >= 1345 ? 4 : bits >= 476 ? 5 : bits >= 347 ? 7 : 40;
}

/* What the rounds share: n limbs each of 1 and p - 1 in Montgomery form, and
   the odd part of p - 1. */
#define ROUND_ONE(_ws_, _n_) (_ws_)
#define ROUND_MINUS_ONE(_ws_, _n_) ((_ws_) + (_n_))
#define ROUND_ODD(_ws_, _n_) ((_ws_) + 2 * (_n_))
#define ROUND_BASE(_ws_, _n_) ((_ws_) + 3 * (_n_))
#define ROUND_REST(_ws_, _n_) ((_ws_) + 5 * (_n_))

static size_t rounds_begin(cczp_const_t zp, cc_unit *ws)
{
    const cc_size n = cczp_n(zp);
    cc_unit *odd = ROUND_ODD(ws, n);
    size_t twos;

    cczp_one(zp, ROUND_ONE(ws, n), ROUND_REST(ws, n));
    (void)ccn_sub(n, ROUND_MINUS_ONE(ws, n), cczp_prime(zp), ROUND_ONE(ws, n));
    ccn_set(n, odd, cczp_prime(zp));
    odd[0] ^= 1;
    twos = ccn_trailing_zeros(n, odd);
    ccn_shr(n, odd, twos);
    return twos;
}

/* One round with the base at ROUND_BASE, in Montgomery form. */
static int round_passes(cczp_const_t zp, size_t twos, cc_unit *ws)
{
    const cc_size n = cczp_n(zp);
    const cc_unit *one = ROUND_ONE(ws, n);
    const cc_unit *minus_one = ROUND_MINUS_ONE(ws, n);
    cc_unit *x = ROUND_BASE(ws, n) + n;
    cc_unit *rest = ROUND_REST(ws, n);
    /* How often 2 divides p - 1 stays hidden up to 64 times, which no random
       prime reaches. */
    size_t squarings = twos > 64 ? twos : 64;
    cc_unit good;

    cc_declassify(sizeof(squarings), &squarings);
    cczp_pow_ws(zp, x, ROUND_BASE(ws, n), cczp_bitlen(zp), ROUND_ODD(ws, n), rest);
    good = 0 - (cc_unit)(ccn_cmp(n, x, one) == 0);
    for (size_t i = 0; i < squarings; i++) {
        const cc_unit counts = 0 - (cc_unit)(i < twos);

        good |= counts & (0 - (cc_unit)(ccn_cmp(n, x, minus_one) == 0));
        cczp_sqr_ws(zp, x, x, rest);
    }
    cc_declassify(sizeof(good), &good);
    return (int)(good & 1);
}

int ccprime_miller_rabin(cczp_const_t zp, size_t rounds, struct ccrng_state *rng, cc_unit *ws)
{
    const cc_size n = cczp_n(zp);
    const size_t twos = rounds_begin(zp, ws);
    cc_unit *base = ROUND_BASE(ws, n);

    for (size_t i = 0; i < rounds; i++) {
        /* A random number is as random when it is read as a Montgomery form.
           1 and p - 1 prove nothing, so another is drawn for them. */
        do {
            const int status = ccn_random_below(n, base, cczp_prime(zp), rng);

            if (status != CCERR_OK) {
                return status;
            }
        } while (cczp_bitlen(zp) > 2 && (ccn_cmp(n, base, ROUND_ONE(ws, n)) == 0 ||
                                         ccn_cmp(n, base, ROUND_MINUS_ONE(ws, n)) == 0));
        if (round_passes(zp, twos, ws) == 0) {
            return 0;
        }
    }
    return 1;
}

int ccprime_fixed_bases(cczp_const_t zp, size_t bases, cc_unit *ws)
{
    const cc_size n = cczp_n(zp);
    const size_t twos = rounds_begin(zp, ws);
    cc_unit *base = ROUND_BASE(ws, n);

    for (size_t i = 0; i < bases && i < FIXED_BASES; i++) {
        ccn_seti(n, base, i == 0 ? 2 : small_primes[i - 1]);
        if (ccn_cmp(n, base, cczp_prime(zp)) >= 0) {
            break;
        }
        cczp_to_mont(zp, base, base, ROUND_REST(ws, n));
        if (round_passes(zp, twos, ws) == 0) {
            return 0;
        }
    }
    return 1;
}

/* A number without zeros in front of it. */
static int probable(const uint8_t *n, size_t n_len, size_t rounds)
{
    const cc_size limbs = ccn_nof_size(n_len);
    ccn_ws_decl(cczp_nof_n(limbs), number);
    ccn_ws_decl(CCPRIME_TEST_WS(limbs), ws);
    const cczp_t zp = (cczp_t)(void *)number;
    int answer;

    CCZP_N(zp) = limbs;
    (void)ccn_read_uint(limbs, cczp_prime_writable(zp), n_len, n);
    answer = ccprime_trial_division(limbs, cczp_prime(zp));
    if ((n[n_len - 1] & 1) == 0) {
        answer = answer != 0 ? 1 : -1; /* 2, or another even number */
    }
    else if (cczp_init_ws(zp, ws) != CCERR_OK) {
        answer = 0; /* 1 */
    }
    else if (answer != 0) {
        answer = ccprime_fixed_bases(zp, rounds == 0 ? FIXED_BASES : rounds, ws);
        if (answer > 0 && rounds > FIXED_BASES) {
            answer = ccprime_miller_rabin(zp, rounds - FIXED_BASES, ccrng_get(), ws);
        }
    }
    ccn_clear(CCPRIME_TEST_WS(limbs), ws);
    ccn_clear(cczp_nof_n(limbs), number);
    return answer < 0 ? -1 : answer;
}

int ccprime_is_probable(const uint8_t *n, size_t n_len, size_t rounds)
{
    if (n == NULL || n_len == 0 || n_len > CCZP_MAX_MODULUS_BYTES) {
        return -1;
    }
    while (n[0] == 0) {
        n++;
        n_len--;
        if (n_len == 0) {
            return 0;
        }
    }
    return probable(n, n_len, rounds);
}

int ccprime_random(const struct ccdigest_info *di, size_t bits, uint8_t *out)
{
    (void)di;
    if (out == NULL || bits < 2 || bits > ccn_bitsof_n(CCZP_MAX_N)) {
        return -1;
    }
    {
        const cc_size n = ccn_nof(bits);
        ccn_ws_decl(n, candidate);

        if (ccn_random_bits(bits, candidate, ccrng_get()) != CCERR_OK) {
            return -1;
        }
        ccn_set_bit(candidate, bits - 1);
        ccn_set_bit(candidate, bits - 2);
        candidate[0] |= 1;
        ccn_write_uint(n, candidate, CC_BITLEN_TO_BYTELEN(bits), out);
        ccn_clear(n, candidate);
    }
    return 0;
}
