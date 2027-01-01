/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The public-key rows: RSA with its private and its public exponent, each curve
 * of CommonCrypto and the Diffie-Hellman group it offers. Key generation of RSA
 * has no row; how long it takes is up to the numbers it happens to draw.
 */

#include "../libcc_kext_rsa_openssl/keys.h"
#include "bench.h"
#include "keys.h"

#include <corecrypto/ccdh_gp.h>
#include <corecrypto/ccec_priv.h>
#include <corecrypto/ccrand.h>
#include <corecrypto/ccrsa_priv.h>
#include <corecrypto/ccsha.h>

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#if defined(BENCH_OPENSSL)
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/bn.h>
#include <openssl/dh.h>
#include <openssl/ec.h>
#include <openssl/ecdh.h>
#include <openssl/ecdsa.h>
#include <openssl/obj_mac.h>
#include <openssl/rsa.h>
#endif

#define DIGEST_SIZE 32
#define DH_EXPONENT_BITS 256

static const uint8_t digest[DIGEST_SIZE] = {0x5a, 1, 2, 3};
static const uint8_t f4[] = {1, 0, 1};
static struct ccrng_state *rng;
/* Some operation gave an error, or a signature that does not hold. */
static bool wrong;

#define NEED(_c_)                                                                                  \
    do {                                                                                           \
        if (!(_c_)) {                                                                              \
            wrong = true;                                                                          \
        }                                                                                          \
    } while (0)

/* ---- RSA ----------------------------------------------------------------- */

struct rsa {
    cc_unit key[ccrsa_full_ctx_n_(ccn_nof(8192))];
    uint8_t signature[1024];
    size_t size;
#if defined(BENCH_OPENSSL)
    RSA *ref;
#endif
};
static struct rsa rsa2048, rsa3072, rsa4096, rsa6144, rsa8192;

static ccrsa_full_ctx_t rsa_full(struct rsa *rsa)
{
    return (ccrsa_full_ctx_t)(void *)rsa->key;
}

static void rsa_sign(struct rsa *rsa)
{
    size_t size = sizeof(rsa->signature);

    NEED(ccrsa_sign_pkcs1v15(rsa_full(rsa), ccsha256_di()->oid, DIGEST_SIZE, digest, &size,
                             rsa->signature) == 0 &&
         size == rsa->size);
}

static void rsa_verify(struct rsa *rsa)
{
    bool valid = false;

    NEED(ccrsa_verify_pkcs1v15(ccrsa_ctx_public(rsa_full(rsa)), ccsha256_di()->oid, DIGEST_SIZE,
                               digest, rsa->size, rsa->signature, &valid) == 0 &&
         valid);
}

#if defined(BENCH_OPENSSL)
static void ref_rsa_sign(struct rsa *rsa)
{
    unsigned size = 0;

    NEED(RSA_sign(NID_sha256, digest, DIGEST_SIZE, rsa->signature, &size, rsa->ref) == 1 &&
         size == rsa->size);
}

static void ref_rsa_verify(struct rsa *rsa)
{
    NEED(RSA_verify(NID_sha256, digest, DIGEST_SIZE, rsa->signature, (unsigned)rsa->size,
                    rsa->ref) == 1);
}

static RSA *ref_rsa_key(size_t len, const uint8_t *p, const uint8_t *q)
{
    BN_CTX *ctx = BN_CTX_new();
    BIGNUM *bp = BN_bin2bn(p, (int)len, NULL), *bq = BN_bin2bn(q, (int)len, NULL);
    BIGNUM *e = BN_bin2bn(f4, sizeof(f4), NULL), *n = BN_new(), *d = BN_new();
    BIGNUM *dp = BN_new(), *dq = BN_new(), *qinv = BN_new();
    BIGNUM *p1 = BN_dup(bp), *q1 = BN_dup(bq), *phi = BN_new();
    RSA *rsa = RSA_new();

    BN_sub_word(p1, 1);
    BN_sub_word(q1, 1);
    BN_mul(n, bp, bq, ctx);
    BN_mul(phi, p1, q1, ctx);
    BN_mod_inverse(d, e, phi, ctx);
    BN_mod(dp, d, p1, ctx);
    BN_mod(dq, d, q1, ctx);
    BN_mod_inverse(qinv, bq, bp, ctx);
    NEED(RSA_set0_key(rsa, n, e, d) == 1 && RSA_set0_factors(rsa, bp, bq) == 1 &&
         RSA_set0_crt_params(rsa, dp, dq, qinv) == 1);
    BN_free(p1);
    BN_free(q1);
    BN_free(phi);
    BN_CTX_free(ctx);
    return rsa;
}
#endif

static void rsa_setup(struct rsa *rsa, size_t len, const uint8_t *p, const uint8_t *q)
{
    rsa->size = 2 * len;
    ccrsa_ctx_n(rsa_full(rsa)) = ccn_nof_size(rsa->size);
    NEED(ccrsa_make_priv(rsa_full(rsa), sizeof(f4), f4, len, p, len, q) == 0);
#if defined(BENCH_OPENSSL)
    rsa->ref = ref_rsa_key(len, p, q);
    /* Each takes what the other signed. */
    ref_rsa_sign(rsa);
    rsa_verify(rsa);
    rsa_sign(rsa);
    ref_rsa_verify(rsa);
#endif
    rsa_sign(rsa);
    rsa_verify(rsa);
}

