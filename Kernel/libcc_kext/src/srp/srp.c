/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SRP-6a (RFC 5054 section 2.6, group parameters from its Appendix A).
 *
 * The arithmetic is Montgomery's, over `uint32_t` limbs, in the little-endian
 * limb order that makes the carry propagation simple; every public entry point
 * takes and returns big-endian byte strings of gp->n_len bytes, which is the
 * RFC's PAD() form and what the hashes run over.
 *
 * The one place this file has to be careful beyond the RFC's prose is the
 * client's exponent: S = (B - k*g^x)^(a + u*x) is a power by a value wider
 * than N, so the exponentiation here takes the exponent as a big-endian byte
 * string of any length rather than as a number that has to fit the modulus.
 */

#include <corecrypto/ccmem.h>

#include <corecrypto/cc.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccsrp.h>

#define SRP_MAX_WORDS (CCSRP_MAX_GROUP_BYTES / 4)

/* Widest digest this file will hash with (SHA-512, or a Keccak wide enough). */
#define SRP_MAX_DIGEST 64

/* RFC 5054 Appendix A, the 1024-bit group; the generator is 2. */
static const uint8_t srp_n_1024[128] = {
    0xee, 0xaf, 0x0a, 0xb9, 0xad, 0xb3, 0x8d, 0xd6, 0x9c, 0x33, 0xf8, 0x0a, 0xfa, 0x8f, 0xc5, 0xe8,
    0x60, 0x72, 0x61, 0x87, 0x75, 0xff, 0x3c, 0x0b, 0x9e, 0xa2, 0x31, 0x4c, 0x9c, 0x25, 0x65, 0x76,
    0xd6, 0x74, 0xdf, 0x74, 0x96, 0xea, 0x81, 0xd3, 0x38, 0x3b, 0x48, 0x13, 0xd6, 0x92, 0xc6, 0xe0,
    0xe0, 0xd5, 0xd8, 0xe2, 0x50, 0xb9, 0x8b, 0xe4, 0x8e, 0x49, 0x5c, 0x1d, 0x60, 0x89, 0xda, 0xd1,
    0x5d, 0xc7, 0xd7, 0xb4, 0x61, 0x54, 0xd6, 0xb6, 0xce, 0x8e, 0xf4, 0xad, 0x69, 0xb1, 0x5d, 0x49,
    0x82, 0x55, 0x9b, 0x29, 0x7b, 0xcf, 0x18, 0x85, 0xc5, 0x29, 0xf5, 0x66, 0x66, 0x0e, 0x57, 0xec,
    0x68, 0xed, 0xbc, 0x3c, 0x05, 0x72, 0x6c, 0xc0, 0x2f, 0xd4, 0xcb, 0xf4, 0x97, 0x6e, 0xaa, 0x9a,
    0xfd, 0x51, 0x38, 0xfe, 0x83, 0x76, 0x43, 0x5b, 0x9f, 0xc6, 0x1d, 0x2f, 0xc0, 0xeb, 0x06, 0xe3,
};

static const uint8_t srp_g_1024[1] = {0x02};

const struct ccsrp_group ccsrp_group_1024 = {
    .n = srp_n_1024,
    .n_len = sizeof(srp_n_1024),
    .g = srp_g_1024,
    .g_len = sizeof(srp_g_1024),
};

/* Little-endian limb helpers, the order the Montgomery code works in. */
static uint32_t limb_ge(const uint32_t *a, const uint32_t *b, size_t len)
{
    uint64_t borrow = 0;

    for (size_t i = 0; i < len; i++) {
        uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;

        borrow = (d >> 63) & 1u;
    }
    return (uint32_t)(borrow ^ 1u);
}

static uint32_t limb_is_zero(const uint32_t *a, size_t len)
{
    uint32_t acc = 0;

    for (size_t i = 0; i < len; i++) {
        acc |= a[i];
    }
    return ((acc | (0u - acc)) >> 31) ^ 1u;
}

