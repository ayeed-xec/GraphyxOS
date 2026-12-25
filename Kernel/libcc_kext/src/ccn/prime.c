/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Miller-Rabin probable-prime testing and candidate generation.
 *
 * The candidate is a caller-owned big-endian byte string. Trial division by
 * 2, 3, 5, ..., 43 removes the cheap composites; the remaining witnesses are
 * the same primes as fixed bases, so a call with `rounds` up to fourteen is
 * entirely deterministic (the list is the standard one whose strong
 * pseudoprime record bounds below 3.3e24 are known). Larger requests add
 * random bases in [2, n-2] from the system DRBG.
 *
 * The modular exponentiation itself is cczp over the candidate as modulus,
 * which is why this file needs no second big-integer implementation.
 */

#include <corecrypto/ccmem.h>

#include <corecrypto/ccprime.h>
#include <corecrypto/ccrand.h>

#define PRIME_SMALL_COUNT 14
#define PRIME_RANDOM_TRIES 128

static const uint8_t prime_small[PRIME_SMALL_COUNT] = {
    2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43,
};

static int prime_cmp_bytes(const uint8_t *a, const uint8_t *b, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (a[i] != b[i]) {
            return a[i] > b[i] ? 1 : -1;
        }
    }
    return 0;
}

static size_t prime_skip_zeroes(const uint8_t *a, size_t len)
{
    size_t i = 0;

    while (i < len && a[i] == 0) {
        i++;
    }
    return i;
}

/* The value `a` is `v`, where v is a byte. */
static int prime_equals_small(const uint8_t *a, size_t len, unsigned v)
{
    size_t i = prime_skip_zeroes(a, len);

    if (i + 1 != len) {
        return 0;
    }
    return a[i] == v;
}

/* a mod v, for a one-byte v. */
static unsigned prime_mod_small(const uint8_t *a, size_t len, unsigned v)
{
    unsigned r = 0;

    for (size_t i = 0; i < len; i++) {
        r = (r * 256u + a[i]) % v;
    }
    return r;
}

/* out = in >> shift, big endian, with both strings `len` bytes. */
static void prime_shr(uint8_t *out, const uint8_t *in, size_t len, size_t shift)
{
    size_t bytes = shift / 8;
    unsigned bits = (unsigned)(shift % 8);

    memset(out, 0, len);
    for (size_t i = 0; i < len; i++) {
        /* out[i] comes from in[i + bytes] and the low `bits` of the byte to its
         * left, which is the more significant one in big-endian order. */
        size_t src = i + bytes;
        unsigned v = 0;

        if (src < len) {
            v = (unsigned)in[src] >> bits;
            if (bits != 0 && src > 0) {
                v |= (unsigned)in[src - 1] << (8u - bits);
            }
        }
        out[i] = (uint8_t)v;
    }
}

/* A random base in [2, n-2], reduced and rejected until it lands in range. */
static int prime_random_base(struct ccrng_state *rng, const uint8_t *n, size_t len,
                             const uint8_t *nm1, uint8_t *out)
{
    size_t top = prime_skip_zeroes(n, len);
    unsigned top_bits = 0;
    uint8_t top_byte;

    if (top == len) {
        return -1;
    }
    top_byte = n[top];
    while (top_byte != 0) {
        top_bits++;
        top_byte >>= 1;
    }

    for (unsigned tries = 0; tries < PRIME_RANDOM_TRIES; tries++) {
        if (ccrng_generate(rng, len, out) != 0) {
            return -1;
        }
        /* Keep the candidate below 2^bitlen(n), so most draws are usable. */
        out[top] &= (uint8_t)(0xffu >> (8u - top_bits));
        for (size_t i = 0; i < top; i++) {
            out[i] = 0;
        }
        if (prime_cmp_bytes(out, nm1, len) < 0 && !prime_equals_small(out, len, 0) &&
            !prime_equals_small(out, len, 1)) {
            return 0;
        }
    }
    return -1;
}

/*
 * One Miller-Rabin round for the odd n > 2 with n - 1 = d * 2^s: 1 if the base
 * witnesses n as probably prime, 0 if it proves n composite, -1 on an error.
 */
static int prime_round(const struct cczp *zp, const uint8_t *base, const uint8_t *d, size_t len,
                       const uint8_t *nm1, size_t s)
{
    uint8_t x[CCZP_MAX_MODULUS_BYTES];
    uint8_t one[CCZP_MAX_MODULUS_BYTES];

    memset(one, 0, len);
    one[len - 1] = 1;
    if (cczp_pow(zp, x, base, d, len) != 0) {
        return -1;
    }
    if (prime_cmp_bytes(x, one, len) == 0 || prime_cmp_bytes(x, nm1, len) == 0) {
        return 1;
    }
    for (size_t i = 1; i < s; i++) {
        if (cczp_sqr(zp, x, x) != 0) {
            return -1;
        }
        if (prime_cmp_bytes(x, nm1, len) == 0) {
            return 1;
        }
        if (prime_cmp_bytes(x, one, len) == 0) {
            return 0;
        }
    }
    return 0;
}

