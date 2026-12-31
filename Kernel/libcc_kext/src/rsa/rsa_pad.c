/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The encodings of RFC 8017, one block at a time: EMSA-PKCS1-v1_5 and EMSA-PSS
 * for signatures, EME-PKCS1-v1_5 and EME-OAEP for encryption. rsa_schemes.c puts
 * them around the raw operations; Security does that itself.
 *
 * Verifying builds the block that has to be there and compares all of it, so
 * there is no parser to fool. Decrypting looks at every byte, carries what it
 * finds in masks, and branches once, on the final answer.
 */

#include "rsa_priv.h"

#include <corecrypto/cchmac.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha2.h>

#define MAX_BYTES CCRSA_MAX_MODULUS_BYTES
#define RANDOM_TRIES 128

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

/* ---- signatures: PKCS #1 v1.5 ------------------------------------------- */

/* 00 01 FF ... FF 00 DigestInfo, with at least eight FF. */
int ccrsa_emsa_pkcs1v15_encode(size_t em_len, uint8_t *em, size_t digest_len, const uint8_t *digest,
                               const uint8_t *oid)
{
    size_t header = 0;
    size_t info;
    uint8_t *p;

    if (em == NULL || (digest == NULL && digest_len != 0) || digest_len > em_len) {
        return CCERR_PARAMETER;
    }
    if (oid != NULL) {
        /* Everything is below 128 bytes long, so every length takes one. */
        if (oid[0] != 0x06 || oid[1] == 0 || oid[1] > 32 || digest_len > 64) {
            return CCERR_PARAMETER;
        }
        header = (size_t)oid[1] + 10;
    }
    info = header + digest_len;
    if (em_len < info + 11) {
        return CCERR_PARAMETER;
    }
    em[0] = 0x00;
    em[1] = 0x01;
    memset(em + 2, 0xff, em_len - info - 3);
    em[em_len - info - 1] = 0x00;
    p = em + em_len - info;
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
    if (digest_len != 0) {
        memcpy(p, digest, digest_len);
    }
    return CCERR_OK;
}

int ccrsa_emsa_pkcs1v15_verify(size_t em_len, const uint8_t *em, size_t digest_len,
                               const uint8_t *digest, const uint8_t *oid)
{
    if (em == NULL || em_len == 0 || em_len > MAX_BYTES) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(em_len, want);
        const int status = ccrsa_emsa_pkcs1v15_encode(em_len, want, digest_len, digest, oid);

        if (status != CCERR_OK) {
            return status;
        }
        return cc_cmp_safe(em_len, em, want) == 0 ? CCERR_OK : CCERR_INVALID_SIGNATURE;
    }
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
static void pss_hash(const struct ccdigest_info *di, size_t digest_len, const uint8_t *digest,
                     size_t salt_len, const uint8_t *salt, uint8_t *out)
{
    static const uint8_t zeros[8];
    ccdigest_di_decl(di, ctx);

    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, sizeof(zeros), zeros);
    ccdigest_update(di, ctx, digest_len, digest);
    ccdigest_update(di, ctx, salt_len, salt);
    ccdigest_final(di, ctx, out);
    ccdigest_di_clear(di, ctx);
}

size_t rsa_pss_size(const struct ccdigest_info *di, const struct ccdigest_info *mgfdi,
                    size_t salt_len, size_t em_bits)
{
    const size_t len = CC_BITLEN_TO_BYTELEN(em_bits);

    if (di == NULL || mgfdi == NULL || em_bits == 0 || em_bits >= CCRSA_MAX_MODULUS_BITS ||
        salt_len > len || len < di->output_size + salt_len + 2) {
        return 0;
    }
    return len;
}

/* The bits of the first byte that em_bits leaves unused. */
static uint8_t pss_unused(size_t em_len, size_t em_bits)
{
    return (uint8_t) ~(0xff >> (8 * em_len - em_bits));
}

