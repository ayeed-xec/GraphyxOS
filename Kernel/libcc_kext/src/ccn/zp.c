/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Modular arithmetic over a prime field, on `uint32_t` limbs.
 *
 * The public values are big-endian byte strings of zp->modulus_bytes bytes.
 * Internally the values are little-endian limbs (word 0 least significant), as
 * in src/rsa/bn.c, whose Montgomery helpers this file repeats: the CIOS
 * multiplication, the modular doubling and the Newton step for -n0^-1 mod 2^32.
 * Nothing is allocated and nothing is written to a caller's buffer until every
 * check has passed.
 */

#include <corecrypto/ccmem.h>

#include <corecrypto/cczp.h>

#define CCZP_MAX_MODULUS_WORDS (CCZP_MAX_MODULUS_BYTES / 4)

/* Little-endian limbs internally (word 0 least significant). */

static int zp_cmp_limbs(const uint32_t *a, const uint32_t *b, size_t len)
{
    size_t i = len;

    while (i-- > 0) {
        if (a[i] != b[i]) {
            return a[i] > b[i] ? 1 : -1;
        }
    }
    return 0;
}

/* a -= b in place, both `len` words; the borrow is dropped. */
static void zp_sub_limbs(uint32_t *a, const uint32_t *b, size_t len)
{
    uint64_t borrow = 0;

    for (size_t i = 0; i < len; i++) {
        uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;

        a[i] = (uint32_t)d;
        borrow = (d >> 63) & 1u;
    }
}

/* a = 2*a mod n for a < n; n >= 1. */
static void zp_double_mod(uint32_t *a, const uint32_t *n, size_t len)
{
    uint32_t carry = 0;

    for (size_t i = 0; i < len; i++) {
        uint32_t hi = a[i] >> 31;

        a[i] = (uint32_t)(a[i] << 1) | carry;
        carry = hi;
    }
    if (carry != 0 || zp_cmp_limbs(a, n, len) >= 0) {
        zp_sub_limbs(a, n, len);
    }
}

/* -n0^-1 mod 2^32, by five Newton steps (each doubles the correct bits). */
static uint32_t zp_mont_inv(uint32_t n0)
{
    uint32_t inv = 1;

    for (unsigned i = 0; i < 5; i++) {
        inv *= 2u - n0 * inv;
    }
    return 0u - inv;
}

/*
 * z = a*b*R^-1 mod n (CIOS), R = 2^(32*len). Inputs are < n and n is odd.
 * `z` may alias `a` or `b`: the product is accumulated in `t` first.
 */
static void zp_mont_mul(uint32_t *z, const uint32_t *a, const uint32_t *b, const uint32_t *n,
                        size_t len, uint32_t n0inv)
{
    uint32_t t[CCZP_MAX_MODULUS_WORDS + 2] = {0};

    for (size_t i = 0; i < len; i++) {
        uint64_t c = 0;
        uint64_t c2;
        uint32_t m;

        for (size_t j = 0; j < len; j++) {
            c += (uint64_t)t[j] + (uint64_t)a[j] * b[i];
            t[j] = (uint32_t)c;
            c >>= 32;
        }
        c += (uint64_t)t[len];
        t[len] = (uint32_t)c;
        t[len + 1] = (uint32_t)(c >> 32);

        m = t[0] * n0inv;
        c = (uint64_t)t[0] + (uint64_t)m * n[0];
        for (size_t j = 1; j < len; j++) {
            uint64_t s = (uint64_t)t[j] + (uint64_t)m * n[j] + (c >> 32);

            t[j - 1] = (uint32_t)s;
            c = s;
        }
        c2 = (uint64_t)t[len] + (c >> 32);
        t[len - 1] = (uint32_t)c2;
        t[len] = t[len + 1] + (uint32_t)(c2 >> 32);
        t[len + 1] = 0;
    }

    if (t[len] != 0 || zp_cmp_limbs(t, n, len) >= 0) {
        zp_sub_limbs(t, n, len);
    }
    for (size_t i = 0; i < len; i++) {
        z[i] = t[i];
    }
}

struct zp_mont {
    uint32_t n[CCZP_MAX_MODULUS_WORDS];
    uint32_t r2[CCZP_MAX_MODULUS_WORDS];
    uint32_t one[CCZP_MAX_MODULUS_WORDS];
    size_t words;
    size_t bytes;
    uint32_t n0inv;
};

