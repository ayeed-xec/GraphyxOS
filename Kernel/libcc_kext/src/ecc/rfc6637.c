/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RFC 6637: ECDH for OpenPGP (sections 6 to 8). A wrapped key is
 *
 *     the bits of the point as two bytes, 04, x, y       ephemeral key, an MPI
 *     one byte of length, AES-Wrap(KEK, m)
 *     m = algorithm, session key, sum of its bytes as two bytes, padding
 *
 * where the KEK is the start of Hash(00 00 00 01, x of the shared point, Param).
 */

#include "curve.h"

#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha2.h>
#include <corecrypto/ccwrap.h>

#define PARAM_ECDH 18
#define MAX_KEK_BYTES 32
#define WRAP_BYTES 8  /* what AES key wrap adds, and its unit */
#define MIN_PLAIN 16  /* the least it takes */
#define MAX_PLAIN 240 /* with those eight, the most that one byte of length says */

struct ccec_rfc6637_curve {
    size_t bits;
    uint8_t oid[9]; /* length first, no tag */
};

struct kdf {
    const struct ccdigest_info *(*di)(void);
    uint8_t hash_id;
    uint8_t kek_id;
    uint8_t kek_len;
};
struct ccec_rfc6637_wrap {
    struct kdf kdf;
};
struct ccec_rfc6637_unwrap {
    struct kdf kdf;
};

const struct ccec_rfc6637_curve ccec_rfc6637_dh_curve_p256 = {
    256, {8, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07}};
const struct ccec_rfc6637_curve ccec_rfc6637_dh_curve_p521 = {521,
                                                              {5, 0x2b, 0x81, 0x04, 0x00, 0x23}};

/* RFC 4880 section 9.4 and 9.2: SHA-256 is 8, SHA-512 10; AES-128 7, AES-256 9. */
/* clang-format off */
#define KDF_SHA256_AES128                                                                          \
    {                                                                                              \
        ccsha256_di, 8, 7, 16                                                                      \
    }
#define KDF_SHA512_AES256                                                                          \
    {                                                                                              \
        ccsha512_di, 10, 9, 32                                                                     \
    }
/* clang-format on */
const struct ccec_rfc6637_wrap ccec_rfc6637_wrap_sha256_kek_aes128 = {KDF_SHA256_AES128};
const struct ccec_rfc6637_wrap ccec_rfc6637_wrap_sha512_kek_aes256 = {KDF_SHA512_AES256};
const struct ccec_rfc6637_unwrap ccec_rfc6637_unwrap_sha256_kek_aes128 = {KDF_SHA256_AES128};
const struct ccec_rfc6637_unwrap ccec_rfc6637_unwrap_sha512_kek_aes256 = {KDF_SHA512_AES256};

/* Section 7. */
static int derive_kek(ccec_full_ctx_t own, ccec_pub_ctx_t other,
                      const struct ccec_rfc6637_curve *curve, const struct kdf *kdf,
                      const uint8_t *fingerprint, uint8_t *kek)
{
    static const uint8_t counter[4] = {0, 0, 0, 1};
    static const char sender[] = "Anonymous Sender    ";
    const uint8_t kinds[5] = {PARAM_ECDH, 3, 1, kdf->hash_id, kdf->kek_id};
    const struct ccdigest_info *di = kdf->di();
    uint8_t z[CURVE_MAX_BYTES];
    uint8_t digest[CCK_MAX_DIGEST_OUTPUT];
    size_t z_len = sizeof(z);
    ccdigest_di_decl(di, ctx);
    const int status = ccecdh_compute_shared_secret(own, other, &z_len, z, NULL);

    if (status == CCERR_OK) {
        ccdigest_init(di, ctx);
        ccdigest_update(di, ctx, sizeof(counter), counter);
        ccdigest_update(di, ctx, z_len, z);
        ccdigest_update(di, ctx, (size_t)curve->oid[0] + 1, curve->oid);
        ccdigest_update(di, ctx, sizeof(kinds), kinds);
        ccdigest_update(di, ctx, sizeof(sender) - 1, sender);
        ccdigest_update(di, ctx, CCEC_RFC6637_FINGERPRINT_NBYTES, fingerprint);
        ccdigest_final(di, ctx, digest);
        memcpy(kek, digest, kdf->kek_len);
    }
    ccdigest_di_clear(di, ctx);
    cc_clear(sizeof(z), z);
    cc_clear(sizeof(digest), digest);
    return status;
}

/* Algorithm, key, sum and one to eight bytes of padding. */
static size_t plain_size(size_t key_len)
{
    const size_t len = key_len > MAX_PLAIN ? 0 : (key_len + 3) / WRAP_BYTES * WRAP_BYTES + 8;

    return len < MIN_PLAIN || len > MAX_PLAIN ? 0 : len;
}

static unsigned sum_of(size_t len, const uint8_t *key)
{
    unsigned sum = 0;

    for (size_t i = 0; i < len; i++) {
        sum += key[i];
    }
    return sum;
}

size_t ccec_rfc6637_wrap_key_size(ccec_pub_ctx_t public_key, unsigned long flags, size_t key_len)
{
    const size_t plain = plain_size(key_len);
    size_t bits;

    if (public_key == NULL || ccec_ctx_cp(public_key) == NULL || flags != 0 || plain == 0) {
        return 0;
    }
    bits = ccec_ctx_cp(public_key)->bits;
    if (bits != ccec_rfc6637_dh_curve_p256.bits && bits != ccec_rfc6637_dh_curve_p521.bits) {
        return 0;
    }
    return 2 + ccec_export_pub_size(public_key) + 1 + plain + WRAP_BYTES;
}