/* a -= (b & mask); the final borrow is dropped. */
static void limb_sub_mask(uint32_t *a, const uint32_t *b, size_t len, uint32_t mask)
{
    uint64_t borrow = 0;

    for (size_t i = 0; i < len; i++) {
        uint64_t d = (uint64_t)a[i] - ((uint64_t)b[i] & mask) - borrow;

        a[i] = (uint32_t)d;
        borrow = (d >> 63) & 1u;
    }
}

/* a -= n when `force` is set or a >= n. */
static void limb_reduce_once(uint32_t *a, const uint32_t *n, size_t len, uint32_t force)
{
    uint64_t borrow = 0;

    for (size_t i = 0; i < len; i++) {
        uint64_t d = (uint64_t)a[i] - (uint64_t)n[i] - borrow;

        borrow = (d >> 63) & 1u;
    }
    uint32_t mask = 0u - ((force != 0) | ((uint32_t)borrow ^ 1u));
    limb_sub_mask(a, n, len, mask);
}

/* a = 2*a mod n, for a < n. */
static void limb_double_mod(uint32_t *a, const uint32_t *n, size_t len)
{
    uint32_t carry = 0;

    for (size_t i = 0; i < len; i++) {
        uint32_t hi = a[i] >> 31;

        a[i] = (a[i] << 1) | carry;
        carry = hi;
    }
    limb_reduce_once(a, n, len, carry);
}

/* -n0^-1 mod 2^32 by five Newton steps. */
static uint32_t limb_mont_inv(uint32_t n0)
{
    uint32_t inv = 1;

    for (unsigned i = 0; i < 5; i++) {
        inv *= 2u - n0 * inv;
    }
    return 0u - inv;
}

/* z = a*b*R^-1 mod n (CIOS), R = 2^(32*len); inputs below n, n odd. */
static void limb_mont_mul(uint32_t *z, const uint32_t *a, const uint32_t *b, const uint32_t *n,
                          size_t len, uint32_t n0inv)
{
    uint32_t t[SRP_MAX_WORDS + 2] = {0};

    for (size_t i = 0; i < len; i++) {
        uint64_t c = 0;
        uint64_t c2;
        uint32_t m;

        for (size_t j = 0; j < len; j++) {
            c += (uint64_t)t[j] + (uint64_t)a[j] * (uint64_t)b[i];
            t[j] = (uint32_t)c;
            c >>= 32;
        }
        c += (uint64_t)t[len];
        t[len] = (uint32_t)c;
        t[len + 1] = (uint32_t)(c >> 32);

        m = t[0] * n0inv;
        c = (uint64_t)t[0] + (uint64_t)m * (uint64_t)n[0];
        for (size_t j = 1; j < len; j++) {
            uint64_t s = (uint64_t)t[j] + (uint64_t)m * (uint64_t)n[j] + (c >> 32);

            t[j - 1] = (uint32_t)s;
            c = s;
        }
        c2 = (uint64_t)t[len] + (c >> 32);
        t[len - 1] = (uint32_t)c2;
        t[len] = t[len + 1] + (uint32_t)(c2 >> 32);
        t[len + 1] = 0;
    }

    limb_reduce_once(t, n, len, t[len]);
    for (size_t i = 0; i < len; i++) {
        z[i] = t[i];
    }
}

/* r2 = R^2 mod n, by 2*32*len doublings of 1. */
static void limb_r2(uint32_t *r2, const uint32_t *n, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        r2[i] = 0;
    }
    r2[0] = 1;
    for (size_t i = 0; i < 64u * len; i++) {
        limb_double_mod(r2, n, len);
    }
}

/* Bring a big-endian byte string of exactly len*4 bytes into limb order. */
static void be_to_limbs(uint32_t *w, size_t len, const uint8_t *b)
{
    for (size_t i = 0; i < len; i++) {
        const uint8_t *p = b + 4 * (len - 1 - i);

        w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
               (uint32_t)p[3];
    }
}

static void limbs_to_be(uint8_t *b, size_t len, const uint32_t *w)
{
    for (size_t i = 0; i < len; i++) {
        uint32_t v = w[len - 1 - i];

        b[4 * i] = (uint8_t)(v >> 24);
        b[4 * i + 1] = (uint8_t)(v >> 16);
        b[4 * i + 2] = (uint8_t)(v >> 8);
        b[4 * i + 3] = (uint8_t)v;
    }
}