/* ---- curves -------------------------------------------------------------- */

struct curve {
    cc_unit key[ccec_full_ctx_size(66) / sizeof(cc_unit)];
    uint8_t signature[160];
    size_t signature_size;
#if defined(BENCH_OPENSSL)
    EC_KEY *ref;
#endif
};
static struct curve p192, p224, p256, p384, p521;

static ccec_full_ctx_t ec_full(struct curve *curve)
{
    return (ccec_full_ctx_t)(void *)curve->key;
}

static void ec_generate(struct curve *curve)
{
    const ccec_const_cp_t cp = ccec_ctx_cp(ec_full(curve));
    struct curve other;

    NEED(ccec_generate_key(cp, rng, ec_full(&other)) == 0);
}

static void ec_sign(struct curve *curve)
{
    curve->signature_size = sizeof(curve->signature);
    NEED(ccec_sign(ec_full(curve), DIGEST_SIZE, digest, &curve->signature_size, curve->signature,
                   rng) == 0);
}

static void ec_verify(struct curve *curve)
{
    bool valid = false;

    NEED(ccec_verify(ccec_ctx_public(ec_full(curve)), DIGEST_SIZE, digest, curve->signature_size,
                     curve->signature, &valid) == 0 &&
         valid);
}

static void ec_agree(struct curve *curve)
{
    uint8_t secret[66];
    size_t size = sizeof(secret);

    NEED(ccecdh_compute_shared_secret(ec_full(curve), ccec_ctx_public(ec_full(curve)), &size,
                                      secret, rng) == 0);
}

#if defined(BENCH_OPENSSL)
static void ref_ec_generate(struct curve *curve)
{
    EC_KEY *key = EC_KEY_new();

    NEED(EC_KEY_set_group(key, EC_KEY_get0_group(curve->ref)) == 1 &&
         EC_KEY_generate_key(key) == 1);
    EC_KEY_free(key);
}

static void ref_ec_sign(struct curve *curve)
{
    unsigned size = 0;

    NEED(ECDSA_sign(0, digest, DIGEST_SIZE, curve->signature, &size, curve->ref) == 1);
    curve->signature_size = size;
}

static void ref_ec_verify(struct curve *curve)
{
    NEED(ECDSA_verify(0, digest, DIGEST_SIZE, curve->signature, (int)curve->signature_size,
                      curve->ref) == 1);
}

static void ref_ec_agree(struct curve *curve)
{
    uint8_t secret[66];

    NEED(ECDH_compute_key(secret, sizeof(secret), EC_KEY_get0_public_key(curve->ref), curve->ref,
                          NULL) > 0);
}
#endif

static void ec_setup(struct curve *curve, size_t bits, int nid)
{
    NEED(ccec_generate_key(ccec_get_cp(bits), rng, ec_full(curve)) == 0);
#if defined(BENCH_OPENSSL)
    {
        const size_t len = (bits + 7) / 8;
        uint8_t file[1 + 3 * 66];
        BIGNUM *d;

        /* The same key, so that each takes what the other signed. */
        curve->ref = EC_KEY_new_by_curve_name(nid);
        ccec_x963_export(1, file, ec_full(curve));
        d = BN_bin2bn(file + 1 + 2 * len, (int)len, NULL);
        NEED(EC_KEY_oct2key(curve->ref, file, 1 + 2 * len, NULL) == 1 &&
             EC_KEY_set_private_key(curve->ref, d) == 1);
        BN_free(d);
        ref_ec_sign(curve);
        ec_verify(curve);
        ec_sign(curve);
        ref_ec_verify(curve);
    }
#else
    (void)nid;
#endif
    ec_sign(curve);
    ec_verify(curve);
}

/* ---- Diffie-Hellman ------------------------------------------------------ */

static cc_unit dh_key[ccdh_full_ctx_size(192) / sizeof(cc_unit)];

static void dh_generate(void)
{
    NEED(ccdh_generate_key(ccdh_gp_rfc3526group05(), rng, (ccdh_full_ctx_t)(void *)dh_key) == 0);
}

static void dh_agree(void)
{
    const ccdh_full_ctx_t key = (ccdh_full_ctx_t)(void *)dh_key;
    uint8_t secret[192];
    size_t size = sizeof(secret);

    NEED(ccdh_compute_shared_secret(key, ccdh_ctx_public(key), &size, secret, rng) == 0);
}

#if defined(BENCH_OPENSSL)
static DH *ref_dh;

static DH *ref_dh_new(void)
{
    DH *dh = DH_new();
    BIGNUM *two = BN_new();

    BN_set_word(two, 2);
    NEED(DH_set0_pqg(dh, BN_get_rfc3526_prime_1536(NULL), NULL, two) == 1 &&
         DH_set_length(dh, DH_EXPONENT_BITS) == 1);
    return dh;
}

