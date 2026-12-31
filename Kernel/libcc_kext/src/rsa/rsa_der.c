/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA keys as DER (RFC 8017 appendix A.1, RFC 5280 section 4.1).
 */

#include "rsa_priv.h"

#include <corecrypto/cck_der.h>
#include <corecrypto/ccmem.h>

/* An INTEGER that is not negative: its bytes, without the sign's. */
struct magnitude {
    const uint8_t *bytes;
    size_t len;
};

static int read_magnitude(const uint8_t **der, const uint8_t *end, struct magnitude *m)
{
    struct cck_der_tag tag;
    const uint8_t *p = *der;
    size_t len;

    if (cck_der_decode_tl(&tag, &len, &p, end) != 0 || tag.cls != CCK_DER_CLASS_UNIVERSAL ||
        tag.constructed != 0 || tag.number != CCK_DER_TAG_INTEGER || len == 0 ||
        len > (size_t)(end - p) || (p[0] & 0x80) != 0 ||
        (len > 1 && p[0] == 0 && (p[1] & 0x80) == 0)) {
        return CCERR_PARAMETER;
    }
    *der = p + len;
    m->bytes = p[0] == 0 ? p + 1 : p;
    m->len = p[0] == 0 ? len - 1 : len;
    return CCERR_OK;
}

/* RSAPublicKey ::= SEQUENCE { modulus, publicExponent } */
static int read_rsa_public_key(const uint8_t *der, const uint8_t *end, struct magnitude key[2])
{
    const uint8_t *p;

    if (cck_der_decode_sequence(&der, end, &p, &end) != 0) {
        return CCERR_PARAMETER;
    }
    for (int i = 0; i < 2; i++) {
        if (read_magnitude(&p, end, &key[i]) != CCERR_OK) {
            return CCERR_PARAMETER;
        }
    }
    return p == end && key[0].len != 0 ? CCERR_OK : CCERR_PARAMETER;
}

/* SubjectPublicKeyInfo ::= SEQUENCE { { rsaEncryption, NULL }, BIT STRING } */
static int read_public(size_t len, const uint8_t *der, struct magnitude key[2])
{
    static const uint8_t rsa_encryption[] = {0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86,
                                             0xf7, 0x0d, 0x01, 0x01, 0x01, 0x05, 0x00};
    struct cck_der_tag tag;
    const uint8_t *end;
    const uint8_t *info_end;
    const uint8_t *p;
    size_t bits;

    if (der == NULL) {
        return CCERR_PARAMETER;
    }
    end = der + len;
    if (read_rsa_public_key(der, end, key) == CCERR_OK) {
        return CCERR_OK;
    }
    if (cck_der_decode_sequence(&der, end, &p, &info_end) != 0 ||
        (size_t)(info_end - p) < sizeof(rsa_encryption) ||
        memcmp(p, rsa_encryption, sizeof(rsa_encryption)) != 0) {
        return CCERR_PARAMETER;
    }
    p += sizeof(rsa_encryption);
    if (cck_der_decode_tl(&tag, &bits, &p, info_end) != 0 || tag.cls != CCK_DER_CLASS_UNIVERSAL ||
        tag.constructed != 0 || tag.number != CCK_DER_TAG_BIT_STRING || bits < 1 ||
        bits != (size_t)(info_end - p) || p[0] != 0) {
        return CCERR_PARAMETER;
    }
    return read_rsa_public_key(p + 1, info_end, key);
}

cc_size ccrsa_import_pub_n(size_t len, const uint8_t *der)
{
    struct magnitude key[2];

    return read_public(len, der, key) == CCERR_OK ? ccn_nof_size(key[0].len) : 0;
}

int ccrsa_import_pub(ccrsa_pub_ctx_t pubk, size_t len, const uint8_t *der)
{
    struct magnitude key[2];

    if (read_public(len, der, key) != CCERR_OK) {
        return CCERR_PARAMETER;
    }
    return ccrsa_make_pub(pubk, key[1].len, key[1].bytes, key[0].len, key[0].bytes);
}

/* RSAPrivateKey ::= SEQUENCE { version, n, e, d, p, q, dP, dQ, qInv }, where
   version 0 is the one with two primes. */
enum { MODULUS, PUBLIC, PRIVATE, PRIME1, PRIME2, EXPONENT1, EXPONENT2, COEFFICIENT, NUMBERS };

