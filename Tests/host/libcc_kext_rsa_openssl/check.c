/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA of Kernel/libcc_kext against OpenSSL in the same process, each reading
 * what the other wrote, and against input that has to be refused.
 */

#include <corecrypto/ccrsa_priv.h>
#include <corecrypto/ccsha.h>

/* Only its RSA structure writes a file with the primes in the other order. */
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

#include "keys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
            fprintf(stderr, "%d (%zu bits): %s\n", __LINE__, now_bits, #_c_);                      \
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

#define MAX CCRSA_MAX_MODULUS_BYTES

/* The library's own generator, and one that has failed. */
static struct ccrng_state *rng;

static int broken_generate(struct ccrng_state *state, size_t len, void *out)
{
    (void)state;
    memset(out, 0, len);
    return -1;
}
static struct ccrng_state broken = {.generate = broken_generate};

/* A generator stuck on zero, which never gives a padding byte or a prime. */
static int zero_generate(struct ccrng_state *state, size_t len, void *out)
{
    (void)state;
    memset(out, 0, len);
    return 0;
}
static struct ccrng_state stuck = {.generate = zero_generate};

/* 49 of 50 draws are too small for a prime, which must not count as candidates
   that were tried: one key in 2000 was refused when they did. */
static int small_generate(struct ccrng_state *state, size_t len, void *out)
{
    static unsigned draws;
    const int status = ccrng_generate(rng, len, out);

    (void)state;
    if (++draws % 50 != 0) {
        ((uint8_t *)out)[len - 1] = 0;
    }
    else {
        ((uint8_t *)out)[len - 1] |= 0xc0;
    }
    return status;
}
static struct ccrng_state mostly_small = {.generate = small_generate};

struct digest {
    const struct ccdigest_info *di;
    const uint8_t *oid;
    const EVP_MD *md;
};
static struct digest digests[5];

static ccrsa_full_ctx_t new_full(size_t bytes)
{
    /* Exactly the size the header says, so that ASan sees a step past it. */
    ccrsa_full_ctx_t fk = malloc(ccrsa_full_ctx_size(bytes));

    MUST(fk != NULL);
    memset(fk, 0xa5, ccrsa_full_ctx_size(bytes));
    ccrsa_ctx_n(fk) = ccn_nof_size(bytes);
    return fk;
}

static ccrsa_pub_ctx_t new_pub(size_t bytes)
{
    ccrsa_pub_ctx_t pub = malloc(ccrsa_pub_ctx_size(bytes));

    MUST(pub != NULL);
    memset(pub, 0xa5, ccrsa_pub_ctx_size(bytes));
    ccrsa_ctx_n(pub) = ccn_nof_size(bytes);
    return pub;
}

static ccrsa_full_ctx_t import_full(size_t len, const uint8_t *der)
{
    const cc_size n = ccrsa_import_priv_n(len, der);
    ccrsa_full_ctx_t fk;

    if (n == 0 || n > ccn_nof(CCRSA_MAX_MODULUS_BITS)) {
        return NULL;
    }
    fk = new_full(ccn_sizeof_n(n));
    if (ccrsa_import_priv(fk, len, der) != 0) {
        free(fk);
        return NULL;
    }
    return fk;
}

static size_t number(EVP_PKEY *key, const char *name, uint8_t *out)
{
    BIGNUM *bn = NULL;
    int len;

    MUST(EVP_PKEY_get_bn_param(key, name, &bn));
    len = BN_bn2bin(bn, out);
    BN_clear_free(bn);
    return (size_t)len;
}

/* FIPS 186-5 has d below lcm(p - 1, q - 1); OpenSSL's own generator takes it
   below (p - 1)(q - 1) at some lengths, which undoes e just as well. */
static size_t smallest_d(EVP_PKEY *key, uint8_t *out)
{
    static const char *const names[] = {OSSL_PKEY_PARAM_RSA_D, OSSL_PKEY_PARAM_RSA_FACTOR1,
                                        OSSL_PKEY_PARAM_RSA_FACTOR2};
    BIGNUM *bn[3] = {NULL};
    BIGNUM *lcm = BN_new();
    BIGNUM *gcd = BN_new();
    BN_CTX *ctx = BN_CTX_new();
    int len;

    for (int i = 0; i < 3; i++) {
        MUST(EVP_PKEY_get_bn_param(key, names[i], &bn[i]));
    }
    MUST(BN_sub_word(bn[1], 1) && BN_sub_word(bn[2], 1) && BN_gcd(gcd, bn[1], bn[2], ctx) &&
         BN_mul(lcm, bn[1], bn[2], ctx) && BN_div(lcm, NULL, lcm, gcd, ctx) &&
         BN_mod(bn[0], bn[0], lcm, ctx));
    len = BN_bn2bin(bn[0], out);
    for (int i = 0; i < 3; i++) {
        BN_free(bn[i]);
    }
    BN_free(lcm);
    BN_free(gcd);
    BN_CTX_free(ctx);
    return (size_t)len;
}

/* Whether a key made from its primes alone is this one. */
static int same_but_d(EVP_PKEY *key, ccrsa_full_ctx_t fk, ccrsa_full_ctx_t other)
{
    const cc_size n = ccrsa_ctx_n(fk);
    uint8_t want[MAX], have[MAX];
    const size_t len = smallest_d(key, want);

    if (ccrsa_ctx_n(other) != n || ccn_write_uint_size(n, ccrsa_ctx_d(other)) != len) {
        return 0;
    }
    ccn_write_uint(n, ccrsa_ctx_d(other), len, have);
    if (memcmp(have, want, len) != 0 || memcmp(fk, other, ccn_sizeof_n(ccrsa_pub_ctx_n_(n))) != 0) {
        return 0;
    }
    /* The primes with their constants, and the exponents. */
    for (int i = 0; i < 2; i++) {
        cczp_t a = i == 0 ? ccrsa_ctx_private_zp(fk) : ccrsa_ctx_private_zq(fk);
        cczp_t b = i == 0 ? ccrsa_ctx_private_zp(other) : ccrsa_ctx_private_zq(other);

        if (cczp_n(a) != cczp_n(b) || memcmp(a, b, ccn_sizeof_n(cczp_nof_n(cczp_n(a)))) != 0) {
            return 0;
        }
    }
    return ccn_cmp(cczp_n(ccrsa_ctx_private_zp(fk)), ccrsa_ctx_private_dp(fk),
                   ccrsa_ctx_private_dp(other)) == 0 &&
           ccn_cmp(cczp_n(ccrsa_ctx_private_zp(fk)), ccrsa_ctx_private_dq(fk),
                   ccrsa_ctx_private_dq(other)) == 0 &&
           ccn_cmp(cczp_n(ccrsa_ctx_private_zp(fk)), ccrsa_ctx_private_qinv(fk),
                   ccrsa_ctx_private_qinv(other)) == 0;
}

/* ---- the same key on both sides ----------------------------------------- */

/*
 * The next odd multiple of 3 above an odd number, with e still invertible modulo
 * that number less 1: a factor of e there is what ccrsa_make_priv() refuses, and
 * the exponent of 256 bits is a multiple of 19.
 */
static void make_multiple_of_3(size_t size, uint8_t *bytes, size_t ne, const uint8_t *e)
{
    BIGNUM *number = BN_bin2bn(bytes, (int)size, NULL);
    BIGNUM *exponent = BN_bin2bn(e, (int)ne, NULL);
    BIGNUM *less = BN_new();
    BIGNUM *common = BN_new();
    BN_CTX *ctx = BN_CTX_new();

    MUST(number != NULL && exponent != NULL && less != NULL && common != NULL && ctx != NULL);
    do {
        MUST(BN_add_word(number, 2) == 1 && BN_sub(less, number, BN_value_one()) == 1 &&
             BN_gcd(common, exponent, less, ctx) == 1);
    } while (BN_mod_word(number, 3) != 0 || !BN_is_one(common));
    MUST(BN_bn2binpad(number, bytes, (int)size) == (int)size);
    BN_clear_free(number);
    BN_free(exponent);
    BN_clear_free(less);
    BN_clear_free(common);
    BN_CTX_free(ctx);
}

static void check_forms(EVP_PKEY *key, ccrsa_full_ctx_t fk)
{
    uint8_t *der = NULL;
    uint8_t mine[8192];
    uint8_t m[MAX], e[MAX], d[MAX], p[MAX], q[MAX];
    uint8_t out[4][MAX];
    cc_unit three[CCZP_MAX_N];
    size_t len[4] = {MAX, MAX, MAX, MAX};
    size_t nm = number(key, OSSL_PKEY_PARAM_RSA_N, m);
    size_t ne = number(key, OSSL_PKEY_PARAM_RSA_E, e);
    size_t nd = number(key, OSSL_PKEY_PARAM_RSA_D, d);
    size_t np = number(key, OSSL_PKEY_PARAM_RSA_FACTOR1, p);
    size_t nq = number(key, OSSL_PKEY_PARAM_RSA_FACTOR2, q);
    int size;
    ccrsa_pub_ctx_t pub;
    ccrsa_full_ctx_t other;

    /* RSAPrivateKey: the same bytes from the same key. */
    size = i2d_PrivateKey(key, &der);
    MUST(size > 0);
    CHECK(ccrsa_export_priv_size(fk) == (size_t)size);
    CHECK(ccrsa_export_priv(fk, (size_t)size, mine) == 0 && memcmp(mine, der, (size_t)size) == 0);
    CHECK(ccrsa_export_priv(fk, (size_t)size - 1, mine) != 0);

    /* Its parts, and the key from only the primes, or only n, e and d. */
    CHECK(ccrsa_get_fullkey_components(fk, out[0], &len[0], out[1], &len[1], out[2], &len[2],
                                       out[3], &len[3]) == 0);
    CHECK(len[0] == nm && memcmp(out[0], m, nm) == 0 && len[1] == nd && memcmp(out[1], d, nd) == 0);
    CHECK(len[2] == np && memcmp(out[2], p, np) == 0 && len[3] == nq && memcmp(out[3], q, nq) == 0);
    len[3]--;
    CHECK(ccrsa_get_fullkey_components(fk, out[0], &len[0], out[1], &len[1], out[2], &len[2],
                                       out[3], &len[3]) != 0);
    other = new_full(nm);
    CHECK(ccrsa_make_priv(other, ne, e, np, p, nq, q) == 0);
    CHECK(same_but_d(key, fk, other));
    free(other);
    other = new_full(nm);
    CHECK(ccrsa_make_priv(other, ne, e, nq, q, np, p) == 0);
    CHECK(same_but_d(key, fk, other));
    CHECK(ccrsa_make_priv(other, ne, e, np, p, np, p) != 0);
    p[np - 1] ^= 1;
    ccrsa_ctx_n(other) = ccn_nof_size(nm);
    CHECK(ccrsa_make_priv(other, ne, e, np, p, nq, q) != 0);
    p[np - 1] ^= 1;
    /* An odd p that is no prime is taken, and the key fails when it is used. */
    make_multiple_of_3(np, p, ne, e);
    ccrsa_ctx_n(other) = ccn_nof_size(nm);
    CHECK(ccrsa_make_priv(other, ne, e, np, p, nq, q) == 0);
    ccn_seti(ccrsa_ctx_n(other), three, 3);
    CHECK(ccrsa_priv_crypt(other, three, three) == CCERR_INTEGRITY);
    free(other);
    other = new_full(MAX); /* more room than the key needs, as in the kernel */
    CHECK(ccrsa_recover_priv(other, nm, m, ne, e, nd, d, rng) == 0);
    CHECK(ccrsa_export_priv_size(other) == (size_t)size &&
          ccrsa_export_priv(other, (size_t)size, mine) == 0 &&
          memcmp(mine, der, (size_t)size) == 0);
    ccrsa_ctx_n(other) = ccn_nof_size(MAX);
    d[nd - 1] ^= 2;
    CHECK(ccrsa_recover_priv(other, nm, m, ne, e, nd, d, rng) != 0);
    ccrsa_ctx_n(other) = ccn_nof_size(MAX);
    d[nd - 1] ^= 2;
    CHECK(ccrsa_recover_priv(other, nm, m, ne, e, nd, d, &broken) != 0);
    free(other);
    OPENSSL_free(der);

    /* RSAPublicKey, and the same in a SubjectPublicKeyInfo with bytes after it. */
    der = NULL;
    size = i2d_PublicKey(key, &der);
    MUST(size > 0);
    CHECK(ccrsa_export_pub_size(ccrsa_ctx_public(fk)) == (size_t)size);
    CHECK(ccrsa_export_pub(ccrsa_ctx_public(fk), (size_t)size, mine) == 0 &&
          memcmp(mine, der, (size_t)size) == 0);
    pub = new_pub(nm);
    CHECK(ccrsa_import_pub_n((size_t)size, der) == ccn_nof_size(nm));
    CHECK(ccrsa_import_pub(pub, (size_t)size, der) == 0);
    len[0] = len[1] = MAX;
    CHECK(ccrsa_get_pubkey_components(pub, out[0], &len[0], out[1], &len[1]) == 0);
    CHECK(len[0] == nm && memcmp(out[0], m, nm) == 0 && len[1] == ne && memcmp(out[1], e, ne) == 0);
    for (int i = 0; i < size; i++) {
        CHECK(ccrsa_import_pub_n((size_t)i, der) == 0);
    }
    OPENSSL_free(der);
    der = NULL;
    size = i2d_PUBKEY(key, &der);
    MUST(size > 0 && size < (int)sizeof(mine) - 2);
    memcpy(mine, der, (size_t)size);
    memset(mine + size, 0xee, 2);
    ccrsa_ctx_n(pub) = ccn_nof_size(nm);
    CHECK(ccrsa_import_pub(pub, (size_t)size + 2, mine) == 0 && ccrsa_block_size(pub) == nm);
    OPENSSL_free(der);
    free(pub);
}

/* A private key file with one thing wrong in each number, and p and q swapped. */
static void check_damaged_files(EVP_PKEY *key)
{
    uint8_t *der = NULL;
    int size = i2d_PrivateKey(key, &der);
    size_t at;
    int cut = 0;

    MUST(size > 0);
    /* Past the header of the sequence and the version. */
    at = der[1] < 0x80 ? 2 : 2U + (der[1] & 0x7f);
    at += 3;
    for (int i = 0; i < 8; i++) {
        size_t len = der[at + 1];
        size_t head = 2;
        ccrsa_full_ctx_t fk;

        if (len >= 0x80) {
            const size_t count = len & 0x7f;

            len = 0;
            for (size_t j = 0; j < count; j++) {
                len = len << 8 | der[at + 2 + j];
            }
            head += count;
        }
        at += head + len;
        der[at - 1] ^= 0x02;
        fk = import_full((size_t)size, der);
        CHECK(fk == NULL);
        free(fk);
        der[at - 1] ^= 0x02;
    }
    CHECK(at == (size_t)size);
    /* No shorter file is one, whose length differs from key to key. */
    for (int i = 0; i < size; i++) {
        cut += ccrsa_import_priv_n((size_t)i, der) == 0;
    }
    CHECK(cut == size);
    OPENSSL_free(der);
}

/* OpenSSL writes a file whose first prime is the smaller one. */
static void check_swapped_file(EVP_PKEY *key)
{
    static const char *const names[] = {OSSL_PKEY_PARAM_RSA_N,        OSSL_PKEY_PARAM_RSA_E,
                                        OSSL_PKEY_PARAM_RSA_D,        OSSL_PKEY_PARAM_RSA_FACTOR2,
                                        OSSL_PKEY_PARAM_RSA_FACTOR1,  OSSL_PKEY_PARAM_RSA_EXPONENT2,
                                        OSSL_PKEY_PARAM_RSA_EXPONENT1};
    BIGNUM *bn[8] = {NULL};
    BN_CTX *ctx = BN_CTX_new();
    RSA *rsa = RSA_new();
    uint8_t *der = NULL;
    uint8_t mine[8192];
    uint8_t *want = NULL;
    int size;
    int normal = i2d_PrivateKey(key, &want);
    ccrsa_full_ctx_t fk;

    for (int i = 0; i < 7; i++) {
        MUST(EVP_PKEY_get_bn_param(key, names[i], &bn[i]));
    }
    bn[7] = BN_mod_inverse(NULL, bn[4], bn[3], ctx);
    MUST(RSA_set0_key(rsa, bn[0], bn[1], bn[2]) && RSA_set0_factors(rsa, bn[3], bn[4]) &&
         RSA_set0_crt_params(rsa, bn[5], bn[6], bn[7]));
    size = i2d_RSAPrivateKey(rsa, &der);
    MUST(size > 0 && normal > 0);
    fk = import_full((size_t)size, der);
    CHECK(fk != NULL);
    if (fk != NULL) {
        CHECK(ccrsa_export_priv(fk, (size_t)normal, mine) == 0 &&
              memcmp(mine, want, (size_t)normal) == 0);
        free(fk);
    }
    der[size - 1] ^= 1;
    fk = import_full((size_t)size, der);
    CHECK(fk == NULL);
    free(fk);
    OPENSSL_free(der);
    OPENSSL_free(want);
    RSA_free(rsa);
    BN_CTX_free(ctx);
}

/* ---- signatures --------------------------------------------------------- */

static EVP_PKEY_CTX *context(EVP_PKEY *key, int (*init)(EVP_PKEY_CTX *), int padding,
                             const EVP_MD *md, int salt)
{
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(key, NULL);

    MUST(ctx != NULL && init(ctx) == 1 && EVP_PKEY_CTX_set_rsa_padding(ctx, padding) == 1);
    if (padding == RSA_PKCS1_OAEP_PADDING) {
        MUST(EVP_PKEY_CTX_set_rsa_oaep_md(ctx, md) == 1);
    }
    else if (md != NULL) {
        MUST(EVP_PKEY_CTX_set_signature_md(ctx, md) == 1);
    }
    if (padding == RSA_PKCS1_PSS_PADDING) {
        MUST(EVP_PKEY_CTX_set_rsa_pss_saltlen(ctx, salt) == 1);
    }
    return ctx;
}

/* PKCS #1 v1.5, which has one signature for a digest. */
static void check_pkcs1_signature(EVP_PKEY *key, ccrsa_full_ctx_t fk, int i, uint8_t *hash)
{
    const ccrsa_pub_ctx_t pub = ccrsa_ctx_public(fk);
    const size_t k = ccrsa_block_size(pub);
    const struct digest *d = &digests[i];
    const size_t h = d->di->output_size;
    uint8_t sig[MAX + 1] = {0}, theirs[MAX], canary[16];
    size_t len = k;
    size_t their_len = sizeof(theirs);
    EVP_PKEY_CTX *ctx;
    bool valid = true;

    /* 11 bytes of padding, and 8 beside the identifier and the digest. */
    if (k < h + d->oid[1] + 2U + 8 + 11) {
        CHECK(ccrsa_sign_pkcs1v15(fk, d->oid, h, hash, &len, sig) == CCERR_PARAMETER);
        CHECK(ccrsa_verify_pkcs1v15(pub, d->oid, h, hash, k, sig, &valid) != 0 && !valid);
        return;
    }
    CHECK(ccrsa_sign_pkcs1v15(fk, d->oid, h, hash, &len, sig) == 0 && len == k);
    ctx = context(key, EVP_PKEY_sign_init, RSA_PKCS1_PADDING, d->md, 0);
    MUST(EVP_PKEY_sign(ctx, theirs, &their_len, hash, h) == 1);
    EVP_PKEY_CTX_free(ctx);
    CHECK(their_len == k && memcmp(sig, theirs, k) == 0);
    CHECK(ccrsa_verify_pkcs1v15_digest(pub, d->oid, h, hash, k, sig, canary) == 0 &&
          memcmp(canary, CCRSA_PKCS1_FAULT_CANARY, 16) == 0);
    CHECK(ccrsa_verify_pkcs1v15(pub, d->oid, h, hash, k, sig, &valid) == 0 && valid);
    for (size_t j = 0; j < k; j += 1 + k / 40) {
        sig[j] ^= 0x10;
        CHECK(ccrsa_verify_pkcs1v15_digest(pub, d->oid, h, hash, k, sig, canary) ==
                  CCERR_INVALID_SIGNATURE &&
              memcmp(canary, CCRSA_PKCS1_FAULT_CANARY, 16) != 0);
        sig[j] ^= 0x10;
    }
    hash[0] ^= 1;
    CHECK(ccrsa_verify_pkcs1v15(pub, d->oid, h, hash, k, sig, &valid) != 0 && !valid);
    hash[0] ^= 1;
    CHECK(ccrsa_verify_pkcs1v15_digest(pub, d->oid, h, hash, k - 1, sig, canary) != 0);
    CHECK(ccrsa_verify_pkcs1v15_digest(pub, d->oid, h, hash, k + 1, sig, canary) != 0);
    CHECK(ccrsa_verify_pkcs1v15_digest(pub, digests[(i + 1) % 5].oid, h, hash, k, sig, canary) !=
          0);
    CHECK(ccrsa_verify_pkcs1v15_digest(pub, NULL, h, hash, k, sig, canary) != 0);
    len = k - 1;
    CHECK(ccrsa_sign_pkcs1v15(fk, d->oid, h, hash, &len, sig) != 0);
    len = k;
    CHECK(ccrsa_sign_pkcs1v15(fk, d->oid, h - 1, hash, &len, sig) != 0);
    /* Without a DigestInfo. */
    CHECK(ccrsa_sign_pkcs1v15(fk, NULL, h, hash, &len, sig) == 0);
    ctx = context(key, EVP_PKEY_verify_init, RSA_PKCS1_PADDING, NULL, 0);
    CHECK(EVP_PKEY_verify(ctx, sig, k, hash, h) == 1);
    EVP_PKEY_CTX_free(ctx);
    CHECK(ccrsa_verify_pkcs1v15_digest(pub, NULL, h, hash, k, sig, canary) == 0);
}

static void check_signatures(EVP_PKEY *key, ccrsa_full_ctx_t fk)
{
    const ccrsa_pub_ctx_t pub = ccrsa_ctx_public(fk);
    const size_t k = ccrsa_block_size(pub);
    uint8_t canary[16];

    for (int i = 0; i < 5; i++) {
        const struct digest *d = &digests[i];
        const size_t h = d->di->output_size;
        const size_t em = (ccrsa_pubkeylength(pub) - 1 + 7) / 8;
        const size_t salts[] = {0, 1, h, em >= 2 + h ? em - 2 - h : 0};
        uint8_t hash[64], sig[MAX + 1], theirs[MAX];
        size_t len = k;
        size_t their_len = sizeof(theirs);
        EVP_PKEY_CTX *ctx;

        MUST(ccrng_generate(rng, sizeof(hash), hash) == 0);

        check_pkcs1_signature(key, fk, i, hash);

        /* PSS, with every salt length at an edge. */
        for (int s = 0; s < 4; s++) {
            const size_t salt = salts[s];

            len = k;
            if (em < h + salt + 2) {
                CHECK(ccrsa_sign_pss(fk, d->di, d->di, salt, rng, h, hash, &len, sig) != 0);
                continue;
            }
            CHECK(ccrsa_sign_pss(fk, d->di, d->di, salt, rng, h, hash, &len, sig) == 0 && len == k);
            ctx = context(key, EVP_PKEY_verify_init, RSA_PKCS1_PSS_PADDING, d->md, (int)salt);
            CHECK(EVP_PKEY_verify(ctx, sig, k, hash, h) == 1);
            EVP_PKEY_CTX_free(ctx);
            CHECK(ccrsa_verify_pss_digest(pub, d->di, d->di, h, hash, k, sig, salt, canary) == 0 &&
                  memcmp(canary, CCRSA_PSS_FAULT_CANARY, 16) == 0);

            ctx = context(key, EVP_PKEY_sign_init, RSA_PKCS1_PSS_PADDING, d->md, (int)salt);
            their_len = sizeof(theirs);
            MUST(EVP_PKEY_sign(ctx, theirs, &their_len, hash, h) == 1);
            EVP_PKEY_CTX_free(ctx);
            CHECK(ccrsa_verify_pss_digest(pub, d->di, d->di, h, hash, k, theirs, salt, canary) ==
                  0);
            CHECK(ccrsa_verify_pss_digest(pub, d->di, d->di, h, hash, k, theirs, salt + 1,
                                          canary) != 0);
            if (salt != 0) {
                CHECK(ccrsa_verify_pss_digest(pub, d->di, d->di, h, hash, k, theirs, salt - 1,
                                              canary) != 0);
                CHECK(ccrsa_sign_pss(fk, d->di, d->di, salt, &broken, h, hash, &len, sig) != 0);
            }
            for (size_t j = 0; j < k; j += 1 + k / 20) {
                theirs[j] ^= 0x04;
                CHECK(ccrsa_verify_pss_digest(pub, d->di, d->di, h, hash, k, theirs, salt,
                                              canary) == CCERR_INVALID_SIGNATURE &&
                      memcmp(canary, CCRSA_PSS_FAULT_CANARY, 16) != 0);
                theirs[j] ^= 0x04;
            }
            CHECK(ccrsa_verify_pss_digest(pub, d->di, d->di, h - 1, hash, k, theirs, salt,
                                          canary) != 0);
        }
    }
}

/* ---- encryption --------------------------------------------------------- */

static void openssl_encrypt(EVP_PKEY *key, int padding, const EVP_MD *md, size_t in_len,
                            const uint8_t *in, uint8_t *out)
{
    EVP_PKEY_CTX *ctx = context(key, EVP_PKEY_encrypt_init, padding, md, 0);
    size_t len = MAX;

    MUST(EVP_PKEY_encrypt(ctx, out, &len, in, in_len) == 1);
    EVP_PKEY_CTX_free(ctx);
}

static int openssl_decrypts(EVP_PKEY *key, int padding, const EVP_MD *md, size_t k,
                            const uint8_t *in, size_t want_len, const uint8_t *want)
{
    EVP_PKEY_CTX *ctx = context(key, EVP_PKEY_decrypt_init, padding, md, 0);
    uint8_t out[MAX];
    size_t len = sizeof(out);
    int good = EVP_PKEY_decrypt(ctx, out, &len, in, k) == 1 && len == want_len &&
               memcmp(out, want, len) == 0;

    EVP_PKEY_CTX_free(ctx);
    return good;
}

/* A block of our choice through the public operation. */
static void encrypt_block(ccrsa_pub_ctx_t pub, size_t k, const uint8_t *em, uint8_t *out)
{
    cc_unit x[ccn_nof(CCRSA_MAX_MODULUS_BITS)];

    MUST(ccn_read_uint(ccrsa_ctx_n(pub), x, k, em) == 0);
    CHECK(ccrsa_pub_crypt(pub, x, x) == 0);
    ccn_write_uint(ccrsa_ctx_n(pub), x, k, out);
}

/* 1 when the message came back and nothing was written behind it. */
static int came_back(int status, size_t len, const uint8_t *out, size_t want_len,
                     const uint8_t *want)
{
    if (status != 0 || len != want_len || memcmp(out, want, want_len) != 0) {
        return 0;
    }
    for (size_t i = want_len; i < MAX; i++) {
        if (out[i] != 0x77) {
            return 0;
        }
    }
    return 1;
}

/* 1 when it was refused with the one error and left out and its length alone. */
static int refused(int status, size_t len, size_t room, const uint8_t *out)
{
    for (size_t i = 0; i < MAX; i++) {
        if (out[i] != 0x77) {
            return 0;
        }
    }
    return status == CCERR_RSA_PADDING && len == room;
}

static void check_pkcs1_encryption(EVP_PKEY *key, ccrsa_full_ctx_t fk)
{
    const ccrsa_pub_ctx_t pub = ccrsa_ctx_public(fk);
    const size_t k = ccrsa_block_size(pub);
    const size_t lengths[] = {0, 1, 2, 16, 48, k / 2, k - 12, k - 11};
    uint8_t message[MAX], cipher[MAX], out[MAX], em[MAX];
    size_t len;
    int status;

    MUST(ccrng_generate(rng, sizeof(message), message) == 0);
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        const size_t size = lengths[i];

        len = k;
        CHECK(ccrsa_encrypt_eme_pkcs1v15(pub, rng, &len, cipher, size, message) == 0 && len == k);
        CHECK(openssl_decrypts(key, RSA_PKCS1_PADDING, NULL, k, cipher, size, message));
        openssl_encrypt(key, RSA_PKCS1_PADDING, NULL, size, message, cipher);
        for (size_t room = size; room <= k; room += 1 + (k - size) / 3) {
            memset(out, 0x77, sizeof(out));
            len = room;
            status = ccrsa_decrypt_eme_pkcs1v15(fk, &len, out, k, cipher);
            CHECK(came_back(status, len, out, size, message));
        }
        if (size != 0) {
            memset(out, 0x77, sizeof(out));
            len = size - 1;
            status = ccrsa_decrypt_eme_pkcs1v15(fk, &len, out, k, cipher);
            CHECK(refused(status, len, size - 1, out));
        }
    }
    len = k;
    CHECK(ccrsa_encrypt_eme_pkcs1v15(pub, rng, &len, cipher, k - 10, message) != 0);
    len = k - 1;
    CHECK(ccrsa_encrypt_eme_pkcs1v15(pub, rng, &len, cipher, 5, message) != 0);
    len = k;
    CHECK(ccrsa_encrypt_eme_pkcs1v15(pub, &broken, &len, cipher, 5, message) != 0);
    CHECK(ccrsa_encrypt_eme_pkcs1v15(pub, &stuck, &len, cipher, 5, message) != 0);
    CHECK(ccrsa_decrypt_eme_pkcs1v15(fk, &len, out, k - 1, cipher) != 0);

    /* Every place of the separator, and the wrong byte in every place that counts. */
    for (size_t zero = 2; zero <= k; zero++) {
        memset(em, 0x5a, k);
        em[0] = 0;
        em[1] = 2;
        if (zero < k) {
            em[zero] = 0;
        }
        encrypt_block(pub, k, em, cipher);
        memset(out, 0x77, sizeof(out));
        len = k;
        status = ccrsa_decrypt_eme_pkcs1v15(fk, &len, out, k, cipher);
        if (zero >= 10 && zero < k) {
            CHECK(came_back(status, len, out, k - zero - 1, em + zero + 1));
        }
        else {
            CHECK(refused(status, len, k, out));
        }
        if (now_bits > 1100 && zero > 12 && zero < k - 3) {
            zero += 20;
        }
    }
    for (int wrong = 0; wrong < 3; wrong++) {
        memset(em, 0x5a, k);
        em[0] = wrong == 0;
        em[1] = wrong == 1 ? 1 : wrong == 2 ? 0 : 2;
        em[k - 9] = 0;
        encrypt_block(pub, k, em, cipher);
        memset(out, 0x77, sizeof(out));
        len = k;
        status = ccrsa_decrypt_eme_pkcs1v15(fk, &len, out, k, cipher);
        CHECK(refused(status, len, k, out));
    }
}

