/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DER (X.690) tests for Kernel/libcc_kext.
 *
 * The 294-byte SubjectPublicKeyInfo is an RSA-2048 public key generated
 * locally with `openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048`
 * and exported with `openssl pkey -pubout -outform DER`. It is decoded into
 * its OID, NULL, BIT STRING, modulus and exponent and re-encoded with the
 * write-backwards encoder; the result must be byte-identical to OpenSSL's.
 *
 * Every truncation of that blob (all 294 proper prefixes) must be rejected
 * with the cursor left where it started, and each malformed header, length,
 * INTEGER, BIT STRING, NULL and OID form gets its own rejection check.
 */

#include <corecrypto/cck_der.h>

#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

static const uint8_t spki[] = {
    0x30, 0x82, 0x01, 0x22, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01,
    0x01, 0x05, 0x00, 0x03, 0x82, 0x01, 0x0f, 0x00, 0x30, 0x82, 0x01, 0x0a, 0x02, 0x82, 0x01, 0x01,
    0x00, 0xdc, 0xf9, 0xe1, 0xdb, 0xad, 0x35, 0x43, 0xbc, 0xbc, 0xb4, 0x56, 0x59, 0xb6, 0x88, 0x2c,
    0xdf, 0x36, 0xf0, 0xc5, 0x79, 0xec, 0x03, 0xf3, 0x66, 0xd6, 0x5e, 0x75, 0x71, 0x80, 0x74, 0x74,
    0x06, 0x74, 0x8c, 0x45, 0xe3, 0xda, 0x4b, 0x2a, 0x33, 0xf6, 0x15, 0x81, 0xfb, 0xf6, 0x52, 0x48,
    0x4b, 0x60, 0x53, 0xe9, 0x47, 0x5a, 0x9b, 0x51, 0x8d, 0xb4, 0x79, 0xd6, 0x27, 0x77, 0x70, 0x09,
    0x65, 0xc1, 0x90, 0x1a, 0xd7, 0xdd, 0x29, 0xf2, 0xca, 0xcf, 0xc7, 0xab, 0x10, 0x96, 0x59, 0x61,
    0xdc, 0x7d, 0x0b, 0xfb, 0x04, 0x16, 0x7f, 0x2b, 0xc2, 0xa5, 0xd9, 0xc8, 0xb1, 0x48, 0x87, 0x50,
    0xf0, 0x5c, 0x01, 0x10, 0xd8, 0xf6, 0x39, 0x8d, 0x5a, 0xac, 0x9b, 0xb4, 0x62, 0x73, 0x25, 0xbc,
    0xe2, 0x85, 0xfd, 0xf3, 0xc0, 0x66, 0xe4, 0x9f, 0xcf, 0x7a, 0x59, 0x76, 0x33, 0xf0, 0xf9, 0x35,
    0xc2, 0x54, 0x48, 0x80, 0x71, 0x62, 0xfa, 0x3a, 0xf1, 0xac, 0xb7, 0x07, 0x60, 0xc9, 0x04, 0xb2,
    0xd3, 0x01, 0x89, 0x1c, 0x32, 0x86, 0xb8, 0x3e, 0x2e, 0xf0, 0xef, 0x44, 0xe4, 0xdd, 0xc6, 0xd4,
    0x0b, 0xc9, 0x63, 0x55, 0x4c, 0x23, 0x6d, 0x3a, 0x0c, 0x3b, 0xf9, 0x7f, 0x0d, 0x1c, 0xf7, 0x0d,
    0x90, 0x62, 0xc4, 0x33, 0x58, 0xca, 0x51, 0x24, 0xd7, 0x9d, 0x1c, 0xb7, 0x3a, 0xbf, 0xb9, 0x3f,
    0xc3, 0xed, 0xc7, 0x44, 0x01, 0x0f, 0xe0, 0x05, 0xb9, 0xeb, 0x2f, 0x97, 0x7a, 0xe1, 0xdb, 0x16,
    0xaa, 0xac, 0xe2, 0x43, 0xe4, 0x27, 0xca, 0x7d, 0x6f, 0x64, 0x80, 0xf5, 0x3d, 0xc3, 0x58, 0x91,
    0x1c, 0xb7, 0xdb, 0x5b, 0x56, 0xd7, 0x89, 0x71, 0x49, 0x3d, 0xfd, 0xe4, 0xf2, 0x1c, 0x25, 0x6f,
    0xe8, 0xe9, 0x97, 0xf9, 0x16, 0x07, 0xad, 0xed, 0x19, 0x62, 0x3d, 0x6e, 0xc7, 0xae, 0x7a, 0x8d,
    0xd5, 0x02, 0x03, 0x01, 0x00, 0x01,
};

