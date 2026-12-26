/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA signing (RFC 8017): EMSA-PKCS1-v1_5 (§9.2) and EMSA-PSS (§9.1), with
 * MGF1 (§B.2.1), over the fixed-width bignum in src/rsa/bn.c. The private
 * operation uses the CRT when p, q, dP, dQ and qInv are available and plain
 * m^d mod n otherwise. Everything is stack storage; no allocation, no I/O.
 */

#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccrsa_sign.h>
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

static int rsa_digest_supported(const struct ccdigest_info *di)
{
    return di == ccsha256_di() || di == cckeckext_sha1_di() ? 0 : -1;
}

static int rsa_digest_prefix(const struct ccdigest_info *di, const uint8_t **prefix,
                             size_t *prefix_len)
{
    if (di == ccsha256_di()) {
        *prefix = digest_info_sha256;
        *prefix_len = sizeof(digest_info_sha256);
        return 0;
    }
    if (di == cckeckext_sha1_di()) {
        *prefix = digest_info_sha1;
        *prefix_len = sizeof(digest_info_sha1);
        return 0;
    }
    return -1;
}

/* Copies `in_len` big-endian bytes into the low end of `nwords` words. */
static void be_words_from_bytes(const uint8_t *in, size_t in_len, uint32_t *out, size_t nwords)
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

static uint32_t bn_borrow_be(const uint32_t *a, const uint32_t *b, size_t n)
{
    uint64_t borrow = 0;

    for (size_t i = n; i-- > 0;) {
        uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;
        borrow = (d >> 63) & 1u;
    }
    return (uint32_t)borrow;
}

/* a -= (b & mask), word by word; the final borrow is dropped. */
static void bn_sub_mask_be(uint32_t *a, const uint32_t *b, size_t n, uint32_t mask)
{
    uint64_t borrow = 0;

    for (size_t i = n; i-- > 0;) {
        uint64_t d = (uint64_t)a[i] - ((uint64_t)b[i] & mask) - borrow;
        a[i] = (uint32_t)d;
        borrow = (d >> 63) & 1u;
    }
}

/* r -= m when `force` is set or r >= m; `force` is a carry out of a word. */
static void bn_reduce_once_be(uint32_t *r, const uint32_t *m, size_t n, uint32_t force)
{
    uint32_t borrow = bn_borrow_be(r, m, n);
    uint32_t mask = 0u - ((force & 1u) | (borrow ^ 1u));

    bn_sub_mask_be(r, m, n, mask);
}

/* r = (r << 1) + bit mod m for r < m. The carry out of the shift and the
 * borrow out of the subtraction are both one word and cancel each other. */
static void bn_shift_add_bit_mod(uint32_t *r, const uint32_t *m, size_t n, uint32_t bit)
{
    uint32_t carry = bit & 1u;

    for (size_t i = n; i-- > 0;) {
        uint32_t next = r[i] >> 31;
        r[i] = (uint32_t)(r[i] << 1) | carry;
        carry = next;
    }
    bn_reduce_once_be(r, m, n, carry);
}

/* out = src mod m, bit by bit from the top of `src`. */
static void bn_mod_be(uint32_t *out, const uint32_t *src, size_t srcn, const uint32_t *m, size_t mn)
{
    for (size_t i = 0; i < mn; i++) {
        out[i] = 0;
    }
    for (size_t bit = srcn * 32u; bit-- > 0;) {
        uint32_t v = (src[srcn - 1 - bit / 32u] >> (bit % 32u)) & 1u;
        bn_shift_add_bit_mod(out, m, mn, v);
    }
}

/* r = r + (a & mask) mod m for r, a < m. */
static void bn_add_mod_be_masked(uint32_t *r, const uint32_t *a, const uint32_t *m, size_t n,
                                 uint32_t mask)
{
    uint32_t carry = 0;

    for (size_t i = n; i-- > 0;) {
        uint64_t s = (uint64_t)r[i] + ((uint64_t)a[i] & mask) + carry;
        r[i] = (uint32_t)s;
        carry = (uint32_t)(s >> 32);
    }
    bn_reduce_once_be(r, m, n, carry);
}