static void check_oaep(EVP_PKEY *key, ccrsa_full_ctx_t fk)
{
    static const uint8_t label[] = "a label";
    const ccrsa_pub_ctx_t pub = ccrsa_ctx_public(fk);
    const size_t k = ccrsa_block_size(pub);
    uint8_t message[MAX], cipher[MAX], out[MAX];
    size_t len;
    int status;

    MUST(ccrng_generate(rng, sizeof(message), message) == 0);
    for (int i = 0; i < 5; i++) {
        const struct digest *d = &digests[i];
        const size_t h = d->di->output_size;
        size_t most;
        size_t lengths[4];

        len = k;
        if (k < 2 * h + 2) {
            CHECK(ccrsa_encrypt_oaep(pub, d->di, rng, &len, cipher, 0, message, 0, NULL) != 0);
            CHECK(ccrsa_decrypt_oaep(fk, d->di, &len, out, k, cipher, 0, NULL) != 0);
            continue;
        }
        most = k - 2 * h - 2;
        lengths[0] = 0;
        lengths[1] = most / 2;
        lengths[2] = most == 0 ? 0 : most - 1;
        lengths[3] = most;
        for (int j = 0; j < 4; j++) {
            const size_t size = lengths[j];

            len = k;
            CHECK(ccrsa_encrypt_oaep(pub, d->di, rng, &len, cipher, size, message, 0, NULL) == 0 &&
                  len == k);
            CHECK(openssl_decrypts(key, RSA_PKCS1_OAEP_PADDING, d->md, k, cipher, size, message));
            openssl_encrypt(key, RSA_PKCS1_OAEP_PADDING, d->md, size, message, cipher);
            memset(out, 0x77, sizeof(out));
            len = size;
            status = ccrsa_decrypt_oaep(fk, d->di, &len, out, k, cipher, 0, NULL);
            CHECK(came_back(status, len, out, size, message));
            memset(out, 0x77, sizeof(out));
            len = MAX;
            status = ccrsa_decrypt_oaep(fk, d->di, &len, out, k, cipher, sizeof(label), label);
            CHECK(refused(status, len, MAX, out));
            if (size != 0) {
                len = size - 1;
                status = ccrsa_decrypt_oaep(fk, d->di, &len, out, k, cipher, 0, NULL);
                CHECK(refused(status, len, size - 1, out));
            }
            for (size_t at = 1; at < k; at += 1 + k / 5) {
                cipher[at] ^= 0x20;
                len = k;
                status = ccrsa_decrypt_oaep(fk, d->di, &len, out, k, cipher, 0, NULL);
                CHECK(refused(status, len, k, out));
                cipher[at] ^= 0x20;
            }
            len = k;
            CHECK(ccrsa_encrypt_oaep(pub, d->di, rng, &len, cipher, size, message, sizeof(label),
                                     label) == 0);
            memset(out, 0x77, sizeof(out));
            status = ccrsa_decrypt_oaep(fk, d->di, &len, out, k, cipher, sizeof(label), label);
            CHECK(came_back(status, len, out, size, message));
        }
        len = k;
        CHECK(ccrsa_encrypt_oaep(pub, d->di, rng, &len, cipher, most + 1, message, 0, NULL) != 0);
        CHECK(ccrsa_encrypt_oaep(pub, d->di, &broken, &len, cipher, 0, message, 0, NULL) != 0);
    }
}