int ccprime_is_probable(const uint8_t *n, size_t n_len, size_t rounds)
{
    struct cczp zp;
    uint8_t nm1[CCZP_MAX_MODULUS_BYTES];
    uint8_t d[CCZP_MAX_MODULUS_BYTES];
    uint8_t base[CCZP_MAX_MODULUS_BYTES];
    size_t top;
    size_t len;
    size_t s = 0;
    size_t deterministic;
    struct ccrng_state *rng = NULL;

    if (n == NULL || n_len == 0 || n_len > CCZP_MAX_MODULUS_BYTES) {
        return -1;
    }
    top = prime_skip_zeroes(n, n_len);
    if (top == n_len) {
        return 0;
    }
    n += top;
    len = n_len - top;

    if ((n[len - 1] & 1u) == 0) {
        return prime_equals_small(n, len, 2) ? 1 : -1;
    }
    if (prime_equals_small(n, len, 1)) {
        return 0;
    }

    for (size_t i = 0; i < PRIME_SMALL_COUNT; i++) {
        unsigned p = prime_small[i];

        if (prime_mod_small(n, len, p) == 0) {
            return prime_equals_small(n, len, p) ? 1 : 0;
        }
    }

    /* nm1 = n - 1 and its 2-adic valuation s. */
    memcpy(nm1, n, len);
    for (size_t i = len; i-- > 0;) {
        if (nm1[i] != 0) {
            nm1[i]--;
            break;
        }
        nm1[i] = 0xff;
    }
    for (size_t i = len; i-- > 0;) {
        if (nm1[i] == 0) {
            s += 8;
        }
        else {
            unsigned v = nm1[i];

            while ((v & 1u) == 0) {
                s++;
                v >>= 1;
            }
            break;
        }
    }
    prime_shr(d, nm1, len, s);

    if (cczp_init(&zp, n, len) != 0) {
        return -1;
    }

    /*
     * The fixed bases fill the deterministic budget; zero rounds means the
     * whole list, which is the safest reading of the default. Anything past
     * the list is a random round.
     */
    deterministic = rounds == 0 ? PRIME_SMALL_COUNT : rounds;
    if (deterministic > PRIME_SMALL_COUNT) {
        deterministic = PRIME_SMALL_COUNT;
    }
    if (rounds > PRIME_SMALL_COUNT) {
        rng = ccrng_get();
        if (rng == NULL) {
            return -1;
        }
    }

    for (size_t round = 0; round < rounds || (rounds == 0 && round < PRIME_SMALL_COUNT); round++) {
        int rc;

        if (round < deterministic) {
            memset(base, 0, len);
            base[len - 1] = prime_small[round];
            if (prime_cmp_bytes(base, nm1, len) >= 0) {
                continue;
            }
        }
        else if (prime_random_base(rng, n, len, nm1, base) != 0) {
            return -1;
        }

        rc = prime_round(&zp, base, d, len, nm1, s);
        if (rc <= 0) {
            return rc;
        }
    }
    return 1;
}

int ccprime_random(const struct ccdigest_info *di, size_t bits, uint8_t *out)
{
    struct ccrng_state *rng;
    size_t bytes;
    size_t top_abs;
    size_t second_abs;
    size_t top_byte;
    size_t second_byte;
    unsigned excess;

    (void)di;
    if (out == NULL || bits < 2 || bits > CCZP_MAX_MODULUS_BYTES * 8) {
        return -1;
    }
    rng = ccrng_get();
    if (rng == NULL) {
        return -1;
    }

    bytes = (bits + 7) / 8;
    if (ccrng_generate(rng, bytes, out) != 0) {
        return -1;
    }

    /* Drop the bits above `bits`, then set bits `bits - 1` and `bits - 2`. */
    excess = (unsigned)(bytes * 8 - bits);
    out[0] &= (uint8_t)(0xffu >> excess);

    top_abs = bits - 1;
    top_byte = bytes - 1 - top_abs / 8;
    out[top_byte] |= (uint8_t)(1u << (unsigned)(top_abs % 8));
    second_abs = bits - 2;
    second_byte = bytes - 1 - second_abs / 8;
    out[second_byte] |= (uint8_t)(1u << (unsigned)(second_abs % 8));

    out[bytes - 1] |= 1u;
    return 0;
}