/* diff = a - b mod m for a, b < m. */
static void bn_sub_mod_be(uint32_t *diff, const uint32_t *a, const uint32_t *b, const uint32_t *m,
                          size_t n)
{
    uint64_t borrow = 0;

    for (size_t i = n; i-- > 0;) {
        uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;
        diff[i] = (uint32_t)d;
        borrow = (d >> 63) & 1u;
    }
    uint64_t addend = 0u - (uint32_t)borrow;
    uint32_t carry = 0;
    for (size_t i = n; i-- > 0;) {
        uint64_t s = (uint64_t)diff[i] + ((uint64_t)m[i] & addend) + carry;
        diff[i] = (uint32_t)s;
        carry = (uint32_t)(s >> 32);
    }
}

/* out = a*b mod m, by MSB-first double-and-add over the bits of b. */
static void bn_mulmod_be(uint32_t *out, const uint32_t *a, const uint32_t *b, const uint32_t *m,
                         size_t n)
{
    for (size_t i = 0; i < n; i++) {
        out[i] = 0;
    }
    for (size_t bit = n * 32u; bit-- > 0;) {
        uint32_t v = (b[n - 1 - bit / 32u] >> (bit % 32u)) & 1u;
        bn_shift_add_bit_mod(out, m, n, 0);
        bn_add_mod_be_masked(out, a, m, n, 0u - v);
    }
}

/* out = a*b as an `outn`-word big-endian product; outn == an + bn. */
static void bn_mul_be(uint32_t *out, size_t outn, const uint32_t *a, size_t an, const uint32_t *b,
                      size_t bn)
{
    for (size_t i = 0; i < outn; i++) {
        out[i] = 0;
    }
    for (size_t i = an; i-- > 0;) {
        uint64_t carry = 0;
        for (size_t j = bn; j-- > 0;) {
            size_t pos = (an - 1 - i) + (bn - 1 - j);
            uint64_t acc = (uint64_t)a[i] * (uint64_t)b[j] + (uint64_t)out[outn - 1 - pos] + carry;
            out[outn - 1 - pos] = (uint32_t)acc;
            carry = acc >> 32;
        }
        for (size_t pos = (an - 1 - i) + bn; pos < outn; pos++) {
            uint64_t acc = (uint64_t)out[outn - 1 - pos] + carry;
            out[outn - 1 - pos] = (uint32_t)acc;
            carry = acc >> 32;
        }
    }
}

/* out += a, both big-endian, `a` right-aligned in `out`. */
static void bn_add_low_be(uint32_t *out, size_t outn, const uint32_t *a, size_t an)
{
    uint64_t carry = 0;
    size_t pos = outn;

    for (size_t k = an; k-- > 0;) {
        pos--;
        uint64_t s = (uint64_t)out[pos] + (uint64_t)a[k] + carry;
        out[pos] = (uint32_t)s;
        carry = s >> 32;
    }
    for (; pos > 0; pos--) {
        uint64_t s = (uint64_t)out[pos - 1] + carry;
        out[pos - 1] = (uint32_t)s;
        carry = s >> 32;
    }
}

