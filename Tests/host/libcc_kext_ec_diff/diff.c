/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/cced25519.h>
#include <corecrypto/ccp256.h>
#include <corecrypto/ccp384.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

int ccp256_field_matches(const uint64_t a[4], const uint64_t b[4]);
int ccp384_field_matches(const uint64_t a[6], const uint64_t b[6]);
int ccp384_base_matches(const unsigned char scalar[48]);
int ccp521_field_matches(const uint64_t a[9], const uint64_t b[9]);
int ccp521_fp_matches(const uint64_t a[9], const uint64_t b[9]);
int ccp521_base_matches(const unsigned char scalar[66]);
void cced25519_ge_scalarmult_base(struct cced25519_ge *r, const unsigned char s[32]);
int cced25519_fe_matches(const uint64_t f[5], const uint64_t g[5]);
int ccx25519_fe_matches(const uint64_t f[5], const uint64_t g[5]);
void cced25519_ge_scalarmult_ref(struct cced25519_ge *r, const struct cced25519_ge *p,
                                 const unsigned char s[32]);

#define POINT CCEC_P256_POINT_NBYTES

static uint64_t rng = 0x9e3779b97f4a7c15ULL;
static unsigned long compared;

static uint64_t rnd64(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

static const uint64_t edge_limbs[] = {
    0x0ULL,
    0x1ULL,
    0xffffffffULL,
    0x100000000ULL,
    0xffffffff00000000ULL,
    0xffffffff00000001ULL,
    0x8000000000000000ULL,
    0xfffffffffffffffeULL,
    0xffffffffffffffffULL,
};

#define EDGES (sizeof(edge_limbs) / sizeof(edge_limbs[0]))

static void field_operand(uint64_t v[4], unsigned long round)
{
    for (int i = 0; i < 4; i++) {
        const uint64_t r = rnd64();

        v[i] = (round & 1u) != 0 && (r & 3u) != 0 ? edge_limbs[(r >> 8) % EDGES] : rnd64();
    }
}

static int field_cases(void)
{
    static const uint64_t prime[4] = {0xffffffffffffffffULL, 0x00000000ffffffffULL, 0x0ULL,
                                      0xffffffff00000001ULL};
    uint64_t a[4], b[4];
    int bad = 0;

    for (unsigned long round = 0; round < 200000; round++) {
        field_operand(a, round);
        field_operand(b, round >> 1);
        if (round % 97 == 0) {
            memcpy(a, prime, sizeof(a));
            a[0] -= round % 5;
        }
        if (round % 89 == 0) {
            memcpy(b, prime, sizeof(b));
            b[0] -= round % 3;
        }
        if (ccp256_field_matches(a, b) != 1) {
            fprintf(stderr, "p256 field: round %lu differs\n", round);
            bad = 1;
        }
        compared++;
    }
    return bad;
}

static void scalar(unsigned char k[32], unsigned shape)
{
    unsigned char raw[32];

    for (int i = 0; i < 32; i++) {
        raw[i] = (unsigned char)rnd64();
    }
    switch (shape) {
    case 1:
        memset(raw, 0, 32);
        raw[31] = (unsigned char)(1 + rnd64() % 40);
        break;
    case 2:
        memset(raw, 0xff, 32);
        raw[31] = (unsigned char)rnd64();
        break;
    case 3:
        memset(raw, 0x0f, 32);
        break;
    case 4:
        memset(raw, 0xf0, 32);
        break;
    case 5:
        memset(raw, 0, 32);
        raw[rnd64() % 32] = (unsigned char)(1u << (rnd64() % 8));
        break;
    case 6:
        memset(raw + 16, 0, 16);
        break;
    default:
        break;
    }
    ccp256_scalar_reduce(k, raw);
    if (memcmp(k, (unsigned char[32]){0}, 32) == 0) {
        k[31] = 1;
    }
}

static int same(const char *what, unsigned round, const unsigned char *x, const unsigned char *y)
{
    compared++;
    if (memcmp(x, y, POINT) != 0) {
        fprintf(stderr, "p256 %s: round %u differs\n", what, round);
        return 1;
    }
    return 0;
}

static void below_order(unsigned char *out, const unsigned char *order, size_t len, unsigned d)
{
    unsigned borrow = d;

    for (size_t i = len; i-- > 0;) {
        const unsigned v = (unsigned)order[i] + 0x10000u - borrow;

        out[i] = (unsigned char)v;
        borrow = ((v >> 8) & 0xffu) == 0 ? 0u : 0x100u - ((v >> 8) & 0xffu);
    }
}

#define NEAR_ORDER 96

static const unsigned char p256_order[32] = {
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xbc, 0xe6, 0xfa, 0xad, 0xa7, 0x17, 0x9e, 0x84, 0xf3, 0xb9, 0xca, 0xc2, 0xfc, 0x63, 0x25, 0x51};
static const unsigned char p384_n_bytes[48] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xc7, 0x63, 0x4d, 0x81, 0xf4, 0x37, 0x2d, 0xdf,
    0x58, 0x1a, 0x0d, 0xb2, 0x48, 0xb0, 0xa7, 0x7a, 0xec, 0xec, 0x19, 0x6a, 0xcc, 0xc5, 0x29, 0x73};
