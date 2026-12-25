/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSASSA-PKCS1-v1_5 verification (RFC 8017 §8.2.2 and §9.2). The signature is
 * raised to the public exponent with ccbn_mod_exp() and the recovered encoded
 * message is compared, in constant time, against the expected 0x00 0x01
 * FF..FF 0x00 DigestInfo encoding built here. No branch looks at the
 * recovered bytes before that comparison.
 */

#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccrsa.h>
#include <corecrypto/ccsha.h>

#include <corecrypto/ccmem.h>

#include "bn_priv.h"

static const uint8_t digest_info_sha256[] = {
    0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
    0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20,
};

static const uint8_t digest_info_sha1[] = {
    0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14,
};

int ccrsa_pub_ctx_init(struct ccrsa_pub_ctx *ctx, size_t modulus_bits, const uint8_t *modulus,
                       const uint8_t *exponent, size_t exponent_len)
{
    size_t modulus_len;

    if (ctx == NULL || modulus == NULL || exponent == NULL) {
        return -1;
    }
    if (modulus_bits == 0 || modulus_bits > CCRSA_MAX_MODULUS_BITS) {
        return -1;
    }
    if (exponent_len == 0 || exponent_len > CCRSA_MAX_EXPONENT_BYTES) {
        return -1;
    }
    modulus_len = (modulus_bits + 7) / 8;

    memset(ctx, 0, sizeof(*ctx));
    ctx->modulus_bits = modulus_bits;
    ctx->modulus_len = modulus_len;
    ctx->exponent_len = exponent_len;
    memcpy(ctx->modulus, modulus, modulus_len);
    memcpy(ctx->exponent, exponent, exponent_len);
    return 0;
}

/* Copies `in_len` big-endian bytes into the low end of `nwords` words. */
static void bytes_to_be_words(const uint8_t *in, size_t in_len, uint32_t *out, size_t nwords)
{
    size_t padded = nwords * 4;

    for (size_t i = 0; i < nwords; i++) {
        out[i] = 0;
    }
    for (size_t i = 0; i < in_len; i++) {
        size_t idx = padded - in_len + i;
        unsigned shift = (unsigned)(3 - (idx % 4)) * 8u;
        out[idx / 4] |= (uint32_t)in[i] << shift;
    }
}

/* Writes the low `out_len` bytes of `nwords` big-endian words. */
static void be_words_to_bytes(const uint32_t *in, size_t nwords, size_t out_len, uint8_t *out)
{
    size_t padded = nwords * 4;

    for (size_t i = 0; i < out_len; i++) {
        size_t idx = padded - out_len + i;
        unsigned shift = (unsigned)(3 - (idx % 4)) * 8u;
        out[i] = (uint8_t)(in[idx / 4] >> shift);
    }
}

int ccrsa_verify_pkcs1v15(const struct ccrsa_pub_ctx *ctx, const struct ccdigest_info *di,
                          const uint8_t *expected_digest, size_t sig_len, const uint8_t *sig)
{
    const uint8_t *prefix;
    size_t prefix_len;
    size_t digest_len;
    size_t t_len;
    size_t ps_len;
    size_t nwords;
    size_t modulus_len;
    uint32_t n[CCRSA_MAX_MODULUS_WORDS];
    uint32_t s[CCRSA_MAX_MODULUS_WORDS];
    uint32_t e[CCRSA_MAX_MODULUS_WORDS];
    uint32_t m[CCRSA_MAX_MODULUS_WORDS];
    uint8_t recovered[CCRSA_MAX_MODULUS_BYTES];
    uint8_t expected[CCRSA_MAX_MODULUS_BYTES];

    if (ctx == NULL || di == NULL || expected_digest == NULL || sig == NULL) {
        return -1;
    }
    modulus_len = ctx->modulus_len;
    if (modulus_len == 0 || modulus_len > CCRSA_MAX_MODULUS_BYTES) {
        return -1;
    }

    if (di == ccsha256_di()) {
        prefix = digest_info_sha256;
        prefix_len = sizeof(digest_info_sha256);
    }
    else if (di == cckeckext_sha1_di()) {
        prefix = digest_info_sha1;
        prefix_len = sizeof(digest_info_sha1);
    }
    else {
        return -1;
    }
    digest_len = di->output_size;
    t_len = prefix_len + digest_len;
    if (modulus_len < t_len + 3) {
        return -1;
    }
    ps_len = modulus_len - t_len - 3;
    if (ps_len < 8) {
        return -1;
    }

    /* A signature of the wrong length is not a valid ciphertext. */
    if (sig_len != modulus_len) {
        return -1;
    }
    /* s must be a proper residue: s >= n (same byte length) is rejected. */
    if (memcmp(sig, ctx->modulus, modulus_len) >= 0) {
        return -1;
    }

    nwords = (modulus_len + 3) / 4;
    bytes_to_be_words(ctx->modulus, modulus_len, n, nwords);
    bytes_to_be_words(ctx->exponent, ctx->exponent_len, e, nwords);
    bytes_to_be_words(sig, sig_len, s, nwords);

    if (ccbn_mod_exp_public(m, s, e, n, nwords) != 0) {
        return -1;
    }
    be_words_to_bytes(m, nwords, modulus_len, recovered);

    /* EM = 0x00 0x01 PS 0x00 DigestInfo; PS is at least 8 bytes of 0xFF. */
    expected[0] = 0x00;
    expected[1] = 0x01;
    memset(expected + 2, 0xff, ps_len);
    expected[2 + ps_len] = 0x00;
    memcpy(expected + 3 + ps_len, prefix, prefix_len);
    memcpy(expected + 3 + ps_len + prefix_len, expected_digest, digest_len);

    if (cc_cmp_safe(modulus_len, expected, recovered) != 0) {
        return -1;
    }
    return 0;
}
