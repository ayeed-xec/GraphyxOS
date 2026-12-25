/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * X25519 (RFC 7748) over GF(2^255 - 19).
 *
 * A field element is five 51-bit limbs, little-endian, in uint64_t. A limb
 * fits comfortably below 2^52, so a product of two limbs accumulated with the
 * 2^255 = 19 fold stays inside the 128-bit product type and the carry out of
 * a limb still fits a uint64_t.
 *
 * The scalar multiplication is the Montgomery ladder of section 5 with a
 * conditional swap on a mask: every one of the 255 iterations performs the
 * same operations, and the scalar bit only selects which half of the state the
 * swap exchanges. `ccx25519` multiplies x2 by z2^(p-2), which is constant time
 * because the exponent is public.
 *
 * Vectors: RFC 7748 section 5.2 (two scalar multiplications and the iterated
 * test after 1 and after 1000 iterations) and section 6.1 (Alice's and Bob's
 * private and public keys and their shared secret).
 */

#include <corecrypto/cc.h>
#include <corecrypto/cccurve25519.h>

#include <corecrypto/ccmem.h>

typedef uint64_t fe[5];

#define FE_MASK UINT64_C(0x7ffffffffffff)
#define A24 UINT64_C(121665)

/* Limbs of 2p, added before a subtraction so every limb stays non-negative. */
#define FE_2P0 UINT64_C(0xfffffffffffda)
#define FE_2P1 UINT64_C(0xffffffffffffe)

static uint64_t load64_le(const uint8_t *s)
{
    return (uint64_t)s[0] | (uint64_t)s[1] << 8 | (uint64_t)s[2] << 16 | (uint64_t)s[3] << 24 |
           (uint64_t)s[4] << 32 | (uint64_t)s[5] << 40 | (uint64_t)s[6] << 48 |
           (uint64_t)s[7] << 56;
}

static void fe_0(fe h)
{
    h[0] = 0;
    h[1] = 0;
    h[2] = 0;
    h[3] = 0;
    h[4] = 0;
}

static void fe_1(fe h)
{
    h[0] = 1;
    h[1] = 0;
    h[2] = 0;
    h[3] = 0;
    h[4] = 0;
}

static void fe_copy(fe h, const fe f)
{
    for (int i = 0; i < 5; i++) {
        h[i] = f[i];
    }
}

/* Load 32 bytes, dropping bit 255, as section 5 requires. */
static void fe_frombytes(fe h, const uint8_t s[32])
{
    h[0] = load64_le(s) & FE_MASK;
    h[1] = (load64_le(s + 6) >> 3) & FE_MASK;
    h[2] = (load64_le(s + 12) >> 6) & FE_MASK;
    h[3] = (load64_le(s + 19) >> 1) & FE_MASK;
    /* The shift drops the final bit, so the top bit of the point is masked. */
    h[4] = (load64_le(s + 24) >> 12) & FE_MASK;
}

/*
 * Carry every limb into the next and fold the carry out of the top limb back
 * into limb 0 as 19. Three rounds leave every limb below 2^51 except possibly
 * limb 0, which is at most 2^51 + 18; a conditional subtraction of p handles
 * that.
 */
static void fe_carry(fe h)
{
    for (int pass = 0; pass < 3; pass++) {
        uint64_t c;

        for (int i = 0; i < 4; i++) {
            c = h[i] >> 51;
            h[i] &= FE_MASK;
            h[i + 1] += c;
        }
        c = h[4] >> 51;
        h[4] &= FE_MASK;
        h[0] += 19 * c;
    }
}