static void ref_dh_generate(void)
{
    DH *dh = ref_dh_new();

    NEED(DH_generate_key(dh) == 1);
    DH_free(dh);
}

static void ref_dh_agree(void)
{
    uint8_t secret[192];

    NEED(DH_compute_key(secret, DH_get0_pub_key(ref_dh), ref_dh) > 0);
}
#endif

/* ---- the table ----------------------------------------------------------- */

#if defined(BENCH_OPENSSL)
#define OPERATION(_key_, _operation_)                                                              \
    static void _key_##_##_operation_(void)                                                        \
    {                                                                                              \
        _operation_(&_key_);                                                                       \
    }                                                                                              \
    static void ref_##_key_##_##_operation_(void)                                                  \
    {                                                                                              \
        ref_##_operation_(&_key_);                                                                 \
    }
#else
#define OPERATION(_key_, _operation_)                                                              \
    static void _key_##_##_operation_(void)                                                        \
    {                                                                                              \
        _operation_(&_key_);                                                                       \
    }
#endif
#define RSA_OPERATIONS(_key_) OPERATION(_key_, rsa_sign) OPERATION(_key_, rsa_verify)
#define EC_OPERATIONS(_key_)                                                                       \
    OPERATION(_key_, ec_generate)                                                                  \
    OPERATION(_key_, ec_sign)                                                                      \
    OPERATION(_key_, ec_verify)                                                                    \
    OPERATION(_key_, ec_agree)

RSA_OPERATIONS(rsa2048)
RSA_OPERATIONS(rsa3072)
RSA_OPERATIONS(rsa4096)
RSA_OPERATIONS(rsa6144)
RSA_OPERATIONS(rsa8192)
EC_OPERATIONS(p192)
EC_OPERATIONS(p224)
EC_OPERATIONS(p256)
EC_OPERATIONS(p384)
EC_OPERATIONS(p521)

/* clang-format off */
#define ROW(_name_, _f_)                                                                           \
    {                                                                                              \
        _name_, _f_, BENCH_REF(ref_##_f_), 0                                                       \
    }
/* clang-format on */
#define RSA_ROWS(_name_, _key_)                                                                    \
    ROW(_name_ " sign", _key_##_rsa_sign), ROW(_name_ " verify", _key_##_rsa_verify)
#define EC_ROWS(_name_, _key_)                                                                     \
    ROW(_name_ " generate", _key_##_ec_generate), ROW(_name_ " sign", _key_##_ec_sign),            \
        ROW(_name_ " verify", _key_##_ec_verify), ROW(_name_ " agree", _key_##_ec_agree)

const struct bench_row *public_key_rows(size_t *count)
{
    static const uint8_t entropy[48] = "the same numbers in every run of the bench";
    static const struct bench_row rows[] = {
        RSA_ROWS("RSA-2048", rsa2048),
        RSA_ROWS("RSA-3072", rsa3072),
        RSA_ROWS("RSA-4096", rsa4096),
        RSA_ROWS("RSA-6144", rsa6144),
        RSA_ROWS("RSA-8192", rsa8192),
        EC_ROWS("P-192", p192),
        EC_ROWS("P-224", p224),
        EC_ROWS("P-256", p256),
        EC_ROWS("P-384", p384),
        EC_ROWS("P-521", p521),
        ROW("DH group 5 generate", dh_generate),
        ROW("DH group 5 agree", dh_agree),
    };

    NEED(ccrng_seed(sizeof(entropy), entropy, 0, NULL, 0, NULL) == 0);
    rng = ccrng(NULL);
    rsa_setup(&rsa2048, sizeof(rsa2048_p), rsa2048_p, rsa2048_q);
    rsa_setup(&rsa3072, sizeof(rsa3072_p), rsa3072_p, rsa3072_q);
    rsa_setup(&rsa4096, sizeof(rsa4096_p), rsa4096_p, rsa4096_q);
    rsa_setup(&rsa6144, sizeof(p_6144), p_6144, q_6144);
    rsa_setup(&rsa8192, sizeof(p_8192), p_8192, q_8192);
#if defined(BENCH_OPENSSL)
    ec_setup(&p192, 192, NID_X9_62_prime192v1);
    ec_setup(&p224, 224, NID_secp224r1);
    ec_setup(&p256, 256, NID_X9_62_prime256v1);
    ec_setup(&p384, 384, NID_secp384r1);
    ec_setup(&p521, 521, NID_secp521r1);
    ref_dh = ref_dh_new();
    NEED(DH_generate_key(ref_dh) == 1);
#else
    ec_setup(&p192, 192, 0);
    ec_setup(&p224, 224, 0);
    ec_setup(&p256, 256, 0);
    ec_setup(&p384, 384, 0);
    ec_setup(&p521, 521, 0);
#endif
    dh_generate();
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        rows[i].body();
        if (rows[i].ref != NULL) {
            rows[i].ref();
        }
    }
    *count = sizeof(rows) / sizeof(rows[0]);
    return rows;
}

bool public_key_rows_worked(void)
{
    return !wrong;
}