/* The private operation: sig = em^d mod n, through the CRT when it is set. */
static int rsa_priv_power(const struct ccrsa_priv_ctx *ctx, const uint8_t *em, uint8_t *sig)
{
    size_t nwords = (ctx->modulus_len + 3) / 4;
    size_t pwords = (ctx->p_len + 3) / 4;
    size_t qwords = (ctx->q_len + 3) / 4;
    size_t prodn = pwords + qwords;
    uint32_t n[CCRSA_MAX_MODULUS_WORDS];
    uint32_t d[CCRSA_MAX_MODULUS_WORDS];
    uint32_t emw[CCRSA_MAX_MODULUS_WORDS];
    uint32_t outw[CCRSA_MAX_MODULUS_WORDS];
    uint32_t p[CCRSA_MAX_MODULUS_WORDS];
    uint32_t q[CCRSA_MAX_MODULUS_WORDS];
    uint32_t dp[CCRSA_MAX_MODULUS_WORDS];
    uint32_t dq[CCRSA_MAX_MODULUS_WORDS];
    uint32_t qinv[CCRSA_MAX_MODULUS_WORDS];
    uint32_t m1[CCRSA_MAX_MODULUS_WORDS];
    uint32_t m2[CCRSA_MAX_MODULUS_WORDS];
    uint32_t m2p[CCRSA_MAX_MODULUS_WORDS];
    uint32_t diff[CCRSA_MAX_MODULUS_WORDS];
    uint32_t h[CCRSA_MAX_MODULUS_WORDS];
    uint32_t prod[CCRSA_MAX_MODULUS_WORDS];
    int rc = -1;

    if (nwords == 0 || nwords > CCRSA_MAX_MODULUS_WORDS) {
        return -1;
    }
    be_words_from_bytes(ctx->modulus, ctx->modulus_len, n, nwords);
    be_words_from_bytes(em, ctx->modulus_len, emw, nwords);

    if (!ctx->has_crt) {
        be_words_from_bytes(ctx->d, ctx->d_len, d, nwords);
        if (ccbn_mod_exp(outw, emw, d, n, nwords) == 0) {
            be_words_to_bytes(outw, nwords, ctx->modulus_len, sig);
            rc = 0;
        }
        cc_clear(sizeof(d), d);
        cc_clear(sizeof(emw), emw);
        cc_clear(sizeof(outw), outw);
        return rc;
    }

    if (pwords == 0 || qwords == 0 || prodn > CCRSA_MAX_MODULUS_WORDS) {
        cc_clear(sizeof(emw), emw);
        return -1;
    }
    be_words_from_bytes(ctx->p, ctx->p_len, p, pwords);
    be_words_from_bytes(ctx->q, ctx->q_len, q, qwords);
    be_words_from_bytes(ctx->dp, ctx->dp_len, dp, pwords);
    be_words_from_bytes(ctx->dq, ctx->dq_len, dq, qwords);
    be_words_from_bytes(ctx->qinv, ctx->qinv_len, qinv, pwords);

    bn_mod_be(m1, emw, nwords, p, pwords);
    bn_mod_be(m2, emw, nwords, q, qwords);
    if (ccbn_mod_exp_secret(m1, m1, dp, p, pwords) == 0 &&
        ccbn_mod_exp_secret(m2, m2, dq, q, qwords) == 0) {
        bn_mod_be(m2p, m2, qwords, p, pwords);
        bn_sub_mod_be(diff, m1, m2p, p, pwords);
        bn_mulmod_be(h, diff, qinv, p, pwords);
        bn_mul_be(prod, prodn, q, qwords, h, pwords);
        bn_add_low_be(prod, prodn, m2, qwords);
        be_words_to_bytes(prod, prodn, ctx->modulus_len, sig);
        cc_clear(sizeof(m2p), m2p);
        cc_clear(sizeof(diff), diff);
        cc_clear(sizeof(h), h);
        cc_clear(sizeof(prod), prod);
        rc = 0;
    }
    cc_clear(sizeof(emw), emw);
    cc_clear(sizeof(p), p);
    cc_clear(sizeof(q), q);
    cc_clear(sizeof(dp), dp);
    cc_clear(sizeof(dq), dq);
    cc_clear(sizeof(qinv), qinv);
    cc_clear(sizeof(m1), m1);
    cc_clear(sizeof(m2), m2);
    return rc;
}

/*
 * The private operation, judged by the public one before anyone sees it. One
 * wrong half of a CRT result, from a fault or a damaged key, gives away a
 * factor of the modulus (Boneh, DeMillo and Lipton, 1997), so a result that is
 * not a signature is cleared and refused.
 */
static int rsa_priv_op(const struct ccrsa_priv_ctx *ctx, const uint8_t *em, uint8_t *sig)
{
    size_t nwords = (ctx->modulus_len + 3) / 4;
    uint32_t n[CCRSA_MAX_MODULUS_WORDS];
    uint32_t e[CCRSA_MAX_MODULUS_WORDS];
    uint32_t s[CCRSA_MAX_MODULUS_WORDS];
    uint32_t want[CCRSA_MAX_MODULUS_WORDS];
    uint32_t wrong = 0;
    uint32_t keep;

    if (ctx->exponent_len > ctx->modulus_len || rsa_priv_power(ctx, em, sig) != 0) {
        return -1;
    }
    be_words_from_bytes(ctx->modulus, ctx->modulus_len, n, nwords);
    be_words_from_bytes(ctx->exponent, ctx->exponent_len, e, nwords);
    be_words_from_bytes(sig, ctx->modulus_len, s, nwords);
    be_words_from_bytes(em, ctx->modulus_len, want, nwords);
    if (ccbn_mod_exp_public(s, s, e, n, nwords) != 0) {
        cc_clear(ctx->modulus_len, sig);
        return -1;
    }
    for (size_t i = 0; i < nwords; i++) {
        wrong |= s[i] ^ want[i];
    }
    wrong = (wrong | (0u - wrong)) >> 31;
    keep = wrong - 1u;
    for (size_t i = 0; i < ctx->modulus_len; i++) {
        sig[i] &= (uint8_t)keep;
    }
    cc_clear(sizeof(s), s);
    return -(int)wrong;
}