static const unsigned char p521_n_bytes[66] = {
    0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xfa, 0x51, 0x86, 0x87, 0x83, 0xbf, 0x2f, 0x96, 0x6b,
    0x7f, 0xcc, 0x01, 0x48, 0xf7, 0x09, 0xa5, 0xd0, 0x3b, 0xb5, 0xc9, 0xb8, 0x89, 0x9c,
    0x47, 0xae, 0xbb, 0x6f, 0xb7, 0x1e, 0x91, 0x38, 0x64, 0x09};

static int point_cases(void)
{
    static const unsigned char one[32] = {[31] = 1};
    static const unsigned char two[32] = {[31] = 2};
    unsigned char g[POINT], g2[POINT], a[32], b[32], c[32];
    unsigned char pa[POINT], pb[POINT], left[POINT], right[POINT];
    int bad = 0;

    if (ccp256_point_mul_base(g, one) != 0 || ccp256_point_mul_base(g2, two) != 0 ||
        ccp256_point_add(left, g, g) != 0) {
        return 1;
    }
    bad |= same("doubling", 0, left, g2);

    for (unsigned d = 1; d <= NEAR_ORDER; d++) {
        memset(b, 0, sizeof(b));
        b[31] = (unsigned char)d;
        below_order(a, p256_order, sizeof(a), d);
        if (ccp256_point_mul_base(left, a) != 0 || ccp256_point_mul(right, a, g) != 0 ||
            ccp256_point_mul(pa, b, g) != 0 || ccp256_point_neg(pb, pa) != 0) {
            fprintf(stderr, "p256: order - %u refused\n", d);
            return 1;
        }
        bad |= same("order minus", d, left, right);
        bad |= same("order minus, negated", d, right, pb);
    }

    for (unsigned window = 0; window < 64; window++) {
        for (unsigned digit = 1; digit < 16; digit++) {
            memset(a, 0, sizeof(a));
            a[31 - window / 2] = (unsigned char)(digit << (4 * (window % 2)));
            if (ccp256_point_mul_base(left, a) != 0 || ccp256_point_mul(right, a, g) != 0) {
                fprintf(stderr, "p256: table entry %u of window %u refused\n", digit, window);
                return 1;
            }
            bad |= same("table entry", window * 16 + digit, left, right);
        }
    }

    for (unsigned round = 0; round < 280; round++) {
        scalar(a, round % 7);
        scalar(b, (round / 7) % 7);
        if (ccp256_point_mul_base(pa, a) != 0 || ccp256_point_mul_base(pb, b) != 0 ||
            ccp256_point_mul(left, a, g) != 0) {
            fprintf(stderr, "p256: round %u refused a valid scalar\n", round);
            return 1;
        }
        bad |= same("base against general", round, left, pa);

        if (ccp256_scalar_mul(c, a, b) != 0 || ccp256_point_mul(left, a, pb) != 0 ||
            ccp256_point_mul_base(right, c) != 0) {
            fprintf(stderr, "p256: round %u refused a product\n", round);
            return 1;
        }
        bad |= same("product", round, left, right);

        if (ccp256_scalar_add(c, a, b) == 0 && ccp256_point_mul_base(right, c) == 0 &&
            ccp256_point_add(left, pa, pb) == 0) {
            bad |= same("sum", round, left, right);
        }
        fwrite(pa, 1, POINT, stdout);
        fwrite(left, 1, POINT, stdout);
    }
    return bad;
}