#define SPKI_LEN ((size_t)sizeof spki)

static void ok(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n", what);
        failed++;
    }
}

static void hexline(const uint8_t *b, size_t n, char *out, size_t cap)
{
    static const char digits[] = "0123456789abcdef";
    size_t i;

    for (i = 0; i < n && 2 * i + 2 < cap; i++) {
        out[2 * i] = digits[b[i] >> 4];
        out[2 * i + 1] = digits[b[i] & 0x0f];
    }
    out[2 * i] = 0;
}

static void expect_bytes(const char *what, const uint8_t *want, size_t want_len, const uint8_t *got,
                         size_t got_len)
{
    char text[2 * 512 + 1];

    if (want_len == got_len && memcmp(want, got, want_len) == 0) {
        passed++;
        return;
    }
    hexline(got, got_len < 512 ? got_len : 512, text, sizeof text);
    fprintf(stderr, "  %s\n    want %zu bytes, got %zu: %s\n", what, want_len, got_len, text);
    failed++;
}

/* ------------------------------ RSA SPKI ------------------------------ */

static void test_spki(void)
{
    const uint8_t *p = spki;
    const uint8_t *end = spki + SPKI_LEN;
    const uint8_t *alg, *alg_end;
    const uint8_t *params, *params_end;
    const uint8_t *rsa, *rsa_end;
    const uint8_t *q, *q_end;
    char oid[64];
    size_t oid_len = 0;
    uint8_t bits[sizeof spki];
    size_t bits_len = 0;
    unsigned unused = 0;
    uint8_t modulus[300];
    uint8_t exponent[16];
    size_t modulus_len = 0;
    size_t exponent_len = 0;
    int neg = 0;
    uint8_t out[sizeof spki + 32];
    uint8_t *out_end = out + sizeof out;
    uint8_t *bs_start = NULL;
    uint8_t *w;
    struct cck_der_tag seq = {CCK_DER_CLASS_UNIVERSAL, 1, CCK_DER_TAG_SEQUENCE};
    size_t i;

    ok("spki: outer SEQUENCE", cck_der_decode_sequence(&p, end, &alg, &alg_end) == 0 && p == end);
    ok("spki: algorithm SEQUENCE",
       cck_der_decode_sequence(&alg, alg_end, &params, &params_end) == 0);
    ok("spki: rsaEncryption OID",
       cck_der_decode_oid(&params, params_end, oid, sizeof oid, &oid_len) == 0 &&
           strcmp(oid, "1.2.840.113549.1.1.1") == 0);
    ok("spki: NULL parameters",
       cck_der_decode_null(&params, params_end) == 0 && params == params_end);
    ok("spki: BIT STRING wraps RSAPublicKey",
       cck_der_decode_bit_string(&alg, alg_end, bits, sizeof bits, &bits_len, &unused) == 0 &&
           unused == 0);
    ok("spki: no bytes after bit string", alg == alg_end);

    q = bits;
    q_end = bits + bits_len;
    ok("rsa: RSAPublicKey SEQUENCE",
       cck_der_decode_sequence(&q, q_end, &rsa, &rsa_end) == 0 && q == q_end);
    ok("rsa: modulus INTEGER",
       cck_der_decode_integer(&rsa, rsa_end, &neg, modulus, sizeof modulus, &modulus_len) == 0 &&
           neg == 0 && modulus_len == 256);
    ok("rsa: exponent INTEGER is 65537",
       cck_der_decode_integer(&rsa, rsa_end, &neg, exponent, sizeof exponent, &exponent_len) == 0 &&
           neg == 0 && exponent_len == 3 && exponent[0] == 1 && exponent[1] == 0 &&
           exponent[2] == 1);
    ok("rsa: key sequence fully consumed", rsa == rsa_end);

    w = cck_der_encode_integer(0, exponent, exponent_len, out, out_end);
    ok("rsa: encode exponent", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_integer(0, modulus, modulus_len, out, w);
    }
    ok("rsa: encode modulus", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_constructed(seq, out, w, out_end);
    }
    ok("rsa: wrap RSAPublicKey", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_bit_string(w, (size_t)(out_end - w), 0, out, out_end);
        bs_start = w;
    }
    ok("rsa: wrap BIT STRING", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_null(out, w);
    }
    ok("rsa: encode NULL", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_oid("1.2.840.113549.1.1.1", out, w);
    }
    ok("rsa: encode algorithm OID", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_constructed(seq, out, w, bs_start);
    }
    ok("rsa: wrap AlgorithmIdentifier", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_constructed(seq, out, w, out_end);
    }
    ok("rsa: wrap SubjectPublicKeyInfo", w != NULL);
    if (w != NULL) {
        expect_bytes("rsa: SPKI re-encodes byte-identically", spki, SPKI_LEN, w,
                     (size_t)(out_end - w));
    }

    /* Every proper truncation must fail and leave the cursor alone. */
    for (i = 0; i < SPKI_LEN; i++) {
        const uint8_t *tp = spki;
        const uint8_t *tc;
        const uint8_t *tce;
        int r = cck_der_decode_sequence(&tp, spki + i, &tc, &tce);

        if (r == 0 || tp != spki) {
            fprintf(stderr, "  spki truncation at %zu bytes was accepted\n", i);
            failed++;
        }
        else {
            passed++;
        }
    }
}