/* MGF1 (RFC 8017 §B.2.1): mask = Hash(seed || counter) blocks. */
static void mgf1(const struct ccdigest_info *di, const uint8_t *seed, size_t seed_len,
                 uint8_t *mask, size_t mask_len)
{
    size_t hlen = di->output_size;
    uint8_t block[CCK_MAX_STATE];
    uint8_t counter[4];
    uint32_t c = 0;

    while (mask_len > 0) {
        size_t take = mask_len < hlen ? mask_len : hlen;
        ccdigest_di_decl(di, ctx);

        counter[0] = (uint8_t)(c >> 24);
        counter[1] = (uint8_t)(c >> 16);
        counter[2] = (uint8_t)(c >> 8);
        counter[3] = (uint8_t)c;
        ccdigest_init(di, ctx);
        ccdigest_update(di, ctx, seed_len, seed);
        ccdigest_update(di, ctx, sizeof(counter), counter);
        ccdigest_final(di, ctx, block);
        memcpy(mask, block, take);
        mask += take;
        mask_len -= take;
        c++;
    }
}

/* EMSA-PKCS1-v1_5: EM = 0x00 0x01 FF..FF 0x00 DigestInfo(digest). */
static int pkcs1v15_encode(const struct ccdigest_info *di, const uint8_t *digest,
                           size_t modulus_len, uint8_t *em)
{
    const uint8_t *prefix;
    size_t prefix_len;
    size_t digest_len = di->output_size;
    size_t t_len;
    size_t ps_len;

    if (rsa_digest_prefix(di, &prefix, &prefix_len) != 0) {
        return -1;
    }
    t_len = prefix_len + digest_len;
    if (modulus_len < t_len + 11) {
        return -1;
    }
    ps_len = modulus_len - t_len - 3;

    em[0] = 0x00;
    em[1] = 0x01;
    memset(em + 2, 0xff, ps_len);
    em[2 + ps_len] = 0x00;
    memcpy(em + 3 + ps_len, prefix, prefix_len);
    memcpy(em + 3 + ps_len + prefix_len, digest, digest_len);
    return 0;
}

/* EMSA-PSS-ENCODE (RFC 8017 §9.1.1) with sLen = hLen. `em` holds em_len
 * bytes; the leftmost 8*em_len - emBits bits are cleared. */
static int pss_encode(const struct ccdigest_info *di, const uint8_t *digest, const uint8_t *salt,
                      size_t salt_len, size_t em_bits, uint8_t *em, size_t em_len)
{
    static const uint8_t zero8[8] = {0};
    size_t hlen = di->output_size;
    size_t db_len = em_len - hlen - 1;
    uint8_t hbuf[CCK_MAX_STATE];
    uint8_t db[CCRSA_MAX_MODULUS_BYTES];
    uint8_t mask[CCRSA_MAX_MODULUS_BYTES];
    size_t top_bits = 8 * em_len - em_bits;
    ccdigest_di_decl(di, ctx);

    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, sizeof(zero8), zero8);
    ccdigest_update(di, ctx, hlen, digest);
    ccdigest_update(di, ctx, salt_len, salt);
    ccdigest_final(di, ctx, hbuf);

    memset(db, 0, db_len - salt_len - 1);
    db[db_len - salt_len - 1] = 0x01;
    memcpy(db + db_len - salt_len, salt, salt_len);

    mgf1(di, hbuf, hlen, mask, db_len);
    for (size_t i = 0; i < db_len; i++) {
        em[i] = (uint8_t)(db[i] ^ mask[i]);
    }
    if (top_bits != 0) {
        em[0] &= (uint8_t)(0xffu >> top_bits);
    }
    memcpy(em + db_len, hbuf, hlen);
    em[em_len - 1] = 0xbc;
    return 0;
}