int ccrsa_emsa_pss_encode(const struct ccdigest_info *di, const struct ccdigest_info *mgfdi,
                          size_t salt_len, const uint8_t *salt, size_t digest_len,
                          const uint8_t *digest, size_t em_bits, uint8_t *em)
{
    const size_t em_len = rsa_pss_size(di, mgfdi, salt_len, em_bits);
    size_t db_len;

    if (em_len == 0 || em == NULL || (salt == NULL && salt_len != 0) ||
        (digest == NULL && digest_len != 0)) {
        return CCERR_PARAMETER;
    }
    if (em_bits % 8 == 0) {
        *em++ = 0;
    }
    /* (zeros, 01, salt) ^ MGF1(H), H, BC. */
    db_len = em_len - di->output_size - 1;
    memset(em, 0, db_len - salt_len);
    em[db_len - salt_len - 1] = 0x01;
    if (salt_len != 0) {
        memcpy(em + db_len - salt_len, salt, salt_len);
    }
    pss_hash(di, digest_len, digest, salt_len, em + db_len - salt_len, em + db_len);
    mgf1_xor(mgfdi, di->output_size, em + db_len, db_len, em);
    em[0] &= (uint8_t)~pss_unused(em_len, em_bits);
    em[em_len - 1] = 0xbc;
    return CCERR_OK;
}

int rsa_pss_expect(const struct ccdigest_info *di, const struct ccdigest_info *mgfdi,
                   size_t salt_len, size_t digest_len, const uint8_t *digest, size_t em_bits,
                   uint8_t *em, uint8_t *want)
{
    const size_t em_len = CC_BITLEN_TO_BYTELEN(em_bits);
    const size_t db_len = em_len - di->output_size - 1;
    const uint8_t unused = pss_unused(em_len, em_bits);

    if ((em[0] & unused) != 0) {
        return -1;
    }
    /* Unmasks the salt where it stands, then builds what belongs around it. */
    mgf1_xor(mgfdi, di->output_size, em + db_len, db_len, em);
    em[0] &= (uint8_t)~unused;
    memset(want, 0, db_len);
    want[db_len - salt_len - 1] = 0x01;
    memcpy(want + db_len - salt_len, em + db_len - salt_len, salt_len);
    pss_hash(di, digest_len, digest, salt_len, em + db_len - salt_len, want + db_len);
    want[em_len - 1] = 0xbc;
    return 0;
}