static const uint64_t p384_prime[6] = {0x00000000ffffffffULL, 0xffffffff00000000ULL,
                                       0xfffffffffffffffeULL, 0xffffffffffffffffULL,
                                       0xffffffffffffffffULL, 0xffffffffffffffffULL};
static const uint64_t p384_order[6] = {0xecec196accc52973ULL, 0x581a0db248b0a77aULL,
                                       0xc7634d81f4372ddfULL, 0xffffffffffffffffULL,
                                       0xffffffffffffffffULL, 0xffffffffffffffffULL};

static int p384_field_cases(void)
{
    uint64_t a[6], b[6];
    int bad = 0;

    for (unsigned long round = 0; round < 100000; round++) {
        for (int i = 0; i < 6; i++) {
            const uint64_t r = rnd64();
            const uint64_t q = rnd64();

            a[i] = (round & 1u) != 0 && (r & 3u) != 0 ? edge_limbs[(r >> 8) % EDGES] : rnd64();
            b[i] = (round & 2u) != 0 && (q & 3u) != 0 ? edge_limbs[(q >> 8) % EDGES] : rnd64();
        }
        if (round % 97 == 0) {
            memcpy(a, round % 2 != 0 ? p384_prime : p384_order, sizeof(a));
            a[0] -= round % 5;
        }
        if (round % 89 == 0) {
            memcpy(b, round % 2 != 0 ? p384_order : p384_prime, sizeof(b));
            b[0] -= round % 3;
        }
        if (ccp384_field_matches(a, b) != 1) {
            fprintf(stderr, "p384 field: round %lu differs\n", round);
            bad = 1;
        }
        compared++;
    }
    return bad;
}

static void p384_seed(unsigned char k[CCP384_KEY_BYTES], unsigned shape)
{
    for (int i = 0; i < CCP384_KEY_BYTES; i++) {
        k[i] = (unsigned char)rnd64();
    }
    switch (shape) {
    case 1:
        memset(k, 0, CCP384_KEY_BYTES);
        k[CCP384_KEY_BYTES - 1] = (unsigned char)(1 + rnd64() % 40);
        break;
    case 2:
        memset(k, 0xff, 20);
        k[20] = 0;
        break;
    case 3:
        memset(k, 0x0f, CCP384_KEY_BYTES);
        break;
    case 4:
        memset(k, 0xf0, CCP384_KEY_BYTES);
        k[0] = 0x70;
        break;
    case 5:
        memset(k, 0, CCP384_KEY_BYTES);
        k[rnd64() % CCP384_KEY_BYTES] = (unsigned char)(1u << (rnd64() % 8));
        break;
    case 6:
        memset(k + 24, 0, 24);
        break;
    default:
        break;
    }
}