static void fe_tobytes(uint8_t s[32], const fe f)
{
    fe h;
    uint64_t t[5];
    uint64_t borrow = 0;
    uint64_t mask;
    static const uint64_t p[5] = {UINT64_C(0x7ffffffffffed), FE_MASK, FE_MASK, FE_MASK, FE_MASK};

    fe_copy(h, f);
    fe_carry(h);

    /* t = h - p; the borrow out of the top limb says whether h was below p. */
    for (int i = 0; i < 5; i++) {
        int64_t d = (int64_t)h[i] - (int64_t)p[i] - (int64_t)borrow;

        borrow = (uint64_t)((uint64_t)d >> 63);
        t[i] = (uint64_t)d & FE_MASK;
    }
    /* No borrow: h >= p, so use h - p. Otherwise keep h. */
    mask = (uint64_t)0 - (borrow ^ 1);
    for (int i = 0; i < 5; i++) {
        h[i] = (h[i] & ~mask) | (t[i] & mask);
    }

    s[0] = (uint8_t)h[0];
    s[1] = (uint8_t)(h[0] >> 8);
    s[2] = (uint8_t)(h[0] >> 16);
    s[3] = (uint8_t)(h[0] >> 24);
    s[4] = (uint8_t)(h[0] >> 32);
    s[5] = (uint8_t)(h[0] >> 40);
    s[6] = (uint8_t)((h[0] >> 48) | (h[1] << 3));
    s[7] = (uint8_t)(h[1] >> 5);
    s[8] = (uint8_t)(h[1] >> 13);
    s[9] = (uint8_t)(h[1] >> 21);
    s[10] = (uint8_t)(h[1] >> 29);
    s[11] = (uint8_t)(h[1] >> 37);
    s[12] = (uint8_t)((h[1] >> 45) | (h[2] << 6));
    s[13] = (uint8_t)(h[2] >> 2);
    s[14] = (uint8_t)(h[2] >> 10);
    s[15] = (uint8_t)(h[2] >> 18);
    s[16] = (uint8_t)(h[2] >> 26);
    s[17] = (uint8_t)(h[2] >> 34);
    s[18] = (uint8_t)(h[2] >> 42);
    s[19] = (uint8_t)((h[2] >> 50) | (h[3] << 1));
    s[20] = (uint8_t)(h[3] >> 7);
    s[21] = (uint8_t)(h[3] >> 15);
    s[22] = (uint8_t)(h[3] >> 23);
    s[23] = (uint8_t)(h[3] >> 31);
    s[24] = (uint8_t)(h[3] >> 39);
    s[25] = (uint8_t)((h[3] >> 47) | (h[4] << 4));
    s[26] = (uint8_t)(h[4] >> 4);
    s[27] = (uint8_t)(h[4] >> 12);
    s[28] = (uint8_t)(h[4] >> 20);
    s[29] = (uint8_t)(h[4] >> 28);
    s[30] = (uint8_t)(h[4] >> 36);
    s[31] = (uint8_t)(h[4] >> 44);
}

static void fe_add(fe h, const fe f, const fe g)
{
    for (int i = 0; i < 5; i++) {
        h[i] = f[i] + g[i];
    }
}

static void fe_sub(fe h, const fe f, const fe g)
{
    h[0] = f[0] + FE_2P0 - g[0];
    for (int i = 1; i < 5; i++) {
        h[i] = f[i] + FE_2P1 - g[i];
    }
}

static void fe_mul_ref(fe h, const fe f, const fe g)
{
    unsigned __int128 t[5];
    uint64_t c;
    uint64_t r[5];
    const uint64_t f0 = f[0], f1 = f[1], f2 = f[2], f3 = f[3], f4 = f[4];
    const uint64_t g0 = g[0], g1 = g[1], g2 = g[2], g3 = g[3], g4 = g[4];

    t[0] =
        (unsigned __int128)f0 * g0 + 19 * ((unsigned __int128)f1 * g4 + (unsigned __int128)f2 * g3 +
                                           (unsigned __int128)f3 * g2 + (unsigned __int128)f4 * g1);
    t[1] =
        (unsigned __int128)f0 * g1 + (unsigned __int128)f1 * g0 +
        19 * ((unsigned __int128)f2 * g4 + (unsigned __int128)f3 * g3 + (unsigned __int128)f4 * g2);
    t[2] = (unsigned __int128)f0 * g2 + (unsigned __int128)f1 * g1 + (unsigned __int128)f2 * g0 +
           19 * ((unsigned __int128)f3 * g4 + (unsigned __int128)f4 * g3);
    t[3] = (unsigned __int128)f0 * g3 + (unsigned __int128)f1 * g2 + (unsigned __int128)f2 * g1 +
           (unsigned __int128)f3 * g0 + 19 * ((unsigned __int128)f4 * g4);
    t[4] = (unsigned __int128)f0 * g4 + (unsigned __int128)f1 * g3 + (unsigned __int128)f2 * g2 +
           (unsigned __int128)f3 * g1 + (unsigned __int128)f4 * g0;

    for (int i = 0; i < 4; i++) {
        r[i] = (uint64_t)(t[i] & FE_MASK);
        t[i + 1] += t[i] >> 51;
    }
    r[4] = (uint64_t)(t[4] & FE_MASK);
    r[0] += 19 * (uint64_t)(t[4] >> 51);

    c = r[0] >> 51;
    r[0] &= FE_MASK;
    r[1] += c;
    c = r[1] >> 51;
    r[1] &= FE_MASK;
    r[2] += c;
    c = r[2] >> 51;
    r[2] &= FE_MASK;
    r[3] += c;
    c = r[3] >> 51;
    r[3] &= FE_MASK;
    r[4] += c;
    c = r[4] >> 51;
    r[4] &= FE_MASK;
    r[0] += 19 * c;

    for (int i = 0; i < 5; i++) {
        h[i] = r[i];
    }
}