int ccrsa_emsa_pss_decode(const struct ccdigest_info *di, const struct ccdigest_info *mgfdi,
                          size_t salt_len, size_t digest_len, const uint8_t *digest, size_t em_bits,
                          const uint8_t *em)
{
    const size_t em_len = rsa_pss_size(di, mgfdi, salt_len, em_bits);

    if (em_len == 0 || em == NULL || (digest == NULL && digest_len != 0)) {
        return CCERR_PARAMETER;
    }
    if (em_bits % 8 == 0 && *em++ != 0) {
        return CCERR_INVALID_SIGNATURE;
    }
    {
        rsa_block_decl(em_len, have);
        rsa_block_decl(em_len, want);

        memcpy(have, em, em_len);
        if (rsa_pss_expect(di, mgfdi, salt_len, digest_len, digest, em_bits, have, want) != 0) {
            return CCERR_INVALID_SIGNATURE;
        }
        return cc_cmp_safe(em_len, have, want) == 0 ? CCERR_OK : CCERR_INVALID_SIGNATURE;
    }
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
                    cc_clear(sizeof(pool), pool);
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

int rsa_encode_eme_pkcs1v15(struct ccrng_state *rng, size_t k, uint8_t *em, size_t in_len,
                            const uint8_t *in)
{
    int status;

    if (in == NULL && in_len != 0) {
        return CCERR_PARAMETER;
    }
    if (k < 11 || in_len > k - 11) {
        return CCERR_RSA_MESSAGE_SIZE;
    }
    em[0] = 0x00;
    em[1] = 0x02;
    status = nonzero_bytes(rng, k - in_len - 3, em + 2);
    em[k - in_len - 1] = 0x00;
    if (status == CCERR_OK && in_len != 0) {
        memcpy(em + k - in_len, in, in_len);
    }
    return status;
}

int rsa_encode_oaep(const struct ccdigest_info *di, struct ccrng_state *rng, size_t k, uint8_t *em,
                    size_t in_len, const uint8_t *in, size_t label_len, const uint8_t *label)
{
    const size_t h = di->output_size;
    uint8_t *seed = em + 1;
    uint8_t *db = seed + h;
    size_t db_len;

    if ((in == NULL && in_len != 0) || (label == NULL && label_len != 0)) {
        return CCERR_PARAMETER;
    }
    if (k < 2 * h + 2 || in_len > k - 2 * h - 2) {
        return CCERR_RSA_MESSAGE_SIZE;
    }
    /* 00, seed ^ MGF1(db), db ^ MGF1(seed); db is (label's hash, zeros, 01, in). */
    db_len = k - h - 1;
    em[0] = 0x00;
    if (ccrng_generate(rng, h, seed) != 0) {
        return CCERR_INTERNAL;
    }
    ccdigest(di, label_len, label, db);
    memset(db + h, 0, db_len - h - in_len - 1);
    db[db_len - in_len - 1] = 0x01;
    if (in_len != 0) {
        memcpy(db + db_len - in_len, in, in_len);
    }
    mgf1_xor(di, h, seed, db_len, db);
    mgf1_xor(di, db_len, db, h, seed);
    return CCERR_OK;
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
        return CCERR_RSA_PADDING;
    }
    *out_len = len;
    return CCERR_OK;
}

/* Where the message of a block of type 2 starts. When there is none, the mask
   is 0 and the message is taken to be empty, so that every index stays in the
   block. */
static mask find_message(size_t k, const uint8_t *em, size_t *start)
{
    size_t at = 0;
    mask found = 0;
    mask good = is_zero(em[0]) & is_zero(em[1] ^ 0x02U);

    for (size_t i = 2; i < k; i++) {
        const mask here = is_zero(em[i]) & ~found;

        at |= (i + 1) & here;
        found |= here;
    }
    good &= found & ~is_less(at, 11); /* at least eight bytes of padding */
    *start = (at & good) | (k & ~good);
    return good;
}

int rsa_decode_eme_pkcs1v15(size_t k, uint8_t *em, size_t *out_len, uint8_t *out)
{
    size_t start;
    const mask good = find_message(k, em, &start);

    return release(k, em, 11, start, good, out_len, out);
}

int rsa_decode_oaep(const struct ccdigest_info *di, size_t k, uint8_t *em, size_t *out_len,
                    uint8_t *out, size_t label_len, const uint8_t *label)
{
    const size_t h = di->output_size;
    const size_t least = 2 * h + 2;
    uint8_t label_hash[CCK_MAX_STATE];
    size_t start = 0;
    mask found = 0;
    mask good;

    mgf1_xor(di, k - h - 1, em + 1 + h, h, em + 1);
    mgf1_xor(di, h, em + 1, k - h - 1, em + 1 + h);
    ccdigest(di, label_len, label, label_hash);

    good = is_zero(em[0]);
    good &= is_zero((size_t)cc_cmp_safe(h, em + 1 + h, label_hash));
    for (size_t i = least - 1; i < k; i++) {
        const mask one = is_zero(em[i] ^ 0x01U) & ~found;
        const mask zero = is_zero(em[i]);

        start |= (i + 1) & one;
        good &= found | one | zero;
        found |= one;
    }
    good &= found;
    start = (start & good) | (k & ~good);
    return release(k, em, least, start, good, out_len, out);
}

/* ---- the same on limbs, for whoever does the raw operation -------------- */