static int p384_point_cases(void)
{
    unsigned char sa[CCP384_KEY_BYTES], sb[CCP384_KEY_BYTES], da[CCP384_KEY_BYTES];
    unsigned char db[CCP384_KEY_BYTES], pa[CCP384_PUBKEY_BYTES], pb[CCP384_PUBKEY_BYTES];
    unsigned char ab[CCP384_COORD_BYTES], ba[CCP384_COORD_BYTES], hash[CCP384_HASH_BYTES];
    unsigned char r[CCP384_SCALAR_BYTES], s[CCP384_SCALAR_BYTES];
    int bad = 0;

    for (unsigned nibble = 0; nibble < 96; nibble++) {
        for (unsigned digit = 1; digit < 16; digit++) {
            memset(sa, 0, sizeof(sa));
            sa[47 - nibble / 2] = (unsigned char)(digit << (4 * (nibble % 2)));
            compared++;
            if (ccp384_base_matches(sa) != 1) {
                fprintf(stderr, "p384 base: digit %u of nibble %u differs\n", digit, nibble);
                bad = 1;
            }
        }
    }
    for (unsigned round = 0; round < 70; round++) {
        p384_seed(sa, round % 7);
        if (round >= 35) {
            memset(sa, 0xff, 24);
        }
        compared++;
        if (ccp384_base_matches(sa) != 1) {
            fprintf(stderr, "p384 base: round %u differs\n", round);
            bad = 1;
        }
    }
    for (unsigned d = 1; d <= NEAR_ORDER; d++) {
        below_order(sa, p384_n_bytes, sizeof(p384_n_bytes), d);
        compared++;
        if (ccp384_base_matches(sa) != 1) {
            fprintf(stderr, "p384 base: order - %u differs\n", d);
            bad = 1;
        }
    }

    for (unsigned round = 0; round < 98; round++) {
        p384_seed(sa, round % 7);
        p384_seed(sb, (round / 7) % 7);
        for (int i = 0; i < CCP384_HASH_BYTES; i++) {
            hash[i] = (unsigned char)rnd64();
        }
        if (ccp384_keygen(pa, da, sa) != 0 || ccp384_keygen(pb, db, sb) != 0 ||
            ccp384_ecdh(ab, pb, da) != 0 || ccp384_ecdh(ba, pa, db) != 0) {
            fprintf(stderr, "p384: round %u refused a valid key\n", round);
            return 1;
        }
        compared++;
        if (memcmp(ab, ba, sizeof(ab)) != 0) {
            fprintf(stderr, "p384 ecdh: round %u differs\n", round);
            bad = 1;
        }
        compared++;
        if (ccp384_ecdsa_sign(r, s, hash, da) != 0 || ccp384_ecdsa_verify(r, s, hash, pa) != 0) {
            fprintf(stderr, "p384 ecdsa: round %u does not verify\n", round);
            bad = 1;
        }
        hash[round % CCP384_HASH_BYTES] ^= 1;
        compared++;
        if (ccp384_ecdsa_verify(r, s, hash, pa) == 0) {
            fprintf(stderr, "p384 ecdsa: round %u accepts another hash\n", round);
            bad = 1;
        }
        fwrite(pa, 1, sizeof(pa), stdout);
        fwrite(ab, 1, sizeof(ab), stdout);
        fwrite(r, 1, sizeof(r), stdout);
        fwrite(s, 1, sizeof(s), stdout);
    }
    return bad;
}

static const uint64_t p521_order[9] = {
    0xbb6fb71e91386409ULL, 0x3bb5c9b8899c47aeULL, 0x7fcc0148f709a5d0ULL,
    0x51868783bf2f966bULL, 0xfffffffffffffffaULL, 0xffffffffffffffffULL,
    0xffffffffffffffffULL, 0xffffffffffffffffULL, 0x00000000000001ffULL};

static int p521_field_cases(void)
{
    uint64_t a[9], b[9];
    int bad = 0;

    for (unsigned long round = 0; round < 60000; round++) {
        for (int i = 0; i < 9; i++) {
            const uint64_t r = rnd64();
            const uint64_t q = rnd64();

            a[i] = (round & 1u) != 0 && (r & 3u) != 0 ? edge_limbs[(r >> 8) % EDGES] : rnd64();
            b[i] = (round & 2u) != 0 && (q & 3u) != 0 ? edge_limbs[(q >> 8) % EDGES] : rnd64();
        }
        if (round % 97 == 0) {
            memcpy(a, p521_order, sizeof(a));
            if (round % 2 != 0) {
                memset(a, 0xff, 8 * sizeof(a[0]));
            }
            a[0] -= round % 5;
        }
        if (round % 89 == 0) {
            memcpy(b, p521_order, sizeof(b));
            if (round % 2 == 0) {
                memset(b, 0xff, 8 * sizeof(b[0]));
            }
            b[0] -= round % 3;
        }
        if (ccp521_field_matches(a, b) != 1) {
            fprintf(stderr, "p521 field: round %lu differs\n", round);
            bad = 1;
        }
        compared++;
        if (ccp521_fp_matches(a, b) != 1) {
            fprintf(stderr, "p521 prime field: round %lu differs\n", round);
            bad = 1;
        }
        compared++;
    }
    return bad;
}