static inline void fe_carry_wide(fe h, unsigned __int128 r0, unsigned __int128 r1,
                                 unsigned __int128 r2, unsigned __int128 r3, unsigned __int128 r4)
{
    uint64_t s0, s1;

    r1 += (uint64_t)(r0 >> 51);
    s0 = (uint64_t)r0 & FE_MASK;
    r2 += (uint64_t)(r1 >> 51);
    s1 = (uint64_t)r1 & FE_MASK;
    r3 += (uint64_t)(r2 >> 51);
    r4 += (uint64_t)(r3 >> 51);
    s0 += 19 * (uint64_t)(r4 >> 51);
    s1 += s0 >> 51;

    h[0] = s0 & FE_MASK;
    h[1] = s1;
    h[2] = (uint64_t)r2 & FE_MASK;
    h[3] = (uint64_t)r3 & FE_MASK;
    h[4] = (uint64_t)r4 & FE_MASK;
}

static void fe_mul(fe h, const fe f, const fe g)
{
    const uint64_t f0 = f[0], f1 = f[1], f2 = f[2], f3 = f[3], f4 = f[4];
    const uint64_t g0 = g[0], g1 = g[1], g2 = g[2], g3 = g[3], g4 = g[4];
    const uint64_t g1_19 = 19 * g1, g2_19 = 19 * g2, g3_19 = 19 * g3, g4_19 = 19 * g4;
    unsigned __int128 r0, r1, r2, r3, r4;

    r0 = (unsigned __int128)f0 * g0 + (unsigned __int128)f1 * g4_19 +
         (unsigned __int128)f2 * g3_19 + (unsigned __int128)f3 * g2_19 +
         (unsigned __int128)f4 * g1_19;
    r1 = (unsigned __int128)f0 * g1 + (unsigned __int128)f1 * g0 + (unsigned __int128)f2 * g4_19 +
         (unsigned __int128)f3 * g3_19 + (unsigned __int128)f4 * g2_19;
    r2 = (unsigned __int128)f0 * g2 + (unsigned __int128)f1 * g1 + (unsigned __int128)f2 * g0 +
         (unsigned __int128)f3 * g4_19 + (unsigned __int128)f4 * g3_19;
    r3 = (unsigned __int128)f0 * g3 + (unsigned __int128)f1 * g2 + (unsigned __int128)f2 * g1 +
         (unsigned __int128)f3 * g0 + (unsigned __int128)f4 * g4_19;
    r4 = (unsigned __int128)f0 * g4 + (unsigned __int128)f1 * g3 + (unsigned __int128)f2 * g2 +
         (unsigned __int128)f3 * g1 + (unsigned __int128)f4 * g0;
    fe_carry_wide(h, r0, r1, r2, r3, r4);
}