/* ------------------------------ INTEGER ------------------------------- */

static void test_integer(void)
{
    static const uint8_t high_bit[] = {0x02, 0x02, 0x00, 0x80};
    static const uint8_t minus_one[] = {0x02, 0x01, 0xff};
    static const uint8_t zero[] = {0x02, 0x01, 0x00};
    uint8_t out[8];
    uint8_t *end = out + sizeof out;
    uint8_t *w;
    uint8_t mag[8];
    size_t mag_len = 0;
    int neg = 0;
    const uint8_t *p;
    const uint8_t *after;

    w = cck_der_encode_integer(0, (const uint8_t *)"\x80", 1, out, end);
    ok("integer: 0x80 gains a leading zero",
       w != NULL && (size_t)(end - w) == 4 && memcmp(w, high_bit, 4) == 0);
    p = high_bit;
    after = high_bit + sizeof high_bit;
    ok("integer: decode 0x80",
       cck_der_decode_integer(&p, after, &neg, mag, sizeof mag, &mag_len) == 0 && p == after &&
           neg == 0 && mag_len == 1 && mag[0] == 0x80);

    p = minus_one;
    after = minus_one + sizeof minus_one;
    ok("integer: decode -1",
       cck_der_decode_integer(&p, after, &neg, mag, sizeof mag, &mag_len) == 0 && p == after &&
           neg == 1 && mag_len == 1 && mag[0] == 0x01);
    w = cck_der_encode_integer(1, mag, mag_len, out, end);
    ok("integer: -1 re-encodes",
       w != NULL && (size_t)(end - w) == 3 && memcmp(w, minus_one, 3) == 0);

    mag[0] = 0x81;
    w = cck_der_encode_integer(1, mag, 1, out, end);
    ok("integer: -129 is FF 7F", w != NULL && (size_t)(end - w) == 4 && w[0] == 0x02 &&
                                     w[1] == 0x02 && w[2] == 0xff && w[3] == 0x7f);
    p = w;
    ok("integer: -129 decodes back",
       cck_der_decode_integer(&p, end, &neg, mag, sizeof mag, &mag_len) == 0 && neg == 1 &&
           mag_len == 1 && mag[0] == 0x81);

    w = cck_der_encode_integer(0, NULL, 0, out, end);
    ok("integer: zero is 02 01 00", w != NULL && (size_t)(end - w) == 3 && memcmp(w, zero, 3) == 0);
    p = zero;
    after = zero + sizeof zero;
    ok("integer: decode zero",
       cck_der_decode_integer(&p, after, &neg, mag, sizeof mag, &mag_len) == 0 && neg == 0 &&
           mag_len == 0);

    /* No room for the leading zero. */
    w = cck_der_encode_integer(0, (const uint8_t *)"\x80", 1, out, out + 2);
    ok("integer: overflow returns NULL", w == NULL);
}