static int read_private(size_t len, const uint8_t *der, struct magnitude key[NUMBERS])
{
    struct magnitude version;
    const uint8_t *p;
    const uint8_t *end;

    if (der == NULL || cck_der_decode_sequence(&der, der + len, &p, &end) != 0 ||
        read_magnitude(&p, end, &version) != CCERR_OK || version.len != 0) {
        return CCERR_PARAMETER;
    }
    for (int i = 0; i < NUMBERS; i++) {
        if (read_magnitude(&p, end, &key[i]) != CCERR_OK) {
            return CCERR_PARAMETER;
        }
    }
    return p == end && key[MODULUS].len != 0 ? CCERR_OK : CCERR_PARAMETER;
}

cc_size ccrsa_import_priv_n(size_t len, const uint8_t *der)
{
    struct magnitude key[NUMBERS];

    return read_private(len, der, key) == CCERR_OK ? ccn_nof_size(key[MODULUS].len) : 0;
}

/* Whether the three numbers for the Chinese remainder theorem are those of the
   key, whose primes were read in the other order when `swapped` says so. */
static int crt_matches(ccrsa_full_ctx_t fk, int swapped, const cc_unit *dp, const cc_unit *dq,
                       const cc_unit *qinv)
{
    const cczp_const_t zq = ccrsa_ctx_private_zq(fk);
    const cc_size np = cczp_n(zq);
    cc_unit product[CCZP_MAX_N / 2 + 1];
    int same;

    if (ccn_cmp(np, dp, swapped ? ccrsa_ctx_private_dq(fk) : ccrsa_ctx_private_dp(fk)) != 0 ||
        ccn_cmp(np, dq, swapped ? ccrsa_ctx_private_dp(fk) : ccrsa_ctx_private_dq(fk)) != 0) {
        return 0;
    }
    if (!swapped) {
        return ccn_cmp(np, qinv, ccrsa_ctx_private_qinv(fk)) == 0;
    }
    /* The inverse of the larger prime modulo the smaller one, which the key does
       not keep. */
    if (ccn_cmp(np, qinv, cczp_prime(zq)) >= 0 ||
        cczp_modn(zq, product, np, cczp_prime(ccrsa_ctx_private_zp(fk))) != CCERR_OK) {
        return 0;
    }
    cczp_mul(zq, product, product, qinv);
    product[0] ^= 1;
    same = ccn_zero(np, product);
    ccn_clear(np, product);
    return same;
}

int ccrsa_import_priv(ccrsa_full_ctx_t fk, size_t len, const uint8_t *der)
{
    struct magnitude key[NUMBERS];
    cc_size room;
    cc_size h;
    int status = CCERR_OK;

    if (fk == NULL || read_private(len, der, key) != CCERR_OK) {
        return CCERR_PARAMETER;
    }
    room = ccrsa_ctx_n(fk);
    h = ccrsa_prime_n_(room);
    if (room == 0 || room > CCZP_MAX_N) {
        return CCERR_PARAMETER;
    }
    {
        const cc_size total = PRIME1 * room + (NUMBERS - PRIME1) * h;
        ccn_ws_decl(total, ws);
        cc_unit *numbers[NUMBERS];
        cc_unit *next = ws;

        for (int i = 0; i < NUMBERS && status == CCERR_OK; i++) {
            const cc_size n = i < PRIME1 ? room : h;

            numbers[i] = next;
            next += n;
            if (ccn_read_uint(n, numbers[i], key[i].len, key[i].bytes) != 0) {
                status = CCERR_PARAMETER;
            }
        }
        if (status == CCERR_OK) {
            status = ccrsa_set_priv(fk, h, numbers[PRIME1], numbers[PRIME2], room, numbers[PUBLIC],
                                    room, numbers[PRIVATE], room, numbers[MODULUS]);
        }
        /* ccrsa_set_priv() has seen that both primes fit the key. */
        if (status == CCERR_OK &&
            !(crt_matches(fk, ccn_cmp(h, numbers[PRIME1], numbers[PRIME2]) < 0, numbers[EXPONENT1],
                          numbers[EXPONENT2], numbers[COEFFICIENT]) &&
              ccn_n(h, numbers[EXPONENT1]) <= cczp_n(ccrsa_ctx_private_zp(fk)) &&
              ccn_n(h, numbers[EXPONENT2]) <= cczp_n(ccrsa_ctx_private_zp(fk)) &&
              ccn_n(h, numbers[COEFFICIENT]) <= cczp_n(ccrsa_ctx_private_zp(fk)))) {
            cc_clear(ccrsa_full_ctx_size(ccn_sizeof_n(room)), fk);
            ccrsa_ctx_n(fk) = room;
            status = CCERR_PARAMETER;
        }
        ccn_clear(total, ws);
    }
    return status;
}

