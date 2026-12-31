/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What Security's key files call in Kernel/libcc_kext, against published
 * answers and input that has to be refused, without another library. The suites
 * libcc_kext_der_openssl and libcc_kext_pad_openssl do the same next to OpenSSL.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccder_decode_eckey.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/ccrsa_priv.h>
#include <corecrypto/ccsha.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../libcc_kext_der_openssl/wrapped.h"
#include "../libcc_kext_pad_openssl/rejected.h"

static int passed;
static int failed;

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

static struct ccrng_state *rng;

static int broken_generate(struct ccrng_state *state, size_t len, void *out)
{
    (void)state;
    memset(out, 0, len);
    return -1;
}
static struct ccrng_state broken = {.generate = broken_generate};

/* ---- DER ------------------------------------------------------------------ */

static void check_der(void)
{
    /* X.690 8.1.3.5: 201 bytes; 8.3: 128 and -128 differ in a zero in front. */
    static const uint8_t two[] = {0x30, 0x07, 0x02, 0x02, 0x00, 0x80, 0x02, 0x01, 0x05};
    static const struct {
        size_t len;
        uint8_t bytes[14];
    } bad[] = {
        {2, {0x30, 0x00}},
        {5, {0x30, 0x03, 0x02, 0x01, 0x05}},                   /* one number */
        {8, {0x30, 0x06, 0x02, 0x01, 0x80, 0x02, 0x01, 0x05}}, /* negative */
        {9, {0x30, 0x07, 0x02, 0x02, 0x00, 0x05, 0x02, 0x01, 0x05}},
        {7, {0x30, 0x05, 0x02, 0x00, 0x02, 0x01, 0x05}}, /* no byte */
        {8, {0x30, 0x06, 0x04, 0x01, 0x05, 0x02, 0x01, 0x05}},
        {11, {0x30, 0x09, 0x02, 0x01, 0x05, 0x02, 0x01, 0x05, 0x02, 0x01, 0x05}}, /* three */
        {9, {0x30, 0x81, 0x06, 0x02, 0x01, 0x05, 0x02, 0x01, 0x05}}, /* a length too long */
        {8, {0x30, 0x80, 0x02, 0x01, 0x05, 0x02, 0x01, 0x05}},
        {8, {0x31, 0x06, 0x02, 0x01, 0x05, 0x02, 0x01, 0x05}},
        {8, {0x30, 0x07, 0x02, 0x01, 0x05, 0x02, 0x01, 0x05}},
        {8, {0x30, 0x06, 0x02, 0x04, 0x05, 0x02, 0x01, 0x05}}, /* past the sequence */
    };
    cc_unit r[1], s[1];
    uint8_t out[300];
    uint8_t *const end = out + sizeof(out);
    const uint8_t *body_end = NULL;
    size_t len = 0;

    CHECK(ccder_decode_seqii(1, r, s, two, two + sizeof(two)) == two + sizeof(two) && r[0] == 128 &&
          s[0] == 5);
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        r[0] = s[0] = 7;
        CHECK(ccder_decode_seqii(1, r, s, bad[i].bytes, bad[i].bytes + bad[i].len) == NULL &&
              r[0] == 0 && s[0] == 0);
    }
    CHECK(ccder_encode_tl(CCDER_CONTEXT_SPECIFIC | 201, 201, out, end) == end - 5 &&
          memcmp(end - 5, "\x9f\x81\x49\x81\xc9", 5) == 0);
    CHECK(ccder_encode_tl(CCDER_PRIVATE | CCDER_CONSTRUCTED | 30, 0, out, end) == end - 2 &&
          memcmp(end - 2, "\xfe\x00", 2) == 0);
    CHECK(ccder_encode_tl(CCDER_OCTET_STRING, 65536, out, end) == end - 5 &&
          memcmp(end - 5, "\x04\x83\x01\x00\x00", 5) == 0);
    CHECK(ccder_sizeof(CCDER_OCTET_STRING, SIZE_MAX) == SIZE_MAX);
    r[0] = 128;
    CHECK(ccder_sizeof_integer(1, r) == 4);
    CHECK(ccder_encode_integer(1, r, out, end) == end - 4 &&
          memcmp(end - 4, "\x02\x02\x00\x80", 4) == 0);

    /* No room, and NULL to go on from. */
    CHECK(ccder_encode_integer(1, r, end - 3, end) == NULL);
    CHECK(ccder_encode_integer(1, r, end - 1, end) == NULL);
    CHECK(ccder_encode_tl(CCDER_NULL, 0, out, NULL) == NULL);
    CHECK(ccder_encode_tl(CCDER_NULL, 0, NULL, end) == NULL);
    CHECK(ccder_encode_tl(CCDER_NULL, 0, end, out) == NULL);
    CHECK(ccder_encode_body(1, NULL, out, end) == NULL);
    CHECK(ccder_encode_body(0, NULL, out, end) == end);
    CHECK(ccder_encode_body(1, two, out, NULL) == NULL);
    CHECK(ccder_encode_constructed_tl(CCDER_CONSTRUCTED_SET, end, out, NULL) == NULL);
    CHECK(ccder_encode_constructed_tl(CCDER_CONSTRUCTED_SET, NULL, out, end) == NULL);
    CHECK(ccder_encode_constructed_tl(CCDER_CONSTRUCTED_SET, out, out, end) == NULL);
    CHECK(ccder_encode_constructed_tl(CCDER_CONSTRUCTED_SET, end, out, end) == end - 2);
    CHECK(ccder_decode_tl(CCDER_NULL, &len, NULL, end) == NULL);
    CHECK(ccder_decode_tl(CCDER_NULL, &len, two, NULL) == NULL);
    CHECK(ccder_decode_tl(CCDER_NULL, &len, two + 1, two) == NULL);
    CHECK(ccder_decode_sequence_tl(&body_end, two, two + 8) == NULL && body_end == NULL);
    CHECK(ccder_decode_sequence_tl(&body_end, two, two + 9) == two + 2 && body_end == two + 9);
}