/* Big-endian `len` bytes into `words` little-endian limbs. */
static void zp_read(uint32_t *r, size_t words, const uint8_t *b, size_t len)
{
    memset(r, 0, words * sizeof(*r));
    for (size_t i = 0; i < len; i++) {
        size_t pos = len - 1 - i;

        r[pos / 4] |= (uint32_t)b[i] << (8u * (unsigned)(pos % 4));
    }
}

/* `words` little-endian limbs into the big-endian `len` bytes. */
static void zp_write(uint8_t *out, size_t len, const uint32_t *a)
{
    for (size_t i = 0; i < len; i++) {
        size_t pos = len - 1 - i;

        out[i] = (uint8_t)(a[pos / 4] >> (8u * (unsigned)(pos % 4)));
    }
}

static int zp_is_one(const uint8_t *a, size_t len)
{
    if (a[len - 1] != 1) {
        return 0;
    }
    for (size_t i = 0; i + 1 < len; i++) {
        if (a[i] != 0) {
            return 0;
        }
    }
    return 1;
}

/* The modulus in `zp` is usable: odd, greater than one and in range. */
static int zp_valid(const struct cczp *zp)
{
    if (zp == NULL || zp->modulus == NULL) {
        return 0;
    }
    if (zp->modulus_bytes == 0 || zp->modulus_bytes > CCZP_MAX_MODULUS_BYTES) {
        return 0;
    }
    if ((zp->modulus[zp->modulus_bytes - 1] & 1u) == 0) {
        return 0;
    }
    return !zp_is_one(zp->modulus, zp->modulus_bytes);
}

static int zp_cmp_bytes(const uint8_t *a, const uint8_t *b, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (a[i] != b[i]) {
            return a[i] > b[i] ? 1 : -1;
        }
    }
    return 0;
}

/* a is a canonical field element: less than the modulus. */
static int zp_value_ok(const struct cczp *zp, const uint8_t *a)
{
    return zp_cmp_bytes(a, zp->modulus, zp->modulus_bytes) < 0;
}

/*
 * Limbs, R mod n and R^2 mod n for `zp`. R = 2^(32*words) is greater than the
 * modulus because the modulus fits in `words` words.
 */
static void zp_mont_init(struct zp_mont *ctx, const struct cczp *zp)
{
    size_t bits;

    ctx->bytes = zp->modulus_bytes;
    ctx->words = (zp->modulus_bytes + 3) / 4;
    zp_read(ctx->n, ctx->words, zp->modulus, zp->modulus_bytes);
    ctx->n0inv = zp_mont_inv(ctx->n[0]);

    memset(ctx->one, 0, sizeof(ctx->one));
    ctx->one[0] = 1;
    bits = 32u * ctx->words;
    for (size_t i = 0; i < bits; i++) {
        zp_double_mod(ctx->one, ctx->n, ctx->words);
    }
    memcpy(ctx->r2, ctx->one, ctx->words * sizeof(ctx->r2[0]));
    for (size_t i = 0; i < bits; i++) {
        zp_double_mod(ctx->r2, ctx->n, ctx->words);
    }
}

/* r = a^exp mod n, where a is an ordinary (not Montgomery) value below n. */
static void zp_pow_mont(struct zp_mont *ctx, uint32_t *r, const uint32_t *a, const uint8_t *exp,
                        size_t exp_len)
{
    uint32_t base[CCZP_MAX_MODULUS_WORDS];

    zp_mont_mul(base, a, ctx->r2, ctx->n, ctx->words, ctx->n0inv);
    memcpy(r, ctx->one, ctx->words * sizeof(r[0]));

    for (size_t i = 0; i < exp_len; i++) {
        unsigned byte = exp[i];

        for (unsigned bit = 8; bit-- > 0;) {
            zp_mont_mul(r, r, r, ctx->n, ctx->words, ctx->n0inv);
            if (((byte >> bit) & 1u) != 0) {
                zp_mont_mul(r, r, base, ctx->n, ctx->words, ctx->n0inv);
            }
        }
    }

    /* Out of Montgomery form: multiply by 1. */
    memset(base, 0, sizeof(base));
    base[0] = 1;
    zp_mont_mul(r, r, base, ctx->n, ctx->words, ctx->n0inv);
}

