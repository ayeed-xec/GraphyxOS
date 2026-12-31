/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The encodings of RFC 8017 that Kernel/libcc_kext gives without the raw
 * operation, against those of OpenSSL in the same process, and against blocks
 * that a forger would make.
 */

#include <corecrypto/ccrsa_priv.h>
#include <corecrypto/ccsha.h>

/* Only the old interface gives the encodings alone. */
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../libcc_kext_rsa_openssl/keys.h"
#include "rejected.h"

#define MAX CCRSA_MAX_MODULUS_BYTES
#define LIMBS ccn_nof(CCRSA_MAX_MODULUS_BITS)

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

/* What only the test needs has to work. */
#define MUST(_c_)                                                                                  \
    do {                                                                                           \
        if (!(_c_)) {                                                                              \
            fprintf(stderr, "%d: %s\n", __LINE__, #_c_);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static struct ccrng_state *rng;

static int broken_generate(struct ccrng_state *state, size_t len, void *out)
{
    (void)state;
    memset(out, 0, len);
    return -1;
}
static struct ccrng_state broken = {.generate = broken_generate};

static size_t below(size_t limit)
{
    uint32_t x;

    MUST(ccrng_generate(rng, sizeof(x), &x) == 0);
    return x % limit;
}

struct digest {
    const struct ccdigest_info *di;
    const uint8_t *oid;
    const EVP_MD *md;
};
static struct digest digests[5];

/* Copies of exactly this size, so that ASan sees a step past either end. */
static uint8_t *copy_of(size_t len, const void *in)
{
    uint8_t *out = malloc(len == 0 ? 1 : len);

    MUST(out != NULL);
    memcpy(out, in, len);
    return out;
}

/* ---- EMSA-PKCS1-v1_5 ----------------------------------------------------- */

static int accepts(size_t k, const uint8_t *em, const struct digest *d, const uint8_t *hash)
{
    uint8_t *exact = copy_of(k, em);
    const int status = ccrsa_emsa_pkcs1v15_verify(k, exact, d->di->output_size, hash, d->oid);

    free(exact);
    CHECK(status == CCERR_OK || status == CCERR_INVALID_SIGNATURE || status == CCERR_PARAMETER);
    return status == CCERR_OK;
}

/* RFC 8017 section 9.2, written out from its notes. */
static size_t digest_info(const struct digest *d, const uint8_t *hash, uint8_t *out)
{
    const size_t h = d->di->output_size;
    const size_t oid = d->oid[1] + 2U;
    uint8_t *p = out;

    *p++ = 0x30;
    *p++ = (uint8_t)(oid + h + 6);
    *p++ = 0x30;
    *p++ = (uint8_t)(oid + 2);
    memcpy(p, d->oid, oid);
    p += oid;
    *p++ = 5;
    *p++ = 0;
    *p++ = 4;
    *p++ = (uint8_t)h;
    memcpy(p, hash, h);
    return (size_t)(p - out) + h;
}

static void block_of(size_t k, uint8_t *em, size_t padding, size_t len, const uint8_t *info)
{
    memset(em, 0xee, k);
    em[0] = 0;
    em[1] = 1;
    memset(em + 2, 0xff, padding);
    em[2 + padding] = 0;
    memcpy(em + 3 + padding, info, len);
}

static void check_pkcs1v15(size_t k, const struct digest *d)
{
    const size_t h = d->di->output_size;
    uint8_t hash[64], info[128], want[MAX], *em = malloc(k);
    size_t len;

    MUST(em != NULL && ccrng_generate(rng, sizeof(hash), hash) == 0);
    len = digest_info(d, hash, info);
    if (k < len + 11) {
        CHECK(ccrsa_emsa_pkcs1v15_encode(k, em, h, hash, d->oid) == CCERR_PARAMETER);
        CHECK(ccrsa_emsa_pkcs1v15_verify(k, em, h, hash, d->oid) != CCERR_OK);
        free(em);
        return;
    }
    MUST(RSA_padding_add_PKCS1_type_1(want, (int)k, info, (int)len) == 1);
    CHECK(ccrsa_emsa_pkcs1v15_encode(k, em, h, hash, d->oid) == CCERR_OK &&
          memcmp(em, want, k) == 0);
    CHECK(accepts(k, em, d, hash));
    /* One wrong bit anywhere. */
    for (size_t i = 0; i < k; i++) {
        em[i] ^= (uint8_t)(1 << below(8));
        CHECK(!accepts(k, em, d, hash));
        em[i] = want[i];
    }

    /* Bleichenbacher's forgery for e = 3 (2006): short padding, then rubbish. */
    for (size_t padding = 0; padding < k - 3 - len; padding++) {
        block_of(k, em, padding, len, info);
        CHECK(!accepts(k, em, d, hash));
    }
    /* The rubbish in the parameters of the algorithm instead (2008). */
    if (k > len + 24) {
        uint8_t loose[MAX];
        const size_t oid = d->oid[1] + 2U;
        const size_t room = 12;

        memcpy(loose, info, len);
        loose[1] = (uint8_t)(loose[1] + room);
        loose[3] = (uint8_t)(loose[3] + room);
        loose[5 + oid] = (uint8_t)room;
        memset(loose + 6 + oid, 0x41, room);
        memcpy(loose + 6 + oid + room, info + 6 + oid, len - 6 - oid);
        block_of(k, em, k - 3 - len - room, len + room, loose);
        CHECK(!accepts(k, em, d, hash));
        /* A length in more bytes than it needs. */
        loose[0] = 0x30;
        loose[1] = 0x81;
        memcpy(loose + 2, info + 1, len - 1);
        block_of(k, em, k - 3 - len - 1, len + 1, loose);
        CHECK(!accepts(k, em, d, hash));
        /* No NULL: OpenSSL takes this one, the encoding does not have it. */
        memcpy(loose, info, 4 + oid);
        loose[1] = (uint8_t)(info[1] - 2);
        loose[3] = (uint8_t)(info[3] - 2);
        memcpy(loose + 4 + oid, info + 6 + oid, len - 6 - oid);
        block_of(k, em, k - 3 - len + 2, len - 2, loose);
        CHECK(!accepts(k, em, d, hash));
    }

    /* Without a DigestInfo, and lengths that are not those of the hash. */
    CHECK(ccrsa_emsa_pkcs1v15_encode(k, em, h, hash, NULL) == CCERR_OK);
    MUST(RSA_padding_add_PKCS1_type_1(want, (int)k, hash, (int)h) == 1);
    CHECK(memcmp(em, want, k) == 0);
    CHECK(ccrsa_emsa_pkcs1v15_verify(k, em, h, hash, NULL) == CCERR_OK);
    CHECK(!accepts(k, em, d, hash));
    CHECK(ccrsa_emsa_pkcs1v15_encode(k, em, h - 1, hash, d->oid) == CCERR_OK);
    CHECK(!accepts(k, em, d, hash));
    free(em);
}

/* ---- EMSA-PSS ------------------------------------------------------------ */

static void check_pss(RSA *rsa, const struct digest *d, const struct digest *mgf)
{
    const size_t bits = (size_t)RSA_bits(rsa) - 1;
    const size_t size = bits / 8 + 1;
    const size_t em_len = (bits + 7) / 8;
    const size_t h = d->di->output_size;
    const size_t most = em_len >= h + 2 ? em_len - h - 2 : 0;
    const size_t salts[] = {0, 1, h, most == 0 ? 0 : most - 1, most};
    uint8_t hash[64], salt[MAX], theirs[MAX], *em = malloc(size);

    MUST(em != NULL && ccrng_generate(rng, sizeof(hash), hash) == 0 &&
         ccrng_generate(rng, sizeof(salt), salt) == 0);
    for (int i = 0; i < 5; i++) {
        const size_t s = salts[i];
        uint8_t *exact = copy_of(s, salt);

        if (em_len < h + s + 2) {
            CHECK(ccrsa_emsa_pss_encode(d->di, mgf->di, s, exact, h, hash, bits, em) ==
                  CCERR_PARAMETER);
            free(exact);
            continue;
        }
        CHECK(ccrsa_emsa_pss_encode(d->di, mgf->di, s, exact, h, hash, bits, em) == CCERR_OK);
        free(exact);
        CHECK(RSA_verify_PKCS1_PSS_mgf1(rsa, hash, d->md, mgf->md, em, (int)s) == 1);
        CHECK(ccrsa_emsa_pss_decode(d->di, mgf->di, s, h, hash, bits, em) == CCERR_OK);
        MUST(RSA_padding_add_PKCS1_PSS_mgf1(rsa, theirs, hash, d->md, mgf->md, (int)s) == 1);
        memcpy(em, theirs, size);
        CHECK(ccrsa_emsa_pss_decode(d->di, mgf->di, s, h, hash, bits, em) == CCERR_OK);
        CHECK(ccrsa_emsa_pss_decode(d->di, mgf->di, s + 1, h, hash, bits, em) != CCERR_OK);
        CHECK(s == 0 ||
              ccrsa_emsa_pss_decode(d->di, mgf->di, s - 1, h, hash, bits, em) != CCERR_OK);
        for (size_t at = 0; at < size; at += 1 + size / 60) {
            em[at] ^= (uint8_t)(1 << below(8));
            CHECK(ccrsa_emsa_pss_decode(d->di, mgf->di, s, h, hash, bits, em) != CCERR_OK);
            em[at] = theirs[at];
        }
        /* The bits above em_bits. */
        for (size_t bit = bits; bit < 8 * size; bit++) {
            em[size - 1 - bit / 8] ^= (uint8_t)(1 << bit % 8);
            CHECK(ccrsa_emsa_pss_decode(d->di, mgf->di, s, h, hash, bits, em) != CCERR_OK);
            em[size - 1 - bit / 8] ^= (uint8_t)(1 << bit % 8);
        }
        hash[h - 1] ^= 1;
        CHECK(ccrsa_emsa_pss_decode(d->di, mgf->di, s, h, hash, bits, em) != CCERR_OK);
        hash[h - 1] ^= 1;
    }
    CHECK(ccrsa_emsa_pss_encode(d->di, mgf->di, SIZE_MAX, salt, h, hash, bits, em) != CCERR_OK);
    CHECK(ccrsa_emsa_pss_decode(d->di, mgf->di, SIZE_MAX, h, hash, bits, em) != CCERR_OK);
    CHECK(ccrsa_emsa_pss_decode(d->di, mgf->di, SIZE_MAX - h, h, hash, bits, em) != CCERR_OK);
    free(em);
}

/* ---- encryption ---------------------------------------------------------- */

static cc_unit *limbs_of(size_t k, const uint8_t *em)
{
    cc_unit *out = malloc(ccn_sizeof_size(k));

    MUST(out != NULL && ccn_read_uint(ccn_nof_size(k), out, k, em) == 0);
    return out;
}

/* A decoder's answer next to OpenSSL's, whose is -1 for a refusal. */
static void same_answer(int status, size_t len, size_t room, const uint8_t *out, int their_len,
                        const uint8_t *theirs)
{
    if (their_len >= 0 && (size_t)their_len <= room) {
        CHECK(status == CCERR_OK && len == (size_t)their_len && memcmp(out, theirs, len) == 0);
    }
    else {
        CHECK(status == CCERR_RSA_PADDING && len == room);
        len = 0;
    }
    /* Nothing is written behind the message. */
    while (len < room && out[len] == 0x77) {
        len++;
    }
    CHECK(len == room);
}

static void decode_both(size_t k, const uint8_t *em, size_t room, const struct digest *d)
{
    cc_unit *r = limbs_of(k, em);
    uint8_t *out = malloc(room + 1), theirs[MAX];
    size_t len = room;
    int status;
    int their_len;

    MUST(out != NULL);
    memset(out, 0x77, room + 1);
    if (d == NULL) {
        status = ccrsa_eme_pkcs1v15_decode(&len, out, k, r);
        their_len = em[0] != 0
                        ? -1
                        : RSA_padding_check_PKCS1_type_2(theirs, MAX, em + 1, (int)k - 1, (int)k);
    }
    else {
        status = ccrsa_oaep_decode(d->di, &len, out, k, r);
        their_len = em[0] != 0 ? -1
                               : RSA_padding_check_PKCS1_OAEP_mgf1(theirs, MAX, em + 1, (int)k - 1,
                                                                   (int)k, NULL, 0, d->md, d->md);
    }
    same_answer(status, len, room, out, their_len, theirs);
    CHECK(out[room] == 0x77);
    free(out);
    free(r);
}

static void check_encryption(size_t k, const struct digest *d)
{
    const size_t most = d == NULL ? k - 11 : k - 2 * d->di->output_size - 2;
    const size_t lengths[] = {0, 1, most / 2, most};
    uint8_t message[MAX], em[MAX], theirs[MAX];
    cc_unit *r = malloc(ccn_sizeof_size(k));

    MUST(r != NULL && ccrng_generate(rng, sizeof(message), message) == 0);
    for (int i = 0; i < 4; i++) {
        const size_t size = lengths[i];
        uint8_t *exact = copy_of(size, message);
        int len;

        if (d == NULL) {
            CHECK(ccrsa_eme_pkcs1v15_encode(rng, k, r, size, exact) == CCERR_OK);
            ccn_write_uint_padded(ccn_nof_size(k), r, k, em);
            len = RSA_padding_check_PKCS1_type_2(theirs, MAX, em + 1, (int)k - 1, (int)k);
        }
        else {
            CHECK(ccrsa_oaep_encode(d->di, rng, k, r, size, exact) == CCERR_OK);
            ccn_write_uint_padded(ccn_nof_size(k), r, k, em);
            len = RSA_padding_check_PKCS1_OAEP_mgf1(theirs, MAX, em + 1, (int)k - 1, (int)k, NULL,
                                                    0, d->md, d->md);
        }
        CHECK(em[0] == 0 && len == (int)size && memcmp(theirs, message, size) == 0);
        if (d == NULL) {
            MUST(RSA_padding_add_PKCS1_type_2(em, (int)k, exact, (int)size) == 1);
        }
        else {
            MUST(RSA_padding_add_PKCS1_OAEP_mgf1(em, (int)k, exact, (int)size, NULL, 0, d->md,
                                                 d->md) == 1);
        }
        free(exact);
        decode_both(k, em, k, d);
        decode_both(k, em, size, d);
        if (size != 0) {
            decode_both(k, em, size - 1, d);
        }
        for (int j = 0; j < 60; j++) {
            const size_t at = j < 12 ? (size_t)j : below(k);
            const uint8_t before = em[at];

            em[at] = j % 3 == 0 ? 0 : (uint8_t)(before ^ 1 << below(8));
            decode_both(k, em, k, d);
            em[at] = before;
        }
    }
    if (d == NULL) {
        CHECK(ccrsa_eme_pkcs1v15_encode(rng, k, r, most + 1, message) == CCERR_RSA_MESSAGE_SIZE);
        CHECK(ccrsa_eme_pkcs1v15_encode(&broken, k, r, 1, message) != CCERR_OK);
    }
    else {
        CHECK(ccrsa_oaep_encode(d->di, rng, k, r, most + 1, message) == CCERR_RSA_MESSAGE_SIZE);
        CHECK(ccrsa_oaep_encode(d->di, &broken, k, r, 1, message) != CCERR_OK);
    }
    free(r);
}

/* ---- implicit rejection -------------------------------------------------- */

struct primes {
    size_t bits;
    unsigned long e;
    size_t p_len;
    const uint8_t *p;
    size_t q_len;
    const uint8_t *q;
};

static void check_rejection(const struct primes *key)
{
    const size_t k = (key->bits + 7) / 8;
    const uint8_t e[3] = {key->e >> 16 & 0xff, key->e >> 8 & 0xff, key->e & 0xff};
    ccrsa_full_ctx_t fk = malloc(ccrsa_full_ctx_size(k));
    uint8_t em[MAX], out[MAX], again[MAX], digest[32];
    cc_unit x[LIMBS];
    cc_unit *r;
    size_t len;

    now_bits = key->bits;
    MUST(fk != NULL);
    ccrsa_ctx_n(fk) = ccn_nof_size(k);
    MUST(ccrsa_make_priv(fk, 3, e, key->p_len, key->p, key->q_len, key->q) == 0 &&
         ccrsa_block_size(ccrsa_ctx_public(fk)) == k);
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        if (rejected[i].bits != key->bits) {
            continue;
        }
        em[0] = 0;
        for (size_t j = 1; j < k; j++) {
            em[j] = (uint8_t)(31 * j + 7 * rejected[i].seed + j * j);
        }
        r = limbs_of(k, em);
        MUST(ccrsa_priv_crypt(fk, r, r) == 0);
        memset(out, 0x77, sizeof(out));
        len = k - 11;
        CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k, r) == CCERR_OK &&
              len == rejected[i].len);
        ccdigest(ccsha256_di(), len, out, digest);
        CHECK(memcmp(digest, rejected[i].digest, sizeof(digest)) == 0);
        CHECK(out[len] == 0x77);
        /* The same each time, or two questions would tell. */
        len = k - 11;
        CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, again, k, r) == CCERR_OK &&
              len == rejected[i].len && memcmp(out, again, len) == 0);
        len = k - 12;
        CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, again, k, r) == CCERR_PARAMETER);
        len = k;
        CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, again, k - 1, r) == CCERR_PARAMETER);
        free(r);
    }
    /* A good block gives its message. */
    for (size_t size = 0; size <= k - 11; size += 1 + k / 7) {
        MUST(ccrng_generate(rng, sizeof(again), again) == 0 &&
             RSA_padding_add_PKCS1_type_2(em, (int)k, again, (int)size) == 1);
        r = limbs_of(k, em);
        memset(out, 0x77, sizeof(out));
        len = k - 11;
        CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k, r) == CCERR_OK && len == size &&
              memcmp(out, again, size) == 0 && out[size] == 0x77);
        free(r);
    }
    /* Not below the modulus. */
    ccn_set(ccrsa_ctx_n(fk), x, ccrsa_ctx_m(fk));
    len = k - 11;
    CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k, x) != CCERR_OK);
    free(fk);
}

