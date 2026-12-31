/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The encodings of RFC 8017 over the raw operations: EMSA-PKCS1-v1_5 and
 * EMSA-PSS for signatures, EME-PKCS1-v1_5 and EME-OAEP for encryption.
 *
 * Verifying builds the block that has to be there and compares all of it, so
 * there is no parser to fool. Decrypting looks at every byte, carries what it
 * finds in masks, and branches once, on the final answer.
 */

#include "rsa_priv.h"

#include <corecrypto/ccasn1.h>
#include <corecrypto/ccmem.h>

#define MAX_BYTES CCRSA_MAX_MODULUS_BYTES
#define RANDOM_TRIES 128

const uint8_t CCRSA_PKCS1_FAULT_CANARY[16] = {
    0x9d, 0x2c, 0x5f, 0xe1, 0x47, 0xb8, 0x03, 0x7a, 0xc6, 0x91, 0x5e, 0x34, 0xeb, 0x70, 0xa9, 0x1d,
};
const uint8_t CCRSA_PSS_FAULT_CANARY[16] = {
    0x36, 0xe8, 0x81, 0x4b, 0xd7, 0x1f, 0xa2, 0x65, 0x5c, 0x0b, 0xf4, 0x9e, 0x23, 0xca, 0x78, 0xb1,
};

/* ---- masks -------------------------------------------------------------- */

typedef size_t mask;

/* All ones when v is 0, and when a < b, for numbers below 2^63. */
static mask is_zero(size_t v)
{
    return 0 - ((~v & (v - 1)) >> (8 * sizeof(v) - 1));
}

static mask is_less(size_t a, size_t b)
{
    return 0 - ((a - b) >> (8 * sizeof(a) - 1));
}

/* ---- blocks through the raw operations ---------------------------------- */

static size_t block_bytes(ccrsa_pub_ctx_t pubk)
{
    const cc_size n = ccrsa_ctx_n(pubk);

    return n == 0 || n > CCZP_MAX_N ? 0 : ccrsa_block_size(pubk);
}

static int public_block(ccrsa_pub_ctx_t pubk, size_t k, uint8_t *out, const uint8_t *in)
{
    const cc_size n = ccrsa_ctx_n(pubk);
    cc_unit x[CCZP_MAX_N];
    int status;

    (void)ccn_read_uint(n, x, k, in);
    status = ccrsa_pub_crypt(pubk, x, x);
    if (status == CCERR_OK) {
        ccn_write_uint(n, x, k, out);
    }
    ccn_clear(n, x);
    return status;
}

static int private_block(ccrsa_full_ctx_t fk, size_t k, uint8_t *out, const uint8_t *in)
{
    const cc_size n = ccrsa_ctx_n(fk);
    cc_unit x[CCZP_MAX_N];
    int status;

    (void)ccn_read_uint(n, x, k, in);
    status = ccrsa_priv_crypt(fk, x, x);
    if (status != CCERR_OK) {
        ccn_clear(n, x);
    }
    ccn_write_uint(n, x, k, out);
    ccn_clear(n, x);
    return status;
}

/* ---- signatures: PKCS #1 v1.5 ------------------------------------------- */

/* 00 01 FF ... FF 00 DigestInfo, with at least eight FF. */
static int encode_pkcs1v15(size_t k, uint8_t *em, const uint8_t *oid, size_t digest_len,
                           const uint8_t *digest)
{
    size_t info = digest_len;
    uint8_t *p;

    if (digest == NULL || digest_len == 0 || digest_len > 64) {
        return CCERR_PARAMETER;
    }
    if (oid != NULL) {
        const struct ccdigest_info *di;

        if (oid[0] != 0x06 || oid[1] == 0 || oid[1] > 32) {
            return CCERR_PARAMETER;
        }
        di = ccdigest_oid_lookup(oid, (size_t)oid[1] + 2);
        if (di != NULL && di->output_size != digest_len) {
            return CCERR_PARAMETER;
        }
        info += (size_t)oid[1] + 10;
    }
    if (k < info + 11) {
        return CCERR_PARAMETER;
    }
    em[0] = 0x00;
    em[1] = 0x01;
    memset(em + 2, 0xff, k - info - 3);
    em[k - info - 1] = 0x00;
    p = em + k - info;
    if (oid != NULL) {
        const size_t oid_size = (size_t)oid[1] + 2;

        *p++ = 0x30;
        *p++ = (uint8_t)(info - 2);
        *p++ = 0x30;
        *p++ = (uint8_t)(oid_size + 2);
        memcpy(p, oid, oid_size);
        p += oid_size;
        *p++ = 0x05;
        *p++ = 0x00;
        *p++ = 0x04;
        *p++ = (uint8_t)digest_len;
    }
    memcpy(p, digest, digest_len);
    return CCERR_OK;
}