/* ------------------------- strings and sequences ---------------------- */

static void test_strings(void)
{
    static const uint8_t empty_octet[] = {0x04, 0x00};
    static const uint8_t octet[] = {0x04, 0x02, 0x00, 0xff};
    static const uint8_t empty_bits[] = {0x03, 0x01, 0x00};
    static const uint8_t bits[] = {0x03, 0x02, 0x03, 0xa0};
    static const uint8_t nested[] = {0x30, 0x0a, 0x30, 0x08, 0x02, 0x01,
                                     0x05, 0x04, 0x03, 0x61, 0x62, 0x63};
    static const uint8_t null_der[] = {0x05, 0x00};
    static const uint8_t rsa_oid[] = {0x06, 0x09, 0x2a, 0x86, 0x48, 0x86,
                                      0xf7, 0x0d, 0x01, 0x01, 0x01};
    uint8_t out[64];
    uint8_t *end = out + sizeof out;
    uint8_t *w;
    uint8_t body[16];
    size_t body_len = 0;
    unsigned unused = 0;
    const uint8_t *p;
    const uint8_t *after;
    const uint8_t *c;
    const uint8_t *ce;
    const uint8_t *ic;
    const uint8_t *ice;
    char text[64];
    size_t text_len = 0;
    int neg = 0;
    size_t int_len = 0;

    w = cck_der_encode_octet_string(NULL, 0, out, end);
    ok("octet: empty", w != NULL && (size_t)(end - w) == 2 && memcmp(w, empty_octet, 2) == 0);
    p = empty_octet;
    after = empty_octet + sizeof empty_octet;
    ok("octet: decode empty",
       cck_der_decode_octet_string(&p, after, body, sizeof body, &body_len) == 0 && p == after &&
           body_len == 0);

    w = cck_der_encode_octet_string((const uint8_t *)"\x00\xff", 2, out, end);
    ok("octet: 00 FF", w != NULL && (size_t)(end - w) == 4 && memcmp(w, octet, 4) == 0);
    p = octet;
    after = octet + sizeof octet;
    ok("octet: decode 00 FF",
       cck_der_decode_octet_string(&p, after, body, sizeof body, &body_len) == 0 && body_len == 2 &&
           body[0] == 0 && body[1] == 0xff);

    w = cck_der_encode_bit_string(NULL, 0, 0, out, end);
    ok("bits: empty", w != NULL && (size_t)(end - w) == 3 && memcmp(w, empty_bits, 3) == 0);
    w = cck_der_encode_bit_string((const uint8_t *)"\xa0", 1, 3, out, end);
    ok("bits: A0 with 3 unused", w != NULL && (size_t)(end - w) == 4 && memcmp(w, bits, 4) == 0);
    p = bits;
    after = bits + sizeof bits;
    ok("bits: decode unused count",
       cck_der_decode_bit_string(&p, after, body, sizeof body, &body_len, &unused) == 0 &&
           p == after && body_len == 1 && body[0] == 0xa0 && unused == 3);
    w = cck_der_encode_bit_string((const uint8_t *)"\xa1", 1, 3, out, end);
    ok("bits: nonzero padding bits are refused", w == NULL);

    w = cck_der_encode_octet_string((const uint8_t *)"\x61\x62\x63", 3, out, end);
    ok("sequence: encode inner OCTET STRING", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_integer(0, (const uint8_t *)"\x05", 1, out, w);
    }
    ok("sequence: encode inner INTEGER", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_constructed(
            (struct cck_der_tag){CCK_DER_CLASS_UNIVERSAL, 1, CCK_DER_TAG_SEQUENCE}, out, w, end);
    }
    ok("sequence: wrap inner", w != NULL);
    if (w != NULL) {
        w = cck_der_encode_constructed(
            (struct cck_der_tag){CCK_DER_CLASS_UNIVERSAL, 1, CCK_DER_TAG_SEQUENCE}, out, w, end);
    }
    ok("sequence: wrap outer", w != NULL);
    if (w != NULL) {
        expect_bytes("sequence: nested bytes", nested, sizeof nested, w, (size_t)(end - w));
    }

    p = nested;
    after = nested + sizeof nested;
    ok("sequence: decode outer", cck_der_decode_sequence(&p, after, &c, &ce) == 0 && p == after);
    ok("sequence: decode inner", cck_der_decode_sequence(&c, ce, &ic, &ice) == 0);
    ok("sequence: inner INTEGER",
       cck_der_decode_integer(&ic, ice, &neg, body, sizeof body, &int_len) == 0 && int_len == 1 &&
           body[0] == 0x05);
    ok("sequence: inner OCTET STRING",
       cck_der_decode_octet_string(&ic, ice, body, sizeof body, &body_len) == 0 && body_len == 3 &&
           memcmp(body, "abc", 3) == 0);
    ok("sequence: inner fully consumed", ic == ice);

    w = cck_der_encode_null(out, end);
    ok("null: encode", w != NULL && (size_t)(end - w) == 2 && memcmp(w, null_der, 2) == 0);
    p = null_der;
    after = null_der + sizeof null_der;
    ok("null: decode", cck_der_decode_null(&p, after) == 0 && p == after);

    w = cck_der_encode_oid("1.2.840.113549.1.1.1", out, end);
    ok("oid: encode rsaEncryption",
       w != NULL && (size_t)(end - w) == sizeof rsa_oid && memcmp(w, rsa_oid, sizeof rsa_oid) == 0);
    p = rsa_oid;
    after = rsa_oid + sizeof rsa_oid;
    ok("oid: decode rsaEncryption",
       cck_der_decode_oid(&p, after, text, sizeof text, &text_len) == 0 && p == after &&
           strcmp(text, "1.2.840.113549.1.1.1") == 0);
    w = cck_der_encode_oid("2.999.3", out, end);
    ok("oid: 2.999.3 encodes", w != NULL && (size_t)(end - w) == 5 && w[0] == 0x06 &&
                                   w[1] == 0x03 && w[2] == 0x88 && w[3] == 0x37 && w[4] == 0x03);

    /*
     * The decode produces a C string, so every buffer shorter than the text
     * plus its terminator must be refused rather than overrun, and the exact
     * fit must decode and terminate.
     */
    for (size_t cap = 1; cap <= sizeof("1.2.840.113549.1.1.1"); cap++) {
        char short_out[32];
        size_t short_len;
        const uint8_t *q = rsa_oid;

        memset(short_out, 0xAA, sizeof short_out);
        if (cap < sizeof("1.2.840.113549.1.1.1")) {
            ok("oid: short buffer refused",
               cck_der_decode_oid(&q, rsa_oid + sizeof rsa_oid, short_out, cap, &short_len) != 0);
        }
        else {
            ok("oid: exact buffer accepted",
               cck_der_decode_oid(&q, rsa_oid + sizeof rsa_oid, short_out, cap, &short_len) == 0 &&
                   strcmp(short_out, "1.2.840.113549.1.1.1") == 0 &&
                   short_len == sizeof("1.2.840.113549.1.1.1") - 1);
        }
    }
}