/* Common prologue for the binary operations. */
static int zp_binary_args(const struct cczp *zp, const uint8_t *r, const uint8_t *a,
                          const uint8_t *b)
{
    return zp_valid(zp) && r != NULL && a != NULL && b != NULL && zp_value_ok(zp, a) &&
           zp_value_ok(zp, b);
}

int cczp_init(struct cczp *zp, const uint8_t *modulus, size_t modulus_bytes)
{
    if (zp == NULL || modulus == NULL || modulus_bytes == 0 ||
        modulus_bytes > CCZP_MAX_MODULUS_BYTES) {
        return -1;
    }
    if ((modulus[modulus_bytes - 1] & 1u) == 0 || zp_is_one(modulus, modulus_bytes)) {
        return -1;
    }
    zp->modulus = modulus;
    zp->modulus_bytes = modulus_bytes;
    return 0;
}

int cczp_add(const struct cczp *zp, uint8_t *r, const uint8_t *a, const uint8_t *b)
{
    uint32_t x[CCZP_MAX_MODULUS_WORDS];
    uint32_t y[CCZP_MAX_MODULUS_WORDS];
    uint32_t out[CCZP_MAX_MODULUS_WORDS];
    uint64_t carry = 0;
    size_t words;

    if (!zp_binary_args(zp, r, a, b)) {
        return -1;
    }
    words = (zp->modulus_bytes + 3) / 4;
    zp_read(x, words, a, zp->modulus_bytes);
    zp_read(y, words, b, zp->modulus_bytes);

    for (size_t i = 0; i < words; i++) {
        uint64_t sum = (uint64_t)x[i] + y[i] + carry;

        out[i] = (uint32_t)sum;
        carry = sum >> 32;
    }
    zp_read(y, words, zp->modulus, zp->modulus_bytes);
    if (carry != 0 || zp_cmp_limbs(out, y, words) >= 0) {
        zp_sub_limbs(out, y, words);
    }
    zp_write(r, zp->modulus_bytes, out);
    return 0;
}

int cczp_sub(const struct cczp *zp, uint8_t *r, const uint8_t *a, const uint8_t *b)
{
    uint32_t x[CCZP_MAX_MODULUS_WORDS];
    uint32_t y[CCZP_MAX_MODULUS_WORDS];
    uint32_t n[CCZP_MAX_MODULUS_WORDS];
    uint32_t out[CCZP_MAX_MODULUS_WORDS];
    uint64_t borrow = 0;
    size_t words;

    if (!zp_binary_args(zp, r, a, b)) {
        return -1;
    }
    words = (zp->modulus_bytes + 3) / 4;
    zp_read(x, words, a, zp->modulus_bytes);
    zp_read(y, words, b, zp->modulus_bytes);
    zp_read(n, words, zp->modulus, zp->modulus_bytes);

    for (size_t i = 0; i < words; i++) {
        uint64_t d = (uint64_t)x[i] - y[i] - borrow;

        out[i] = (uint32_t)d;
        borrow = (d >> 63) & 1u;
    }
    if (borrow != 0) {
        uint64_t carry = 0;

        for (size_t i = 0; i < words; i++) {
            uint64_t sum = (uint64_t)out[i] + n[i] + carry;

            out[i] = (uint32_t)sum;
            carry = sum >> 32;
        }
    }
    zp_write(r, zp->modulus_bytes, out);
    return 0;
}

int cczp_mul(const struct cczp *zp, uint8_t *r, const uint8_t *a, const uint8_t *b)
{
    struct zp_mont ctx;
    uint32_t x[CCZP_MAX_MODULUS_WORDS];
    uint32_t y[CCZP_MAX_MODULUS_WORDS];
    uint32_t out[CCZP_MAX_MODULUS_WORDS];

    if (!zp_binary_args(zp, r, a, b)) {
        return -1;
    }
    zp_mont_init(&ctx, zp);
    zp_read(x, ctx.words, a, ctx.bytes);
    zp_read(y, ctx.words, b, ctx.bytes);
    /* xyR^-1, then multiply by R^2 to land back on xy. */
    zp_mont_mul(out, x, y, ctx.n, ctx.words, ctx.n0inv);
    zp_mont_mul(out, out, ctx.r2, ctx.n, ctx.words, ctx.n0inv);
    zp_write(r, ctx.bytes, out);
    return 0;
}

int cczp_sqr(const struct cczp *zp, uint8_t *r, const uint8_t *a)
{
    return cczp_mul(zp, r, a, a);
}