static void check_oid(void)
{
    CHECK(ccoid_equal(CC_EC_OID_SECP256R1, CC_EC_OID_SECP256R1));
    CHECK(!ccoid_equal(CC_EC_OID_SECP256R1, CC_EC_OID_SECP192R1));
    CHECK(!ccoid_equal(CC_EC_OID_SECP256R1, CC_EC_OID_SECP384R1));
    CHECK(!ccoid_equal(NULL, CC_EC_OID_SECP384R1) && !ccoid_equal(CC_EC_OID_SECP384R1, NULL));
    CHECK(ccoid_size(CC_EC_OID_SECP256R1) == 10 && ccoid_size(CC_EC_OID_SECP521R1) == 7);
}

/* ---- keys of elliptic curves ---------------------------------------------- */

/* RFC 6979 A.2.5, as RFC 5915 writes it. */
static const uint8_t p256_file[] = {
    0x30, 0x77, 0x02, 0x01, 0x01, 0x04, 0x20, 0xc9, 0xaf, 0xa9, 0xd8, 0x45, 0xba, 0x75, 0x16, 0x6b,
    0x5c, 0x21, 0x57, 0x67, 0xb1, 0xd6, 0x93, 0x4e, 0x50, 0xc3, 0xdb, 0x36, 0xe8, 0x9b, 0x12, 0x7b,
    0x8a, 0x62, 0x2b, 0x12, 0x0f, 0x67, 0x21, 0xa0, 0x0a, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d,
    0x03, 0x01, 0x07, 0xa1, 0x44, 0x03, 0x42, 0x00, 0x04, 0x60, 0xfe, 0xd4, 0xba, 0x25, 0x5a, 0x9d,
    0x31, 0xc9, 0x61, 0xeb, 0x74, 0xc6, 0x35, 0x6d, 0x68, 0xc0, 0x49, 0xb8, 0x92, 0x3b, 0x61, 0xfa,
    0x6c, 0xe6, 0x69, 0x62, 0x2e, 0x60, 0xf2, 0x9f, 0xb6, 0x79, 0x03, 0xfe, 0x10, 0x08, 0xb8, 0xbc,
    0x99, 0xa4, 0x1a, 0xe9, 0xe9, 0x56, 0x28, 0xbc, 0x64, 0xf2, 0xf1, 0xb2, 0x0c, 0x2d, 0x7e, 0x9f,
    0x51, 0x77, 0xa3, 0xc2, 0x94, 0xd4, 0x46, 0x22, 0x99,
};
#define NUMBER_AT 7
#define OID_AT 39
#define POINT_AT 51

static ccec_const_cp_t (*const curves[])(void) = {ccec_cp_192, ccec_cp_224, ccec_cp_256,
                                                  ccec_cp_384, ccec_cp_521};

static int imports(size_t len, const uint8_t *file, uint8_t *x963)
{
    ccec_const_cp_t cp = ccec_cp_256();
    ccec_full_ctx_decl_cp(cp, key);

    if (ccec_der_import_priv(cp, len, file, key) != CCERR_OK) {
        return 0;
    }
    ccec_x963_export(1, x963, key);
    return memcmp(x963, p256_file + 56, 65) == 0 &&
           memcmp(x963 + 65, p256_file + NUMBER_AT, 32) == 0;
}