/* ------------------------------ rejections ----------------------------- */

static void reject_seq(const char *what, const uint8_t *b, size_t n)
{
    const uint8_t *p = b;
    const uint8_t *c;
    const uint8_t *ce;
    int r = cck_der_decode_sequence(&p, b + n, &c, &ce);

    ok(what, r != 0 && p == b);
}

static void reject_int(const char *what, const uint8_t *b, size_t n)
{
    const uint8_t *p = b;
    uint8_t out[16];
    size_t out_len;
    int neg;

    ok(what, cck_der_decode_integer(&p, b + n, &neg, out, sizeof out, &out_len) != 0 && p == b);
}

static void reject_oct(const char *what, const uint8_t *b, size_t n)
{
    const uint8_t *p = b;
    uint8_t out[16];
    size_t out_len;

    ok(what, cck_der_decode_octet_string(&p, b + n, out, sizeof out, &out_len) != 0 && p == b);
}

static void reject_bits(const char *what, const uint8_t *b, size_t n)
{
    const uint8_t *p = b;
    uint8_t out[16];
    size_t out_len;
    unsigned unused;

    ok(what,
       cck_der_decode_bit_string(&p, b + n, out, sizeof out, &out_len, &unused) != 0 && p == b);
}

static void reject_null(const char *what, const uint8_t *b, size_t n)
{
    const uint8_t *p = b;

    ok(what, cck_der_decode_null(&p, b + n) != 0 && p == b);
}