/* ---- numbers no key may have -------------------------------------------- */

static void check_public_limits(ccrsa_full_ctx_t fk)
{
    const size_t k = ccrsa_block_size(ccrsa_ctx_public(fk));
    static const uint8_t exponents[][3] = {{0, 0, 0}, {0, 0, 1}, {0, 0, 2}, {1, 0, 0}};
    static const uint8_t f4[] = {1, 0, 1};
    uint8_t m[MAX + 1], x[MAX];
    cc_unit in[ccn_nof(CCRSA_MAX_MODULUS_BITS)];
    ccrsa_pub_ctx_t pub = new_pub(k);
    const cc_size n = ccrsa_ctx_n(fk);

    ccn_write_uint(n, ccrsa_ctx_m(fk), k, m);
    for (int i = 0; i < 4; i++) {
        CHECK(ccrsa_make_pub(pub, 3, exponents[i], k, m) != 0);
    }
    CHECK(ccrsa_make_pub(pub, k, m, k, m) != 0); /* e = m */
    CHECK(ccrsa_make_pub(pub, 3, f4, k, m) == 0);
    m[k - 1] ^= 1;
    CHECK(ccrsa_make_pub(pub, 3, f4, k, m) != 0);
    m[k - 1] ^= 1;
    CHECK(ccrsa_make_pub(pub, 3, f4, 0, m) != 0);
    CHECK(ccrsa_make_pub(pub, 0, f4, k, m) != 0);
    if (k >= 16) {
        ccrsa_ctx_n(pub) = ccn_nof_size(k - 8);
        CHECK(ccrsa_make_pub(pub, 3, f4, k, m) != 0); /* no room for it */
    }
    memset(x, 0xff, sizeof(x));
    memset(m, 0xff, sizeof(m));
    CHECK(ccrsa_make_pub(pub, 3, f4, MAX + 1, m) != 0);
    ccn_set(n, in, ccrsa_ctx_m(fk));
    CHECK(ccrsa_pub_crypt(ccrsa_ctx_public(fk), in, in) != 0);
    CHECK(ccrsa_priv_crypt(fk, in, in) != 0);
    free(pub);
}