static void check_ec_files(void)
{
    ccec_const_cp_t cp = ccec_cp_256();
    uint8_t file[sizeof(p256_file)], x963[1 + 3 * 66];
    ccoid_t oid = NULL;
    size_t n = 0;
    ccec_full_ctx_decl_cp(cp, key);

    CHECK(imports(sizeof(p256_file), p256_file, x963));
    CHECK(ccec_der_import_priv_keytype(sizeof(p256_file), p256_file, &oid, &n) == CCERR_OK &&
          oid == p256_file + OID_AT + 2 && n == 32);
    for (size_t i = 0; i < sizeof(p256_file); i++) {
        memcpy(file, p256_file, sizeof(file));
        CHECK(!imports(i, file, x963));
        file[i] ^= 1;
        CHECK(!imports(sizeof(file), file, x963));
    }
    /* Without the point, the identifier, or both. */
    memcpy(file, p256_file, sizeof(file));
    file[1] = POINT_AT - 2;
    CHECK(imports(POINT_AT, file, x963));
    file[1] = OID_AT - 2;
    CHECK(imports(OID_AT, file, x963));
    CHECK(ccec_der_import_priv_keytype(OID_AT, file, &oid, &n) == CCERR_OK && oid == NULL);
    memcpy(file + OID_AT, p256_file + POINT_AT, sizeof(file) - POINT_AT);
    file[1] = 0x77 - 12;
    CHECK(imports(sizeof(file) - 12, file, x963));
    /* An [0] with nothing or with more in it, and no number. */
    CHECK(ccec_der_import_priv_keytype(9, (const uint8_t *)"\x30\x07\x02\x01\x01\x04\x00\xa0\x00",
                                       &oid, &n) != CCERR_OK);
    CHECK(ccec_der_import_priv_keytype(10,
                                       (const uint8_t *)"\x30\x08\x02\x01\x01\x04\x01\x07\xa0\x00",
                                       &oid, &n) != CCERR_OK);
    CHECK(ccec_der_import_priv_keytype(
              15, (const uint8_t *)"\x30\x0d\x02\x01\x01\x04\x01\x07\xa0\x05\x06\x01\x2a\x05\x00",
              &oid, &n) != CCERR_OK);
    CHECK(ccec_der_import_priv_keytype(sizeof(p256_file), NULL, &oid, &n) == CCERR_PARAMETER);
    CHECK(ccec_der_import_priv_keytype(sizeof(p256_file), p256_file, NULL, &n) == CCERR_PARAMETER);
    CHECK(ccec_der_import_priv_keytype(sizeof(p256_file), p256_file, &oid, NULL) ==
          CCERR_PARAMETER);
    CHECK(ccec_der_import_priv(NULL, sizeof(p256_file), p256_file, key) == CCERR_PARAMETER);
    CHECK(ccec_der_import_priv(cp, sizeof(p256_file), NULL, key) == CCERR_PARAMETER);
    CHECK(ccec_der_import_priv(cp, sizeof(p256_file), p256_file, NULL) == CCERR_PARAMETER);
}

/* A key of each curve, with its own identifier and with that of the next. */
static void check_every_curve(void)
{
    static const uint8_t *const oids[] = {CC_EC_OID_SECP192R1, CC_EC_OID_SECP224R1,
                                          CC_EC_OID_SECP256R1, CC_EC_OID_SECP384R1,
                                          CC_EC_OID_SECP521R1};
    static const uint8_t one = 1;

    for (int i = 0; i < 5; i++) {
        ccec_const_cp_t cp = curves[i]();
        const size_t bytes = ccec_cp_prime_size(cp);
        uint8_t x963[1 + 3 * 66], again[1 + 3 * 66], file[128];
        ccec_full_ctx_decl_cp(cp, key);
        ccec_full_ctx_decl_cp(cp, back);
        ccec_full_ctx_decl_cp(curves[(i + 1) % 5](), other);

        CHECK(ccec_generate_key_fips(cp, rng, key) == CCERR_OK);
        CHECK(ccec_generate_key_fips(cp, &broken, back) != CCERR_OK);
        CHECK(ccec_curve_for_length_lookup(8 * bytes, ccec_cp_192(), ccec_cp_224(), ccec_cp_256(),
                                           ccec_cp_384(), ccec_cp_521(), NULL) == cp);
        ccec_x963_export(1, x963, key);
        for (int j = 0; j < 2; j++) {
            uint8_t *const all = file + sizeof(file);
            uint8_t *end = all;
            const uint8_t *oid = oids[(i + j) % 5];

            end = ccder_encode_body(ccoid_size(oid), oid, file, end);
            end = ccder_encode_constructed_tl(CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED, all, file,
                                              end);
            end = ccder_encode_body(bytes, x963 + 1 + 2 * bytes, file, end);
            end = ccder_encode_tl(CCDER_OCTET_STRING, bytes, file, end);
            end = ccder_encode_body(1, &one, file, end);
            end = ccder_encode_tl(CCDER_INTEGER, 1, file, end);
            end = ccder_encode_constructed_tl(CCDER_CONSTRUCTED_SEQUENCE, all, file, end);
            CHECK(end != NULL);
            CHECK((ccec_der_import_priv(cp, (size_t)(all - end), end, back) == CCERR_OK) ==
                  (j == 0));
            if (j == 0) {
                ccec_x963_export(1, again, back);
                CHECK(memcmp(again, x963, 1 + 3 * bytes) == 0);
            }
        }
        {
            size_t len = sizeof(again);

            CHECK(ccec_generate_key(curves[(i + 1) % 5](), rng, other) == CCERR_OK);
            CHECK(ccecdh_compute_shared_secret(key, ccec_ctx_pub(other), &len, again, NULL) ==
                  CCERR_KEY_MISMATCH);
        }
        CHECK(ccec_export_pub(ccec_ctx_pub(key), again) == CCERR_OK &&
              memcmp(again, x963, ccec_export_pub_size(ccec_ctx_pub(key))) == 0);
        CHECK(ccec_import_pub(cp, 1 + 2 * bytes, again, ccec_ctx_pub(back)) == CCERR_OK);
        CHECK(ccec_import_pub(cp, 2 * bytes, again, ccec_ctx_pub(back)) != CCERR_OK);
        again[2 * bytes] ^= 1;
        CHECK(ccec_import_pub(cp, 1 + 2 * bytes, again, ccec_ctx_pub(back)) != CCERR_OK);
    }
    CHECK(ccec_curve_for_length_lookup(200, ccec_cp_192(), NULL) == NULL);
}