static void fe_sq(fe h, const fe f)
{
    const uint64_t f0 = f[0], f1 = f[1], f2 = f[2], f3 = f[3], f4 = f[4];
    const uint64_t f0_2 = 2 * f0, f1_2 = 2 * f1;
    const uint64_t f1_38 = 38 * f1, f2_38 = 38 * f2, f3_38 = 38 * f3;
    const uint64_t f3_19 = 19 * f3, f4_19 = 19 * f4;
    unsigned __int128 r0, r1, r2, r3, r4;

    r0 = (unsigned __int128)f0 * f0 + (unsigned __int128)f1_38 * f4 + (unsigned __int128)f2_38 * f3;
    r1 = (unsigned __int128)f0_2 * f1 + (unsigned __int128)f2_38 * f4 +
         (unsigned __int128)f3_19 * f3;
    r2 = (unsigned __int128)f0_2 * f2 + (unsigned __int128)f1 * f1 + (unsigned __int128)f3_38 * f4;
    r3 =
        (unsigned __int128)f0_2 * f3 + (unsigned __int128)f1_2 * f2 + (unsigned __int128)f4_19 * f4;
    r4 = (unsigned __int128)f0_2 * f4 + (unsigned __int128)f1_2 * f3 + (unsigned __int128)f2 * f2;
    fe_carry_wide(h, r0, r1, r2, r3, r4);
}

int ccx25519_fe_matches(const uint64_t f[5], const uint64_t g[5])
{
    fe a, b, want, got;
    uint8_t w[32], v[32];
    int same = 1;

    for (int i = 0; i < 5; i++) {
        a[i] = f[i] & UINT64_C(0x3fffffffffffff);
        b[i] = g[i] & UINT64_C(0x3fffffffffffff);
    }
    fe_mul_ref(want, a, b);
    fe_mul(got, a, b);
    fe_tobytes(w, want);
    fe_tobytes(v, got);
    same &= memcmp(w, v, 32) == 0;
    fe_mul_ref(want, a, a);
    fe_sq(got, a);
    fe_tobytes(w, want);
    fe_tobytes(v, got);
    same &= memcmp(w, v, 32) == 0;
    for (int i = 0; i < 5; i++) {
        same &= got[i] < ((uint64_t)1 << 52);
    }
    return same;
}

/* h = 121666 * f, the a24 constant of RFC 7748. */
static void fe_mul121666(fe h, const fe f)
{
    unsigned __int128 v;
    uint64_t r[5];
    uint64_t c = 0;

    for (int i = 0; i < 4; i++) {
        v = (unsigned __int128)f[i] * A24 + c;
        r[i] = (uint64_t)(v & FE_MASK);
        c = (uint64_t)(v >> 51);
    }
    v = (unsigned __int128)f[4] * A24 + c;
    r[4] = (uint64_t)(v & FE_MASK);
    r[0] += 19 * (uint64_t)(v >> 51);
    c = r[0] >> 51;
    r[0] &= FE_MASK;
    r[1] += c;

    for (int i = 0; i < 5; i++) {
        h[i] = r[i];
    }
}

/* h = f^(p-2) = f^(2^255 - 21), the fixed addition chain of ref10's shape. */
static void fe_invert(fe out, const fe z)
{
    fe t0, t1, t2, t3;
    int i;

    fe_sq(t0, z);
    fe_sq(t1, t0);
    fe_sq(t1, t1);
    fe_mul(t1, z, t1);
    fe_mul(t0, t0, t1);
    fe_sq(t2, t0);
    fe_mul(t1, t1, t2);
    fe_sq(t2, t1);
    for (i = 1; i < 5; i++) {
        fe_sq(t2, t2);
    }
    fe_mul(t1, t2, t1);
    fe_sq(t2, t1);
    for (i = 1; i < 10; i++) {
        fe_sq(t2, t2);
    }
    fe_mul(t2, t2, t1);
    fe_sq(t3, t2);
    for (i = 1; i < 20; i++) {
        fe_sq(t3, t3);
    }
    fe_mul(t2, t3, t2);
    fe_sq(t2, t2);
    for (i = 1; i < 10; i++) {
        fe_sq(t2, t2);
    }
    fe_mul(t1, t2, t1);
    fe_sq(t2, t1);
    for (i = 1; i < 50; i++) {
        fe_sq(t2, t2);
    }
    fe_mul(t2, t2, t1);
    fe_sq(t3, t2);
    for (i = 1; i < 100; i++) {
        fe_sq(t3, t3);
    }
    fe_mul(t2, t3, t2);
    fe_sq(t2, t2);
    for (i = 1; i < 50; i++) {
        fe_sq(t2, t2);
    }
    fe_mul(t1, t2, t1);
    fe_sq(t1, t1);
    for (i = 1; i < 5; i++) {
        fe_sq(t1, t1);
    }
    fe_mul(out, t1, t0);
}