static uint32_t ct_eq_mask(unsigned a, unsigned b)
{
    uint32_t x = (uint32_t)(a ^ b);

    return 0u - (((x | (0u - x)) >> 31) ^ 1u);
}

/*
 * out = base^exp mod n. `exp` is a big-endian byte string of any length.
 * Fixed four-bit windows and a masked table scan keep the work independent
 * of the exponent bits and of its leading zeros; base must be below n.
 */
static void mod_exp(uint32_t *out, const uint32_t *base, const uint8_t *exp, size_t exp_len,
                    const uint32_t *n, size_t len)
{
    uint32_t r2[SRP_MAX_WORDS];
    uint32_t bm[SRP_MAX_WORDS];
    uint32_t r[SRP_MAX_WORDS];
    uint32_t one[SRP_MAX_WORDS] = {0};
    uint32_t table[16][SRP_MAX_WORDS];
    uint32_t n0inv = limb_mont_inv(n[0]);

    limb_r2(r2, n, len);
    limb_mont_mul(bm, base, r2, n, len, n0inv);

    /* one = R mod n, the Montgomery form of 1. */
    one[0] = 1;
    for (size_t i = 0; i < 32u * len; i++) {
        limb_double_mod(one, n, len);
    }
    for (size_t i = 0; i < len; i++) {
        table[0][i] = one[i];
        table[1][i] = bm[i];
    }
    for (unsigned i = 2; i < 16; i++) {
        limb_mont_mul(table[i], table[i - 1], bm, n, len, n0inv);
    }
    for (size_t i = 0; i < len; i++) {
        r[i] = one[i];
    }

    for (size_t i = 0; i < exp_len; i++) {
        for (unsigned half = 0; half < 2; half++) {
            unsigned digit = half == 0 ? (unsigned)(exp[i] >> 4) : (unsigned)(exp[i] & 0x0fu);
            uint32_t pick[SRP_MAX_WORDS] = {0};

            for (unsigned s = 0; s < 4; s++) {
                limb_mont_mul(r, r, r, n, len, n0inv);
            }
            for (unsigned t = 0; t < 16; t++) {
                uint32_t mask = ct_eq_mask(t, digit);

                for (size_t j = 0; j < len; j++) {
                    pick[j] |= table[t][j] & mask;
                }
            }
            limb_mont_mul(r, r, pick, n, len, n0inv);
        }
    }

    /* Out of Montgomery form. */
    one[0] = 1;
    for (size_t i = 1; i < len; i++) {
        one[i] = 0;
    }
    limb_mont_mul(r, r, one, n, len, n0inv);
    for (size_t i = 0; i < len; i++) {
        out[i] = r[i];
    }
    cc_clear(sizeof(table), table);
    cc_clear(sizeof(bm), bm);
    cc_clear(sizeof(r), r);
    cc_clear(sizeof(one), one);
    cc_clear(sizeof(r2), r2);
}

/* a*b mod n for values already in limb order. */
static void mod_mul(uint32_t *out, const uint32_t *a, const uint32_t *b, const uint32_t *n,
                    size_t len)
{
    uint32_t r2[SRP_MAX_WORDS];
    uint32_t am[SRP_MAX_WORDS];
    uint32_t bm[SRP_MAX_WORDS];
    uint32_t one[SRP_MAX_WORDS] = {0};
    uint32_t n0inv = limb_mont_inv(n[0]);

    limb_r2(r2, n, len);
    limb_mont_mul(am, a, r2, n, len, n0inv);
    limb_mont_mul(bm, b, r2, n, len, n0inv);
    limb_mont_mul(am, am, bm, n, len, n0inv);
    one[0] = 1;
    limb_mont_mul(out, am, one, n, len, n0inv);
}