/* ---- RFC 6637 --------------------------------------------------------------- */

static int unwraps(ccec_full_ctx_t key, size_t i, size_t len, const uint8_t *wrapped, size_t room)
{
    uint8_t out[64], algorithm = 0;
    size_t out_len = room;

    return ccec_rfc6637_unwrap_key(key, &out_len, out, 0, &algorithm,
                                   wrapped_keys[i].p521 ? &ccec_rfc6637_dh_curve_p521
                                                        : &ccec_rfc6637_dh_curve_p256,
                                   wrapped_keys[i].sha512 ? &ccec_rfc6637_unwrap_sha512_kek_aes256
                                                          : &ccec_rfc6637_unwrap_sha256_kek_aes128,
                                   wrapped_keys[i].fingerprint, len, wrapped) == CCERR_OK &&
           out_len == wrapped_keys[i].key_len && algorithm == wrapped_keys[i].algorithm &&
           memcmp(out, wrapped_keys[i].key, out_len) == 0;
}

static void check_session_keys(void)
{
    for (size_t i = 0; i < 4; i++) {
        ccec_const_cp_t cp = wrapped_keys[i].p521 ? ccec_cp_521() : ccec_cp_256();
        const size_t bytes = ccec_cp_prime_size(cp);
        const size_t len = wrapped_keys[i].wrapped_len;
        uint8_t x963[1 + 3 * 66], changed[256];
        ccec_full_ctx_decl_cp(cp, key);

        memcpy(x963, wrapped_keys[i].point, 1 + 2 * bytes);
        memcpy(x963 + 1 + 2 * bytes, wrapped_keys[i].number, bytes);
        CHECK(ccec_x963_import_priv(cp, 1 + 3 * bytes, x963, key) == CCERR_OK);
        CHECK(unwraps(key, i, len, wrapped_keys[i].wrapped, 64));
        CHECK(!unwraps(key, i, len, wrapped_keys[i].wrapped, wrapped_keys[i].key_len - 1));
        for (size_t at = 0; at < len; at += at < 6 ? 1 : 13) {
            memcpy(changed, wrapped_keys[i].wrapped, len);
            changed[at] ^= 0x20;
            CHECK(!unwraps(key, i, len, changed, 64));
            CHECK(!unwraps(key, i, at, changed, 64));
        }
        CHECK(!unwraps(key, i, sizeof(changed), changed, 64));
        CHECK(!unwraps(key, (i + 1) % 4, len, wrapped_keys[i].wrapped, 64));
        for (size_t size = 0; size < 240; size += size < 8 ? 1 : 19) {
            static uint8_t session[240], back[240];
            uint8_t algorithm = 0;
            size_t back_len = sizeof(back);
            size_t want = ccec_rfc6637_wrap_key_size(ccec_ctx_pub(key), 0, size);
            uint8_t out[512];
            const int status = ccec_rfc6637_wrap_key(
                ccec_ctx_pub(key), out, 0, 7, size, session,
                wrapped_keys[i].p521 ? &ccec_rfc6637_dh_curve_p521 : &ccec_rfc6637_dh_curve_p256,
                &ccec_rfc6637_wrap_sha512_kek_aes256, wrapped_keys[i].fingerprint, rng);

            CHECK((status == CCERR_OK) == (size >= 5 && size <= 236) &&
                  (want != 0) == (status == CCERR_OK));
            if (status == CCERR_OK) {
                CHECK(ccec_rfc6637_unwrap_key(key, &back_len, back, 0, &algorithm,
                                              wrapped_keys[i].p521 ? &ccec_rfc6637_dh_curve_p521
                                                                   : &ccec_rfc6637_dh_curve_p256,
                                              &ccec_rfc6637_unwrap_sha512_kek_aes256,
                                              wrapped_keys[i].fingerprint, want, out) == CCERR_OK &&
                      back_len == size && algorithm == 7 && memcmp(back, session, size) == 0);
            }
        }
    }
}