static void reject_oid(const char *what, const uint8_t *b, size_t n)
{
    const uint8_t *p = b;
    char out[32];
    size_t out_len;

    ok(what, cck_der_decode_oid(&p, b + n, out, sizeof out, &out_len) != 0 && p == b);
}

static void test_rejections(void)
{
    static const uint8_t indefinite[] = {0x30, 0x80, 0x00, 0x00};
    static const uint8_t len5[] = {0x04, 0x85, 0x01, 0x02, 0x03, 0x04, 0x05, 0x00};
    static const uint8_t len_long_short[] = {0x04, 0x81, 0x05, 0x00, 0x00};
    static const uint8_t len_zero[] = {0x04, 0x82, 0x00, 0x80, 0x00};
    static const uint8_t truncated[] = {0x04, 0x03, 0x01, 0x02};
    static const uint8_t truncated_len[] = {0x04, 0x82, 0x01};
    static const uint8_t unterminated[] = {0x30, 0x06, 0x02, 0x01, 0x01};
    static const uint8_t int_zero_pad[] = {0x02, 0x02, 0x00, 0x01};
    static const uint8_t int_ff_pad[] = {0x02, 0x02, 0xff, 0xff};
    static const uint8_t int_empty[] = {0x02, 0x00};
    static const uint8_t tag_zero_group[] = {0x1f, 0x80, 0x01};
    static const uint8_t tag_low_in_high[] = {0x1f, 0x1e};
    static const uint8_t bits_unused8[] = {0x03, 0x02, 0x08, 0x00};
    static const uint8_t bits_bad_pad[] = {0x03, 0x02, 0x01, 0x01};
    static const uint8_t bits_no_data[] = {0x03, 0x01, 0x01};
    static const uint8_t null_nonempty[] = {0x05, 0x01, 0x00};
    static const uint8_t oid_empty[] = {0x06, 0x00};
    static const uint8_t oid_truncated[] = {0x06, 0x02, 0x2a, 0x80};
    static const uint8_t oid_nonmin[] = {0x06, 0x03, 0x80, 0x2a, 0x2a};

    reject_seq("reject: indefinite length (4 bytes)", indefinite, sizeof indefinite);
    reject_oct("reject: 5-byte length (8 bytes)", len5, sizeof len5);
    reject_oct("reject: long form for 5 (5 bytes)", len_long_short, sizeof len_long_short);
    reject_oct("reject: length with leading zero (5 bytes)", len_zero, sizeof len_zero);
    reject_oct("reject: truncated content (4 bytes)", truncated, sizeof truncated);
    reject_oct("reject: truncated length (3 bytes)", truncated_len, sizeof truncated_len);
    reject_seq("reject: unterminated nesting (5 bytes)", unterminated, sizeof unterminated);
    reject_int("reject: non-minimal INTEGER 00 pad (4 bytes)", int_zero_pad, sizeof int_zero_pad);
    reject_int("reject: non-minimal INTEGER FF pad (4 bytes)", int_ff_pad, sizeof int_ff_pad);
    reject_int("reject: empty INTEGER (2 bytes)", int_empty, sizeof int_empty);
    reject_oct("reject: high tag with zero group (3 bytes)", tag_zero_group, sizeof tag_zero_group);
    reject_oct("reject: high tag form below 31 (2 bytes)", tag_low_in_high, sizeof tag_low_in_high);
    reject_bits("reject: BIT STRING unused 8 (4 bytes)", bits_unused8, sizeof bits_unused8);
    reject_bits("reject: BIT STRING nonzero pad (4 bytes)", bits_bad_pad, sizeof bits_bad_pad);
    reject_bits("reject: BIT STRING unused without data (3 bytes)", bits_no_data,
                sizeof bits_no_data);
    reject_null("reject: NULL with content (3 bytes)", null_nonempty, sizeof null_nonempty);
    reject_oid("reject: empty OID (2 bytes)", oid_empty, sizeof oid_empty);
    reject_oid("reject: truncated OID subidentifier (4 bytes)", oid_truncated,
               sizeof oid_truncated);
    reject_oid("reject: non-minimal OID subidentifier (5 bytes)", oid_nonmin, sizeof oid_nonmin);
}