/* ---- sizes that no block has --------------------------------------------- */

static void check_sizes(void)
{
    uint8_t bytes[MAX + 1] = {0}, out[MAX];
    cc_unit x[LIMBS + 1] = {0};
    size_t len;

    now_bits = 0;
    for (size_t k = 0; k < 24; k++) {
        CHECK(ccrsa_emsa_pkcs1v15_encode(k, out, 32, bytes, digests[2].oid) != CCERR_OK);
        CHECK(ccrsa_emsa_pkcs1v15_verify(k, bytes, 32, bytes, digests[2].oid) != CCERR_OK);
        CHECK(ccrsa_emsa_pss_encode(digests[2].di, digests[2].di, 0, bytes, 32, bytes, 8 * k,
                                    out) != CCERR_OK);
        CHECK(ccrsa_emsa_pss_decode(digests[2].di, digests[2].di, 0, 32, bytes, 8 * k, bytes) !=
              CCERR_OK);
        len = sizeof(out);
        CHECK(ccrsa_eme_pkcs1v15_decode(&len, out, k, x) != CCERR_OK);
        CHECK(ccrsa_oaep_decode(digests[2].di, &len, out, k, x) != CCERR_OK);
        CHECK(ccrsa_oaep_encode(digests[2].di, rng, k, x, 0, bytes) != CCERR_OK);
        CHECK(k >= 11 || ccrsa_eme_pkcs1v15_encode(rng, k, x, 0, bytes) != CCERR_OK);
        CHECK(len == sizeof(out));
        memset(x, 0, sizeof(x));
    }
    len = sizeof(out);
    CHECK(ccrsa_eme_pkcs1v15_decode(&len, out, MAX + 1, x) != CCERR_OK);
    CHECK(ccrsa_oaep_decode(digests[2].di, &len, out, MAX + 1, x) != CCERR_OK);
    CHECK(ccrsa_eme_pkcs1v15_encode(rng, MAX + 1, x, 0, bytes) != CCERR_OK);
    CHECK(ccrsa_oaep_encode(digests[2].di, rng, MAX + 1, x, 0, bytes) != CCERR_OK);
}