static void p521_seed(unsigned char k[CCP521_KEY_BYTES], unsigned shape)
{
    for (int i = 0; i < CCP521_KEY_BYTES; i++) {
        k[i] = (unsigned char)rnd64();
    }
    switch (shape) {
    case 1:
        memset(k, 0, CCP521_KEY_BYTES);
        k[CCP521_KEY_BYTES - 1] = (unsigned char)(1 + rnd64() % 40);
        break;
    case 2:
        memset(k, 0xff, 30);
        break;
    case 3:
        memset(k, 0x0f, CCP521_KEY_BYTES);
        break;
    case 4:
        memset(k, 0xf0, CCP521_KEY_BYTES);
        break;
    case 5:
        memset(k, 0, CCP521_KEY_BYTES);
        k[2 + rnd64() % (CCP521_KEY_BYTES - 2)] = (unsigned char)(1u << (rnd64() % 8));
        break;
    case 6:
        memset(k + 33, 0, 33);
        break;
    default:
        break;
    }
    k[0] &= 0x01;
    k[1] &= 0x7f;
}

static int p521_point_cases(void)
{
    unsigned char sa[CCP521_KEY_BYTES], sb[CCP521_KEY_BYTES], da[CCP521_KEY_BYTES];
    unsigned char db[CCP521_KEY_BYTES], pa[CCP521_PUBKEY_BYTES], pb[CCP521_PUBKEY_BYTES];
    unsigned char ab[CCP521_COORD_BYTES], ba[CCP521_COORD_BYTES], hash[CCP521_HASH_BYTES];
    unsigned char r[CCP521_SCALAR_BYTES], s[CCP521_SCALAR_BYTES];
    int bad = 0;

    for (unsigned nibble = 0; nibble < 131; nibble++) {
        for (unsigned digit = 1; digit < 16; digit++) {
            if (nibble == 130 && digit > 1) {
                break;
            }
            memset(sa, 0, sizeof(sa));
            sa[65 - nibble / 2] = (unsigned char)(digit << (4 * (nibble % 2)));
            compared++;
            if (ccp521_base_matches(sa) != 1) {
                fprintf(stderr, "p521 base: digit %u of nibble %u differs\n", digit, nibble);
                bad = 1;
            }
        }
    }
    for (unsigned round = 0; round < 42; round++) {
        p521_seed(sa, round % 7);
        compared++;
        if (ccp521_base_matches(sa) != 1) {
            fprintf(stderr, "p521 base: round %u differs\n", round);
            bad = 1;
        }
    }
    for (unsigned d = 1; d <= NEAR_ORDER; d++) {
        below_order(sa, p521_n_bytes, sizeof(p521_n_bytes), d);
        compared++;
        if (ccp521_base_matches(sa) != 1) {
            fprintf(stderr, "p521 base: order - %u differs\n", d);
            bad = 1;
        }
    }

    for (unsigned round = 0; round < 49; round++) {
        p521_seed(sa, round % 7);
        p521_seed(sb, (round / 7) % 7);
        for (int i = 0; i < CCP521_HASH_BYTES; i++) {
            hash[i] = (unsigned char)rnd64();
        }
        if (ccp521_keygen(pa, da, sa) != 0 || ccp521_keygen(pb, db, sb) != 0 ||
            ccp521_ecdh(ab, pb, da) != 0 || ccp521_ecdh(ba, pa, db) != 0) {
            fprintf(stderr, "p521: round %u refused a valid key\n", round);
            return 1;
        }
        compared++;
        if (memcmp(ab, ba, sizeof(ab)) != 0) {
            fprintf(stderr, "p521 ecdh: round %u differs\n", round);
            bad = 1;
        }
        compared++;
        if (ccp521_ecdsa_sign(r, s, hash, da) != 0 || ccp521_ecdsa_verify(r, s, hash, pa) != 0) {
            fprintf(stderr, "p521 ecdsa: round %u does not verify\n", round);
            bad = 1;
        }
        hash[round % CCP521_HASH_BYTES] ^= 1;
        compared++;
        if (ccp521_ecdsa_verify(r, s, hash, pa) == 0) {
            fprintf(stderr, "p521 ecdsa: round %u accepts another hash\n", round);
            bad = 1;
        }
        fwrite(pa, 1, sizeof(pa), stdout);
        fwrite(ab, 1, sizeof(ab), stdout);
        fwrite(r, 1, sizeof(r), stdout);
        fwrite(s, 1, sizeof(s), stdout);
    }
    return bad;
}