/* A fault in either half of the private operation must not come out. */
static void check_faults(ccrsa_full_ctx_t fk)
{
    const cc_size n = ccrsa_ctx_n(fk);
    cc_unit in[ccn_nof(CCRSA_MAX_MODULUS_BITS)];
    cc_unit out[ccn_nof(CCRSA_MAX_MODULUS_BITS)];
    cc_unit *const parts[] = {ccrsa_ctx_private_dp(fk), ccrsa_ctx_private_dq(fk),
                              ccrsa_ctx_private_qinv(fk),
                              cczp_prime_writable(ccrsa_ctx_private_zp(fk)),
                              cczp_prime_writable(ccrsa_ctx_private_zq(fk))};

    ccn_seti(n, in, 0x1234567);
    CHECK(ccrsa_priv_crypt(fk, out, in) == 0);
    for (int i = 0; i < 5; i++) {
        parts[i][1] ^= 8;
        memset(out, 0x77, sizeof(out));
        CHECK(ccrsa_priv_crypt(fk, out, in) != 0 && ccn_zero(n, out) != 0);
        parts[i][1] ^= 8;
    }
    CHECK(ccrsa_priv_crypt(fk, out, in) == 0);
}

static void check_key(EVP_PKEY *key, ccrsa_full_ctx_t fk)
{
    check_forms(key, fk);
    check_damaged_files(key);
    check_swapped_file(key);
    check_signatures(key, fk);
    check_pkcs1_encryption(key, fk);
    check_oaep(key, fk);
    check_public_limits(fk);
    check_faults(fk);
}