/* a + b mod n for values already in limb order. */
static void mod_add(uint32_t *out, const uint32_t *a, const uint32_t *b, const uint32_t *n,
                    size_t len)
{
    uint32_t r[SRP_MAX_WORDS] = {0};
    uint32_t carry = 0;

    for (size_t i = 0; i < len; i++) {
        uint64_t s = (uint64_t)a[i] + (uint64_t)b[i] + carry;

        r[i] = (uint32_t)s;
        carry = (uint32_t)(s >> 32);
    }
    limb_reduce_once(r, n, len, carry);
    for (size_t i = 0; i < len; i++) {
        out[i] = r[i];
    }
}

/* a - b mod n for values already in limb order, a and b below n. */
static void mod_sub(uint32_t *out, const uint32_t *a, const uint32_t *b, const uint32_t *n,
                    size_t len)
{
    uint64_t borrow = 0;

    for (size_t i = 0; i < len; i++) {
        uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;

        out[i] = (uint32_t)d;
        borrow = (d >> 63) & 1u;
    }
    uint32_t mask = 0u - (uint32_t)borrow;
    uint32_t carry = 0;
    for (size_t i = 0; i < len; i++) {
        uint64_t s = (uint64_t)out[i] + ((uint64_t)n[i] & mask) + carry;

        out[i] = (uint32_t)s;
        carry = (uint32_t)(s >> 32);
    }
}

/* Clears a secret that the caller must not have, without a branch on `bad`. */
static void withhold(uint8_t *value, size_t len, uint32_t bad)
{
    for (size_t i = 0; i < len; i++) {
        value[i] &= (uint8_t)(bad - 1u);
    }
}

/* The group's words, after checking the parameters this file can work with. */
static int group_words(const struct ccsrp_group *gp, size_t *len)
{
    if (gp == NULL || gp->n == NULL || gp->g == NULL || gp->g_len == 0) {
        return -1;
    }
    if (gp->n_len == 0 || gp->n_len % 4 != 0 || gp->n_len > CCSRP_MAX_GROUP_BYTES) {
        return -1;
    }
    if (gp->g_len > gp->n_len) {
        return -1;
    }
    /* Montgomery's arithmetic needs an odd modulus. */
    if ((gp->n[gp->n_len - 1] & 1u) == 0) {
        return -1;
    }
    *len = gp->n_len / 4;
    return 0;
}

/* A big-endian scalar of arbitrary length, widened to `len` limbs. */
static int scalar_to_limbs(const uint8_t *in, size_t in_len, uint32_t *out, size_t len)
{
    size_t full = in_len / 4;
    size_t rem = in_len % 4;

    for (size_t i = 0; i < len; i++) {
        out[i] = 0;
    }
    if (in_len == 0 || full > len || (full == len && rem != 0)) {
        return -1;
    }
    for (size_t i = 0; i < full; i++) {
        const uint8_t *q = in + in_len - 4 * (i + 1);

        out[i] = ((uint32_t)q[0] << 24) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 8) |
                 (uint32_t)q[3];
    }
    if (rem != 0) {
        uint32_t v = 0;

        for (size_t i = 0; i < rem; i++) {
            v = (v << 8) | in[i];
        }
        out[full] = v;
    }
    return 0;
}

/* g^scalar mod n, with the scalar widened to the modulus width. */
static int group_pow(uint32_t *out, const struct ccsrp_group *gp, size_t len, const uint8_t *scalar,
                     size_t scalar_len)
{
    uint32_t n[SRP_MAX_WORDS];
    uint32_t g[SRP_MAX_WORDS];
    uint8_t padded[CCSRP_MAX_GROUP_BYTES];

    if (scalar == NULL || scalar_len == 0) {
        return -1;
    }
    be_to_limbs(n, len, gp->n);
    if (scalar_to_limbs(gp->g, gp->g_len, g, len) != 0 || limb_ge(g, n, len) != 0) {
        return -1;
    }
    if (scalar_len <= gp->n_len) {
        /* Left-pad to the modulus width, so PAD() semantics hold. */
        memset(padded, 0, gp->n_len - scalar_len);
        memcpy(padded + (gp->n_len - scalar_len), scalar, scalar_len);
        mod_exp(out, g, padded, gp->n_len, n, len);
    }
    else {
        mod_exp(out, g, scalar, scalar_len, n, len);
    }
    return 0;
}