static void check_size(size_t bits)
{
    const size_t k = (bits + 7) / 8;
    RSA *rsa = RSA_new();
    BIGNUM *n = BN_new();
    BIGNUM *e = BN_new();

    now_bits = bits;
    /* OpenSSL asks a key only for its length here. */
    MUST(rsa != NULL && BN_set_bit(n, (int)bits - 1) && BN_set_bit(n, 0) && BN_set_word(e, 3) &&
         RSA_set0_key(rsa, n, e, NULL));
    for (int i = 0; i < 5; i++) {
        check_pkcs1v15(k, &digests[i]);
        check_pss(rsa, &digests[i], &digests[i]);
        check_pss(rsa, &digests[i], &digests[(i + 2) % 5]);
        if (k >= 2 * digests[i].di->output_size + 2) {
            check_encryption(k, &digests[i]);
        }
    }
    check_encryption(k, NULL);
    RSA_free(rsa);
}

/* check [part parts [seed]] */
int main(int argc, char **argv)
{
    static const size_t sizes[] = {512,  513,  520,  1023, 1024, 1025, 1026, 1031,
                                   2048, 2049, 3072, 4095, 4096, 6145, 7681, 8192};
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

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        if (job++ % parts == part) {
            check_size(sizes[i]);
        }
    }
    if (job++ % parts == part) {
        check_rejection(
            &(struct primes){1024, 65537, sizeof(p_1024), p_1024, sizeof(q_1024), q_1024});
        check_rejection(
            &(struct primes){2048, 65537, sizeof(p_2048), p_2048, sizeof(q_2048), q_2048});
        check_sizes();
    }
    for (size_t i = 0; i < sizeof(long_keys) / sizeof(long_keys[0]); i++) {
        if (job++ % parts == part) {
            check_rejection(&(struct primes){long_keys[i].bits, long_keys[i].e, long_keys[i].p_len,
                                             long_keys[i].p, long_keys[i].q_len, long_keys[i].q});
        }
    }
    printf("pad: %lu passed, %lu failed\n", passed, failed);
    return failed != 0;
}