/* ---- keys from each side ------------------------------------------------ */

static void from_openssl(size_t bits, unsigned long exponent)
{
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, NULL);
    EVP_PKEY *key = NULL;
    BIGNUM *e = BN_new();
    uint8_t *der = NULL;
    int size;
    ccrsa_full_ctx_t fk;

    now_bits = bits;
    MUST(BN_set_word(e, exponent) && EVP_PKEY_keygen_init(ctx) == 1 &&
         EVP_PKEY_CTX_set_rsa_keygen_bits(ctx, (int)bits) == 1 &&
         EVP_PKEY_CTX_set1_rsa_keygen_pubexp(ctx, e) == 1 && EVP_PKEY_generate(ctx, &key) == 1);
    size = i2d_PrivateKey(key, &der);
    MUST(size > 0);
    fk = import_full((size_t)size, der);
    CHECK(fk != NULL);
    if (fk != NULL) {
        check_key(key, fk);
        free(fk);
    }
    OPENSSL_free(der);
    EVP_PKEY_free(key);
    EVP_PKEY_CTX_free(ctx);
    BN_free(e);
}

/* A key of keys.h, from its primes on both sides. */
static void from_primes(size_t i)
{
    BIGNUM *p = BN_bin2bn(long_keys[i].p, (int)long_keys[i].p_len, NULL);
    BIGNUM *q = BN_bin2bn(long_keys[i].q, (int)long_keys[i].q_len, NULL);
    BIGNUM *n = BN_new(), *e = BN_new(), *d = BN_new(), *lcm = BN_new(), *g = BN_new();
    BIGNUM *dp = BN_new(), *dq = BN_new(), *qinv = BN_new();
    BN_CTX *ctx = BN_CTX_new();
    RSA *rsa = RSA_new();
    EVP_PKEY *key = EVP_PKEY_new();
    uint8_t *der = NULL;
    int size;
    ccrsa_full_ctx_t fk;

    now_bits = long_keys[i].bits;
    MUST(BN_set_word(e, long_keys[i].e) && BN_mul(n, p, q, ctx) &&
         BN_num_bits(n) == (int)now_bits && BN_sub_word(p, 1) && BN_sub_word(q, 1) &&
         BN_gcd(g, p, q, ctx) && BN_mul(lcm, p, q, ctx) && BN_div(lcm, NULL, lcm, g, ctx) &&
         BN_mod_inverse(d, e, lcm, ctx) && BN_mod(dp, d, p, ctx) && BN_mod(dq, d, q, ctx) &&
         BN_add_word(p, 1) && BN_add_word(q, 1) && BN_mod_inverse(qinv, q, p, ctx));
    MUST(RSA_set0_key(rsa, n, e, d) && RSA_set0_factors(rsa, p, q) &&
         RSA_set0_crt_params(rsa, dp, dq, qinv) && EVP_PKEY_assign_RSA(key, rsa));
    size = i2d_PrivateKey(key, &der);
    MUST(size > 0);
    fk = import_full((size_t)size, der);
    CHECK(fk != NULL);
    if (fk != NULL) {
        check_key(key, fk);
        free(fk);
    }
    OPENSSL_free(der);
    EVP_PKEY_free(key);
    BN_free(lcm);
    BN_free(g);
    BN_CTX_free(ctx);
}