int cczp_pow(const struct cczp *zp, uint8_t *r, const uint8_t *base, const uint8_t *exp,
             size_t exp_len)
{
    struct zp_mont ctx;
    uint32_t b[CCZP_MAX_MODULUS_WORDS];
    uint32_t out[CCZP_MAX_MODULUS_WORDS];

    if (!zp_valid(zp) || r == NULL || base == NULL || exp == NULL || !zp_value_ok(zp, base)) {
        return -1;
    }
    zp_mont_init(&ctx, zp);
    zp_read(b, ctx.words, base, ctx.bytes);
    zp_pow_mont(&ctx, out, b, exp, exp_len);
    zp_write(r, ctx.bytes, out);
    return 0;
}

int cczp_inv(const struct cczp *zp, uint8_t *r, const uint8_t *a)
{
    struct zp_mont ctx;
    uint8_t e[CCZP_MAX_MODULUS_BYTES];
    uint32_t x[CCZP_MAX_MODULUS_WORDS];
    uint32_t out[CCZP_MAX_MODULUS_WORDS];
    unsigned borrow = 2;

    if (!zp_valid(zp) || r == NULL || a == NULL || !zp_value_ok(zp, a)) {
        return -1;
    }
    if (cczp_is_zero(zp, a) != 0) {
        return -1;
    }

    /* e = p - 2, big endian. */
    memcpy(e, zp->modulus, zp->modulus_bytes);
    for (size_t i = zp->modulus_bytes; i-- > 0;) {
        unsigned d = (unsigned)e[i] - borrow;

        e[i] = (uint8_t)d;
        borrow = (d >> 8) & 1u;
        if (borrow == 0) {
            break;
        }
    }

    zp_mont_init(&ctx, zp);
    zp_read(x, ctx.words, a, ctx.bytes);
    zp_pow_mont(&ctx, out, x, e, ctx.bytes);
    zp_write(r, ctx.bytes, out);
    return 0;
}

int cczp_cmp(const struct cczp *zp, const uint8_t *a, const uint8_t *b)
{
    if (!zp_valid(zp) || a == NULL || b == NULL || !zp_value_ok(zp, a) || !zp_value_ok(zp, b)) {
        return -1;
    }
    return zp_cmp_bytes(a, b, zp->modulus_bytes);
}

int cczp_is_zero(const struct cczp *zp, const uint8_t *a)
{
    if (!zp_valid(zp) || a == NULL || !zp_value_ok(zp, a)) {
        return -1;
    }
    for (size_t i = 0; i < zp->modulus_bytes; i++) {
        if (a[i] != 0) {
            return 0;
        }
    }
    return 1;
}

/* RFC 5054 Appendix A, the 1024-bit group the SRP test vector uses. */
static const uint8_t zp_modulus_1024[128] = {
    0xee, 0xaf, 0x0a, 0xb9, 0xad, 0xb3, 0x8d, 0xd6, 0x9c, 0x33, 0xf8, 0x0a, 0xfa, 0x8f, 0xc5, 0xe8,
    0x60, 0x72, 0x61, 0x87, 0x75, 0xff, 0x3c, 0x0b, 0x9e, 0xa2, 0x31, 0x4c, 0x9c, 0x25, 0x65, 0x76,
    0xd6, 0x74, 0xdf, 0x74, 0x96, 0xea, 0x81, 0xd3, 0x38, 0x3b, 0x48, 0x13, 0xd6, 0x92, 0xc6, 0xe0,
    0xe0, 0xd5, 0xd8, 0xe2, 0x50, 0xb9, 0x8b, 0xe4, 0x8e, 0x49, 0x5c, 0x1d, 0x60, 0x89, 0xda, 0xd1,
    0x5d, 0xc7, 0xd7, 0xb4, 0x61, 0x54, 0xd6, 0xb6, 0xce, 0x8e, 0xf4, 0xad, 0x69, 0xb1, 0x5d, 0x49,
    0x82, 0x55, 0x9b, 0x29, 0x7b, 0xcf, 0x18, 0x85, 0xc5, 0x29, 0xf5, 0x66, 0x66, 0x0e, 0x57, 0xec,
    0x68, 0xed, 0xbc, 0x3c, 0x05, 0x72, 0x6c, 0xc0, 0x2f, 0xd4, 0xcb, 0xf4, 0x97, 0x6e, 0xaa, 0x9a,
    0xfd, 0x51, 0x38, 0xfe, 0x83, 0x76, 0x43, 0x5b, 0x9f, 0xc6, 0x1d, 0x2f, 0xc0, 0xeb, 0x06, 0xe3,
};

