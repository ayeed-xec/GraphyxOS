/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Diffie-Hellman of Kernel/libcc_kext against OpenSSL in the same process, and
 * against public values, room and generators that have to be refused.
 */

#include <corecrypto/ccdh_gp.h>

#include <openssl/bn.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BYTES 192
#define ROUNDS 40

static unsigned long passed;
static unsigned long failed;

#define CHECK(_c_)                                                                                 \
    do {                                                                                           \
        if (_c_) {                                                                                 \
            passed++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            failed++;                                                                              \
            fprintf(stderr, "%d: %s\n", __LINE__, #_c_);                                           \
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

static ccdh_const_gp_t gp;
static BIGNUM *prime;
static BN_CTX *bn_ctx;

static int broken_generate(struct ccrng_state *state, size_t len, void *out)
{
    (void)state;
    memset(out, 0xff, len);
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

/* Contexts have exactly the size the header says, so that ASan sees a step past. */
static ccdh_full_ctx_t new_key(void)
{
    ccdh_full_ctx_t key = malloc(ccdh_full_ctx_size(ccdh_ccn_size(gp)));

    MUST(key != NULL);
    memset(key, 0xa5, ccdh_full_ctx_size(ccdh_ccn_size(gp)));
    ccdh_ctx_init(gp, ccdh_ctx_public(key));
    return key;
}

static ccdh_pub_ctx_t new_pub(void)
{
    ccdh_pub_ctx_t pub = malloc(ccdh_pub_ctx_size(ccdh_ccn_size(gp)));

    MUST(pub != NULL);
    memset(pub, 0xa5, ccdh_pub_ctx_size(ccdh_ccn_size(gp)));
    ccdh_ctx_init(gp, pub);
    return pub;
}

static BIGNUM *bignum(cc_size n, const cc_unit *limbs)
{
    BIGNUM *bn = BN_lebin2bn((const unsigned char *)limbs, (int)ccn_sizeof_n(n), NULL);

    MUST(bn != NULL);
    return bn;
}

static int same(cc_size n, const cc_unit *limbs, const BIGNUM *want)
{
    BIGNUM *bn = bignum(n, limbs);
    const int equal = BN_cmp(bn, want) == 0;

    BN_free(bn);
    return equal;
}

static void check_group(void)
{
    const cc_size n = ccdh_gp_n(gp);
    BIGNUM *want = BN_new();

    CHECK(n == 24 && ccdh_gp_prime_bitlen(gp) == 1536 && ccdh_ccn_size(gp) == BYTES);
    CHECK(same(n, ccdh_gp_prime(gp), prime));
    MUST(BN_lshift(want, BN_value_one(), 3072) && BN_mod(want, want, prime, bn_ctx));
    CHECK(same(n, cczp_r2(ccdh_gp_zp(gp)), want));
    MUST(BN_lshift(want, BN_value_one(), 1537) && BN_mod(want, want, prime, bn_ctx));
    CHECK(same(n, cczp_r2(ccdh_gp_zp(gp)) + n, want));
    CHECK(ccdh_gp_prime(gp)[0] * gp->zp.n0 == ~(cc_unit)0);
    BN_free(want);
}

/* The secret of `key` and `peer`, a BIGNUM; its length, 0 when it was refused. */
static size_t secret_of(ccdh_full_ctx_t key, const BIGNUM *peer, uint8_t out[BYTES])
{
    uint8_t bytes[BYTES];
    ccdh_pub_ctx_t pub = new_pub();
    uint8_t *room = malloc(BYTES);
    size_t len = BYTES;

    MUST(room != NULL && BN_bn2binpad(peer, bytes, BYTES) == BYTES);
    if (ccdh_import_pub(gp, sizeof(bytes), bytes, pub) != 0 ||
        ccdh_compute_shared_secret(key, pub, &len, room, NULL) != 0) {
        len = 0;
    }
    memcpy(out, room, len);
    free(room);
    free(pub);
    return len;
}

/* `key` with a peer whose private number is `theirs`. */
static size_t check_exchange(ccdh_full_ctx_t key, const BIGNUM *theirs)
{
    uint8_t got[BYTES], want[BYTES], bytes[BYTES];
    BIGNUM *two = BN_new();
    BIGNUM *peer = BN_new();
    BIGNUM *mine = BN_new();
    BIGNUM *secret = BN_new();
    size_t len;
    int want_len;

    MUST(BN_set_word(two, 2) && BN_mod_exp(peer, two, theirs, prime, bn_ctx));
    CHECK(ccdh_export_pub_size(ccdh_ctx_public(key)) == BYTES);
    ccdh_export_pub(ccdh_ctx_public(key), bytes);
    MUST(BN_bin2bn(bytes, BYTES, mine) != NULL && BN_mod_exp(secret, mine, theirs, prime, bn_ctx));
    want_len = BN_bn2bin(secret, want);
    len = secret_of(key, peer, got);
    CHECK(len == (size_t)want_len && memcmp(got, want, len) == 0);
    BN_free(two);
    BN_free(peer);
    BN_free(mine);
    BN_free(secret);
    return len;
}

static void check_keys(struct ccrng_state *rng)
{
    BIGNUM *theirs = BN_new();
    BIGNUM *two = BN_new();
    BIGNUM *want = BN_new();
    cc_unit before[24] = {0};

    MUST(BN_set_word(two, 2));
    for (int i = 0; i < ROUNDS; i++) {
        ccdh_full_ctx_t key = new_key();
        uint8_t bytes[48];
        BIGNUM *x;

        CHECK(ccdh_generate_key(gp, rng, key) == 0);
        CHECK(ccn_bitlen(24, ccdh_ctx_x(key)) <= 256 && ccn_bitlen(24, ccdh_ctx_x(key)) > 200);
        CHECK(ccn_cmp(24, before, ccdh_ctx_x(key)) != 0);
        ccn_set(24, before, ccdh_ctx_x(key));
        x = bignum(24, ccdh_ctx_x(key));
        MUST(BN_mod_exp(want, two, x, prime, bn_ctx));
        CHECK(same(24, ccdh_ctx_y(key), want));

        /* The peer may have a longer private number than ours. */
        MUST(ccrng_generate(rng, sizeof(bytes), bytes) == 0);
        MUST(BN_bin2bn(bytes, sizeof(bytes), theirs) != NULL);
        check_exchange(key, theirs);
        BN_free(x);
        free(key);
    }

    /* One secret in 256 is a byte shorter: go on until one is. */
    {
        ccdh_full_ctx_t key = new_key();
        size_t len = BYTES;

        CHECK(ccdh_generate_key(gp, rng, key) == 0);
        MUST(BN_set_word(theirs, 1000));
        for (int i = 0; i < 20000 && len == BYTES; i++) {
            BIGNUM *mine = bignum(24, ccdh_ctx_y(key));

            MUST(BN_add_word(theirs, 1) && BN_mod_exp(want, mine, theirs, prime, bn_ctx));
            len = (size_t)BN_num_bytes(want);
            BN_free(mine);
        }
        CHECK(check_exchange(key, theirs) == len && len < BYTES);
        free(key);
    }
    BN_free(theirs);
    BN_free(two);
    BN_free(want);
}

static void check_refusals(struct ccrng_state *rng)
{
    ccdh_full_ctx_t key = new_key();
    ccdh_full_ctx_t none = new_key();
    ccdh_pub_ctx_t pub = new_pub();
    uint8_t secret[BYTES], bytes[BYTES + 3], room[BYTES], clean[BYTES];
    BIGNUM *y = BN_new();
    size_t len, whole;

    CHECK(ccdh_generate_key(gp, rng, key) == 0);

    /* 0, 1, p - 1, p, p + 1 and all ones give the secret away; their neighbours do not. */
    BN_zero(y);
    CHECK(secret_of(key, y, secret) == 0);
    MUST(BN_add_word(y, 1));
    CHECK(secret_of(key, y, secret) == 0);
    MUST(BN_add_word(y, 1));
    CHECK(secret_of(key, y, secret) != 0);
    MUST(BN_copy(y, prime) != NULL && BN_sub_word(y, 2));
    CHECK(secret_of(key, y, secret) != 0);
    for (int i = 0; i < 3; i++) {
        MUST(BN_add_word(y, 1));
        CHECK(secret_of(key, y, secret) == 0);
    }
    memset(bytes, 0xff, sizeof(bytes));
    CHECK(ccdh_import_pub(gp, BYTES, bytes, pub) != 0);
    CHECK(ccn_zero(24, ccdh_ctx_y(pub)));

    /* Length: zeros in front mean nothing, a longer number is refused. */
    memset(bytes, 0, sizeof(bytes));
    ccdh_export_pub(ccdh_ctx_public(none), bytes + 3);
    bytes[3] = 0x12;
    CHECK(ccdh_import_pub(gp, BYTES + 3, bytes, pub) == 0);
    CHECK(ccdh_import_pub(gp, BYTES, bytes + 3, pub) == 0);
    bytes[2] = 1;
    CHECK(ccdh_import_pub(gp, BYTES + 1, bytes + 2, pub) != 0);
    CHECK(ccdh_import_pub(gp, 1, (const uint8_t *)"\x05", pub) == 0);
    CHECK(ccn_bitlen(24, ccdh_ctx_y(pub)) == 3);
    CHECK(ccdh_import_pub(gp, 0, bytes, pub) == 0 && ccn_zero(24, ccdh_ctx_y(pub)));
    CHECK(ccdh_import_pub(gp, 1, NULL, pub) != 0 && ccdh_import_pub(gp, 1, bytes, NULL) != 0 &&
          ccdh_import_pub(NULL, 1, bytes, pub) != 0);

    /* Room one byte short is left alone; the exact length will do. */
    CHECK(ccdh_import_pub(gp, 1, (const uint8_t *)"\x05", pub) == 0);
    whole = sizeof(room);
    CHECK(ccdh_compute_shared_secret(key, pub, &whole, secret, rng) == 0);
    memset(room, 0x5a, sizeof(room));
    memset(clean, 0x5a, sizeof(clean));
    len = whole - 1;
    CHECK(ccdh_compute_shared_secret(key, pub, &len, room, rng) != 0);
    CHECK(len == whole - 1 && memcmp(room, clean, sizeof(room)) == 0);
    len = whole;
    CHECK(ccdh_compute_shared_secret(key, pub, &len, room, rng) == 0);
    CHECK(len == whole && memcmp(room, secret, whole) == 0);

    /* A peer that no import has seen is checked all the same. */
    memset(room, 0x5a, sizeof(room));
    ccn_seti(24, ccdh_ctx_y(pub), 1);
    len = sizeof(room);
    CHECK(ccdh_compute_shared_secret(key, pub, &len, room, rng) != 0);
    ccn_seti(24, ccdh_ctx_y(pub), 5);

    /* No generator, one that fails and one stuck on zero: no key, and nothing left of one. */
    for (int i = 0; i < 3; i++) {
        struct ccrng_state *bad[] = {NULL, &broken, &stuck};

        CHECK(ccdh_generate_key(gp, bad[i], none) != 0);
        CHECK(ccn_zero(48, ccdh_ctx_y(none)));
        len = sizeof(room);
        CHECK(ccdh_compute_shared_secret(none, pub, &len, room, rng) != 0);
    }
    CHECK(memcmp(room, clean, sizeof(room)) == 0);
    len = sizeof(room);
    CHECK(ccdh_generate_key(NULL, rng, none) != 0 && ccdh_generate_key(gp, rng, NULL) != 0);
    CHECK(ccdh_compute_shared_secret(NULL, pub, &len, room, rng) != 0 &&
          ccdh_compute_shared_secret(key, NULL, &len, room, rng) != 0 &&
          ccdh_compute_shared_secret(key, pub, NULL, room, rng) != 0 &&
          ccdh_compute_shared_secret(key, pub, &len, NULL, rng) != 0);
    ccdh_ctx_init(NULL, pub);
    CHECK(ccdh_compute_shared_secret(key, pub, &len, room, rng) != 0);
    BN_free(y);
    free(key);
    free(none);
    free(pub);
}

int main(int argc, char **argv)
{
    uint8_t seed[48] = "the seed, so that a failure happens again";
    const int part = argc > 2 ? atoi(argv[1]) : 0;

    seed[46] = (uint8_t)(argc > 3 ? atoi(argv[3]) : 0);
    seed[47] = (uint8_t)part;
    MUST(ccrng_seed(sizeof(seed), seed, 0, NULL, 0, NULL) == 0);
    gp = ccdh_gp_rfc3526group05();
    prime = BN_get_rfc3526_prime_1536(NULL);
    bn_ctx = BN_CTX_new();
    MUST(prime != NULL && bn_ctx != NULL);
    check_group();
    check_keys(ccrng(NULL));
    check_refusals(ccrng(NULL));
    BN_free(prime);
    BN_CTX_free(bn_ctx);
    printf("dh: %lu passed, %lu failed\n", passed, failed);
    return failed != 0;
}