/* A block of r_size bytes out of its limbs, as long as nothing is above it. */
static int block_from_limbs(size_t r_size, uint8_t *em, const cc_unit *s)
{
    const cc_size n = ccn_nof_size(r_size);
    const size_t top_bits = 8 * (r_size % sizeof(cc_unit));
    cc_unit above = top_bits == 0 ? 0 : s[n - 1] >> top_bits;

    above = ccn_mask_nonzero(above);
    cc_declassify(sizeof(above), &above);
    if (above != 0) {
        return CCERR_PARAMETER;
    }
    ccn_write_uint_padded(n, s, r_size, em);
    return CCERR_OK;
}

int ccrsa_eme_pkcs1v15_encode(struct ccrng_state *rng, size_t r_size, cc_unit *r, size_t in_len,
                              const uint8_t *in)
{
    if (rng == NULL || r == NULL || r_size == 0 || r_size > MAX_BYTES) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(r_size, em);
        const int status = rsa_encode_eme_pkcs1v15(rng, r_size, em, in_len, in);

        if (status == CCERR_OK) {
            (void)ccn_read_uint(ccn_nof_size(r_size), r, r_size, em);
        }
        cc_clear(r_size, em);
        return status;
    }
}

int ccrsa_oaep_encode(const struct ccdigest_info *di, struct ccrng_state *rng, size_t r_size,
                      cc_unit *r, size_t in_len, const uint8_t *in)
{
    if (di == NULL || rng == NULL || r == NULL || r_size == 0 || r_size > MAX_BYTES) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(r_size, em);
        const int status = rsa_encode_oaep(di, rng, r_size, em, in_len, in, 0, NULL);

        if (status == CCERR_OK) {
            (void)ccn_read_uint(ccn_nof_size(r_size), r, r_size, em);
        }
        cc_clear(r_size, em);
        return status;
    }
}

int ccrsa_eme_pkcs1v15_decode(size_t *out_len, uint8_t *out, size_t r_size, const cc_unit *s)
{
    if (out_len == NULL || out == NULL || s == NULL || r_size < 11 || r_size > MAX_BYTES) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(r_size, em);
        int status = block_from_limbs(r_size, em, s);

        if (status == CCERR_OK) {
            status = rsa_decode_eme_pkcs1v15(r_size, em, out_len, out);
        }
        cc_clear(r_size, em);
        return status;
    }
}

int ccrsa_oaep_decode(const struct ccdigest_info *di, size_t *out_len, uint8_t *out, size_t r_size,
                      const cc_unit *s)
{
    if (di == NULL || out_len == NULL || out == NULL || s == NULL ||
        r_size < 2 * di->output_size + 2 || r_size > MAX_BYTES) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(r_size, em);
        int status = block_from_limbs(r_size, em, s);

        if (status == CCERR_OK) {
            status = rsa_decode_oaep(di, r_size, em, out_len, out, 0, NULL);
        }
        cc_clear(r_size, em);
        return status;
    }
}

/* ---- PKCS #1 v1.5 with implicit rejection -------------------------------- */

/*
 * draft-irtf-cfrg-rsa-guidance, section 7: what comes out for a wrong block is
 * a pseudorandom function of the private exponent and the ciphertext, so that
 * the same ciphertext always gives the same message, wrong or right.
 */
#define KDK_BYTES 32
#define CANDIDATES 128

/* PRF(key, label) of out_len bytes: blocks of HMAC(key, I || label || bits). */
static void rejection_prf(const uint8_t *key, size_t label_len, const char *label, size_t out_len,
                          uint8_t *out)
{
    const struct ccdigest_info *di = ccsha256_di();
    const uint8_t bits[2] = {(uint8_t)(out_len >> 5), (uint8_t)(out_len << 3)};
    uint8_t block[KDK_BYTES];
    cchmac_di_decl(di, ctx);

    for (unsigned i = 0; out_len != 0; i++) {
        const uint8_t index[2] = {(uint8_t)(i >> 8), (uint8_t)i};
        const size_t take = out_len < sizeof(block) ? out_len : sizeof(block);

        cchmac_init(di, ctx, KDK_BYTES, key);
        cchmac_update(di, ctx, sizeof(index), index);
        cchmac_update(di, ctx, label_len, label);
        cchmac_update(di, ctx, sizeof(bits), bits);
        cchmac_final(di, ctx, block);
        memcpy(out, block, take);
        out += take;
        out_len -= take;
    }
    cc_clear(sizeof(block), block);
}