/* Nothing where there has to be something. */
static void check_session_key_arguments(void)
{
    ccec_const_cp_t cp = ccec_cp_256();
    const struct ccec_rfc6637_curve *curve = &ccec_rfc6637_dh_curve_p256;
    const struct ccec_rfc6637_wrap *wrap = &ccec_rfc6637_wrap_sha256_kek_aes128;
    const struct ccec_rfc6637_unwrap *unwrap = &ccec_rfc6637_unwrap_sha256_kek_aes128;
    uint8_t in[20] = {1}, out[256] = {0}, algorithm = 0;
    size_t len = sizeof(out);
    ccec_full_ctx_decl_cp(cp, key);
    ccec_full_ctx_decl_cp(ccec_cp_384(), p384);
    ccec_pub_ctx_t pub = ccec_ctx_pub(key);

    CHECK(ccec_generate_key(cp, rng, key) == CCERR_OK &&
          ccec_generate_key(ccec_cp_384(), rng, p384) == CCERR_OK);
#define WRAP(_pub_, _out_, _flags_, _in_, _curve_, _wrap_, _fp_, _rng_)                            \
    (ccec_rfc6637_wrap_key(_pub_, _out_, _flags_, 7, 16, _in_, _curve_, _wrap_, _fp_, _rng_) ==    \
     CCERR_OK)
    CHECK(WRAP(pub, out, 0, in, curve, wrap, in, rng));
    CHECK(!WRAP(NULL, out, 0, in, curve, wrap, in, rng));
    CHECK(!WRAP(pub, NULL, 0, in, curve, wrap, in, rng));
    CHECK(!WRAP(pub, out, 1, in, curve, wrap, in, rng));
    CHECK(!WRAP(pub, out, 0, NULL, curve, wrap, in, rng));
    CHECK(!WRAP(pub, out, 0, in, NULL, wrap, in, rng));
    CHECK(!WRAP(pub, out, 0, in, &ccec_rfc6637_dh_curve_p521, wrap, in, rng));
    CHECK(!WRAP(pub, out, 0, in, curve, NULL, in, rng));
    CHECK(!WRAP(pub, out, 0, in, curve, wrap, NULL, rng));
    CHECK(!WRAP(pub, out, 0, in, curve, wrap, in, &broken));
    CHECK(!WRAP(ccec_ctx_pub(p384), out, 0, in, curve, wrap, in, rng));
#undef WRAP
#define UNWRAP(_key_, _len_, _out_, _flags_, _alg_, _curve_, _unwrap_, _fp_, _in_)                 \
    ccec_rfc6637_unwrap_key(_key_, _len_, _out_, _flags_, _alg_, _curve_, _unwrap_, _fp_, 100, _in_)
    CHECK(UNWRAP(NULL, &len, out, 0, &algorithm, curve, unwrap, in, out) == CCERR_PARAMETER);
    CHECK(UNWRAP(key, NULL, out, 0, &algorithm, curve, unwrap, in, out) == CCERR_PARAMETER);
    CHECK(UNWRAP(key, &len, NULL, 0, &algorithm, curve, unwrap, in, out) == CCERR_PARAMETER);
    CHECK(UNWRAP(key, &len, out, 1, &algorithm, curve, unwrap, in, out) == CCERR_PARAMETER);
    CHECK(UNWRAP(key, &len, out, 0, NULL, curve, unwrap, in, out) == CCERR_PARAMETER);
    CHECK(UNWRAP(key, &len, out, 0, &algorithm, NULL, unwrap, in, out) == CCERR_PARAMETER);
    CHECK(UNWRAP(p384, &len, out, 0, &algorithm, curve, unwrap, in, out) == CCERR_PARAMETER);
    CHECK(UNWRAP(key, &len, out, 0, &algorithm, curve, NULL, in, out) == CCERR_PARAMETER);
    CHECK(UNWRAP(key, &len, out, 0, &algorithm, curve, unwrap, NULL, out) == CCERR_PARAMETER);
    CHECK(UNWRAP(key, &len, out, 0, &algorithm, curve, unwrap, in, NULL) == CCERR_PARAMETER);
#undef UNWRAP
}

/* ---- RSA --------------------------------------------------------------------- */

#define K 256
#define N ccn_nof(2048)