int ccrsa_priv_ctx_init(struct ccrsa_priv_ctx *ctx, const struct ccrsa_priv_key *key)
{
    size_t modulus_len;
    int have_crt;
    int missing_crt;

    if (ctx == NULL || key == NULL) {
        return -1;
    }
    if (key->modulus_bits == 0 || key->modulus_bits > CCRSA_MAX_MODULUS_BITS) {
        return -1;
    }
    modulus_len = (key->modulus_bits + 7) / 8;
    if (key->modulus == NULL || key->modulus_len != modulus_len) {
        return -1;
    }
    if (key->exponent == NULL || key->exponent_len == 0 ||
        key->exponent_len > CCRSA_MAX_EXPONENT_BYTES) {
        return -1;
    }
    if (key->d == NULL || key->d_len == 0 || key->d_len > modulus_len) {
        return -1;
    }

    have_crt =
        key->p != NULL || key->q != NULL || key->dp != NULL || key->dq != NULL || key->qinv != NULL;
    missing_crt =
        key->p == NULL || key->q == NULL || key->dp == NULL || key->dq == NULL || key->qinv == NULL;
    if (have_crt != !missing_crt) {
        return -1;
    }
    if (have_crt) {
        if (key->p_len == 0 || key->p_len > CCRSA_MAX_PRIME_BYTES || key->q_len == 0 ||
            key->q_len > CCRSA_MAX_PRIME_BYTES || key->dp_len == 0 ||
            key->dp_len > CCRSA_MAX_PRIME_BYTES || key->dq_len == 0 ||
            key->dq_len > CCRSA_MAX_PRIME_BYTES || key->qinv_len == 0 ||
            key->qinv_len > CCRSA_MAX_PRIME_BYTES) {
            return -1;
        }
    }

    memset(ctx, 0, sizeof(*ctx));
    ctx->has_crt = have_crt;
    ctx->modulus_bits = key->modulus_bits;
    ctx->modulus_len = modulus_len;
    ctx->exponent_len = key->exponent_len;
    ctx->d_len = key->d_len;
    memcpy(ctx->modulus, key->modulus, modulus_len);
    memcpy(ctx->exponent, key->exponent, key->exponent_len);
    memcpy(ctx->d, key->d, key->d_len);
    if (have_crt) {
        ctx->p_len = key->p_len;
        ctx->q_len = key->q_len;
        ctx->dp_len = key->dp_len;
        ctx->dq_len = key->dq_len;
        ctx->qinv_len = key->qinv_len;
        memcpy(ctx->p, key->p, key->p_len);
        memcpy(ctx->q, key->q, key->q_len);
        memcpy(ctx->dp, key->dp, key->dp_len);
        memcpy(ctx->dq, key->dq, key->dq_len);
        memcpy(ctx->qinv, key->qinv, key->qinv_len);
    }
    return 0;
}

int ccrsa_sign_pkcs1v15(const struct ccrsa_priv_ctx *ctx, const struct ccdigest_info *di,
                        const uint8_t *digest, size_t sig_len, uint8_t *sig)
{
    uint8_t em[CCRSA_MAX_MODULUS_BYTES];

    if (ctx == NULL || di == NULL || digest == NULL || sig == NULL) {
        return -1;
    }
    if (ctx->modulus_len == 0 || ctx->modulus_len > CCRSA_MAX_MODULUS_BYTES) {
        return -1;
    }
    if (sig_len != ctx->modulus_len) {
        return -1;
    }
    if (pkcs1v15_encode(di, digest, ctx->modulus_len, em) != 0) {
        return -1;
    }
    return rsa_priv_op(ctx, em, sig);
}

int ccrsa_sign_pss(const struct ccrsa_priv_ctx *ctx, const struct ccdigest_info *di,
                   const uint8_t *digest, const uint8_t *salt, size_t salt_len, size_t sig_len,
                   uint8_t *sig)
{
    uint8_t em[CCRSA_MAX_MODULUS_BYTES];
    size_t hlen;
    size_t em_bits;
    size_t em_len;
    size_t pad;

    if (ctx == NULL || di == NULL || digest == NULL || salt == NULL || sig == NULL) {
        return -1;
    }
    if (rsa_digest_supported(di) != 0) {
        return -1;
    }
    hlen = di->output_size;
    if (salt_len != hlen) {
        return -1;
    }
    if (ctx->modulus_bits == 0 || ctx->modulus_bits > CCRSA_MAX_MODULUS_BITS ||
        ctx->modulus_len == 0 || ctx->modulus_len > CCRSA_MAX_MODULUS_BYTES) {
        return -1;
    }
    em_bits = ctx->modulus_bits - 1;
    em_len = (em_bits + 7) / 8;
    if (em_len > ctx->modulus_len || em_len < hlen + salt_len + 2) {
        return -1;
    }
    if (sig_len != ctx->modulus_len) {
        return -1;
    }

    pad = ctx->modulus_len - em_len;
    memset(em, 0, pad);
    if (pss_encode(di, digest, salt, salt_len, em_bits, em + pad, em_len) != 0) {
        return -1;
    }
    return rsa_priv_op(ctx, em, sig);
}

