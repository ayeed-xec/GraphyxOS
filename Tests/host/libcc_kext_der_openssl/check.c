/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ccder of Kernel/libcc_kext, the elliptic curve keys that are read with it and
 * the session keys of RFC 6637, against OpenSSL in the same process, examples of
 * X.690 and input that has to be refused.
 */

#include <corecrypto/ccder_decode_eckey.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/ccsha.h>

/* Only the old interface writes a key without its optional parts. */
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/asn1.h>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/ecdh.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wrapped.h"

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

/* What only the test needs has to work. */
#define MUST(_c_)                                                                                  \
    do {                                                                                           \
        if (!(_c_)) {                                                                              \
            fprintf(stderr, "%d: needed: %s\n", __LINE__, #_c_);                                   \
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

static void fill(size_t len, void *out)
{
    MUST(ccrng_generate(rng, len, out) == 0);
}

static size_t below(size_t limit)
{
    uint32_t x;

    fill(sizeof(x), &x);
    return x % limit;
}

/* Copies of exactly this size, so that ASan sees a step past either end. */
static uint8_t *copy_of(size_t len, const void *in)
{
    uint8_t *out = malloc(len == 0 ? 1 : len);

    MUST(out != NULL);
    memcpy(out, in, len);
    return out;
}

/* ---- headers ------------------------------------------------------------- */

static void check_header(int cls, int constructed, int number, size_t len)
{
    static const ccder_tag classes[] = {CCDER_UNIVERSAL, CCDER_APPLICATION, CCDER_CONTEXT_SPECIFIC,
                                        CCDER_PRIVATE};
    const ccder_tag tag =
        classes[cls >> 6] | (constructed ? CCDER_CONSTRUCTED : 0) | (ccder_tag)number;
    uint8_t want[16], out[16];
    uint8_t *p = want;
    uint8_t *start;
    size_t size;
    size_t got = 99;

    ASN1_put_object(&p, constructed, (int)len, number, cls);
    size = (size_t)(p - want);
    CHECK(ccder_sizeof(tag, len) == size + len);
    memset(out, 0xee, sizeof(out));
    start = ccder_encode_tl(tag, len, out, out + sizeof(out));
    CHECK(start == out + sizeof(out) - size && memcmp(start, want, size) == 0);
    CHECK(start == out || start[-1] == 0xee);
    CHECK(ccder_encode_tl(tag, len, out + sizeof(out) - size, out + sizeof(out)) == start);
    CHECK(ccder_encode_tl(tag, len, out + sizeof(out) - size + 1, out + sizeof(out)) == NULL);
    /* Without its body it is not read. */
    CHECK(len == 0 || ccder_decode_tl(tag, &got, want, want + size) == NULL);
    if (len < 1000000) {
        uint8_t *all = malloc(size + len);

        MUST(all != NULL);
        memcpy(all, want, size);
        memset(all + size, 0, len);
        CHECK(ccder_decode_tl(tag, &got, all, all + size + len) == all + size && got == len);
        CHECK(ccder_decode_tl(tag ^ CCDER_CONSTRUCTED, &got, all, all + size + len) == NULL);
        CHECK(ccder_decode_tl(tag ^ CCDER_APPLICATION, &got, all, all + size + len) == NULL);
        CHECK(ccder_decode_tl(tag + 1, &got, all, all + size + len) == NULL);
        CHECK(ccder_decode_tl(tag, &got, all, all + size + len - 1) == NULL);
        free(all);
    }
}

static void check_headers(void)
{
    static const int numbers[] = {1, 2, 16, 30, 31, 127, 128, 201, 16383, 16384, 2097151, 2097152};
    static const size_t lengths[] = {0,   1,   127,   128,   201,   255,
                                     256, 257, 65535, 65536, 65537, 0x1000000};

    for (int cls = 0; cls < 256; cls += 64) {
        for (int constructed = 0; constructed < 2; constructed++) {
            for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
                for (size_t j = 0; j < sizeof(lengths) / sizeof(lengths[0]); j++) {
                    check_header(cls, constructed ? V_ASN1_CONSTRUCTED : 0, numbers[i], lengths[j]);
                }
            }
        }
    }
    CHECK(ccder_sizeof(CCDER_OCTET_STRING, SIZE_MAX) == SIZE_MAX);
    CHECK(ccder_sizeof(CCDER_OCTET_STRING, SIZE_MAX - 3) == SIZE_MAX);
}

/* What BER allows and DER does not, and what neither does. */
static void check_bad_headers(void)
{
    static const struct {
        ccder_tag tag;
        size_t len;
        uint8_t bytes[12];
    } bad[] = {
        {CCDER_OCTET_STRING, 0, {0}},
        {CCDER_OCTET_STRING, 1, {0x04}},
        {CCDER_OCTET_STRING, 3, {0x04, 0x81, 0x01}},             /* cut */
        {CCDER_OCTET_STRING, 4, {0x04, 0x81, 0x01, 0xaa}},       /* 10.1: not the shortest */
        {CCDER_OCTET_STRING, 5, {0x04, 0x82, 0x00, 0x01, 0xaa}}, /* the same with a zero */
        {CCDER_OCTET_STRING, 4, {0x04, 0x80, 0x00, 0x00}},       /* 8.1.3.6: indefinite */
        {CCDER_CONSTRUCTED_SEQUENCE, 4, {0x30, 0x80, 0x00, 0x00}},
        {CCDER_OCTET_STRING, 3, {0x04, 0xff, 0x00}}, /* 8.1.3.5 c: reserved */
        {CCDER_OCTET_STRING, 10, {0x04, 0x88, 255, 255, 255, 255, 255, 255, 255, 255}},
        {CCDER_OCTET_STRING, 11, {0x04, 0x89, 1, 0, 0, 0, 0, 0, 0, 0, 0}},
        {CCDER_OCTET_STRING, 10, {0x04, 0x88, 0, 0, 0, 0, 0, 0, 0, 0}},
        {CCDER_OCTET_STRING, 3, {0x1f, 0x04, 0x00}}, /* 8.1.2.2: a low number in the long form */
        {CCDER_CONTEXT_SPECIFIC | 31, 4, {0x9f, 0x80, 0x1f, 0x00}}, /* 8.1.2.4.2 c */
        {CCDER_CONTEXT_SPECIFIC | 31, 2, {0x9f, 0x9f}},
        {CCDER_CONTEXT_SPECIFIC,
         12,
         {0x9f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f, 0}},
    };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        uint8_t *exact = copy_of(bad[i].len, bad[i].bytes);
        const uint8_t *end = NULL;
        size_t len;

        CHECK(ccder_decode_tl(bad[i].tag, &len, exact, exact + bad[i].len) == NULL);
        CHECK(ccder_decode_constructed_tl(bad[i].tag, &end, exact, exact + bad[i].len) == NULL &&
              end == NULL);
        free(exact);
    }
}

/* ---- X.690 Annex A.3 ------------------------------------------------------ */

#define TEXT(_tag_, _len_, _s_)                                                                    \
    ccder_encode_tl(_tag_, _len_, der, ccder_encode_body(_len_, (const uint8_t *)(_s_), der, end))

/* A name: [APPLICATION 1] IMPLICIT SEQUENCE of three VisibleStrings. */
static uint8_t *encode_name(const char *given, const char *initial, const char *family,
                            const uint8_t *der, uint8_t *end)
{
    const uint8_t *const body_end = end;

    end = TEXT(26, strlen(family), family);
    end = TEXT(26, strlen(initial), initial);
    end = TEXT(26, strlen(given), given);
    return ccder_encode_constructed_tl(CCDER_APPLICATION | CCDER_CONSTRUCTED | 1, body_end, der,
                                       end);
}

/* [0] Date with the date [APPLICATION 3]. */
static uint8_t *encode_date(unsigned number, const char *date, const uint8_t *der, uint8_t *end)
{
    const uint8_t *const body_end = end;

    end = TEXT(CCDER_APPLICATION | 3, strlen(date), date);
    return ccder_encode_constructed_tl(CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED | number,
                                       body_end, der, end);
}

static uint8_t *encode_child(const char *given, const char *initial, const char *family,
                             const char *born, const uint8_t *der, uint8_t *end)
{
    const uint8_t *const body_end = end;

    end = encode_date(0, born, der, end);
    end = encode_name(given, initial, family, der, end);
    return ccder_encode_constructed_tl(CCDER_CONSTRUCTED_SET, body_end, der, end);
}

static uint8_t *encode_record(const uint8_t *der, uint8_t *end)
{
    const uint8_t *const record_end = end;
    const uint8_t *body_end = end;
    const cc_unit employee = 51;

    end = encode_child("Susan", "B", "Jones", "19590717", der, end);
    end = encode_child("Ralph", "T", "Smith", "19571111", der, end);
    end = ccder_encode_constructed_tl(CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED | 3, body_end, der,
                                      end);
    body_end = end;
    end = encode_name("Mary", "T", "Smith", der, end);
    end = ccder_encode_constructed_tl(CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED | 2, body_end, der,
                                      end);
    end = encode_date(1, "19710917", der, end);
    end = ccder_encode_body(1, (const uint8_t *)&employee, der, end);
    end = ccder_encode_tl(CCDER_APPLICATION | 2, 1, der, end);
    body_end = end;
    end = TEXT(26, 8, "Director");
    end = ccder_encode_constructed_tl(CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED | 0, body_end, der,
                                      end);
    end = encode_name("John", "P", "Smith", der, end);
    return ccder_encode_constructed_tl(CCDER_APPLICATION | CCDER_CONSTRUCTED | 0, record_end, der,
                                       end);
}

static void check_personnel_record(void)
{
    static const uint8_t want[] =
        "\x60\x81\x85\x61\x10\x1a\x04John\x1a\x01P\x1a\x05Smith\xa0\x0a\x1a\x08"
        "Director\x42\x01\x33\xa1\x0a\x43\x08"
        "19710917\xa2\x12\x61\x10\x1a\x04Mary\x1a\x01T\x1a\x05Smith\xa3\x42\x31\x1f\x61\x11\x1a\x05"
        "Ralph\x1a\x01T\x1a\x05Smith\xa0\x0a\x43\x08"
        "19571111\x31\x1f\x61\x11\x1a\x05Susan\x1a\x01"
        "B\x1a\x05Jones\xa0\x0a\x43\x08"
        "19590717";
    const size_t size = sizeof(want) - 1;
    uint8_t *out = malloc(size);
    const uint8_t *end = NULL;
    const uint8_t *p;
    size_t len;

    MUST(out != NULL && size == 136);
    CHECK(encode_record(out, out + size) == out && memcmp(out, want, size) == 0);
    /* One byte less of room anywhere gives NULL all the way up. */
    for (size_t less = 1; less <= size; less++) {
        CHECK(encode_record(out + less, out + size) == NULL);
    }
    p = ccder_decode_constructed_tl(CCDER_APPLICATION | CCDER_CONSTRUCTED, &end, want, want + size);
    CHECK(p == want + 3 && end == want + size);
    p = ccder_decode_constructed_tl(CCDER_APPLICATION | CCDER_CONSTRUCTED | 1, &end, p, end);
    p = ccder_decode_tl(26, &len, p, end);
    CHECK(p != NULL && len == 4 && memcmp(p, "John", 4) == 0);
    free(out);
}

/* ---- numbers ------------------------------------------------------------- */

#define LIMBS 9

static void check_integer(const BIGNUM *bn, cc_size n)
{
    ASN1_INTEGER *number = BN_to_ASN1_INTEGER(bn, NULL);
    uint8_t *want = NULL;
    const int size = i2d_ASN1_INTEGER(number, &want);
    uint8_t bytes[8 * LIMBS] = {0};
    uint8_t *out;
    cc_unit s[LIMBS];

    MUST(size > 0);
    BN_bn2binpad(bn, bytes, (int)ccn_sizeof_n(n));
    MUST(ccn_read_uint(n, s, ccn_sizeof_n(n), bytes) == 0);
    CHECK(ccder_sizeof_integer(n, s) == (size_t)size);
    out = malloc((size_t)size);
    MUST(out != NULL);
    CHECK(ccder_encode_integer(n, s, out, out + size) == out &&
          memcmp(out, want, (size_t)size) == 0);
    CHECK(ccder_encode_integer(n, s, out + 1, out + size) == NULL);
    free(out);
    OPENSSL_free(want);
    ASN1_INTEGER_free(number);
}

/* A signature is read exactly when OpenSSL reads it, writes the same bytes
   again, and its numbers are not negative and fit. */
static int same_reading(size_t len, const uint8_t *der, cc_size n)
{
    uint8_t *exact = copy_of(len, der);
    const uint8_t *in = exact;
    ECDSA_SIG *sig = d2i_ECDSA_SIG(NULL, &in, (long)len);
    uint8_t *again = NULL;
    cc_unit r[LIMBS], s[LIMBS];
    const uint8_t *end;
    int good = 0;
    int same;

    if (sig != NULL) {
        const size_t took = (size_t)(in - exact);
        const BIGNUM *a = ECDSA_SIG_get0_r(sig);
        const BIGNUM *b = ECDSA_SIG_get0_s(sig);

        good = i2d_ECDSA_SIG(sig, &again) == (int)took && memcmp(again, exact, took) == 0 &&
               !BN_is_negative(a) && !BN_is_negative(b) &&
               (size_t)BN_num_bits(a) <= ccn_bitsof_n(n) &&
               (size_t)BN_num_bits(b) <= ccn_bitsof_n(n);
        OPENSSL_free(again);
    }
    memset(r, 0x55, sizeof(r));
    memset(s, 0x55, sizeof(s));
    end = ccder_decode_seqii(n, r, s, exact, exact + len);
    if (good) {
        uint8_t mine[2][8 * LIMBS], theirs[2][8 * LIMBS];
        const int size = (int)ccn_sizeof_n(n);

        ccn_write_uint_padded(n, r, (size_t)size, mine[0]);
        ccn_write_uint_padded(n, s, (size_t)size, mine[1]);
        BN_bn2binpad(ECDSA_SIG_get0_r(sig), theirs[0], size);
        BN_bn2binpad(ECDSA_SIG_get0_s(sig), theirs[1], size);
        same = end == in && memcmp(mine[0], theirs[0], (size_t)size) == 0 &&
               memcmp(mine[1], theirs[1], (size_t)size) == 0;
    }
    else {
        same = end == NULL && ccn_zero(n, r) != 0 && ccn_zero(n, s) != 0;
    }
    ECDSA_SIG_free(sig);
    free(exact);
    return same;
}

static void check_numbers(int rounds)
{
    BIGNUM *a = BN_new();
    BIGNUM *b = BN_new();

    /* 8.3 and 10: zero, the sign bit and whole bytes. */
    for (int i = 0; i < 64 * LIMBS; i++) {
        const cc_size n = ccn_nof((size_t)i + 1);

        BN_zero(a);
        check_integer(a, n);
        MUST(BN_set_bit(a, i));
        check_integer(a, n);
        check_integer(a, LIMBS);
        MUST(BN_sub_word(a, 1));
        check_integer(a, n);
    }
    for (int i = 0; i < rounds; i++) {
        const cc_size n = 1 + below(LIMBS);
        const int bits = (int)below(ccn_bitsof_n(n) + 12);
        ECDSA_SIG *sig = ECDSA_SIG_new();
        uint8_t *der = NULL;
        uint8_t changed[8 * 2 * LIMBS + 32];
        int size;

        MUST(BN_rand(a, bits, BN_RAND_TOP_ANY, BN_RAND_BOTTOM_ANY) &&
             BN_rand(b, bits, BN_RAND_TOP_ANY, BN_RAND_BOTTOM_ANY) &&
             ECDSA_SIG_set0(sig, BN_dup(a), BN_dup(b)));
        if (bits <= (int)ccn_bitsof_n(n)) {
            check_integer(a, n);
        }
        else {
            passed += 3; /* so that every run counts the same */
        }
        size = i2d_ECDSA_SIG(sig, &der);
        MUST(size > 0 && (size_t)size + 8 < sizeof(changed));
        CHECK(same_reading((size_t)size, der, n));
        for (int j = 0; j < 40; j++) {
            size_t len = (size_t)size;
            const size_t at = below(j < 20 ? 6 : len);

            memcpy(changed, der, len);
            switch (j % 4) {
            case 0:
                changed[at] ^= (uint8_t)(1 << below(8));
                break;
            case 1:
                fill(1, changed + at);
                break;
            case 2: /* a byte more, with a sequence that still ends at the end */
                memmove(changed + at + 1, changed + at, len - at);
                changed[at] = 0;
                len++;
                changed[1]++;
                break;
            default:
                len = at;
                break;
            }
            CHECK(same_reading(len, changed, n));
        }
        OPENSSL_free(der);
        ECDSA_SIG_free(sig);
    }
    BN_free(a);
    BN_free(b);
}

/* ---- keys of SEC 1 --------------------------------------------------------- */

static const struct curve {
    ccec_const_cp_t (*cp)(void);
    int nid;
    const uint8_t *oid;
} curves[] = {
    {ccec_cp_192, NID_X9_62_prime192v1, CC_EC_OID_SECP192R1},
    {ccec_cp_224, NID_secp224r1, CC_EC_OID_SECP224R1},
    {ccec_cp_256, NID_X9_62_prime256v1, CC_EC_OID_SECP256R1},
    {ccec_cp_384, NID_secp384r1, CC_EC_OID_SECP384R1},
    {ccec_cp_521, NID_secp521r1, CC_EC_OID_SECP521R1},
};
#define CURVES 5
#define COORDINATE 66

static size_t bytes_of(const struct curve *c)
{
    return ccec_cp_prime_size(c->cp());
}

static ccec_full_ctx_t new_full(ccec_const_cp_t cp)
{
    ccec_full_ctx_t key = malloc(ccec_full_ctx_size(ccec_ccn_size(cp)));

    MUST(key != NULL);
    memset(key, 0xa5, ccec_full_ctx_size(ccec_ccn_size(cp)));
    ccec_ctx_init(cp, key);
    return key;
}

/* An import from a copy of exactly this size: 1 when it gives this X9.63 key,
   0 when it is refused, -1 for anything else. */
static int imports(const struct curve *c, size_t len, const uint8_t *der, const uint8_t *want)
{
    uint8_t *exact = copy_of(len, der);
    ccec_full_ctx_t key = new_full(c->cp());
    const size_t size = 1 + 3 * bytes_of(c);
    uint8_t have[1 + 3 * COORDINATE];
    const int status = ccec_der_import_priv(c->cp(), len, exact, key);
    int answer = 0;

    if (status == CCERR_OK) {
        ccec_x963_export(1, have, key);
        answer = memcmp(have, want, size) == 0 ? 1 : -1;
    }
    else if (status != CCERR_PARAMETER) {
        answer = -1;
    }
    free(key);
    free(exact);
    return answer;
}

static int key_type(size_t len, const uint8_t *der, const uint8_t *oid, size_t want)
{
    uint8_t *exact = copy_of(len, der);
    ccoid_t found = der;
    size_t n = 0;
    const int good = ccec_der_import_priv_keytype(len, exact, &found, &n) == CCERR_OK &&
                     n == want && (oid == NULL ? found == NULL : ccoid_equal(found, oid));

    free(exact);
    return good;
}

/* The key written out: the number, and the parts that are given. */
static size_t write_key(uint8_t *out, size_t room, unsigned version, size_t number_len,
                        const uint8_t *number, size_t oid_len, const uint8_t *oid, size_t point_len,
                        const uint8_t *point)
{
    static const uint8_t no_bits = 0;
    uint8_t *const all = out + room;
    uint8_t *end = all;
    uint8_t *body = end;
    const uint8_t v = (uint8_t)version;

    if (point != NULL) {
        end = ccder_encode_body(point_len, point, out, end);
        end = ccder_encode_body(1, &no_bits, out, end);
        end = ccder_encode_tl(CCDER_BIT_STRING, point_len + 1, out, end);
        end = ccder_encode_constructed_tl(CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED | 1, body, out,
                                          end);
    }
    body = end;
    if (oid != NULL) {
        end = ccder_encode_body(oid_len, oid, out, end);
        end =
            ccder_encode_constructed_tl(CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED, body, out, end);
    }
    end = ccder_encode_body(number_len, number, out, end);
    end = ccder_encode_tl(CCDER_OCTET_STRING, number_len, out, end);
    end = ccder_encode_body(1, &v, out, end);
    end = ccder_encode_tl(CCDER_INTEGER, 1, out, end);
    end = ccder_encode_constructed_tl(CCDER_CONSTRUCTED_SEQUENCE, all, out, end);
    MUST(end != NULL);
    memmove(out, end, (size_t)(all - end));
    return (size_t)(all - end);
}

static void check_key_files(const struct curve *c)
{
    static const unsigned forms[] = {0, EC_PKEY_NO_PARAMETERS, EC_PKEY_NO_PUBKEY,
                                     EC_PKEY_NO_PARAMETERS | EC_PKEY_NO_PUBKEY};
    const struct curve *other = &curves[(size_t)(c - curves + 1) % CURVES];
    const size_t bytes = bytes_of(c);
    const size_t oid_len = c->oid[1] + 2U;
    EC_KEY *theirs = EC_KEY_new_by_curve_name(c->nid);
    uint8_t want[1 + 3 * COORDINATE], file[300], number[COORDINATE + 1];
    const uint8_t *k = want + 1 + 2 * bytes;
    size_t len;

    MUST(theirs != NULL && EC_KEY_generate_key(theirs) == 1 &&
         EC_POINT_point2oct(EC_KEY_get0_group(theirs), EC_KEY_get0_public_key(theirs),
                            POINT_CONVERSION_UNCOMPRESSED, want, 1 + 2 * bytes,
                            NULL) == 1 + 2 * bytes &&
         BN_bn2binpad(EC_KEY_get0_private_key(theirs), want + 1 + 2 * bytes, (int)bytes) ==
             (int)bytes);
    for (int i = 0; i < 4; i++) {
        uint8_t *der = NULL;
        int size;

        EC_KEY_set_enc_flags(theirs, forms[i]);
        size = i2d_ECPrivateKey(theirs, &der);
        MUST(size > 0 && (size_t)size < sizeof(file));
        CHECK(imports(c, (size_t)size, der, want) == 1);
        CHECK(key_type((size_t)size, der, (forms[i] & EC_PKEY_NO_PARAMETERS) != 0 ? NULL : c->oid,
                       bytes));
        CHECK(imports(other, (size_t)size, der, want) == 0);
        /* What we write is what OpenSSL writes. */
        len = write_key(file, sizeof(file), 1, bytes, k, oid_len,
                        (forms[i] & EC_PKEY_NO_PARAMETERS) != 0 ? NULL : c->oid, 1 + 2 * bytes,
                        (forms[i] & EC_PKEY_NO_PUBKEY) != 0 ? NULL : want);
        CHECK(len == (size_t)size && memcmp(file, der, len) == 0);
        for (size_t cut = 0; cut < len; cut++) {
            CHECK(imports(c, cut, der, want) == 0);
            CHECK(!key_type(cut, der, NULL, bytes) && !key_type(cut, der, c->oid, bytes));
        }
        file[len] = 0;
        CHECK(imports(c, len + 1, file, want) == 0); /* a byte behind it */
        if (forms[i] == 0) {
            for (size_t at = 0; at < len; at++) {
                file[at] ^= (uint8_t)(1 << below(8));
                CHECK(imports(c, len, file, want) == 0);
                file[at] = der[at];
            }
        }
        OPENSSL_free(der);
    }

    /* Versions, and numbers that are no key: 0, the order, more, and other
       lengths of the same number. */
    len = write_key(file, sizeof(file), 0, bytes, k, 0, NULL, 0, NULL);
    CHECK(imports(c, len, file, want) == 0);
    len = write_key(file, sizeof(file), 2, bytes, k, 0, NULL, 0, NULL);
    CHECK(imports(c, len, file, want) == 0);
    memset(number, 0, sizeof(number));
    len = write_key(file, sizeof(file), 1, bytes, number, 0, NULL, 0, NULL);
    CHECK(imports(c, len, file, want) == 0);
    MUST(BN_bn2binpad(EC_GROUP_get0_order(EC_KEY_get0_group(theirs)), number, (int)bytes) ==
         (int)bytes);
    len = write_key(file, sizeof(file), 1, bytes, number, 0, NULL, 0, NULL);
    CHECK(imports(c, len, file, want) == 0);
    memset(number, 0xff, sizeof(number));
    len = write_key(file, sizeof(file), 1, bytes, number, 0, NULL, 0, NULL);
    CHECK(imports(c, len, file, want) == 0);
    number[0] = 0;
    memcpy(number + 1, k, bytes);
    len = write_key(file, sizeof(file), 1, bytes + 1, number, 0, NULL, 0, NULL);
    CHECK(imports(c, len, file, want) == 0);
    len = write_key(file, sizeof(file), 1, bytes - 1, k + 1, 0, NULL, 0, NULL);
    CHECK(imports(c, len, file, want) == 0);
    len = write_key(file, sizeof(file), 1, 0, k, 0, NULL, 0, NULL);
    CHECK(imports(c, len, file, want) == 0);

    /* The identifier of another curve, and the two that libDER once wrote. */
    len = write_key(file, sizeof(file), 1, bytes, k, other->oid[1] + 2U, other->oid, 0, NULL);
    CHECK(imports(c, len, file, want) == 0 && key_type(len, file, other->oid, bytes));
    len = write_key(file, sizeof(file), 1, bytes, k, 6, (const uint8_t *)"\x06\x04\x2b\x84\x00\x22",
                    1 + 2 * bytes, want);
    CHECK(imports(c, len, file, want) == (c->nid == NID_secp384r1));
    len = write_key(file, sizeof(file), 1, bytes, k, 6, (const uint8_t *)"\x06\x04\x2b\x84\x00\x23",
                    1 + 2 * bytes, want);
    CHECK(imports(c, len, file, want) == (c->nid == NID_secp521r1));

    /* The point compressed, of another key, and off the curve. */
    {
        uint8_t point[1 + 2 * COORDINATE];
        EC_KEY *second = EC_KEY_new_by_curve_name(c->nid);

        MUST(EC_POINT_point2oct(EC_KEY_get0_group(theirs), EC_KEY_get0_public_key(theirs),
                                POINT_CONVERSION_COMPRESSED, point, sizeof(point),
                                NULL) == 1 + bytes);
        len = write_key(file, sizeof(file), 1, bytes, k, oid_len, c->oid, 1 + bytes, point);
        CHECK(imports(c, len, file, want) == 0);
        MUST(EC_KEY_generate_key(second) == 1 &&
             EC_POINT_point2oct(EC_KEY_get0_group(second), EC_KEY_get0_public_key(second),
                                POINT_CONVERSION_UNCOMPRESSED, point, sizeof(point),
                                NULL) == 1 + 2 * bytes);
        len = write_key(file, sizeof(file), 1, bytes, k, oid_len, c->oid, 1 + 2 * bytes, point);
        CHECK(imports(c, len, file, want) == 0);
        memcpy(point, want, 1 + 2 * bytes);
        point[2 * bytes] ^= 1;
        len = write_key(file, sizeof(file), 1, bytes, k, oid_len, c->oid, 1 + 2 * bytes, point);
        CHECK(imports(c, len, file, want) == 0);
        EC_KEY_free(second);
    }
    EC_KEY_free(theirs);
}

static void check_curves(void)
{
    for (int i = 0; i < CURVES; i++) {
        const struct curve *c = &curves[i];
        ccec_const_cp_t cp = c->cp();
        ccec_full_ctx_t key = new_full(cp);
        ccec_full_ctx_t other = new_full(curves[(i + 1) % CURVES].cp());
        uint8_t out[COORDINATE], point[1 + 2 * COORDINATE];
        size_t len = sizeof(out);

        CHECK(ccec_curve_for_length_lookup(8 * bytes_of(c), ccec_cp_192(), ccec_cp_224(),
                                           ccec_cp_256(), ccec_cp_384(), ccec_cp_521(),
                                           NULL) == cp);
        CHECK(ccec_curve_for_length_lookup(8 * bytes_of(c), NULL) == NULL);
        CHECK(ccec_generate_key_fips(cp, &broken, key) != CCERR_OK);
        CHECK(ccec_generate_key_fips(cp, rng, key) == CCERR_OK);
        MUST(ccec_generate_key(curves[(i + 1) % CURVES].cp(), rng, other) == 0);
        CHECK(ccecdh_compute_shared_secret(key, ccec_ctx_pub(other), &len, out, NULL) ==
              CCERR_KEY_MISMATCH);
        CHECK(ccec_export_pub_size(ccec_ctx_pub(key)) == 1 + 2 * bytes_of(c) &&
              ccec_export_pub(ccec_ctx_pub(key), point) == CCERR_OK && point[0] == 4);
        CHECK(ccec_import_pub(cp, 1 + 2 * bytes_of(c), point, ccec_ctx_pub(key)) == CCERR_OK &&
              ccec_ctx_size(key) == bytes_of(c));
        free(key);
        free(other);
    }
    CHECK(ccec_curve_for_length_lookup(200, ccec_cp_192(), ccec_cp_256(), NULL) == NULL);
}

/* ---- RFC 6637 --------------------------------------------------------------- */

/* The key encryption key as OpenSSL's parts give it (section 7). */
static void openssl_kek(EC_KEY *own, const EC_POINT *point, int p521, int sha512,
                        const uint8_t *fingerprint, uint8_t *kek)
{
    static const uint8_t p256_oid[] = {8, 0x2a, 0x86, 0x48, 0xce, 0x3d, 3, 1, 7};
    static const uint8_t p521_oid[] = {5, 0x2b, 0x81, 4, 0, 0x23};
    const uint8_t kinds[] = {18, 3, 1, sha512 ? 10 : 8, sha512 ? 9 : 7};
    const int bytes = p521 ? 66 : 32;
    uint8_t z[COORDINATE], digest[64];
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();

    MUST(ECDH_compute_key(z, (size_t)bytes, point, own, NULL) == bytes &&
         EVP_DigestInit_ex(ctx, sha512 ? EVP_sha512() : EVP_sha256(), NULL) == 1 &&
         EVP_DigestUpdate(ctx, "\0\0\0\1", 4) == 1 &&
         EVP_DigestUpdate(ctx, z, (size_t)bytes) == 1 &&
         EVP_DigestUpdate(ctx, p521 ? p521_oid : p256_oid, p521 ? 6 : 9) == 1 &&
         EVP_DigestUpdate(ctx, kinds, sizeof(kinds)) == 1 &&
         EVP_DigestUpdate(ctx, "Anonymous Sender    ", 20) == 1 &&
         EVP_DigestUpdate(ctx, fingerprint, 20) == 1 && EVP_DigestFinal_ex(ctx, digest, NULL) == 1);
    memcpy(kek, digest, sha512 ? 32 : 16);
    EVP_MD_CTX_free(ctx);
}

static int openssl_kw(int wrap, int sha512, const uint8_t *kek, size_t len, const uint8_t *in,
                      uint8_t *out)
{
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int size = 0;
    int good;

    EVP_CIPHER_CTX_set_flags(ctx, EVP_CIPHER_CTX_FLAG_WRAP_ALLOW);
    good = EVP_CipherInit_ex(ctx, sha512 ? EVP_aes_256_wrap() : EVP_aes_128_wrap(), NULL, kek, NULL,
                             wrap) == 1 &&
           EVP_CipherUpdate(ctx, out, &size, in, (int)len) == 1;
    EVP_CIPHER_CTX_free(ctx);
    return good ? size : -1;
}

/* 1 when the key comes back, 0 when it is refused and nothing was written. */
static int unwraps(ccec_full_ctx_t key, int p521, int sha512, const uint8_t *fingerprint,
                   size_t len, const uint8_t *wrapped, size_t room, uint8_t algorithm,
                   size_t want_len, const uint8_t *want)
{
    uint8_t *exact = copy_of(len, wrapped);
    uint8_t out[256];
    uint8_t found = 0x77;
    size_t out_len = room;
    int answer = -1;
    int status;

    memset(out, 0x77, sizeof(out));
    status = ccec_rfc6637_unwrap_key(
        key, &out_len, out, 0, &found,
        p521 ? &ccec_rfc6637_dh_curve_p521 : &ccec_rfc6637_dh_curve_p256,
        sha512 ? &ccec_rfc6637_unwrap_sha512_kek_aes256 : &ccec_rfc6637_unwrap_sha256_kek_aes128,
        fingerprint, len, exact);
    free(exact);
    if (status == CCERR_OK && out_len == want_len && found == algorithm &&
        memcmp(out, want, want_len) == 0) {
        answer = 1;
    }
    else if (status == CCERR_INTEGRITY && out_len == room && found == 0x77) {
        answer = 0;
        out_len = 0;
    }
    for (size_t i = answer < 0 ? sizeof(out) : out_len; i < sizeof(out); i++) {
        if (out[i] != 0x77) {
            return -1;
        }
    }
    return answer;
}

static void check_wrapped_keys(void)
{
    for (size_t i = 0; i < sizeof(wrapped_keys) / sizeof(wrapped_keys[0]); i++) {
        ccec_const_cp_t cp = wrapped_keys[i].p521 ? ccec_cp_521() : ccec_cp_256();
        const size_t bytes = ccec_cp_prime_size(cp);
        const int p521 = wrapped_keys[i].p521;
        const int sha512 = wrapped_keys[i].sha512;
        const size_t len = wrapped_keys[i].wrapped_len;
        ccec_full_ctx_t key = new_full(cp);
        uint8_t file[1 + 3 * COORDINATE], changed[200];

        memcpy(file, wrapped_keys[i].point, 1 + 2 * bytes);
        memcpy(file + 1 + 2 * bytes, wrapped_keys[i].number, bytes);
        MUST(ccec_x963_import_priv(cp, 1 + 3 * bytes, file, key) == 0);
#define UNWRAPS(_sha512_, _fingerprint_, _len_, _wrapped_, _room_)                                 \
    unwraps(key, p521, _sha512_, _fingerprint_, _len_, _wrapped_, _room_,                          \
            wrapped_keys[i].algorithm, wrapped_keys[i].key_len, wrapped_keys[i].key)
        CHECK(UNWRAPS(sha512, wrapped_keys[i].fingerprint, len, wrapped_keys[i].wrapped, 256) == 1);
        CHECK(UNWRAPS(sha512, wrapped_keys[i].fingerprint, len, wrapped_keys[i].wrapped,
                      wrapped_keys[i].key_len) == 1);
        CHECK(UNWRAPS(sha512, wrapped_keys[i].fingerprint, len, wrapped_keys[i].wrapped,
                      wrapped_keys[i].key_len - 1) == 0);
        CHECK(UNWRAPS(!sha512, wrapped_keys[i].fingerprint, len, wrapped_keys[i].wrapped, 256) ==
              0);
        CHECK(UNWRAPS(sha512, wrapped_keys[i].wrapped, len, wrapped_keys[i].wrapped, 256) == 0);
        for (size_t at = 0; at < len; at++) {
            memcpy(changed, wrapped_keys[i].wrapped, len);
            changed[at] ^= (uint8_t)(1 << below(8));
            CHECK(UNWRAPS(sha512, wrapped_keys[i].fingerprint, len, changed, 256) == 0);
            CHECK(UNWRAPS(sha512, wrapped_keys[i].fingerprint, at, wrapped_keys[i].wrapped, 256) ==
                  0);
        }
        memcpy(changed, wrapped_keys[i].wrapped, len);
        memset(changed + len, 0, 8);
        CHECK(UNWRAPS(sha512, wrapped_keys[i].fingerprint, len + 8, changed, 256) == 0);
#undef UNWRAPS
        free(key);
    }
}

/* Every length of a session key, wrapped here and opened by OpenSSL, and with
   wrong insides from OpenSSL that carry a right key wrap. */
static void check_wrapping(int p521, int sha512)
{
    ccec_const_cp_t cp = p521 ? ccec_cp_521() : ccec_cp_256();
    const struct ccec_rfc6637_curve *curve =
        p521 ? &ccec_rfc6637_dh_curve_p521 : &ccec_rfc6637_dh_curve_p256;
    const struct ccec_rfc6637_wrap *wrap =
        sha512 ? &ccec_rfc6637_wrap_sha512_kek_aes256 : &ccec_rfc6637_wrap_sha256_kek_aes128;
    const size_t bytes = ccec_cp_prime_size(cp);
    const size_t before = 2 + 1 + 2 * bytes + 1;
    EC_KEY *theirs = EC_KEY_new_by_curve_name(p521 ? NID_secp521r1 : NID_X9_62_prime256v1);
    const EC_GROUP *group;
    EC_POINT *point;
    BIGNUM *k;
    ccec_full_ctx_t key = new_full(cp);
    uint8_t file[1 + 3 * COORDINATE], fingerprint[20], session[256], out[512], kek[32], m[256];

    MUST(ccec_generate_key(cp, rng, key) == 0 && theirs != NULL);
    group = EC_KEY_get0_group(theirs);
    point = EC_POINT_new(group);
    ccec_x963_export(1, file, key);
    k = BN_bin2bn(file + 1 + 2 * bytes, (int)bytes, NULL);
    MUST(EC_KEY_set_private_key(theirs, k) == 1);
    fill(sizeof(fingerprint), fingerprint);
    fill(sizeof(session), session);
    for (size_t len = 0; len < 250; len++) {
        const size_t size = ccec_rfc6637_wrap_key_size(ccec_ctx_pub(key), 0, len);
        const size_t plain = (len + 3) / 8 * 8 + 8;
        unsigned sum = 0;
        int good;

        memset(out, 0xee, sizeof(out));
        if (len < 5 || len > 236) {
            CHECK(size == 0);
            CHECK(ccec_rfc6637_wrap_key(ccec_ctx_pub(key), out, 0, 9, len, session, curve, wrap,
                                        fingerprint, rng) == CCERR_PARAMETER &&
                  out[0] == 0xee);
            continue;
        }
        CHECK(size == before + plain + 8);
        CHECK(ccec_rfc6637_wrap_key(ccec_ctx_pub(key), out, 0, 9, len, session, curve, wrap,
                                    fingerprint, rng) == CCERR_OK &&
              out[size] == 0xee);
        CHECK(out[0] == (p521 ? 4 : 2) && out[1] == (p521 ? 0x23 : 3) &&
              out[before - 1] == plain + 8);
        good = EC_POINT_oct2point(group, point, out + 2, 1 + 2 * bytes, NULL) == 1;
        CHECK(good);
        if (good) {
            openssl_kek(theirs, point, p521, sha512, fingerprint, kek);
            CHECK(openssl_kw(0, sha512, kek, plain + 8, out + before, m) == (int)plain);
            for (size_t i = 0; i < len; i++) {
                sum += session[i];
            }
            CHECK(m[0] == 9 && memcmp(m + 1, session, len) == 0 && m[len + 1] == (sum >> 8) &&
                  m[len + 2] == (sum & 0xff));
            good = 1;
            for (size_t i = len + 3; i < plain; i++) {
                good &= m[i] == plain - len - 3;
            }
            CHECK(good);
        }
        CHECK(unwraps(key, p521, sha512, fingerprint, size, out, len, 9, len, session) == 1);

        /* A sum, a padding byte and a padding length that are wrong. */
        for (int wrong = 0; wrong < 4; wrong++) {
            uint8_t bad[256];

            memcpy(bad, m, plain);
            switch (wrong) {
            case 0:
                bad[len + 1 + below(2)] ^= (uint8_t)(1 << below(8));
                break;
            case 1:
                bad[plain - 1] = 0;
                break;
            case 2:
                bad[plain - 1] = (uint8_t)(plain - 3 + below(20));
                break;
            default:
                bad[1 + below(len)] ^= (uint8_t)(1 << below(8));
                break;
            }
            MUST(openssl_kw(1, sha512, kek, plain, bad, out + before) == (int)plain + 8);
            CHECK(unwraps(key, p521, sha512, fingerprint, size, out, 256, 9, len, session) == 0);
        }
    }
    /* Flags, the other curve, and nothing at all. */
    CHECK(ccec_rfc6637_wrap_key_size(ccec_ctx_pub(key), 1, 16) == 0);
    CHECK(ccec_rfc6637_wrap_key(ccec_ctx_pub(key), out, 1, 9, 16, session, curve, wrap, fingerprint,
                                rng) == CCERR_PARAMETER);
    CHECK(ccec_rfc6637_wrap_key(ccec_ctx_pub(key), out, 0, 9, 16, session,
                                p521 ? &ccec_rfc6637_dh_curve_p256 : &ccec_rfc6637_dh_curve_p521,
                                wrap, fingerprint, rng) == CCERR_PARAMETER);
    CHECK(ccec_rfc6637_wrap_key(ccec_ctx_pub(key), out, 0, 9, 16, session, curve, wrap, fingerprint,
                                &broken) != CCERR_OK);
    CHECK(ccec_rfc6637_wrap_key(ccec_ctx_pub(key), out, 0, 9, 16, session, curve, wrap, NULL,
                                rng) == CCERR_PARAMETER);
    EC_POINT_free(point);
    BN_free(k);
    EC_KEY_free(theirs);
    free(key);
}

/* check [part parts [seed]] */
int main(int argc, char **argv)
{
    const int part = argc > 2 ? atoi(argv[1]) : 0;
    const int parts = argc > 2 ? atoi(argv[2]) : 1;
    uint8_t seed[48] = "the seed, so that a failure happens again";
    int job = 0;

    MUST(parts > 0);
    seed[46] = (uint8_t)(argc > 3 ? atoi(argv[3]) : 0);
    seed[47] = (uint8_t)part;
    MUST(ccrng_seed(sizeof(seed), seed, 0, NULL, 0, NULL) == 0);
    rng = ccrng_get();
    if (job++ % parts == part) {
        check_headers();
        check_bad_headers();
        check_personnel_record();
        check_curves();
        check_wrapped_keys();
    }
    for (int i = 0; i < 4; i++) {
        if (job++ % parts == part) {
            check_wrapping(i & 1, i >> 1);
        }
    }
    for (int i = 0; i < 4; i++) {
        if (job++ % parts == part) {
            check_numbers(1500);
        }
    }
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < CURVES; i++) {
            if (job++ % parts == part) {
                check_key_files(&curves[i]);
            }
        }
    }
    printf("der: %lu passed, %lu failed\n", passed, failed);
    return failed != 0;
}