static void check_signature_paddings(const struct ccdigest_info *di, const uint8_t *oid)
{
    const size_t h = di->output_size;
    uint8_t hash[64] = "a digest", salt[64] = "a salt", em[K], again[K];

    CHECK(ccrsa_emsa_pkcs1v15_encode(K, em, h, hash, oid) == CCERR_OK && em[0] == 0 && em[1] == 1);
    CHECK(ccrsa_emsa_pkcs1v15_verify(K, em, h, hash, oid) == CCERR_OK);
    em[K - 1] ^= 1;
    CHECK(ccrsa_emsa_pkcs1v15_verify(K, em, h, hash, oid) != CCERR_OK);
    /* Bleichenbacher's block: the digest further to the front, then rubbish. */
    em[K - 1] ^= 1;
    memcpy(again, em, K);
    memmove(again + 40, em + 60, K - 60);
    memset(again + K - 20, 0x5a, 20);
    CHECK(ccrsa_emsa_pkcs1v15_verify(K, again, h, hash, oid) != CCERR_OK);
    CHECK(ccrsa_emsa_pkcs1v15_encode(K, em, h, hash, NULL) == CCERR_OK &&
          ccrsa_emsa_pkcs1v15_verify(K, em, h, hash, NULL) == CCERR_OK);
    CHECK(ccrsa_emsa_pkcs1v15_encode(h + 20, em, h, hash, oid) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_encode(K, NULL, h, hash, oid) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_encode(K, em, h, NULL, oid) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_encode(K, em, K + 1, hash, NULL) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_encode(K, em, 65, em, oid) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_encode(K, em, h, hash, (const uint8_t *)"\x05\x01\x00") ==
          CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_encode(K, em, h, hash, (const uint8_t *)"\x06\x00") ==
          CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_encode(K, em, h, hash, (const uint8_t *)"\x06\x21") ==
          CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_verify(K, NULL, h, hash, oid) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_verify(0, em, h, hash, oid) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pkcs1v15_verify(CCRSA_MAX_MODULUS_BYTES + 1, em, h, hash, oid) ==
          CCERR_PARAMETER);

    for (size_t bits = 8 * K - 9; bits < 8 * K; bits++) {
        const size_t size = bits / 8 + 1;

        CHECK(ccrsa_emsa_pss_encode(di, di, h, salt, h, hash, bits, em) == CCERR_OK);
        CHECK(ccrsa_emsa_pss_decode(di, di, h, h, hash, bits, em) == CCERR_OK);
        CHECK(ccrsa_emsa_pss_decode(di, di, h - 1, h, hash, bits, em) != CCERR_OK);
        for (size_t at = 0; at < size; at += 1 + size / 9) {
            em[at] ^= 0x80;
            CHECK(ccrsa_emsa_pss_decode(di, di, h, h, hash, bits, em) != CCERR_OK);
            em[at] ^= 0x80;
        }
    }
    CHECK(ccrsa_emsa_pss_encode(di, di, 0, NULL, h, hash, 8 * K - 1, em) == CCERR_OK);
    CHECK(ccrsa_emsa_pss_encode(di, di, 1, NULL, h, hash, 8 * K - 1, em) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pss_encode(di, di, 0, NULL, h, NULL, 8 * K - 1, em) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pss_encode(di, di, 0, NULL, h, hash, 8 * K - 1, NULL) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pss_encode(NULL, di, 0, NULL, h, hash, 8 * K - 1, em) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pss_encode(di, NULL, 0, NULL, h, hash, 8 * K - 1, em) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pss_encode(di, di, 0, NULL, h, hash, 8 * h, em) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pss_encode(di, di, 0, NULL, h, hash, 0, em) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pss_encode(di, di, 0, NULL, h, hash, CCRSA_MAX_MODULUS_BITS, em) ==
          CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pss_decode(di, di, 0, h, hash, 8 * K - 1, NULL) == CCERR_PARAMETER);
    CHECK(ccrsa_emsa_pss_decode(di, di, 0, h, NULL, 8 * K - 1, em) == CCERR_PARAMETER);
}