static void from_library(size_t bits, size_t e_len, const uint8_t *e, int all)
{
    ccrsa_full_ctx_t fk = new_full((bits + 7) / 8);
    uint8_t der[8192];
    const uint8_t *in = der;
    size_t size;
    EVP_PKEY *key;
    EVP_PKEY_CTX *ctx;

    now_bits = bits;
    CHECK(ccrsa_generate_fips186_key(bits, fk, e_len, e, rng, rng) == 0);
    CHECK(ccrsa_pubkeylength(ccrsa_ctx_public(fk)) == bits);
    CHECK(cczp_bitlen(ccrsa_ctx_private_zp(fk)) == bits - bits / 2 &&
          cczp_bitlen(ccrsa_ctx_private_zq(fk)) == bits / 2);
    size = ccrsa_export_priv_size(fk);
    MUST(size <= sizeof(der) && ccrsa_export_priv(fk, size, der) == 0);
    key = d2i_PrivateKey(EVP_PKEY_RSA, NULL, &in, (long)size);
    CHECK(key != NULL);
    MUST(key != NULL);
    ctx = EVP_PKEY_CTX_new(key, NULL);
    CHECK(EVP_PKEY_check(ctx) == 1);
    EVP_PKEY_CTX_free(ctx);
    if (all) {
        check_key(key, fk);
    }
    EVP_PKEY_free(key);
    free(fk);
}

