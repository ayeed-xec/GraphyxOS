/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ccec of Kernel/libcc_kext against OpenSSL in the same process, its two
 * engines against each other, and against input that has to be refused.
 */

#include "../../../Kernel/libcc_kext/src/ecc/curve.h"

#include <corecrypto/ccec_priv.h>
#include <corecrypto/cch2c.h>

/* Only the old interface multiplies a point and signs a digest of any length. */
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/ecdh.h>
#include <openssl/ecdsa.h>
#include <openssl/obj_mac.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "h2c.h"

#define BYTES CURVE_MAX_BYTES

static unsigned long passed;
static unsigned long failed;
static size_t now_bits;

#define CHECK(_c_)                                                                                 \
    do {                                                                                           \
        if (_c_) {                                                                                 \
            passed++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            failed++;                                                                              \
            fprintf(stderr, "%d (P-%zu): %s\n", __LINE__, now_bits, #_c_);                         \
        }                                                                                          \
    } while (0)

/* What only the test needs from OpenSSL has to work. */
#define MUST(_c_)                                                                                  \
    do {                                                                                           \
        if (!(_c_)) {                                                                              \
            fprintf(stderr, "%d: OpenSSL: %s\n", __LINE__, #_c_);                                  \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static struct ccrng_state *rng;

static int broken_generate(struct ccrng_state *state, size_t len, void *out)
{
    (void)state;
    memset(out, 0x11, len);
    return -1;
}
static struct ccrng_state broken = {.generate = broken_generate};

/* A generator stuck on zero, which never gives a private key. */
static int zero_generate(struct ccrng_state *state, size_t len, void *out)
{
    (void)state;
    memset(out, 0, len);
    return 0;
}
static struct ccrng_state stuck = {.generate = zero_generate};

/* The curve under test and OpenSSL's. */
static ccec_const_cp_t cp;
static size_t bytes;
static EC_GROUP *group;
static BIGNUM *prime, *order;
static BN_CTX *bn_ctx;

/* Contexts have exactly the size the header says, so that ASan sees a step past. */
static ccec_full_ctx_t new_full(void)
{
    ccec_full_ctx_t key = malloc(ccec_full_ctx_size(ccec_ccn_size(cp)));

    MUST(key != NULL);
    memset(key, 0xa5, ccec_full_ctx_size(ccec_ccn_size(cp)));
    ccec_ctx_init(cp, ccec_ctx_public(key));
    return key;
}

static ccec_pub_ctx_t new_pub(void)
{
    ccec_pub_ctx_t key = malloc(ccec_pub_ctx_size(ccec_ccn_size(cp)));

    MUST(key != NULL);
    memset(key, 0xa5, ccec_pub_ctx_size(ccec_ccn_size(cp)));
    ccec_ctx_init(cp, key);
    return key;
}

static int same_point(const void *a, const void *b)
{
    return ccn_cmp(2 * ccec_cp_n(cp), ((const struct ccec_pub_ctx *)a)->xy,
                   ((const struct ccec_pub_ctx *)b)->xy) == 0;
}

static void to_bytes(const BIGNUM *bn, uint8_t *out)
{
    MUST(BN_bn2binpad(bn, out, (int)bytes) == (int)bytes);
}

/* Limbs in Montgomery form against a plain number. */
static int same_mont(cczp_const_t zp, const cc_unit *limbs, const BIGNUM *want)
{
    const cc_size n = cczp_n(zp);
    BIGNUM *got = BN_lebin2bn((const unsigned char *)limbs, (int)ccn_sizeof_n(n), NULL);
    BIGNUM *shifted = BN_new();
    int same;

    MUST(got != NULL && BN_lshift(shifted, want, (int)(64 * n)) &&
         BN_nnmod(shifted, shifted, zp == cp->p ? prime : order, bn_ctx));
    same = BN_cmp(got, shifted) == 0;
    BN_free(got);
    BN_free(shifted);
    return same;
}

static void check_modulus(cczp_const_t zp, const BIGNUM *want)
{
    const cc_size n = cczp_n(zp);
    uint8_t little[8 * CURVE_MAX_N];
    BIGNUM *r = BN_new();

    MUST(BN_bn2lebinpad(want, little, (int)(8 * n)) == (int)(8 * n));
    CHECK(memcmp(little, cczp_prime(zp), 8 * n) == 0);
    CHECK(cczp_bitlen(zp) == (size_t)BN_num_bits(want));
    CHECK(cczp_prime(zp)[0] * zp->n0 == ~(cc_unit)0);
    MUST(BN_one(r) && BN_lshift(r, r, (int)(64 * n)));
    CHECK(same_mont(zp, cczp_r2(zp), r));
    BN_free(r);
}

static void check_parameters(void)
{
    BIGNUM *a = BN_new(), *b = BN_new(), *x = BN_new(), *y = BN_new();

    MUST(EC_GROUP_get_curve(group, NULL, a, b, bn_ctx) &&
         EC_POINT_get_affine_coordinates(group, EC_GROUP_get0_generator(group), x, y, bn_ctx));
    check_modulus(cp->p, prime);
    check_modulus(cp->q, order);
    CHECK(same_mont(cp->p, cp->b, b) && same_mont(cp->p, cp->gx, x) && same_mont(cp->p, cp->gy, y));
    MUST(BN_add_word(a, 3));
    CHECK(BN_cmp(a, prime) == 0);
    if (now_bits >= 256) {
        /* RFC 9380 section 8.2 to 8.4: Z is -10, -12 and -4. */
        const BN_ULONG z = now_bits == 256 ? 10 : now_bits == 384 ? 12 : 4;
        BIGNUM *root = BN_new();

        MUST(BN_set_word(a, z) && BN_mod_sqrt(root, a, prime, bn_ctx) != NULL);
        MUST(BN_sub(b, prime, root));
        CHECK(same_mont(cp->p, cp->root, root) || same_mont(cp->p, cp->root, b));
        MUST(BN_sub(a, prime, a));
        CHECK(same_mont(cp->p, cp->z, a));
        BN_free(root);
    }
    CHECK(ccec_get_cp(now_bits) == cp && ccec_keysize_is_supported(now_bits));
    CHECK(ccec_cp_prime_bitlen(cp) == now_bits && ccec_cp_order_bitlen(cp) == now_bits);
    CHECK(ccec_cp_prime_size(cp) == bytes && ccec_ccn_size(cp) == (bytes + 7) / 8 * 8);
    CHECK(!ccec_keysize_is_supported(now_bits - 1) && ccec_get_cp(now_bits + 1) == NULL);
    BN_free(a);
    BN_free(b);
    BN_free(x);
    BN_free(y);
}

static void openssl_mul(const BIGNUM *k, const uint8_t *point, uint8_t *out)
{
    EC_POINT *r = EC_POINT_new(group);
    BIGNUM *x = BN_new(), *y = BN_new();

    if (point == NULL) {
        MUST(EC_POINT_mul(group, r, k, NULL, NULL, bn_ctx));
    }
    else {
        EC_POINT *p = EC_POINT_new(group);

        BN_bin2bn(point, (int)bytes, x);
        BN_bin2bn(point + bytes, (int)bytes, y);
        MUST(EC_POINT_set_affine_coordinates(group, p, x, y, bn_ctx) &&
             EC_POINT_mul(group, r, NULL, p, k, bn_ctx));
        EC_POINT_free(p);
    }
    MUST(EC_POINT_get_affine_coordinates(group, r, x, y, bn_ctx));
    to_bytes(x, out);
    to_bytes(y, out + bytes);
    EC_POINT_free(r);
    BN_free(x);
    BN_free(y);
}

/* Both engines and OpenSSL with one scalar. */
static void check_scalar(const BIGNUM *k, const uint8_t *point)
{
    uint8_t scalar[BYTES], want[2 * BYTES], got[2 * BYTES];

    to_bytes(k, scalar);
    openssl_mul(k, point, want);
    CHECK(curve_mul(cp, got, scalar, point) == 0 && memcmp(got, want, 2 * bytes) == 0);
    if (cp->fast != NULL) {
        memset(got, 0, sizeof(got));
        CHECK(cp->fast->mul(got, scalar, point) == 0 && memcmp(got, want, 2 * bytes) == 0);
    }
}

static void check_multiplication(int rounds)
{
    BIGNUM *k = BN_new();
    uint8_t point[2 * BYTES], scalar[BYTES], out[2 * BYTES];

    MUST(BN_rand_range(k, order) && BN_add_word(k, 1));
    openssl_mul(k, NULL, point);
    for (BN_ULONG small = 1; small <= 33; small++) {
        MUST(BN_set_word(k, small));
        check_scalar(k, NULL);
        check_scalar(k, point);
        MUST(BN_sub(k, order, k));
        check_scalar(k, NULL);
        check_scalar(k, point);
    }
    for (int bit = 1; bit < (int)now_bits - 1; bit += 7) {
        BN_zero(k);
        MUST(BN_set_bit(k, bit));
        check_scalar(k, point);
        MUST(BN_sub_word(k, 1));
        check_scalar(k, NULL);
    }
    for (int i = 0; i < rounds; i++) {
        MUST(BN_rand_range(k, order) && BN_add_word(k, 1) && BN_mod(k, k, order, bn_ctx));
        check_scalar(k, NULL);
        check_scalar(k, point);
        openssl_mul(k, NULL, point);
    }
    /* 0, q and more are no scalars, and a point has to be one. */
    BN_zero(k);
    to_bytes(k, scalar);
    CHECK(curve_mul(cp, out, scalar, NULL) != 0 && curve_mul(cp, out, scalar, point) != 0);
    CHECK(cp->fast == NULL || cp->fast->mul(out, scalar, NULL) != 0);
    to_bytes(order, scalar);
    CHECK(curve_mul(cp, out, scalar, NULL) != 0);
    CHECK(cp->fast == NULL || cp->fast->mul(out, scalar, point) != 0);
    memset(scalar, 0xff, sizeof(scalar));
    CHECK(curve_mul(cp, out, scalar, NULL) != 0);
    CHECK(cp->fast == NULL || cp->fast->mul(out, scalar, NULL) != 0);
    memset(scalar, 0, sizeof(scalar));
    scalar[bytes - 1] = 7;
    point[bytes - 1] ^= 1;
    CHECK(curve_mul(cp, out, scalar, point) != 0);
    CHECK(cp->fast == NULL || cp->fast->mul(out, scalar, point) != 0);
    BN_free(k);
}

/* Our key as OpenSSL's. */
static EC_KEY *to_openssl(ccec_full_ctx_t key)
{
    uint8_t file[1 + 3 * BYTES];
    EC_KEY *theirs = EC_KEY_new();
    EC_POINT *point = EC_POINT_new(group);
    BIGNUM *k;

    ccec_x963_export(1, file, key);
    k = BN_bin2bn(file + 1 + 2 * bytes, (int)bytes, NULL);
    MUST(EC_KEY_set_group(theirs, group) &&
         EC_POINT_oct2point(group, point, file, 1 + 2 * bytes, bn_ctx) &&
         EC_KEY_set_public_key(theirs, point) && EC_KEY_set_private_key(theirs, k) &&
         EC_KEY_check_key(theirs));
    EC_POINT_free(point);
    BN_free(k);
    return theirs;
}

/* Both engines verify r and s the same way; returns the answer. */
static int engines_verify(ccec_pub_ctx_t key, const uint8_t *e, const BIGNUM *r, const BIGNUM *s)
{
    uint8_t file[1 + 2 * BYTES], rb[BYTES], sb[BYTES];
    int good;

    if ((size_t)BN_num_bytes(r) > bytes || (size_t)BN_num_bytes(s) > bytes) {
        return 0;
    }
    to_bytes(r, rb);
    to_bytes(s, sb);
    ccec_x963_export(0, file, (ccec_full_ctx_t)(void *)key);
    good = curve_verify(cp, rb, sb, e, file + 1) == 0;
    if (cp->fast != NULL) {
        CHECK((cp->fast->verify(rb, sb, e, file + 1) == 0) == good);
    }
    return good;
}

/* What ccec_verify says of a DER signature: 1, 0, or -1 for none at all. The bytes
   are on the heap, so that ASan sees a read past them. */
static int verify(ccec_pub_ctx_t key, size_t digest_len, const uint8_t *digest, size_t len,
                  const uint8_t *der)
{
    uint8_t *copy = malloc(len == 0 ? 1 : len);
    bool valid = true;
    int status;

    MUST(copy != NULL);
    memcpy(copy, der, len);
    status = ccec_verify(key, digest_len, digest, len, copy, &valid);
    free(copy);
    if (status != CCERR_OK && valid) {
        /* Not a CHECK: how often this runs depends on the length of a signature. */
        failed++;
        fprintf(stderr, "%d (P-%zu): an error with a good answer\n", __LINE__, now_bits);
    }
    return status == CCERR_OK ? valid : -1;
}

static int verify_numbers(ccec_pub_ctx_t key, size_t digest_len, const uint8_t *digest,
                          const BIGNUM *r, const BIGNUM *s)
{
    ECDSA_SIG *sig = ECDSA_SIG_new();
    uint8_t *der = NULL;
    int len;
    int answer;

    MUST(ECDSA_SIG_set0(sig, BN_dup(r), BN_dup(s)));
    len = i2d_ECDSA_SIG(sig, &der);
    MUST(len > 0);
    answer = verify(key, digest_len, digest, (size_t)len, der);
    OPENSSL_free(der);
    ECDSA_SIG_free(sig);
    return answer;
}

static void check_signatures(ccec_full_ctx_t key, EC_KEY *theirs)
{
    static const size_t lengths[] = {1, 16, 20, 28, 32, 48, 64, 65, 66, 67, 100};
    ccec_pub_ctx_t pub = ccec_ctx_public(key);
    uint8_t digest[100], k[BYTES], e[BYTES] = {0}, r[2][BYTES], s[2][BYTES], hedge[32];

    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        const size_t len = lengths[i];
        size_t sig_len = ccec_sign_max_size(cp);
        uint8_t *sig = malloc(sig_len);
        uint8_t their_sig[200];
        unsigned their_len = sizeof(their_sig);

        MUST(sig != NULL && ccrng_generate(rng, sizeof(digest), digest) == 0);
        CHECK(ccec_sign(key, len, digest, &sig_len, sig, rng) == 0);
        CHECK(sig_len <= ccec_sign_max_size(cp));
        CHECK(ECDSA_verify(0, digest, (int)len, sig, (int)sig_len, theirs) == 1);
        CHECK(verify(pub, len, digest, sig_len, sig) == 1);
        MUST(ECDSA_sign(0, digest, (int)len, their_sig, &their_len, theirs));
        CHECK(verify(pub, len, digest, their_len, their_sig) == 1);
        /* The last byte only counts when it is not cut off. */
        digest[0] ^= 0x80;
        CHECK(verify(pub, len, digest, their_len, their_sig) == 0);
        digest[0] ^= 0x80;
        digest[len - 1] ^= 1;
        CHECK(verify(pub, len, digest, their_len, their_sig) ==
              (ECDSA_verify(0, digest, (int)len, their_sig, (int)their_len, theirs) == 1));
        free(sig);
    }
    {
        size_t sig_len = ccec_sign_max_size(cp);
        uint8_t sig[200];

        CHECK(ccec_sign(key, 0, NULL, &sig_len, sig, rng) == 0);
        CHECK(ECDSA_verify(0, digest, 0, sig, (int)sig_len, theirs) == 1);
        CHECK(verify(pub, 0, NULL, sig_len, sig) == 1);
    }

    /* The two engines sign alike, hedged and not, and the hedge changes the nonce. */
    ccn_write_uint_padded(ccec_cp_n(cp), ccec_ctx_k(key), bytes, k);
    MUST(ccrng_generate(rng, sizeof(hedge), hedge) == 0);
    memcpy(e + 1, digest, bytes - 1);
    CHECK(curve_sign(cp, r[0], s[0], e, k, NULL) == 0);
    CHECK(curve_sign(cp, r[1], s[1], e, k, hedge) == 0 && memcmp(r[0], r[1], bytes) != 0);
    if (cp->fast != NULL) {
        uint8_t fr[BYTES], fs[BYTES];

        CHECK(cp->fast->sign(fr, fs, e, k, NULL) == 0 && memcmp(fr, r[0], bytes) == 0 &&
              memcmp(fs, s[0], bytes) == 0);
        CHECK(cp->fast->sign(fr, fs, e, k, hedge) == 0 && memcmp(fr, r[1], bytes) == 0 &&
              memcmp(fs, s[1], bytes) == 0);
    }
}

/* Numbers a signature must not have, and near misses. */
static void check_bad_signatures(ccec_full_ctx_t key, EC_KEY *theirs)
{
    ccec_pub_ctx_t pub = ccec_ctx_public(key);
    uint8_t digest[32], e[BYTES] = {0};
    BIGNUM *bad[7], *t = BN_new();
    ECDSA_SIG *sig;
    const BIGNUM *r, *s;
    size_t trimmed = bytes < 32 ? bytes : 32;

    MUST(ccrng_generate(rng, sizeof(digest), digest) == 0);
    memcpy(e + bytes - trimmed, digest, trimmed);
    sig = ECDSA_do_sign(digest, sizeof(digest), theirs);
    MUST(sig != NULL);
    ECDSA_SIG_get0(sig, &r, &s);
    CHECK(verify_numbers(pub, sizeof(digest), digest, r, s) == 1);
    CHECK(engines_verify(pub, e, r, s) == 1);

    for (int i = 0; i < 7; i++) {
        bad[i] = BN_new();
    }
    BN_zero(bad[0]);
    MUST(BN_copy(bad[1], order) != NULL && BN_add(bad[2], order, BN_value_one()) &&
         BN_copy(bad[3], prime) != NULL && BN_set_bit(bad[4], (int)now_bits + 9) &&
         BN_one(bad[5]) && BN_sub(bad[6], order, BN_value_one()));
    for (int i = 0; i < 7; i++) {
        CHECK(verify_numbers(pub, sizeof(digest), digest, bad[i], s) == 0);
        CHECK(verify_numbers(pub, sizeof(digest), digest, r, bad[i]) == 0);
        CHECK(verify_numbers(pub, sizeof(digest), digest, bad[i], bad[i]) == 0);
        CHECK(engines_verify(pub, e, bad[i], s) == 0 && engines_verify(pub, e, r, bad[i]) == 0);
    }
    MUST(BN_add(t, r, order));
    CHECK(verify_numbers(pub, sizeof(digest), digest, t, s) == 0);
    MUST(BN_add(t, s, order));
    CHECK(verify_numbers(pub, sizeof(digest), digest, r, t) == 0);
    /* The other s of the same signature is as good. */
    MUST(BN_sub(t, order, s));
    CHECK(verify_numbers(pub, sizeof(digest), digest, r, t) == 1);
    CHECK(verify_numbers(pub, sizeof(digest), digest, s, r) == 0);

    /* [e / s] G + [r / s] Q is infinity when r k = -e. */
    MUST(BN_bin2bn(e, (int)bytes, t) != NULL &&
         BN_mod_inverse(bad[0], EC_KEY_get0_private_key(theirs), order, bn_ctx) != NULL &&
         BN_mod_mul(t, t, bad[0], order, bn_ctx) && BN_sub(t, order, t));
    CHECK(engines_verify(pub, e, t, s) == 0);

    /* And with e = r k both halves are the same point, which only a doubling adds. */
    MUST(BN_mod_mul(t, r, EC_KEY_get0_private_key(theirs), order, bn_ctx));
    {
        BIGNUM *x = BN_new(), *inverse = BN_new();
        uint8_t xy[2 * BYTES];

        /* r = x([2 r / s] Q) needs s: take u2 = j, R = [2j] Q, s = r / j. */
        MUST(BN_set_word(inverse, 24));
        MUST(BN_mod_mul(x, inverse, EC_KEY_get0_private_key(theirs), order, bn_ctx));
        openssl_mul(x, NULL, xy);
        MUST(BN_bin2bn(xy, (int)bytes, x) != NULL && BN_nnmod(x, x, order, bn_ctx));
        MUST(BN_set_word(inverse, 12) && BN_mod_inverse(inverse, inverse, order, bn_ctx) != NULL &&
             BN_mod_mul(inverse, inverse, x, order, bn_ctx));
        MUST(BN_mod_mul(t, x, EC_KEY_get0_private_key(theirs), order, bn_ctx));
        to_bytes(t, e);
        CHECK(engines_verify(pub, e, x, inverse) == 1);
        BN_free(x);
        BN_free(inverse);
    }
    for (int i = 0; i < 7; i++) {
        BN_free(bad[i]);
    }
    BN_free(t);
    ECDSA_SIG_free(sig);
}

/* Damaged DER: what OpenSSL takes as a good signature and what we do are the same. */
static void check_der(ccec_full_ctx_t key, EC_KEY *theirs, int rounds)
{
    ccec_pub_ctx_t pub = ccec_ctx_public(key);
    uint8_t digest[32], sig[200], bad[220];
    unsigned len = sizeof(sig);
    unsigned long wrong = 0;
    bool valid = true;

    MUST(ccrng_generate(rng, sizeof(digest), digest) == 0);
    MUST(ECDSA_sign(0, digest, sizeof(digest), sig, &len, theirs));
    for (unsigned cut = 0; cut < len; cut++) {
        wrong += verify(pub, sizeof(digest), digest, cut, sig) != -1;
    }
    memcpy(bad, sig, len);
    bad[len] = 0;
    wrong += verify(pub, sizeof(digest), digest, len + 1, bad) != -1;
    for (int i = 0; i < rounds; i++) {
        uint8_t random[4];
        unsigned bad_len = len;
        int ours;

        MUST(ccrng_generate(rng, sizeof(random), random) == 0);
        memcpy(bad, sig, len);
        switch (random[0] % 4) {
        case 0:
            bad[random[1] % len] ^= (uint8_t)(1u << (random[2] % 8));
            break;
        case 1:
            bad[random[1] % 8] = random[2];
            break;
        case 2:
            memmove(bad + random[1] % len + 1, bad + random[1] % len, len - random[1] % len);
            bad_len++;
            break;
        default:
            bad[1] = random[1];
            bad[3] = random[2];
            break;
        }
        ours = verify(pub, sizeof(digest), digest, bad_len, bad);
        wrong += (ours == 1) !=
                 (ECDSA_verify(0, digest, sizeof(digest), bad, (int)bad_len, theirs) == 1);
    }
    CHECK(wrong == 0);
    /* Two numbers of a byte: a signature, not a good one. A third, or a negative one: none. */
    CHECK(verify(pub, 32, digest, 8, (const uint8_t *)"\x30\x06\x02\x01\x01\x02\x01\x01") == 0);
    CHECK(verify(pub, 32, digest, 11,
                 (const uint8_t *)"\x30\x09\x02\x01\x01\x02\x01\x01\x02\x01\x01") == -1);
    CHECK(verify(pub, 32, digest, 8, (const uint8_t *)"\x30\x06\x02\x01\x81\x02\x01\x01") == -1);
    CHECK(verify(pub, 32, digest, 9, (const uint8_t *)"\x30\x07\x02\x02\x00\x01\x02\x01\x01") ==
          -1);
    CHECK(verify(pub, 32, digest, 7, (const uint8_t *)"\x30\x05\x02\x00\x02\x01\x01") == -1);
    CHECK(ccec_verify(NULL, 32, digest, len, sig, &valid) != 0 && !valid);
    CHECK(ccec_verify(pub, 32, NULL, len, sig, &valid) != 0 &&
          ccec_verify(pub, 32, digest, len, NULL, &valid) != 0 &&
          ccec_verify(pub, 32, digest, len, sig, NULL) != 0);
}

/* Whether `part` is the number of `whole` without its leading zeros. */
static int short_form(const uint8_t *part, size_t size, const uint8_t *whole, size_t whole_size)
{
    while (whole_size != 0 && *whole == 0) {
        whole++;
        whole_size--;
    }
    return size == whole_size && memcmp(part, whole, size) == 0;
}

static void check_files(ccec_full_ctx_t key)
{
    ccec_pub_ctx_t pub = ccec_ctx_public(key);
    ccec_pub_ctx_t copy = new_pub();
    ccec_full_ctx_t full = new_full();
    const size_t pub_len = 1 + 2 * bytes, full_len = 1 + 3 * bytes;
    uint8_t *file = malloc(full_len);
    uint8_t x[BYTES + 9] = {0}, y[BYTES + 9] = {0}, k[BYTES];
    size_t x_len = bytes, y_len = bytes, k_len = bytes, x_short, k_short, nbits = 0;

    MUST(file != NULL);
    CHECK(ccec_x963_export_size(1, pub) == full_len && ccec_x963_export_size(0, pub) == pub_len);
    CHECK(ccec_x963_import_pub_size(pub_len) == now_bits &&
          ccec_x963_import_priv_size(full_len) == now_bits);
    CHECK(ccec_x963_import_pub_size(pub_len - 1) == 0 && ccec_x963_import_pub_size(0) == 0 &&
          ccec_x963_import_priv_size(full_len + 1) == 0 && ccec_x963_import_pub_size(~0ul) == 0 &&
          ccec_x963_import_priv_size(~0ul - 2) == 0);
    ccec_x963_export(1, file, key);
    CHECK(ccec_x963_import_priv(cp, full_len, file, full) == 0);
    CHECK(same_point(full, key) && ccn_cmp(ccec_cp_n(cp), ccec_ctx_k(full), ccec_ctx_k(key)) == 0);
    CHECK(ccec_x963_import_pub(cp, pub_len, file, copy) == 0 && same_point(copy, key));

    /* The parts come without leading zeros, and are taken with them. */
    CHECK(ccec_get_fullkey_components(key, &nbits, x, &x_len, y, &y_len, k, &k_len) == 0);
    CHECK(nbits == now_bits && short_form(x, x_len, file + 1, bytes) &&
          short_form(y, y_len, file + 1 + bytes, bytes) &&
          short_form(k, k_len, file + 1 + 2 * bytes, bytes));
    CHECK(ccec_make_pub(now_bits, x_len, x, y_len, y, copy) == 0 && same_point(copy, key));
    x_short = x_len;
    k_short = k_len;
    memcpy(x, file + 1, bytes);
    memcpy(y, file + 1 + bytes, bytes);
    CHECK(ccec_make_pub(now_bits, bytes, x, bytes, y, copy) == 0 && same_point(copy, key));
    memmove(x + 9, x, bytes);
    memset(x, 0, 9);
    CHECK(ccec_make_pub(now_bits, bytes + 9, x, bytes, y, copy) == 0 && same_point(copy, key));
    x[0] = 1;
    CHECK(ccec_make_pub(now_bits, bytes + 9, x, bytes, y, copy) != 0);
    CHECK(ccec_make_pub(now_bits, bytes, x + 9, bytes - 1, y, copy) != 0);
    CHECK(ccec_make_pub(now_bits, 0, x, 0, y, copy) != 0);
    CHECK(ccec_make_pub(now_bits + 1, bytes, x + 9, bytes, y, copy) != 0);
    x_len = x_short - 1;
    y_len = bytes;
    CHECK(ccec_get_pubkey_components(pub, &nbits, x, &x_len, y, &y_len) == CCERR_BUFFER_TOO_SMALL &&
          x_len == x_short);
    k_len = 0;
    CHECK(ccec_get_fullkey_components(key, &nbits, x, &x_len, y, &y_len, k, &k_len) ==
              CCERR_BUFFER_TOO_SMALL &&
          k_len == k_short);
    CHECK(ccec_get_pubkey_components(pub, NULL, x, &x_len, y, &y_len) != 0 &&
          ccec_get_pubkey_components(NULL, &nbits, x, &x_len, y, &y_len) != 0);

    /* Wrong kinds, lengths, points and numbers. */
    for (int kind = 0; kind < 8; kind++) {
        file[0] = (uint8_t)kind;
        CHECK((ccec_x963_import_pub(cp, pub_len, file, copy) == 0) == (kind == 4));
        CHECK((ccec_x963_import_priv(cp, full_len, file, full) == 0) == (kind == 4));
    }
    file[0] = 4;
    CHECK(ccec_x963_import_pub(cp, pub_len - 1, file, copy) != 0 &&
          ccec_x963_import_pub(cp, 1, file, copy) != 0 &&
          ccec_x963_import_pub(cp, 0, file, copy) != 0 &&
          ccec_x963_import_priv(cp, pub_len, file, full) != 0);
    file[bytes] ^= 1;
    CHECK(ccec_x963_import_pub(cp, pub_len, file, copy) != 0);
    CHECK(ccec_x963_import_priv(cp, full_len, file, full) != 0);
    file[bytes] ^= 1;
    file[full_len - 1] ^= 1;
    CHECK(ccec_x963_import_priv(cp, full_len, file, full) != 0);
    file[full_len - 1] ^= 1;
    memset(file + 1 + 2 * bytes, 0, bytes);
    CHECK(ccec_x963_import_priv(cp, full_len, file, full) != 0);
    to_bytes(order, file + 1 + 2 * bytes);
    CHECK(ccec_x963_import_priv(cp, full_len, file, full) != 0);
    memset(file + 1, 0, 2 * bytes);
    CHECK(ccec_x963_import_pub(cp, pub_len, file, copy) != 0);
    to_bytes(prime, file + 1);
    CHECK(ccec_x963_import_pub(cp, pub_len, file, copy) != 0);
    memset(file + 1, 0xff, 2 * bytes);
    CHECK(ccec_x963_import_pub(cp, pub_len, file, copy) != 0);
    CHECK(ccec_x963_import_pub(cp, pub_len, NULL, copy) != 0 &&
          ccec_x963_import_pub(cp, pub_len, file, NULL) != 0 &&
          ccec_x963_import_pub(NULL, pub_len, file, copy) != 0);
    free(file);
    free(copy);
    free(full);
}

/* A number's x gives the smaller y; x + p, and an x of no point, give nothing. */
static void check_compact(ccec_full_ctx_t key, int rounds)
{
    ccec_pub_ctx_t pub = ccec_ctx_public(key);
    ccec_pub_ctx_t back = new_pub();
    uint8_t x[BYTES];
    BIGNUM *bx = BN_new(), *by = BN_new(), *half = BN_new();
    EC_POINT *point = EC_POINT_new(group);
    unsigned long wrong = 0, points = 0;

    MUST(BN_rshift1(half, prime));
    CHECK(ccec_compact_export_size(0, pub) == bytes &&
          ccec_compact_import_pub_size(bytes) == now_bits);
    CHECK(ccec_compact_import_pub_size(bytes + 1) == 0 && ccec_compact_import_pub_size(0) == 0);
    ccec_compact_export_pub(x, pub);
    CHECK(ccec_compact_import_pub(cp, bytes, x, back) == 0);
    CHECK(ccn_cmp(ccec_cp_n(cp), ccec_ctx_x(back), ccec_ctx_x(pub)) == 0);
    for (int i = 0; i < rounds; i++) {
        int theirs;
        int ours;

        MUST(BN_rand_range(bx, prime));
        to_bytes(bx, x);
        theirs = EC_POINT_set_compressed_coordinates(group, point, bx, 0, bn_ctx) == 1;
        ours = ccec_compact_import_pub(cp, bytes, x, back) == 0;
        wrong += theirs != ours;
        if (theirs && ours) {
            uint8_t file[1 + 2 * BYTES];

            points++;
            MUST(EC_POINT_get_affine_coordinates(group, point, NULL, by, bn_ctx));
            if (BN_cmp(by, half) > 0) {
                MUST(BN_sub(by, prime, by));
            }
            ccec_x963_export(0, file, (ccec_full_ctx_t)(void *)back);
            to_bytes(by, x);
            wrong += memcmp(file + 1 + bytes, x, bytes) != 0;
        }
    }
    /* Half the draws are points. With 40 draws, all or none is chance once in 2^39; a
       quarter to three quarters was chance once in 450. */
    CHECK(wrong == 0 && points != 0 && points != (unsigned long)rounds);
    to_bytes(prime, x);
    CHECK(ccec_compact_import_pub(cp, bytes, x, back) != 0);
    CHECK(ccec_compact_import_pub(cp, bytes - 1, x, back) != 0 &&
          ccec_compact_import_pub(cp, bytes, NULL, back) != 0 &&
          ccec_compact_import_pub(NULL, bytes, x, back) != 0);
    BN_free(bx);
    BN_free(by);
    BN_free(half);
    EC_POINT_free(point);
    free(back);
}

static void check_secrets(ccec_full_ctx_t key, EC_KEY *theirs)
{
    ccec_full_ctx_t other = new_full(), blind = new_full(), unblind = new_full();
    ccec_pub_ctx_t hidden = new_pub(), back = new_pub();
    EC_KEY *their_other;
    uint8_t want[BYTES], *got = malloc(bytes);
    size_t len = bytes;

    MUST(got != NULL);
    CHECK(ccec_generate_key(cp, rng, other) == 0);
    their_other = to_openssl(other);
    MUST(ECDH_compute_key(want, sizeof(want), EC_KEY_get0_public_key(their_other), theirs, NULL) ==
         (int)bytes);
    CHECK(ccecdh_compute_shared_secret(key, ccec_ctx_public(other), &len, got, rng) == 0);
    CHECK(len == bytes && memcmp(got, want, bytes) == 0);
    memset(got, 0, bytes);
    CHECK(ccecdh_compute_shared_secret(other, ccec_ctx_public(key), &len, got, NULL) == 0);
    CHECK(memcmp(got, want, bytes) == 0);
    memset(got, 0x5a, bytes);
    len = bytes - 1;
    CHECK(ccecdh_compute_shared_secret(key, ccec_ctx_public(other), &len, got, rng) ==
              CCERR_BUFFER_TOO_SMALL &&
          len == bytes && got[0] == 0x5a);

    CHECK(ccec_generate_blinding_keys(cp, rng, blind, unblind) == 0);
    CHECK(ccec_blind(rng, blind, ccec_ctx_public(key), hidden) == 0);
    CHECK(!same_point(hidden, key));
    CHECK(ccec_unblind(rng, unblind, hidden, back) == 0 && same_point(back, key));
    /* The point may be blinded in its own place. */
    CHECK(ccec_unblind(rng, unblind, hidden, hidden) == 0 && same_point(hidden, key));
    CHECK(ccec_generate_blinding_keys(cp, &broken, blind, unblind) != 0);
    CHECK(ccn_zero(ccec_cp_n(cp), ccec_ctx_k(blind)) &&
          ccn_zero(ccec_cp_n(cp), ccec_ctx_k(unblind)));
    CHECK(ccec_blind(rng, blind, ccec_ctx_public(key), hidden) != 0);

    /* A public key no import has seen, a key without a number, two curves. */
    ccec_ctx_x(back)[0] ^= 1;
    len = bytes;
    memset(got, 0x5a, bytes);
    CHECK(ccecdh_compute_shared_secret(key, back, &len, got, rng) != 0 && got[0] == 0x5a);
    CHECK(ccecdh_compute_shared_secret(blind, ccec_ctx_public(key), &len, got, rng) != 0);
    ccec_ctx_init(cp == ccec_cp_256() ? ccec_cp_224() : ccec_cp_256(), back);
    CHECK(ccecdh_compute_shared_secret(key, back, &len, got, rng) != 0);
    CHECK(ccecdh_compute_shared_secret(NULL, back, &len, got, rng) != 0 &&
          ccecdh_compute_shared_secret(key, NULL, &len, got, rng) != 0 &&
          ccecdh_compute_shared_secret(key, back, NULL, got, rng) != 0 &&
          ccecdh_compute_shared_secret(key, back, &len, NULL, rng) != 0);
    EC_KEY_free(their_other);
    free(other);
    free(blind);
    free(unblind);
    free(hidden);
    free(back);
    free(got);
}

/* No generator, one that fails and one stuck on zero. */
static void check_generators(ccec_full_ctx_t key)
{
    struct ccrng_state *bad[] = {NULL, &broken, &stuck};
    ccec_full_ctx_t none = new_full();
    uint8_t digest[32] = {1}, sig[200];

    for (int i = 0; i < 3; i++) {
        CHECK(ccec_generate_key(cp, bad[i], none) != 0);
        CHECK(ccn_zero(3 * ccec_cp_n(cp), none->xy));
    }
    for (int i = 0; i < 3; i++) {
        size_t len = sizeof(sig);
        const int status = ccec_sign(key, sizeof(digest), digest, &len, sig, bad[i]);

        /* A stuck generator costs nothing: the nonce does not rest on it. */
        CHECK((status == 0) == (i == 2));
        CHECK(status != 0 || verify(ccec_ctx_public(key), 32, digest, len, sig) == 1);
    }
    {
        size_t len = 7;

        memset(sig, 0x5a, sizeof(sig));
        CHECK(ccec_sign(key, sizeof(digest), digest, &len, sig, rng) == CCERR_BUFFER_TOO_SMALL);
        CHECK(len == ccec_sign_max_size(cp) && sig[0] == 0x5a);
        CHECK(ccec_sign(none, sizeof(digest), digest, &len, sig, rng) != 0 && sig[0] == 0x5a);
        CHECK(ccec_sign(key, 32, NULL, &len, sig, rng) != 0 &&
              ccec_sign(key, 32, digest, NULL, sig, rng) != 0 &&
              ccec_sign(key, 32, digest, &len, NULL, rng) != 0 &&
              ccec_sign(NULL, 32, digest, &len, sig, rng) != 0);
    }
    CHECK(ccec_generate_key(NULL, rng, none) != 0 && ccec_generate_key(cp, rng, NULL) != 0);
    free(none);
}

static void check_curve(ccec_const_cp_t curve, int nid, int rounds)
{
    cp = curve;
    now_bits = ccec_cp_prime_bitlen(cp);
    bytes = (now_bits + 7) / 8;
    group = EC_GROUP_new_by_curve_name(nid);
    prime = BN_new();
    order = BN_new();
    MUST(group != NULL && EC_GROUP_get_curve(group, prime, NULL, NULL, bn_ctx) &&
         EC_GROUP_get_order(group, order, bn_ctx));
    check_parameters();
    check_multiplication(10 * rounds);
    for (int i = 0; i < rounds; i++) {
        ccec_full_ctx_t key = new_full();
        EC_KEY *theirs;

        CHECK(ccec_generate_key(cp, rng, key) == 0);
        theirs = to_openssl(key);
        check_signatures(key, theirs);
        check_bad_signatures(key, theirs);
        check_der(key, theirs, 40);
        check_files(key);
        check_compact(key, 40);
        check_secrets(key, theirs);
        check_generators(key);
        EC_KEY_free(theirs);
        free(key);
    }
    EC_GROUP_free(group);
    BN_free(prime);
    BN_free(order);
}

static void check_h2c(void)
{
    static uint8_t msg[700], dst[700];

    memset(msg, 'q', sizeof(msg));
    memset(dst, 'D', sizeof(dst));
    for (size_t i = 0; i < sizeof(h2c_answers) / sizeof(h2c_answers[0]); i++) {
        const size_t hex = strlen(h2c_answers[i].xy);
        uint8_t file[1 + 2 * BYTES];
        char text[4 * BYTES + 1];
        ccec_pub_ctx_t key;

        bytes = hex / 4;
        cp = ccec_get_cp(bytes == 66 ? 521 : 8 * bytes);
        now_bits = ccec_cp_prime_bitlen(cp);
        key = new_pub();
        CHECK(cch2c(h2c_answers[i].info, h2c_answers[i].dst_len, dst, h2c_answers[i].msg_len, msg,
                    key) == 0);
        ccec_x963_export(0, file, (ccec_full_ctx_t)(void *)key);
        for (size_t j = 0; j < 2 * bytes; j++) {
            snprintf(text + 2 * j, 3, "%02x", file[1 + j]);
        }
        CHECK(strcmp(text, h2c_answers[i].xy) == 0);
        CHECK(cch2c(h2c_answers[i].info, 0, dst, 1, msg, key) != 0 &&
              cch2c(h2c_answers[i].info, 1, NULL, 1, msg, key) != 0 &&
              cch2c(h2c_answers[i].info, 1, dst, 1, NULL, key) != 0 &&
              cch2c(h2c_answers[i].info, 1, dst, 1, msg, NULL) != 0 &&
              cch2c(NULL, 1, dst, 1, msg, key) != 0);
        CHECK(cch2c(h2c_answers[i].info, 1, dst, 0, NULL, key) == 0);
        free(key);
    }
}

int main(int argc, char **argv)
{
    static const struct {
        ccec_const_cp_t (*get)(void);
        int nid;
    } curves[] = {
        {ccec_cp_521, NID_secp521r1},        {ccec_cp_384, NID_secp384r1},
        {ccec_cp_256, NID_X9_62_prime256v1}, {ccec_cp_224, NID_secp224r1},
        {ccec_cp_192, NID_X9_62_prime192v1},
    };
    const int part = argc > 2 ? atoi(argv[1]) : 0;
    const int parts = argc > 2 ? atoi(argv[2]) : 1;
    uint8_t seed[48] = "the seed, so that a failure happens again";

    MUST(parts > 0);
    seed[46] = (uint8_t)(argc > 3 ? atoi(argv[3]) : 0);
    seed[47] = (uint8_t)part;
    MUST(ccrng_seed(sizeof(seed), seed, 0, NULL, 0, NULL) == 0);
    rng = ccrng(NULL);
    bn_ctx = BN_CTX_new();
    MUST(bn_ctx != NULL);
    for (int i = 0; i < 5; i++) {
        if (i % parts == part) {
            check_curve(curves[i].get(), curves[i].nid, 4);
        }
    }
    if (5 % parts == part) {
        check_h2c();
    }
    BN_CTX_free(bn_ctx);
    printf("ec: %lu passed, %lu failed\n", passed, failed);
    return failed != 0;
}