static void check_encryption_paddings(void)
{
    const struct ccdigest_info *di = ccsha256_di();
    static const uint8_t message[] = "a message";
    cc_unit block[N];
    uint8_t em[K], out[K];

    for (int oaep = 0; oaep < 2; oaep++) {
        const size_t most = oaep ? K - 66 : K - 11;
        size_t len = K;

#define ENCODE(_rng_, _k_, _r_, _len_, _in_)                                                       \
    (oaep ? ccrsa_oaep_encode(di, _rng_, _k_, _r_, _len_, _in_)                                    \
          : ccrsa_eme_pkcs1v15_encode(_rng_, _k_, _r_, _len_, _in_))
#define DECODE(_len_, _out_, _k_, _s_)                                                             \
    (oaep ? ccrsa_oaep_decode(di, _len_, _out_, _k_, _s_)                                          \
          : ccrsa_eme_pkcs1v15_decode(_len_, _out_, _k_, _s_))
        CHECK(ENCODE(rng, K, block, sizeof(message), message) == CCERR_OK);
        CHECK(DECODE(&len, out, K, block) == CCERR_OK && len == sizeof(message) &&
              memcmp(out, message, len) == 0);
        len = sizeof(message) - 1;
        CHECK(DECODE(&len, out, K, block) == CCERR_RSA_PADDING && len == sizeof(message) - 1);
        for (size_t at = 0; at < K; at += at < 12 ? 1 : 40) {
            ccn_write_uint_padded(N, block, K, em);
            em[at] = at == 0 || oaep ? em[at] ^ 1 : 0;
            CHECK(ccn_read_uint(N, block, K, em) == 0);
            len = K;
            CHECK((DECODE(&len, out, K, block) != CCERR_OK) ==
                  (oaep || at < 10)); /* later, only the message is another */
            CHECK(ENCODE(rng, K, block, sizeof(message), message) == CCERR_OK);
        }
        CHECK(ENCODE(rng, K, block, 0, NULL) == CCERR_OK);
        len = K;
        CHECK(DECODE(&len, out, K, block) == CCERR_OK && len == 0);
        CHECK(ENCODE(rng, K, block, most, out) == CCERR_OK);
        CHECK(ENCODE(rng, K, block, most + 1, out) == CCERR_RSA_MESSAGE_SIZE);
        CHECK(ENCODE(rng, 10, block, 0, out) == CCERR_RSA_MESSAGE_SIZE);
        CHECK(ENCODE(&broken, K, block, 1, out) != CCERR_OK);
        CHECK(ENCODE(rng, K, block, 1, NULL) == CCERR_PARAMETER);
        CHECK(ENCODE(NULL, K, block, 1, out) == CCERR_PARAMETER);
        CHECK(ENCODE(rng, K, NULL, 1, out) == CCERR_PARAMETER);
        CHECK(ENCODE(rng, 0, block, 0, out) == CCERR_PARAMETER);
        CHECK(ENCODE(rng, CCRSA_MAX_MODULUS_BYTES + 1, block, 0, out) == CCERR_PARAMETER);
        CHECK(DECODE(NULL, out, K, block) == CCERR_PARAMETER);
        CHECK(DECODE(&len, NULL, K, block) == CCERR_PARAMETER);
        CHECK(DECODE(&len, out, K, NULL) == CCERR_PARAMETER);
        CHECK(DECODE(&len, out, 10, block) == CCERR_PARAMETER);
        CHECK(DECODE(&len, out, CCRSA_MAX_MODULUS_BYTES + 1, block) == CCERR_PARAMETER);
        block[N - 1] = ~(cc_unit)0;
        CHECK(DECODE(&len, out, K - 3, block) == CCERR_PARAMETER); /* more than K - 3 bytes */
#undef ENCODE
#undef DECODE
    }
    CHECK(ccrsa_oaep_encode(NULL, rng, K, block, 1, message) == CCERR_PARAMETER);
}

static void check_rejection(size_t bits, size_t p_len, const uint8_t *p, size_t q_len,
                            const uint8_t *q)
{
    static const uint8_t f4[] = {1, 0, 1};
    const size_t k = bits / 8;
    const cc_size n = ccn_nof(bits);
    ccrsa_full_ctx_t fk = malloc(ccrsa_full_ctx_size(k));
    uint8_t em[K], out[K], digest[32];
    cc_unit x[N];
    size_t len = K;

    if (fk == NULL) {
        failed++;
        return;
    }
    ccrsa_ctx_n(fk) = n;
    CHECK(ccrsa_make_priv(fk, 3, f4, p_len, p, q_len, q) == CCERR_OK);
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        if (rejected[i].bits != bits) {
            continue;
        }
        em[0] = 0;
        for (size_t j = 1; j < k; j++) {
            em[j] = (uint8_t)(31 * j + 7 * rejected[i].seed + j * j);
        }
        len = K;
        CHECK(ccn_read_uint(n, x, k, em) == 0 && ccrsa_priv_crypt(fk, x, x) == CCERR_OK &&
              ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k, x) == CCERR_OK &&
              len == rejected[i].len);
        ccdigest(ccsha256_di(), len, out, digest);
        CHECK(memcmp(digest, rejected[i].digest, sizeof(digest)) == 0);
    }
    len = K;
    CHECK(ccrsa_eme_pkcs1v15_encode(rng, k, x, 9, (const uint8_t *)"a message") == CCERR_OK);
    CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k, x) == CCERR_OK && len == 9 &&
          memcmp(out, "a message", 9) == 0);
    len = K;
    CHECK(ccrsa_eme_pkcs1v15_decode_safe(NULL, &len, out, k, x) == CCERR_PARAMETER);
    CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, NULL, out, k, x) == CCERR_PARAMETER);
    CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, NULL, k, x) == CCERR_PARAMETER);
    CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k, NULL) == CCERR_PARAMETER);
    CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k - 1, x) == CCERR_PARAMETER);
    len = k - 12;
    CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k, x) == CCERR_PARAMETER);
    len = K;
    CHECK(ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k, ccrsa_ctx_m(fk)) != CCERR_OK);
    free(fk);
}