int ccec_rfc6637_wrap_key(ccec_pub_ctx_t public_key, void *wrapped_key, unsigned long flags,
                          uint8_t symm_alg_id, size_t key_len, const void *key,
                          const struct ccec_rfc6637_curve *curve,
                          const struct ccec_rfc6637_wrap *wrap, const uint8_t *fingerprint,
                          struct ccrng_state *rng)
{
    const size_t plain = plain_size(key_len);
    uint8_t m[MAX_PLAIN];
    uint8_t kek[MAX_KEK_BYTES];
    uint8_t *out = wrapped_key;
    ccec_const_cp_t cp;
    int status;

    if (ccec_rfc6637_wrap_key_size(public_key, flags, key_len) == 0 || out == NULL || key == NULL ||
        curve == NULL || wrap == NULL || fingerprint == NULL) {
        return CCERR_PARAMETER;
    }
    cp = ccec_ctx_cp(public_key);
    if (cp->bits != curve->bits) {
        return CCERR_PARAMETER;
    }
    {
        ccec_full_ctx_decl_cp(cp, ephemeral);
        const size_t point = ccec_export_pub_size(public_key);
        /* The first byte of the point is 4, which has three bits. */
        const size_t point_bits = 8 * (point - 1) + 3;

        status = ccec_generate_key(cp, rng, ephemeral);
        if (status == CCERR_OK) {
            status = derive_kek(ephemeral, public_key, curve, &wrap->kdf, fingerprint, kek);
        }
        if (status == CCERR_OK) {
            const unsigned sum = sum_of(key_len, key);

            m[0] = symm_alg_id;
            memcpy(m + 1, key, key_len);
            m[key_len + 1] = (uint8_t)(sum >> 8);
            m[key_len + 2] = (uint8_t)sum;
            memset(m + key_len + 3, (int)(plain - key_len - 3), plain - key_len - 3);

            out[0] = (uint8_t)(point_bits >> 8);
            out[1] = (uint8_t)point_bits;
            (void)ccec_export_pub(ccec_ctx_public(ephemeral), out + 2);
            out += 2 + point;
            out[0] = (uint8_t)(plain + WRAP_BYTES);
            status = cckw_wrap(wrap->kdf.kek_len, kek, plain, m, out + 1) == 0 ? CCERR_OK
                                                                               : CCERR_INTERNAL;
        }
        cc_clear(ccec_full_ctx_size(ccec_ccn_size(cp)), ephemeral);
    }
    cc_clear(sizeof(m), m);
    cc_clear(sizeof(kek), kek);
    return status;
}

/* The length of the session key in m, or 0 when sum or padding are wrong. m is
   authentic by now, so nobody learns from the time what they did not write. */
static size_t check_plain(size_t plain, const uint8_t *m)
{
    const size_t padding = m[plain - 1];
    size_t key_len;
    unsigned sum;

    if (padding == 0 || padding + 3 >= plain) {
        return 0;
    }
    for (size_t i = plain - padding; i < plain; i++) {
        if (m[i] != padding) {
            return 0;
        }
    }
    key_len = plain - padding - 3;
    sum = sum_of(key_len, m + 1);
    return m[key_len + 1] == (uint8_t)(sum >> 8) && m[key_len + 2] == (uint8_t)sum ? key_len : 0;
}

int ccec_rfc6637_unwrap_key(ccec_full_ctx_t private_key, size_t *key_len, void *key,
                            unsigned long flags, uint8_t *symm_alg_id,
                            const struct ccec_rfc6637_curve *curve,
                            const struct ccec_rfc6637_unwrap *unwrap, const uint8_t *fingerprint,
                            size_t wrapped_key_len, const void *wrapped_key)
{
    /* cckw_unwrap() writes as much as it reads before it cuts eight bytes. */
    uint8_t m[MAX_PLAIN + WRAP_BYTES];
    uint8_t kek[MAX_KEK_BYTES];
    const uint8_t *in = wrapped_key;
    ccec_const_cp_t cp;
    int status = CCERR_INTEGRITY;

    if (private_key == NULL || ccec_ctx_cp(private_key) == NULL || key_len == NULL || key == NULL ||
        flags != 0 || symm_alg_id == NULL || curve == NULL || unwrap == NULL ||
        fingerprint == NULL || in == NULL || ccec_ctx_cp(private_key)->bits != curve->bits) {
        return CCERR_PARAMETER;
    }
    cp = ccec_ctx_cp(private_key);
    {
        ccec_pub_ctx_decl_cp(cp, ephemeral);
        const size_t point = ccec_export_pub_size(ccec_ctx_public(private_key));
        const size_t point_bits = 8 * (point - 1) + 3;
        const size_t before = 2 + point + 1;
        const size_t left = wrapped_key_len > before ? wrapped_key_len - before : 0;
        const size_t plain = left - WRAP_BYTES;
        size_t len = 0;

        if (left < MIN_PLAIN + WRAP_BYTES || left > MAX_PLAIN + WRAP_BYTES ||
            left % WRAP_BYTES != 0 || in[before - 1] != left || in[0] != point_bits >> 8 ||
            in[1] != (point_bits & 0xff) || ccec_import_pub(cp, point, in + 2, ephemeral) != 0) {
            return CCERR_INTEGRITY;
        }
        if (derive_kek(private_key, ephemeral, curve, &unwrap->kdf, fingerprint, kek) == 0 &&
            cckw_unwrap(unwrap->kdf.kek_len, kek, left, in + before, m) == 0) {
            cc_declassify(plain, m);
            len = check_plain(plain, m);
        }
        if (len != 0 && len <= *key_len) {
            *symm_alg_id = m[0];
            memcpy(key, m + 1, len);
            *key_len = len;
            status = CCERR_OK;
        }
    }
    cc_clear(sizeof(m), m);
    cc_clear(sizeof(kek), kek);
    return status;
}