/* The key for one ciphertext: HMAC(SHA-256(d), ciphertext), both k bytes. */
static void rejection_key(ccrsa_full_ctx_t fk, size_t k, const uint8_t *cipher, uint8_t *key)
{
    const struct ccdigest_info *di = ccsha256_di();
    uint8_t hashed[KDK_BYTES];
    rsa_block_decl(k, d);

    ccn_write_uint_padded(ccrsa_ctx_n(fk), ccrsa_ctx_d(fk), k, d);
    ccdigest(di, k, d, hashed);
    cchmac(di, sizeof(hashed), hashed, k, cipher, key);
    cc_clear(k, d);
    cc_clear(sizeof(hashed), hashed);
}

/* The last of the candidates that fits is the length of the message. */
static size_t rejection_length(size_t k, const uint8_t *key)
{
    const size_t limit = k - 10; /* one more than the longest message */
    uint8_t candidates[2 * CANDIDATES];
    size_t bits = limit;
    size_t len = 0;

    for (unsigned shift = 1; shift < 16; shift <<= 1) {
        bits |= bits >> shift;
    }
    rejection_prf(key, 6, "length", sizeof(candidates), candidates);
    for (size_t i = 0; i < sizeof(candidates); i += 2) {
        const size_t candidate = ((size_t)candidates[i] << 8 | candidates[i + 1]) & bits;
        const mask fits = is_less(candidate, limit);

        len = (candidate & fits) | (len & ~fits);
    }
    cc_clear(sizeof(candidates), candidates);
    return len;
}

int ccrsa_eme_pkcs1v15_decode_safe(ccrsa_full_ctx_t fk, size_t *out_len, uint8_t *out,
                                   size_t r_size, const cc_unit *s)
{
    cc_size n;

    if (fk == NULL || out_len == NULL || out == NULL || s == NULL) {
        return CCERR_PARAMETER;
    }
    n = ccrsa_ctx_n(fk);
    if (n == 0 || n > CCZP_MAX_N || r_size != ccrsa_block_size(ccrsa_ctx_public(fk)) ||
        r_size < 11 || *out_len < r_size - 11) {
        return CCERR_PARAMETER;
    }
    {
        uint8_t key[KDK_BYTES];
        ccn_ws_decl(n, c);
        rsa_block_decl(r_size, em);
        rsa_block_decl(r_size, other);
        size_t start;
        size_t other_start;
        mask good;
        int status;

        /* The caller has the block, not the ciphertext, which is block^e. */
        status = ccrsa_pub_crypt(ccrsa_ctx_public(fk), c, s);
        if (status != CCERR_OK) {
            return status;
        }
        ccn_write_uint_padded(n, c, r_size, em);
        rejection_key(fk, r_size, em, key);
        rejection_prf(key, 7, "message", r_size, other);
        other_start = r_size - rejection_length(r_size, key);

        ccn_write_uint_padded(n, s, r_size, em);
        good = find_message(r_size, em, &start);
        for (size_t i = 0; i < r_size; i++) {
            em[i] = (uint8_t)((em[i] & good) | (other[i] & ~good));
        }
        start = (start & good) | (other_start & ~good);
        status = release(r_size, em, 11, start, ~(mask)0, out_len, out);

        cc_clear(sizeof(key), key);
        cc_clear(r_size, em);
        cc_clear(r_size, other);
        return status;
    }
}