int ccrsa_sign_pkcs1v15(ccrsa_full_ctx_t fk, const uint8_t *oid, size_t digest_len,
                        const uint8_t *digest, size_t *sig_len, uint8_t *sig)
{
    uint8_t em[MAX_BYTES];
    size_t k;
    int status;

    if (fk == NULL || sig_len == NULL || sig == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(ccrsa_ctx_public(fk));
    if (*sig_len < k || encode_pkcs1v15(k, em, oid, digest_len, digest) != CCERR_OK) {
        return CCERR_PARAMETER;
    }
    status = private_block(fk, k, sig, em);
    if (status == CCERR_OK) {
        *sig_len = k;
    }
    return status;
}

/* The canary again, unless one of the bytes differs. */
static void leave_canary(uint8_t *out, const uint8_t canary[16], size_t len, const uint8_t *a,
                         const uint8_t *b)
{
    volatile uint8_t differs = 0;

    if (out == NULL) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        differs |= a[i] ^ b[i];
    }
    for (size_t i = 0; i < 16; i++) {
        out[i] = canary[i] ^ (uint8_t)~is_zero(differs);
    }
}

int ccrsa_verify_pkcs1v15_digest(ccrsa_pub_ctx_t pubk, const uint8_t *oid, size_t digest_len,
                                 const uint8_t *digest, size_t sig_len, const uint8_t *sig,
                                 uint8_t *fault_canary)
{
    uint8_t em[MAX_BYTES];
    uint8_t want[MAX_BYTES];
    size_t k;

    if (fault_canary != NULL) {
        memset(fault_canary, 0, sizeof(CCRSA_PKCS1_FAULT_CANARY));
    }
    if (pubk == NULL || sig == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(pubk);
    if (k == 0 || sig_len != k || encode_pkcs1v15(k, want, oid, digest_len, digest) != CCERR_OK) {
        return CCERR_PARAMETER;
    }
    if (public_block(pubk, k, em, sig) != CCERR_OK) {
        return CCERR_INVALID_SIGNATURE;
    }
    leave_canary(fault_canary, CCRSA_PKCS1_FAULT_CANARY, k, em, want);
    return cc_cmp_safe(k, em, want) == 0 ? CCERR_VALID_SIGNATURE : CCERR_INVALID_SIGNATURE;
}

int ccrsa_verify_pkcs1v15(ccrsa_pub_ctx_t pubk, const uint8_t *oid, size_t digest_len,
                          const uint8_t *digest, size_t sig_len, const uint8_t *sig, bool *valid)
{
    uint8_t canary[sizeof(CCRSA_PKCS1_FAULT_CANARY)];
    int status;

    if (valid == NULL) {
        return CCERR_PARAMETER;
    }
    *valid = false;
    status = ccrsa_verify_pkcs1v15_digest(pubk, oid, digest_len, digest, sig_len, sig, canary);
    if (status == CCERR_VALID_SIGNATURE &&
        cc_cmp_safe(sizeof(canary), canary, CCRSA_PKCS1_FAULT_CANARY) != 0) {
        status = CCERR_INVALID_SIGNATURE;
    }
    *valid = status == CCERR_VALID_SIGNATURE;
    return status;
}

/* ---- MGF1 and PSS ------------------------------------------------------- */

/* out ^= MGF1(seed). */
static void mgf1_xor(const struct ccdigest_info *di, size_t seed_len, const uint8_t *seed,
                     size_t len, uint8_t *out)
{
    ccdigest_di_decl(di, ctx);
    uint8_t block[CCK_MAX_STATE];

    for (uint32_t counter = 0; len != 0; counter++) {
        const size_t take = len < di->output_size ? len : di->output_size;

        ccdigest_init(di, ctx);
        ccdigest_update(di, ctx, seed_len, seed);
        ccdigest_u32(di, ctx, counter);
        ccdigest_final(di, ctx, block);
        for (size_t i = 0; i < take; i++) {
            out[i] ^= block[i];
        }
        out += take;
        len -= take;
    }
    ccdigest_di_clear(di, ctx);
    cc_clear(sizeof(block), block);
}

/* H = Hash(eight zeros, digest, salt). */
static void pss_hash(const struct ccdigest_info *di, const uint8_t *digest, size_t salt_len,
                     const uint8_t *salt, uint8_t *out)
{
    static const uint8_t zeros[8];
    ccdigest_di_decl(di, ctx);

    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, sizeof(zeros), zeros);
    ccdigest_update(di, ctx, di->output_size, digest);
    ccdigest_update(di, ctx, salt_len, salt);
    ccdigest_final(di, ctx, out);
    ccdigest_di_clear(di, ctx);
}