static void check_generator_refusals(void)
{
    static const uint8_t f4[] = {1, 0, 1};
    static const uint8_t even[] = {1, 0, 2};
    static const uint8_t small[] = {0xff, 0xff};
    static const uint8_t wide[33] = {1, [32] = 1};
    ccrsa_full_ctx_t fk = new_full(MAX);

    now_bits = 0;
    CHECK(ccrsa_generate_fips186_key(511, fk, 3, f4, rng, rng) != 0);
    CHECK(ccrsa_generate_fips186_key(CCRSA_MAX_MODULUS_BITS + 1, fk, 3, f4, rng, rng) != 0);
    CHECK(ccrsa_generate_fips186_key(1024, fk, 3, even, rng, rng) != 0);
    CHECK(ccrsa_generate_fips186_key(1024, fk, 2, small, rng, rng) != 0);
    CHECK(ccrsa_generate_fips186_key(1024, fk, 33, wide, rng, rng) != 0);
    CHECK(ccrsa_generate_fips186_key(1024, fk, 3, f4, &broken, rng) != 0);
    ccrsa_ctx_n(fk) = ccn_nof(1024);
    CHECK(ccrsa_generate_fips186_key(1024, fk, 3, f4, rng, &broken) != 0);
    ccrsa_ctx_n(fk) = ccn_nof(1024);
    CHECK(ccrsa_generate_fips186_key(1024, fk, 3, f4, &stuck, rng) != 0);
    for (int i = 0; i < 4; i++) {
        ccrsa_ctx_n(fk) = ccn_nof(1024);
        CHECK(ccrsa_generate_fips186_key(1024, fk, 3, f4, &mostly_small, rng) == 0);
    }
    ccrsa_ctx_n(fk) = ccn_nof(960);
    CHECK(ccrsa_generate_fips186_key(1024, fk, 3, f4, rng, rng) != 0);
    free(fk);
}