int ccrsa_verify_pss(const struct ccrsa_pub_ctx *ctx, const struct ccdigest_info *di,
                     const uint8_t *digest, size_t salt_len, size_t sig_len, const uint8_t *sig)
{
    static const uint8_t zero8[8] = {0};
    size_t hlen;
    size_t em_bits;
    size_t em_len;
    size_t db_len;
    size_t pad;
    size_t nwords;
    size_t top_bits;
    uint8_t hbuf[CCK_MAX_STATE];
    uint8_t hcheck[CCK_MAX_STATE];
    uint8_t db[CCRSA_MAX_MODULUS_BYTES];
    uint8_t mask[CCRSA_MAX_MODULUS_BYTES];
    uint8_t recovered[CCRSA_MAX_MODULUS_BYTES];
    const uint8_t *em;
    uint32_t n[CCRSA_MAX_MODULUS_WORDS];
    uint32_t e[CCRSA_MAX_MODULUS_WORDS];
    uint32_t s[CCRSA_MAX_MODULUS_WORDS];
    uint32_t m[CCRSA_MAX_MODULUS_WORDS];
    const uint8_t *salt;
    ccdigest_di_decl(di, hctx);

    if (ctx == NULL || di == NULL || digest == NULL || sig == NULL) {
        return -1;
    }
    if (rsa_digest_supported(di) != 0) {
        return -1;
    }
    hlen = di->output_size;
    if (salt_len != hlen) {
        return -1;
    }
    if (ctx->modulus_bits == 0 || ctx->modulus_bits > CCRSA_MAX_MODULUS_BITS ||
        ctx->modulus_len == 0 || ctx->modulus_len > CCRSA_MAX_MODULUS_BYTES) {
        return -1;
    }
    if (ctx->modulus_len != (ctx->modulus_bits + 7) / 8) {
        return -1;
    }
    if (sig_len != ctx->modulus_len) {
        return -1;
    }
    em_bits = ctx->modulus_bits - 1;
    em_len = (em_bits + 7) / 8;
    if (em_len > ctx->modulus_len || em_len < hlen + salt_len + 2) {
        return -1;
    }
    if (memcmp(sig, ctx->modulus, ctx->modulus_len) >= 0) {
        return -1;
    }

    nwords = (ctx->modulus_len + 3) / 4;
    if (nwords == 0 || nwords > CCRSA_MAX_MODULUS_WORDS) {
        return -1;
    }
    be_words_from_bytes(ctx->modulus, ctx->modulus_len, n, nwords);
    be_words_from_bytes(ctx->exponent, ctx->exponent_len, e, nwords);
    be_words_from_bytes(sig, sig_len, s, nwords);
    if (ccbn_mod_exp_public(m, s, e, n, nwords) != 0) {
        return -1;
    }
    be_words_to_bytes(m, nwords, ctx->modulus_len, recovered);

    pad = ctx->modulus_len - em_len;
    for (size_t i = 0; i < pad; i++) {
        if (recovered[i] != 0) {
            return -1;
        }
    }
    em = recovered + pad;
    db_len = em_len - hlen - 1;
    if (em[em_len - 1] != 0xbc) {
        return -1;
    }
    top_bits = 8 * em_len - em_bits;
    if (top_bits != 0 && (em[0] >> (8u - top_bits)) != 0) {
        return -1;
    }

    memcpy(db, em, db_len);
    memcpy(hbuf, em + db_len, hlen);
    mgf1(di, hbuf, hlen, mask, db_len);
    for (size_t i = 0; i < db_len; i++) {
        db[i] = (uint8_t)(db[i] ^ mask[i]);
    }
    if (top_bits != 0) {
        db[0] &= (uint8_t)(0xffu >> top_bits);
    }
    for (size_t i = 0; i < db_len - salt_len - 1; i++) {
        if (db[i] != 0) {
            return -1;
        }
    }
    if (db[db_len - salt_len - 1] != 0x01) {
        return -1;
    }
    salt = db + db_len - salt_len;

    ccdigest_init(di, hctx);
    ccdigest_update(di, hctx, sizeof(zero8), zero8);
    ccdigest_update(di, hctx, hlen, digest);
    ccdigest_update(di, hctx, salt_len, salt);
    ccdigest_final(di, hctx, hcheck);
    if (cc_cmp_safe(hlen, hbuf, hcheck) != 0) {
        return -1;
    }
    return 0;
}