/* The length of the encoded message, which is one byte short of the modulus
   when that has 8 k + 1 bits, or 0 when digest and salt do not fit. */
static size_t pss_bytes(ccrsa_pub_ctx_t pubk, const struct ccdigest_info *di,
                        const struct ccdigest_info *mgfdi, size_t digest_len, size_t salt_len)
{
    size_t len;

    if (block_bytes(pubk) == 0 || di == NULL || mgfdi == NULL || digest_len != di->output_size ||
        salt_len > MAX_BYTES) {
        return 0;
    }
    len = CC_BITLEN_TO_BYTELEN(ccrsa_pubkeylength(pubk) - 1);
    return len < digest_len + salt_len + 2 ? 0 : len;
}

int ccrsa_sign_pss(ccrsa_full_ctx_t fk, const struct ccdigest_info *hashdi,
                   const struct ccdigest_info *mgfdi, size_t salt_len, struct ccrng_state *rng,
                   size_t digest_len, const uint8_t *digest, size_t *sig_len, uint8_t *sig)
{
    uint8_t block[MAX_BYTES];
    uint8_t *em = block;
    uint8_t *salt;
    size_t k;
    size_t em_len;
    size_t db_len;
    int status;

    if (fk == NULL || digest == NULL || sig_len == NULL || sig == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(ccrsa_ctx_public(fk));
    em_len = pss_bytes(ccrsa_ctx_public(fk), hashdi, mgfdi, digest_len, salt_len);
    if (em_len == 0 || *sig_len < k) {
        return CCERR_PARAMETER;
    }
    if (em_len < k) {
        *em++ = 0;
    }
    /* em = (zeros, 01, salt) ^ MGF1(H), H, BC. */
    db_len = em_len - digest_len - 1;
    salt = em + db_len - salt_len;
    memset(em, 0, db_len - salt_len);
    salt[-1] = 0x01;
    if (salt_len != 0 && ccrng_generate(rng, salt_len, salt) != 0) {
        cc_clear(sizeof(block), block);
        return CCERR_INTERNAL;
    }
    pss_hash(hashdi, digest, salt_len, salt, em + db_len);
    mgf1_xor(mgfdi, digest_len, em + db_len, db_len, em);
    em[0] &= (uint8_t)(0xff >> (8 * em_len - (ccrsa_pubkeylength(ccrsa_ctx_public(fk)) - 1)));
    em[em_len - 1] = 0xbc;
    status = private_block(fk, k, sig, block);
    if (status == CCERR_OK) {
        *sig_len = k;
    }
    cc_clear(sizeof(block), block);
    return status;
}

int ccrsa_verify_pss_digest(ccrsa_pub_ctx_t pubk, const struct ccdigest_info *di,
                            const struct ccdigest_info *mgfdi, size_t digest_len,
                            const uint8_t *digest, size_t sig_len, const uint8_t *sig,
                            size_t salt_len, uint8_t *fault_canary)
{
    uint8_t block[MAX_BYTES];
    uint8_t want[MAX_BYTES];
    uint8_t *em = block;
    size_t k;
    size_t em_len;
    size_t db_len;
    uint8_t unused_bits;

    if (fault_canary != NULL) {
        memset(fault_canary, 0, sizeof(CCRSA_PSS_FAULT_CANARY));
    }
    if (pubk == NULL || digest == NULL || sig == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(pubk);
    em_len = pss_bytes(pubk, di, mgfdi, digest_len, salt_len);
    if (em_len == 0 || sig_len != k) {
        return CCERR_PARAMETER;
    }
    if (public_block(pubk, k, block, sig) != CCERR_OK) {
        return CCERR_INVALID_SIGNATURE;
    }
    if (em_len < k && *em++ != 0) {
        return CCERR_INVALID_SIGNATURE;
    }
    /* Unmasks the salt where it stands, then builds what belongs around it. */
    db_len = em_len - digest_len - 1;
    unused_bits = (uint8_t) ~(0xff >> (8 * em_len - (ccrsa_pubkeylength(pubk) - 1)));
    if ((em[0] & unused_bits) != 0) {
        return CCERR_INVALID_SIGNATURE;
    }
    mgf1_xor(mgfdi, digest_len, em + db_len, db_len, em);
    em[0] &= (uint8_t)~unused_bits;
    memset(want, 0, db_len);
    want[db_len - salt_len - 1] = 0x01;
    memcpy(want + db_len - salt_len, em + db_len - salt_len, salt_len);
    pss_hash(di, digest, salt_len, em + db_len - salt_len, want + db_len);
    want[em_len - 1] = 0xbc;
    leave_canary(fault_canary, CCRSA_PSS_FAULT_CANARY, em_len, em, want);
    return cc_cmp_safe(em_len, em, want) == 0 ? CCERR_VALID_SIGNATURE : CCERR_INVALID_SIGNATURE;
}

/* ---- encryption --------------------------------------------------------- */

/* Random bytes, none of them zero. */
static int nonzero_bytes(struct ccrng_state *rng, size_t len, uint8_t *out)
{
    uint8_t pool[64];
    size_t left = 0;

    if (ccrng_generate(rng, len, out) != 0) {
        return CCERR_INTERNAL;
    }
    for (size_t i = 0; i < len; i++) {
        for (int tries = 0; out[i] == 0; tries++) {
            if (left == 0) {
                if (tries == RANDOM_TRIES || ccrng_generate(rng, sizeof(pool), pool) != 0) {
                    return CCERR_INTERNAL;
                }
                left = sizeof(pool);
            }
            out[i] = pool[--left];
        }
    }
    cc_clear(sizeof(pool), pool);
    return CCERR_OK;
}

int ccrsa_encrypt_eme_pkcs1v15(ccrsa_pub_ctx_t pubk, struct ccrng_state *rng, size_t *out_len,
                               uint8_t *out, size_t in_len, const uint8_t *in)
{
    uint8_t em[MAX_BYTES];
    size_t k;
    int status;

    if (pubk == NULL || out_len == NULL || out == NULL || (in == NULL && in_len != 0)) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(pubk);
    if (k < 11 || in_len > k - 11 || *out_len < k) {
        return CCERR_PARAMETER;
    }
    em[0] = 0x00;
    em[1] = 0x02;
    status = nonzero_bytes(rng, k - in_len - 3, em + 2);
    if (status == CCERR_OK) {
        em[k - in_len - 1] = 0x00;
        if (in_len != 0) {
            memcpy(em + k - in_len, in, in_len);
        }
        status = public_block(pubk, k, out, em);
    }
    if (status == CCERR_OK) {
        *out_len = k;
    }
    cc_clear(sizeof(em), em);
    return status;
}

int ccrsa_encrypt_oaep(ccrsa_pub_ctx_t pubk, const struct ccdigest_info *di,
                       struct ccrng_state *rng, size_t *out_len, uint8_t *out, size_t in_len,
                       const uint8_t *in, size_t label_len, const uint8_t *label)
{
    uint8_t em[MAX_BYTES];
    size_t k;
    size_t h;
    size_t db_len;
    uint8_t *seed = em + 1;
    uint8_t *db;
    int status;

    if (pubk == NULL || di == NULL || out_len == NULL || out == NULL ||
        (in == NULL && in_len != 0) || (label == NULL && label_len != 0)) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(pubk);
    h = di->output_size;
    if (k < 2 * h + 2 || in_len > k - 2 * h - 2 || *out_len < k) {
        return CCERR_PARAMETER;
    }
    /* 00, seed ^ MGF1(db), db ^ MGF1(seed); db is (label's hash, zeros, 01, in). */
    db = seed + h;
    db_len = k - h - 1;
    em[0] = 0x00;
    status = ccrng_generate(rng, h, seed) == 0 ? CCERR_OK : CCERR_INTERNAL;
    if (status == CCERR_OK) {
        ccdigest(di, label_len, label, db);
        memset(db + h, 0, db_len - h - in_len - 1);
        db[db_len - in_len - 1] = 0x01;
        if (in_len != 0) {
            memcpy(db + db_len - in_len, in, in_len);
        }
        mgf1_xor(di, h, seed, db_len, db);
        mgf1_xor(di, db_len, db, h, seed);
        status = public_block(pubk, k, out, em);
    }
    if (status == CCERR_OK) {
        *out_len = k;
    }
    cc_clear(sizeof(em), em);
    return status;
}

/*
 * The end of a decryption: the message starts at block[start], which is a
 * secret from `least` to k, unless `good` is 0. It moves to the front in steps
 * that do not depend on the distance, and out is written with what it held
 * wherever the message does not go.
 */
static int release(size_t k, uint8_t *block, size_t least, size_t start, mask good, size_t *out_len,
                   uint8_t *out)
{
    const size_t most = k - least;
    const size_t room = *out_len < most ? *out_len : most;
    const size_t len = k - start;
    const size_t distance = start - least;
    uint8_t *message = block + least;

    good &= ~is_less(room, len);
    for (size_t step = 1; step < most; step <<= 1) {
        const uint8_t move = (uint8_t)~is_zero(distance & step);

        for (size_t i = 0; i < most; i++) {
            const uint8_t from = i + step < most ? message[i + step] : 0;

            message[i] ^= (message[i] ^ from) & move;
        }
    }
    for (size_t i = 0; i < room; i++) {
        const uint8_t take = (uint8_t)(good & is_less(i, len));

        out[i] = (uint8_t)((out[i] & ~take) | (message[i] & take));
    }
    cc_declassify(sizeof(good), &good);
    if (good == 0) {
        return CCERR_INTEGRITY;
    }
    *out_len = len;
    return CCERR_OK;
}

int ccrsa_decrypt_eme_pkcs1v15(ccrsa_full_ctx_t fk, size_t *out_len, uint8_t *out, size_t in_len,
                               const uint8_t *in)
{
    uint8_t em[MAX_BYTES];
    size_t k;
    size_t start = 0;
    mask found = 0;
    mask good;
    int status;

    if (fk == NULL || out_len == NULL || out == NULL || in == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(ccrsa_ctx_public(fk));
    if (k < 11 || in_len != k) {
        return CCERR_PARAMETER;
    }
    if (private_block(fk, k, em, in) != CCERR_OK) {
        return CCERR_INTEGRITY;
    }
    good = is_zero(em[0]) & is_zero(em[1] ^ 0x02U);
    for (size_t i = 2; i < k; i++) {
        const mask here = is_zero(em[i]) & ~found;

        start |= (i + 1) & here;
        found |= here;
    }
    /* At least eight bytes of padding. Where that is not so the message is taken
       to be empty, so that every index below stays in the block. */
    good &= found & ~is_less(start, 11);
    start = (start & good) | (k & ~good);
    status = release(k, em, 11, start, good, out_len, out);
    cc_clear(sizeof(em), em);
    return status;
}

int ccrsa_decrypt_oaep(ccrsa_full_ctx_t fk, const struct ccdigest_info *di, size_t *out_len,
                       uint8_t *out, size_t in_len, const uint8_t *in, size_t label_len,
                       const uint8_t *label)
{
    uint8_t em[MAX_BYTES];
    uint8_t label_hash[CCK_MAX_STATE];
    size_t k;
    size_t h;
    size_t start = 0;
    size_t least;
    mask found = 0;
    mask good;
    int status;

    if (fk == NULL || di == NULL || out_len == NULL || out == NULL || in == NULL ||
        (label == NULL && label_len != 0)) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(ccrsa_ctx_public(fk));
    h = di->output_size;
    if (k < 2 * h + 2 || in_len != k) {
        return CCERR_PARAMETER;
    }
    if (private_block(fk, k, em, in) != CCERR_OK) {
        return CCERR_INTEGRITY;
    }
    mgf1_xor(di, k - h - 1, em + 1 + h, h, em + 1);
    mgf1_xor(di, h, em + 1, k - h - 1, em + 1 + h);
    ccdigest(di, label_len, label, label_hash);

    good = is_zero(em[0]);
    good &= is_zero((size_t)cc_cmp_safe(h, em + 1 + h, label_hash));
    least = 2 * h + 2;
    for (size_t i = least - 1; i < k; i++) {
        const mask one = is_zero(em[i] ^ 0x01U) & ~found;
        const mask zero = is_zero(em[i]);

        start |= (i + 1) & one;
        good &= found | one | zero;
        found |= one;
    }
    good &= found;
    start = (start & good) | (k & ~good);
    status = release(k, em, least, start, good, out_len, out);
    cc_clear(sizeof(em), em);
    return status;
}