/* A d that is not of this key costs one try, not a hundred. */
static void check_recovery(void)
{
    static const uint8_t f4[] = {1, 0, 1};
    ccrsa_full_ctx_t fk = malloc(ccrsa_full_ctx_size(K));
    ccrsa_full_ctx_t again = malloc(ccrsa_full_ctx_size(2 * K));
    uint8_t m[K + 2] = {0}, d[K];

    if (fk == NULL || again == NULL) {
        failed++;
        free(fk);
        free(again);
        return;
    }
    ccrsa_ctx_n(fk) = N;
    CHECK(ccrsa_make_priv(fk, 3, f4, sizeof(p_2048), p_2048, sizeof(q_2048), q_2048) == CCERR_OK);
    ccn_write_uint_padded(N, ccrsa_ctx_m(fk), K, m + 2);
    ccn_write_uint_padded(N, ccrsa_ctx_d(fk), K, d);
    ccrsa_ctx_n(again) = 2 * N;
    CHECK(ccrsa_recover_priv(again, K + 2, m, 3, f4, K, d, rng) == CCERR_OK &&
          ccrsa_ctx_n(again) == N && ccn_cmp(N, ccrsa_ctx_d(again), ccrsa_ctx_d(fk)) == 0);
    d[K - 1] ^= 2;
    ccrsa_ctx_n(again) = 2 * N;
    CHECK(ccrsa_recover_priv(again, K, m + 2, 3, f4, K, d, rng) != CCERR_OK);
    CHECK(ccrsa_ctx_n(again) == 2 * N);
    ccrsa_ctx_n(again) = N - 1;
    CHECK(ccrsa_recover_priv(again, K, m + 2, 3, f4, K, d, rng) != CCERR_OK);
    CHECK(ccrsa_recover_priv(again, 0, m, 3, f4, K, d, rng) != CCERR_OK);
    CHECK(ccrsa_recover_priv(again, K, NULL, 3, f4, K, d, rng) != CCERR_OK);
    CHECK(ccrsa_recover_priv(NULL, K, m, 3, f4, K, d, rng) != CCERR_OK);
    free(fk);
    free(again);
}

/* ---- CBC, NIST SP 800-38A F.2.1 ------------------------------------------------ */

static void check_cbc(void)
{
    static const uint8_t key[] = {0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
                                  0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c};
    static const uint8_t iv[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    static const uint8_t plain[] = {0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
                                    0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a};
    static const uint8_t cipher[] = {0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46,
                                     0xce, 0xe9, 0x8e, 0x9b, 0x12, 0xe9, 0x19, 0x7d};
    static const uint8_t zero[16];
    uint8_t out[16], back[16];

    CHECK(cccbc_one_shot(ccaes_cbc_encrypt_mode(), 16, key, iv, 1, plain, out) == 0 &&
          memcmp(out, cipher, 16) == 0);
    CHECK(cccbc_one_shot(ccaes_cbc_decrypt_mode(), 16, key, iv, 1, cipher, out) == 0 &&
          memcmp(out, plain, 16) == 0);
    CHECK(cccbc_one_shot(ccaes_cbc_encrypt_mode(), 16, key, NULL, 1, plain, out) == 0 &&
          cccbc_one_shot(ccaes_cbc_encrypt_mode(), 16, key, zero, 1, plain, back) == 0 &&
          memcmp(out, back, 16) == 0);
    CHECK(cccbc_one_shot(ccaes_cbc_encrypt_mode(), 15, key, iv, 1, plain, out) != 0);
}

int main(void)
{
    static const uint8_t seed[48] = "the seed, so that a failure happens again";

    CHECK(ccrng_seed(sizeof(seed), seed, 0, NULL, 0, NULL) == 0);
    rng = ccrng_get();
    check_der();
    check_oid();
    check_ec_files();
    check_every_curve();
    check_session_keys();
    check_session_key_arguments();
    check_signature_paddings(ccsha1_di(), CC_DIGEST_OID_SHA1);
    check_signature_paddings(ccsha256_di(), CC_DIGEST_OID_SHA256);
    check_signature_paddings(ccsha384_di(), CC_DIGEST_OID_SHA384);
    check_signature_paddings(ccsha512_di(), CC_DIGEST_OID_SHA512);
    check_encryption_paddings();
    check_rejection(1024, sizeof(p_1024), p_1024, sizeof(q_1024), q_1024);
    check_rejection(2048, sizeof(p_2048), p_2048, sizeof(q_2048), q_2048);
    check_recovery();
    check_cbc();
    printf("libcc_kext_keys: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