/* Read a modulus-wide value; return 1 and zero it when it is not below n. */
static uint32_t read_value(uint32_t *out, const uint32_t *n, size_t len, const uint8_t *value,
                           size_t value_len)
{
    if (value == NULL || value_len != len * 4) {
        return 1;
    }
    be_to_limbs(out, len, value);
    uint32_t ge = limb_ge(out, n, len);
    uint32_t mask = 0u - ge;
    for (size_t i = 0; i < len; i++) {
        out[i] &= ~mask;
    }
    return ge;
}

int ccsrp_k(const struct ccdigest_info *di, const struct ccsrp_group *gp, uint8_t *k)
{
    uint8_t padded[CCSRP_MAX_GROUP_BYTES];
    size_t len;

    if (di == NULL || k == NULL || group_words(gp, &len) != 0) {
        return -1;
    }
    if (di->output_size == 0 || di->output_size > SRP_MAX_DIGEST) {
        return -1;
    }
    /* k = H(N || PAD(g)), the generator padded to the width of N. */
    memset(padded, 0, gp->n_len);
    memcpy(padded + (gp->n_len - gp->g_len), gp->g, gp->g_len);
    {
        ccdigest_di_decl(di, ctx);

        ccdigest_init(di, ctx);
        ccdigest_update(di, ctx, gp->n_len, gp->n);
        ccdigest_update(di, ctx, gp->n_len, padded);
        ccdigest_final(di, ctx, k);
        ccdigest_di_clear(di, ctx);
    }
    cc_clear(sizeof(padded), padded);
    return 0;
}

int ccsrp_x(const struct ccdigest_info *di, const uint8_t *salt, size_t salt_len,
            const void *username, size_t username_len, const void *password, size_t password_len,
            uint8_t *x)
{
    static const uint8_t colon = ':';
    uint8_t inner[SRP_MAX_DIGEST];
    ccdigest_di_decl(di, ctx);

    if (di == NULL || salt == NULL || salt_len == 0 || x == NULL ||
        (username_len != 0 && username == NULL) || (password_len != 0 && password == NULL)) {
        return -1;
    }
    if (di->output_size == 0 || di->output_size > sizeof(inner)) {
        return -1;
    }
    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, username_len, username);
    ccdigest_update(di, ctx, sizeof(colon), &colon);
    ccdigest_update(di, ctx, password_len, password);
    ccdigest_final(di, ctx, inner);
    ccdigest_di_clear(di, ctx);

    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, salt_len, salt);
    ccdigest_update(di, ctx, di->output_size, inner);
    ccdigest_final(di, ctx, x);
    ccdigest_di_clear(di, ctx);
    cc_clear(sizeof(inner), inner);
    return 0;
}

int ccsrp_verifier(const struct ccsrp_group *gp, const uint8_t *x, size_t x_len, uint8_t *v)
{
    uint32_t r[SRP_MAX_WORDS];
    size_t len;

    if (v == NULL || group_words(gp, &len) != 0) {
        return -1;
    }
    if (x == NULL || x_len == 0 || group_pow(r, gp, len, x, x_len) != 0) {
        return -1;
    }
    limbs_to_be(v, len, r);
    return 0;
}

int ccsrp_client_public(const struct ccsrp_group *gp, const uint8_t *a, size_t a_len, uint8_t *A)
{
    uint32_t r[SRP_MAX_WORDS];
    size_t len;

    if (A == NULL || group_words(gp, &len) != 0) {
        return -1;
    }
    if (a == NULL || a_len == 0 || group_pow(r, gp, len, a, a_len) != 0) {
        return -1;
    }
    /* A == 0 is refused: it would make u and the secret degenerate. */
    uint32_t zero = limb_is_zero(r, len);
    limbs_to_be(A, len, r);
    return -(int)zero;
}