/* ---- writing ------------------------------------------------------------ */

static size_t header_size(size_t body)
{
    size_t size = 2;

    if (body > 127) {
        for (; body != 0; body >>= 8) {
            size++;
        }
    }
    return size;
}

static size_t integer_size(cc_size n, const cc_unit *s)
{
    size_t body = ccn_write_int_size(n, s);

    cc_declassify(sizeof(body), &body);
    return header_size(body) + body;
}

static uint8_t *write_header(uint8_t *out, uint8_t tag, size_t body)
{
    const size_t size = header_size(body);

    out[0] = tag;
    if (size == 2) {
        out[1] = (uint8_t)body;
    }
    else {
        out[1] = (uint8_t)(0x80 | (size - 2));
        for (size_t i = size; i-- > 2; body >>= 8) {
            out[i] = (uint8_t)body;
        }
    }
    return out + size;
}

static uint8_t *write_integer(uint8_t *out, cc_size n, const cc_unit *s)
{
    size_t body = ccn_write_int_size(n, s);

    cc_declassify(sizeof(body), &body);
    out = write_header(out, 0x02, body);
    ccn_write_int(n, s, body, out);
    return out + body;
}

struct number {
    cc_size n;
    const cc_unit *limbs;
};

static size_t body_size(size_t count, const struct number *numbers)
{
    size_t body = 0;

    for (size_t i = 0; i < count; i++) {
        body += integer_size(numbers[i].n, numbers[i].limbs);
    }
    return body;
}

static size_t sequence_size(size_t count, const struct number *numbers)
{
    const size_t body = body_size(count, numbers);

    return header_size(body) + body;
}

static int write_sequence(size_t count, const struct number *numbers, size_t len, uint8_t *der)
{
    if (der == NULL || len != sequence_size(count, numbers)) {
        return CCERR_PARAMETER;
    }
    der = write_header(der, 0x30, body_size(count, numbers));
    for (size_t i = 0; i < count; i++) {
        der = write_integer(der, numbers[i].n, numbers[i].limbs);
    }
    return CCERR_OK;
}

static void public_numbers(ccrsa_pub_ctx_t pubk, struct number out[2])
{
    const cc_size n = ccrsa_ctx_n(pubk);

    out[0] = (struct number){n, ccrsa_ctx_m(pubk)};
    out[1] = (struct number){n, ccrsa_ctx_e(pubk)};
}

size_t ccrsa_export_pub_size(ccrsa_pub_ctx_t pubk)
{
    struct number numbers[2];

    public_numbers(pubk, numbers);
    return sequence_size(2, numbers);
}

int ccrsa_export_pub(ccrsa_pub_ctx_t pubk, size_t len, uint8_t *der)
{
    struct number numbers[2];

    public_numbers(pubk, numbers);
    return write_sequence(2, numbers, len, der);
}

static void private_numbers(ccrsa_full_ctx_t fk, struct number out[1 + NUMBERS])
{
    static const cc_unit version = 0;
    const cczp_const_t zp = ccrsa_ctx_private_zp(fk);
    const cczp_const_t zq = ccrsa_ctx_private_zq(fk);
    const cc_size np = cczp_n(zp);

    out[0] = (struct number){1, &version};
    public_numbers(ccrsa_ctx_public(fk), out + 1);
    out[1 + PRIVATE] = (struct number){ccrsa_ctx_n(fk), ccrsa_ctx_d(fk)};
    out[1 + PRIME1] = (struct number){np, cczp_prime(zp)};
    out[1 + PRIME2] = (struct number){np, cczp_prime(zq)};
    out[1 + EXPONENT1] = (struct number){np, ccrsa_ctx_private_dp(fk)};
    out[1 + EXPONENT2] = (struct number){np, ccrsa_ctx_private_dq(fk)};
    out[1 + COEFFICIENT] = (struct number){np, ccrsa_ctx_private_qinv(fk)};
}

size_t ccrsa_export_priv_size(ccrsa_full_ctx_t fk)
{
    struct number numbers[1 + NUMBERS];

    private_numbers(fk, numbers);
    return sequence_size(1 + NUMBERS, numbers);
}

int ccrsa_export_priv(ccrsa_full_ctx_t fk, size_t len, uint8_t *der)
{
    struct number numbers[1 + NUMBERS];

    private_numbers(fk, numbers);
    return write_sequence(1 + NUMBERS, numbers, len, der);
}