static int ed25519_one(const struct cced25519_ge *base, const unsigned char k[32], unsigned id)
{
    struct cced25519_ge fixed, window, ref, point, w2, r2;
    unsigned char a[32], b[32], c[32];
    int bad = 0;

    cced25519_ge_scalarmult_base(&fixed, k);
    cced25519_ge_scalarmult(&window, base, k);
    cced25519_ge_scalarmult_ref(&ref, base, k);
    cced25519_ge_encode(a, &fixed);
    cced25519_ge_encode(b, &window);
    cced25519_ge_encode(c, &ref);
    compared += 2;
    if (memcmp(a, c, 32) != 0 || memcmp(b, c, 32) != 0) {
        fprintf(stderr, "ed25519 base: case %u differs\n", id);
        bad = 1;
    }

    point = ref;
    for (int i = 0; i < 32; i++) {
        a[i] = (unsigned char)(k[31 - i] ^ (unsigned char)id);
    }
    cced25519_ge_scalarmult(&w2, &point, a);
    cced25519_ge_scalarmult_ref(&r2, &point, a);
    cced25519_ge_encode(b, &w2);
    cced25519_ge_encode(c, &r2);
    compared++;
    if (memcmp(b, c, 32) != 0) {
        fprintf(stderr, "ed25519 point: case %u differs\n", id);
        bad = 1;
    }
    fwrite(c, 1, 32, stdout);
    return bad;
}

static int ed25519_cases(void)
{
    struct cced25519_ge base;
    unsigned char k[32];
    int bad = 0;

    if (cced25519_ge_base(&base) != 0) {
        return 1;
    }
    for (unsigned long round = 0; round < 200000; round++) {
        uint64_t f[5], g[5];

        for (int i = 0; i < 5; i++) {
            const uint64_t r = rnd64();
            const uint64_t q = rnd64();

            f[i] = (round & 1u) != 0 && (r & 3u) != 0 ? edge_limbs[(r >> 8) % EDGES] : rnd64();
            g[i] = (round & 2u) != 0 && (q & 3u) != 0 ? edge_limbs[(q >> 8) % EDGES] : rnd64();
        }
        compared++;
        if (cced25519_fe_matches(f, g) != 1) {
            fprintf(stderr, "ed25519 field: round %lu differs\n", round);
            bad = 1;
        }
        compared++;
        if (ccx25519_fe_matches(f, g) != 1) {
            fprintf(stderr, "x25519 field: round %lu differs\n", round);
            bad = 1;
        }
    }
    for (unsigned nibble = 0; nibble < 64; nibble++) {
        for (unsigned digit = 1; digit < 16; digit++) {
            memset(k, 0, sizeof(k));
            k[nibble / 2] = (unsigned char)(digit << (4 * (nibble % 2)));
            bad |= ed25519_one(&base, k, nibble * 16 + digit);
        }
    }
    for (unsigned round = 0; round < 70; round++) {
        for (int i = 0; i < 32; i++) {
            k[i] = (unsigned char)rnd64();
        }
        switch (round % 7) {
        case 1:
            memset(k, 0, sizeof(k));
            break;
        case 2:
            memset(k, 0xff, sizeof(k));
            break;
        case 3:
            memset(k, 0x0f, sizeof(k));
            break;
        case 4:
            memset(k, 0xf0, sizeof(k));
            break;
        case 5:
            memset(k + 1, 0, 31);
            break;
        default:
            break;
        }
        bad |= ed25519_one(&base, k, 2000 + round);
    }
    return bad;
}

int main(void)
{
    int bad = field_cases();

    bad |= point_cases();
    bad |= p384_field_cases();
    bad |= p384_point_cases();
    bad |= p521_field_cases();
    bad |= p521_point_cases();
    bad |= ed25519_cases();
    if (bad != 0) {
        return 1;
    }
    fprintf(stderr, "libcc_kext_ec_diff: %lu comparisons equal\n", compared);
    return 0;
}