/* High tag numbers: the continuation bit belongs on every group but the most
 * significant, which the first version of cck_der_encode_tag left off above 127. */
static void test_high_tag(void)
{
    static const struct {
        uint32_t number;
        uint8_t bytes[4];
        size_t len;
    } cases[] = {
        {30, {0xbe}, 1},
        {31, {0xbf, 0x1f}, 2},
        {127, {0xbf, 0x7f}, 2},
        {128, {0xbf, 0x81, 0x00}, 3},
        {16383, {0xbf, 0xff, 0x7f}, 3},
        {16384, {0xbf, 0x81, 0x80, 0x00}, 4},
    };
    uint8_t buf[16];

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct cck_der_tag tag = {CCK_DER_CLASS_CONTEXT, 1, cases[i].number};
        struct cck_der_tag back;
        uint8_t *start = cck_der_encode_tag(tag, buf, buf + sizeof(buf));
        const uint8_t *p;
        char what[80];

        snprintf(what, sizeof(what), "high tag %u encodes", cases[i].number);
        if (start == NULL) {
            ok(what, 0);
            continue;
        }
        expect_bytes(what, cases[i].bytes, cases[i].len, start,
                     (size_t)(buf + sizeof(buf) - start));

        p = start;
        snprintf(what, sizeof(what), "high tag %u round trips", cases[i].number);
        ok(what, cck_der_decode_tag(&back, &p, buf + sizeof(buf)) == 0 &&
                     back.cls == CCK_DER_CLASS_CONTEXT && back.constructed == 1 &&
                     back.number == cases[i].number && p == buf + sizeof(buf));
    }
}

int main(void)
{
    test_spki();
    test_integer();
    test_strings();
    test_rejections();
    test_high_tag();

    printf("libcc_kext_der: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