/* Swap f and g when b is 1, leave them alone when b is 0; no branch on b. */
static void fe_cswap(fe f, fe g, unsigned b)
{
    uint64_t mask = (uint64_t)0 - (uint64_t)b;

    for (int i = 0; i < 5; i++) {
        uint64_t x = (f[i] ^ g[i]) & mask;

        f[i] ^= x;
        g[i] ^= x;
    }
}

static void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
{
    uint8_t k[32];
    fe x1, x2, z2, x3, z3;
    fe t0, t1, t2, t3, t4;
    unsigned swap = 0;

    memcpy(k, scalar, sizeof(k));
    /* Section 5's decodeScalar25519. */
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;

    fe_frombytes(x1, point);
    fe_1(x2);
    fe_0(z2);
    fe_copy(x3, x1);
    fe_1(z3);

    for (int pos = 254; pos >= 0; pos--) {
        unsigned bit = ((unsigned)k[pos / 8] >> (unsigned)(pos & 7)) & 1u;

        swap ^= bit;
        fe_cswap(x2, x3, swap);
        fe_cswap(z2, z3, swap);
        swap = bit;

        fe_add(t0, x3, z3);   /* C  = x3 + z3 */
        fe_sub(t1, x3, z3);   /* D  = x3 - z3 */
        fe_add(t2, x2, z2);   /* A  = x2 + z2 */
        fe_sub(t3, x2, z2);   /* B  = x2 - z2 */
        fe_mul(z3, t0, t3);   /* CB = C * B */
        fe_mul(x3, t1, t2);   /* DA = D * A */
        fe_sq(t0, t2);        /* AA = A^2 */
        fe_sq(t1, t3);        /* BB = B^2 */
        fe_sub(t2, t0, t1);   /* E  = AA - BB */
        fe_mul121666(t4, t2); /* a24 * E */
        fe_add(t4, t4, t0);   /* AA + a24 * E */
        fe_mul(t4, t4, t2);   /* z2 = E * (AA + a24 * E) */
        fe_add(t3, x3, z3);   /* DA + CB */
        fe_sub(t2, x3, z3);   /* DA - CB */
        fe_sq(x3, t3);        /* x3 = (DA + CB)^2 */
        fe_sq(t2, t2);
        fe_mul(z3, x1, t2); /* z3 = x1 * (DA - CB)^2 */
        fe_mul(t0, t0, t1); /* x2 = AA * BB */
        fe_copy(x2, t0);
        fe_copy(z2, t4);
    }
    fe_cswap(x2, x3, swap);
    fe_cswap(z2, z3, swap);

    fe_invert(z2, z2);
    fe_mul(x2, x2, z2);
    fe_tobytes(out, x2);

    cc_clear(sizeof(k), k);
    cc_clear(sizeof(x2), x2);
    cc_clear(sizeof(z2), z2);
    cc_clear(sizeof(x3), x3);
    cc_clear(sizeof(z3), z3);
    cc_clear(sizeof(t0), t0);
    cc_clear(sizeof(t1), t1);
    cc_clear(sizeof(t2), t2);
    cc_clear(sizeof(t3), t3);
    cc_clear(sizeof(t4), t4);
}

static const uint8_t base_point[32] = {9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

int ccx25519(uint8_t out[CCX25519_KEY_SIZE], const uint8_t scalar[CCX25519_KEY_SIZE],
             const uint8_t point[CCX25519_KEY_SIZE])
{
    x25519(out, scalar, point);
    return 0;
}

int ccx25519_base(uint8_t out[CCX25519_KEY_SIZE], const uint8_t scalar[CCX25519_KEY_SIZE])
{
    x25519(out, scalar, base_point);
    return 0;
}

int ccx25519_verify_zero(const uint8_t value[CCX25519_KEY_SIZE])
{
    const volatile uint8_t *p = (const volatile uint8_t *)value;
    uint8_t acc = 0;

    for (size_t i = 0; i < CCX25519_KEY_SIZE; i++) {
        acc |= p[i];
    }
    /* 1 when every byte was zero, 0 otherwise, without a data branch. */
    return (int)(((unsigned)acc - 1u) >> 8 & 1u);
}
