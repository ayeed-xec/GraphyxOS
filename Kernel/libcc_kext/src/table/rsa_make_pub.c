/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DER to ccrsa_pub_ctx, and the table's exponent/modulus entry point.
 */

#include <corecrypto/cck_der.h>
#include <corecrypto/ccrsa_pub.h>

#include <corecrypto/ccmem.h>

#define RSA_ALGORITHM_OID "1.2.840.113549.1.1.1"

struct rsa_key_der {
    uint8_t modulus[CCRSA_MAX_MODULUS_BYTES];
    uint8_t exponent[CCRSA_MAX_EXPONENT_BYTES];
    size_t modulus_len;
    size_t exponent_len;
};

/* DER INTEGER magnitudes arrive without leading zero bytes, so the first
 * byte is the most significant.  Returns the exact bit count. */
static int modulus_bit_count(const uint8_t *mod, size_t len, size_t *bits_out)
{
    size_t bits;
    uint8_t top;
    unsigned lead = 0;

    if (len == 0 || len > CCRSA_MAX_MODULUS_BYTES || mod[0] == 0) {
        return -1;
    }
    top = mod[0];
    while (top != 0) {
        lead++;
        top >>= 1;
    }
    bits = (len - 1) * 8 + lead;
    if (bits == 0 || bits > CCRSA_MAX_MODULUS_BITS) {
        return -1;
    }
    *bits_out = bits;
    return 0;
}

static int decode_rsa_key(const uint8_t *der, const uint8_t *der_end, struct rsa_key_der *key)
{
    const uint8_t *p = der;
    const uint8_t *content;
    const uint8_t *content_end;
    int negative = 0;

    if (der == NULL || der_end < der || key == NULL) {
        return -1;
    }
    if (cck_der_decode_sequence(&p, der_end, &content, &content_end) != 0) {
        return -1;
    }
    if (p != der_end) { /* trailing bytes after RSAPublicKey */
        return -1;
    }
    if (cck_der_decode_integer(&content, content_end, &negative, key->modulus, sizeof(key->modulus),
                               &key->modulus_len) != 0 ||
        negative != 0) {
        return -1;
    }
    if (cck_der_decode_integer(&content, content_end, &negative, key->exponent,
                               sizeof(key->exponent), &key->exponent_len) != 0 ||
        negative != 0) {
        return -1;
    }
    if (content != content_end || key->exponent_len == 0) {
        return -1;
    }
    return 0;
}

static int import_der(const uint8_t *der, const uint8_t *der_end, struct ccrsa_pub_ctx *pubk)
{
    const uint8_t *p = der;
    const uint8_t *content;
    const uint8_t *content_end;
    const uint8_t *peek;
    struct cck_der_tag tag;
    struct rsa_key_der key;
    size_t bits;
    int rc;

    if (der == NULL || der_end <= der || pubk == NULL) {
        return -1;
    }
    if (cck_der_decode_sequence(&p, der_end, &content, &content_end) != 0 || p != der_end) {
        return -1;
    }

    /* PKCS#1 starts with the modulus INTEGER; SubjectPublicKeyInfo starts
     * with the AlgorithmIdentifier SEQUENCE. */
    peek = content;
    if (cck_der_decode_tag(&tag, &peek, content_end) != 0) {
        return -1;
    }

    if (tag.cls == CCK_DER_CLASS_UNIVERSAL && tag.number == CCK_DER_TAG_INTEGER) {
        rc = decode_rsa_key(der, der_end, &key);
    }
    else {
        const uint8_t *alg;
        const uint8_t *alg_end;
        uint8_t key_der[CCRSA_MAX_MODULUS_BYTES + CCRSA_MAX_EXPONENT_BYTES + 32];
        size_t key_der_len = 0;
        size_t oid_len = 0;
        unsigned unused = 0;
        char oid[64];

        if (tag.cls != CCK_DER_CLASS_UNIVERSAL || tag.number != CCK_DER_TAG_SEQUENCE) {
            return -1;
        }
        if (cck_der_decode_sequence(&content, content_end, &alg, &alg_end) != 0) {
            return -1;
        }
        if (cck_der_decode_oid(&alg, alg_end, oid, sizeof(oid), &oid_len) != 0 ||
            oid_len != sizeof(RSA_ALGORITHM_OID) - 1 ||
            memcmp(oid, RSA_ALGORITHM_OID, oid_len) != 0) {
            return -1;
        }
        if (cck_der_decode_null(&alg, alg_end) != 0 || alg != alg_end) {
            return -1;
        }
        if (cck_der_decode_bit_string(&content, content_end, key_der, sizeof(key_der), &key_der_len,
                                      &unused) != 0 ||
            unused != 0) {
            return -1;
        }
        if (content != content_end) {
            return -1;
        }
        rc = decode_rsa_key(key_der, key_der + key_der_len, &key);
        cc_clear(sizeof(key_der), key_der);
    }

    if (rc != 0) {
        return -1;
    }
    if (modulus_bit_count(key.modulus, key.modulus_len, &bits) != 0) {
        return -1;
    }
    return ccrsa_pub_ctx_init(pubk, bits, key.modulus, key.exponent, key.exponent_len);
}

int ccrsa_make_pub(struct ccrsa_pub_ctx *pubk, const uint8_t *der, size_t der_nbytes)
{
    if (der_nbytes == 0) {
        return -1;
    }
    return import_der(der, der + der_nbytes, pubk);
}

/* Strip leading zero bytes from a big-endian magnitude. */
static const uint8_t *skip_zeroes(const uint8_t *p, size_t *len)
{
    while (*len > 1 && p[0] == 0) {
        p++;
        (*len)--;
    }
    return p;
}

int ccrsa_make_pub_exp_mod(ccrsa_pub_ctx_t pubk, size_t exp_nbytes, const uint8_t *exp,
                           size_t mod_nbytes, const uint8_t *mod)
{
    const uint8_t *m = mod;
    const uint8_t *e = exp;
    size_t mlen = mod_nbytes;
    size_t elen = exp_nbytes;
    size_t bits;

    if (pubk == NULL || exp == NULL || mod == NULL || exp_nbytes == 0 || mod_nbytes == 0 ||
        mod_nbytes > CCRSA_MAX_MODULUS_BYTES || exp_nbytes > CCRSA_MAX_EXPONENT_BYTES) {
        return -1;
    }
    m = skip_zeroes(m, &mlen);
    e = skip_zeroes(e, &elen);
    if (modulus_bit_count(m, mlen, &bits) != 0) {
        return -1;
    }
    return ccrsa_pub_ctx_init(pubk, bits, m, e, elen);
}