/* RFC 3526 group 14: the 2048-bit MODP prime. */
static const uint8_t zp_modulus_2048[256] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xc9, 0x0f, 0xda, 0xa2, 0x21, 0x68, 0xc2, 0x34,
    0xc4, 0xc6, 0x62, 0x8b, 0x80, 0xdc, 0x1c, 0xd1, 0x29, 0x02, 0x4e, 0x08, 0x8a, 0x67, 0xcc, 0x74,
    0x02, 0x0b, 0xbe, 0xa6, 0x3b, 0x13, 0x9b, 0x22, 0x51, 0x4a, 0x08, 0x79, 0x8e, 0x34, 0x04, 0xdd,
    0xef, 0x95, 0x19, 0xb3, 0xcd, 0x3a, 0x43, 0x1b, 0x30, 0x2b, 0x0a, 0x6d, 0xf2, 0x5f, 0x14, 0x37,
    0x4f, 0xe1, 0x35, 0x6d, 0x6d, 0x51, 0xc2, 0x45, 0xe4, 0x85, 0xb5, 0x76, 0x62, 0x5e, 0x7e, 0xc6,
    0xf4, 0x4c, 0x42, 0xe9, 0xa6, 0x37, 0xed, 0x6b, 0x0b, 0xff, 0x5c, 0xb6, 0xf4, 0x06, 0xb7, 0xed,
    0xee, 0x38, 0x6b, 0xfb, 0x5a, 0x89, 0x9f, 0xa5, 0xae, 0x9f, 0x24, 0x11, 0x7c, 0x4b, 0x1f, 0xe6,
    0x49, 0x28, 0x66, 0x51, 0xec, 0xe4, 0x5b, 0x3d, 0xc2, 0x00, 0x7c, 0xb8, 0xa1, 0x63, 0xbf, 0x05,
    0x98, 0xda, 0x48, 0x36, 0x1c, 0x55, 0xd3, 0x9a, 0x69, 0x16, 0x3f, 0xa8, 0xfd, 0x24, 0xcf, 0x5f,
    0x83, 0x65, 0x5d, 0x23, 0xdc, 0xa3, 0xad, 0x96, 0x1c, 0x62, 0xf3, 0x56, 0x20, 0x85, 0x52, 0xbb,
    0x9e, 0xd5, 0x29, 0x07, 0x70, 0x96, 0x96, 0x6d, 0x67, 0x0c, 0x35, 0x4e, 0x4a, 0xbc, 0x98, 0x04,
    0xf1, 0x74, 0x6c, 0x08, 0xca, 0x18, 0x21, 0x7c, 0x32, 0x90, 0x5e, 0x46, 0x2e, 0x36, 0xce, 0x3b,
    0xe3, 0x9e, 0x77, 0x2c, 0x18, 0x0e, 0x86, 0x03, 0x9b, 0x27, 0x83, 0xa2, 0xec, 0x07, 0xa2, 0x8f,
    0xb5, 0xc5, 0x5d, 0xf0, 0x6f, 0x4c, 0x52, 0xc9, 0xde, 0x2b, 0xcb, 0xf6, 0x95, 0x58, 0x17, 0x18,
    0x39, 0x95, 0x49, 0x7c, 0xea, 0x95, 0x6a, 0xe5, 0x15, 0xd2, 0x26, 0x18, 0x98, 0xfa, 0x05, 0x10,
    0x15, 0x72, 0x8e, 0x5a, 0x8a, 0xac, 0xaa, 0x68, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

/* The NIST P-256 prime, 2^256 - 2^224 + 2^192 + 2^96 - 1. */
static const uint8_t zp_modulus_p256[32] = {
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

const struct cczp cczp_group_1024 = {
    .modulus = zp_modulus_1024,
    .modulus_bytes = sizeof(zp_modulus_1024),
};

const struct cczp cczp_group_2048 = {
    .modulus = zp_modulus_2048,
    .modulus_bytes = sizeof(zp_modulus_2048),
};

const struct cczp cczp_group_p256 = {
    .modulus = zp_modulus_p256,
    .modulus_bytes = sizeof(zp_modulus_p256),
};