int ccsrp_server_public(const struct ccsrp_group *gp, const uint8_t *k, size_t k_len,
                        const uint8_t *v, const uint8_t *b, size_t b_len, uint8_t *B)
{
    uint32_t n[SRP_MAX_WORDS];
    uint32_t r[SRP_MAX_WORDS];
    uint32_t kk[SRP_MAX_WORDS];
    uint32_t vv[SRP_MAX_WORDS];
    uint32_t kv[SRP_MAX_WORDS];
    size_t len;

    if (k == NULL || v == NULL || B == NULL || b == NULL || b_len == 0 ||
        group_words(gp, &len) != 0) {
        return -1;
    }
    be_to_limbs(n, len, gp->n);
    uint32_t bad_v = read_value(vv, n, len, v, gp->n_len);
    if (scalar_to_limbs(k, k_len, kk, len) != 0 || limb_ge(kk, n, len) != 0) {
        return -1;
    }
    if (group_pow(r, gp, len, b, b_len) != 0) {
        return -1;
    }
    mod_mul(kv, kk, vv, n, len);
    mod_add(r, r, kv, n, len);
    uint32_t zero = limb_is_zero(r, len);
    limbs_to_be(B, len, r);
    return -(int)(bad_v | zero);
}

int ccsrp_u(const struct ccdigest_info *di, const uint8_t *A, const uint8_t *B, size_t n_len,
            uint8_t *u)
{
    ccdigest_di_decl(di, ctx);

    if (di == NULL || A == NULL || B == NULL || u == NULL || n_len == 0) {
        return -1;
    }
    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, n_len, A);
    ccdigest_update(di, ctx, n_len, B);
    ccdigest_final(di, ctx, u);
    ccdigest_di_clear(di, ctx);
    return 0;
}

/*
 * The client's exponent a + u*x, as a big-endian byte string in `out`, with
 * its length in *out_len. It is wider than N whenever u is a hash, so it is
 * built at full width instead of being reduced.
 */
static int client_exponent(uint8_t *out, size_t *out_len, const uint8_t *a, size_t a_len,
                           const uint8_t *u, size_t u_len, const uint8_t *x, size_t x_len)
{
    uint32_t uw[SRP_MAX_WORDS];
    uint32_t xw[SRP_MAX_WORDS];
    uint32_t aw[SRP_MAX_WORDS + 16];
    uint32_t prod[2 * SRP_MAX_WORDS + 16];
    size_t u_words = (u_len + 3) / 4;
    size_t x_words = (x_len + 3) / 4;
    size_t a_words = (a_len + 3) / 4;
    size_t total;
    size_t base_len;
    uint64_t carry = 0;

    if (u_len == 0 || x_len == 0 || a_len == 0) {
        return -1;
    }
    if (u_words > SRP_MAX_WORDS || x_words > SRP_MAX_WORDS || a_words > SRP_MAX_WORDS + 16) {
        return -1;
    }
    if (scalar_to_limbs(u, u_len, uw, u_words) != 0 ||
        scalar_to_limbs(x, x_len, xw, x_words) != 0 ||
        scalar_to_limbs(a, a_len, aw, a_words) != 0) {
        return -1;
    }

    total = u_words + x_words;
    base_len = total > a_words ? total : a_words;
    if (base_len + 1 > SRP_MAX_WORDS + 16) {
        return -1;
    }
    for (size_t i = 0; i < base_len + 1; i++) {
        prod[i] = 0;
    }
    for (size_t i = 0; i < u_words; i++) {
        uint64_t c = 0;

        for (size_t j = 0; j < x_words; j++) {
            uint64_t s = (uint64_t)prod[i + j] + (uint64_t)uw[i] * (uint64_t)xw[j] + c;

            prod[i + j] = (uint32_t)s;
            c = s >> 32;
        }
        prod[i + x_words] = (uint32_t)c;
    }

    for (size_t i = 0; i < base_len + 1; i++) {
        uint64_t add = i < a_words ? (uint64_t)aw[i] : 0u;
        uint64_t s = (uint64_t)prod[i] + add + carry;

        prod[i] = (uint32_t)s;
        carry = s >> 32;
    }
    total = base_len + 1;
    limbs_to_be(out, total, prod);
    *out_len = total * 4;
    cc_clear(sizeof(prod), prod);
    cc_clear(sizeof(uw), uw);
    cc_clear(sizeof(xw), xw);
    cc_clear(sizeof(aw), aw);
    return 0;
}