/* check [part parts [seed]]: every key is a job, and a process takes each job
   whose number is `part` modulo `parts`. */
int main(int argc, char **argv)
{
    static const uint8_t f4[] = {1, 0, 1};
    static const uint8_t wide[32] = {0x80, [31] = 0x0b};
    /* 8 k + 1 bits is where a PSS block is a byte shorter than the modulus. */
    static const size_t theirs[] = {4096, 3072, 2048, 2047, 1536, 1031,
                                    1026, 1025, 1024, 1023, 768,  512};
    static const struct {
        size_t bits;
        size_t e_len;
        const uint8_t *e;
        int all;
    } ours[] = {
        {4096, 3, f4, 0},    {3072, 3, f4, 0}, {2048, 3, f4, 1}, {1026, 3, f4, 1},
        {1090, 32, wide, 1}, {1024, 3, f4, 1}, {512, 3, f4, 1},  {513, 3, f4, 1},
        {577, 32, wide, 1},  {767, 3, f4, 1},  {1023, 3, f4, 1}, {1025, 3, f4, 1},
        {2047, 3, f4, 1},    {2049, 3, f4, 0},
    };
    const int part = argc > 2 ? atoi(argv[1]) : 0;
    const int parts = argc > 2 ? atoi(argv[2]) : 1;
    uint8_t seed[48] = "the seed, so that a failure happens again";
    int job = 0;

    MUST(parts > 0);
    seed[46] = (uint8_t)(argc > 3 ? atoi(argv[3]) : 0);
    seed[47] = (uint8_t)part;
    MUST(ccrng_seed(sizeof(seed), seed, 0, NULL, 0, NULL) == 0);
    rng = ccrng_get();
    digests[0] = (struct digest){ccsha1_di(), CC_DIGEST_OID_SHA1, EVP_sha1()};
    digests[1] = (struct digest){ccsha224_di(), CC_DIGEST_OID_SHA224, EVP_sha224()};
    digests[2] = (struct digest){ccsha256_di(), CC_DIGEST_OID_SHA256, EVP_sha256()};
    digests[3] = (struct digest){ccsha384_di(), CC_DIGEST_OID_SHA384, EVP_sha384()};
    digests[4] = (struct digest){ccsha512_di(), CC_DIGEST_OID_SHA512, EVP_sha512()};

    for (size_t j = 0; j < sizeof(theirs) / sizeof(theirs[0]); j++) {
        if (job++ % parts == part) {
            from_openssl(theirs[j], j % 3 == 2 ? 3 : 65537);
        }
    }
    for (size_t j = 0; j < sizeof(ours) / sizeof(ours[0]); j++) {
        if (job++ % parts == part) {
            from_library(ours[j].bits, ours[j].e_len, ours[j].e, ours[j].all);
        }
    }
    for (size_t j = 0; j < sizeof(long_keys) / sizeof(long_keys[0]); j++) {
        if (job++ % parts == part) {
            from_primes(j);
        }
    }
    if (job++ % parts == part) {
        check_generator_refusals();
    }
    printf("rsa: %lu passed, %lu failed\n", passed, failed);
    return failed != 0;
}