int ccsrp_client_secret(const struct ccsrp_group *gp, const uint8_t *B, const uint8_t *k,
                        size_t k_len, const uint8_t *x, size_t x_len, const uint8_t *a,
                        size_t a_len, const uint8_t *u, size_t u_len, uint8_t *S)
{
    uint32_t n[SRP_MAX_WORDS];
    uint32_t bb[SRP_MAX_WORDS];
    uint32_t gx[SRP_MAX_WORDS];
    uint32_t kk[SRP_MAX_WORDS];
    uint32_t kgx[SRP_MAX_WORDS];
    uint32_t base[SRP_MAX_WORDS];
    uint32_t r[SRP_MAX_WORDS];
    uint8_t exp[CCSRP_MAX_GROUP_BYTES + 64];
    size_t exp_len = 0;
    size_t len;

    if (B == NULL || k == NULL || x == NULL || u == NULL || S == NULL ||
        group_words(gp, &len) != 0) {
        return -1;
    }
    be_to_limbs(n, len, gp->n);
    uint32_t bad_b = read_value(bb, n, len, B, gp->n_len);
    if (scalar_to_limbs(k, k_len, kk, len) != 0 || limb_ge(kk, n, len) != 0) {
        return -1;
    }
    if (group_pow(gx, gp, len, x, x_len) != 0) {
        return -1;
    }
    mod_mul(kgx, kk, gx, n, len);
    mod_sub(base, bb, kgx, n, len);
    uint32_t zero = limb_is_zero(base, len);
    if (client_exponent(exp, &exp_len, a, a_len, u, u_len, x, x_len) != 0) {
        return -1;
    }
    mod_exp(r, base, exp, exp_len, n, len);
    cc_clear(sizeof(exp), exp);
    cc_clear(sizeof(bb), bb);
    cc_clear(sizeof(gx), gx);
    cc_clear(sizeof(kgx), kgx);
    cc_clear(sizeof(base), base);
    limbs_to_be(S, len, r);
    cc_clear(sizeof(r), r);
    withhold(S, gp->n_len, bad_b | zero);
    return -(int)(bad_b | zero);
}

int ccsrp_server_secret(const struct ccsrp_group *gp, const uint8_t *A, const uint8_t *v,
                        const uint8_t *u, size_t u_len, const uint8_t *b, size_t b_len, uint8_t *S)
{
    uint32_t n[SRP_MAX_WORDS];
    uint32_t aa[SRP_MAX_WORDS];
    uint32_t vv[SRP_MAX_WORDS];
    uint32_t vu[SRP_MAX_WORDS];
    uint32_t base[SRP_MAX_WORDS];
    uint32_t r[SRP_MAX_WORDS];
    size_t len;

    if (A == NULL || v == NULL || u == NULL || b == NULL || b_len == 0 || u_len == 0 || S == NULL ||
        group_words(gp, &len) != 0) {
        return -1;
    }
    be_to_limbs(n, len, gp->n);
    uint32_t bad_a = read_value(aa, n, len, A, gp->n_len);
    uint32_t bad_v = read_value(vv, n, len, v, gp->n_len);
    mod_exp(vu, vv, u, u_len, n, len);
    mod_mul(base, aa, vu, n, len);
    uint32_t zero = limb_is_zero(base, len);
    /* S = base^b mod N. */
    mod_exp(r, base, b, b_len, n, len);
    cc_clear(sizeof(aa), aa);
    cc_clear(sizeof(vv), vv);
    cc_clear(sizeof(vu), vu);
    cc_clear(sizeof(base), base);
    limbs_to_be(S, len, r);
    cc_clear(sizeof(r), r);
    withhold(S, gp->n_len, bad_a | bad_v | zero);
    return -(int)(bad_a | bad_v | zero);
}

int ccsrp_session_key(const struct ccdigest_info *di, const uint8_t *S, size_t s_len, uint8_t *K)
{
    if (di == NULL || S == NULL || s_len == 0 || K == NULL) {
        return -1;
    }
    ccdigest(di, s_len, S, K);
    return 0;
}
