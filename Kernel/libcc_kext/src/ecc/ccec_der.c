/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SEC 1 private keys. The structure of a key is public; its private number is
 * only copied and used, never looked at.
 */

#include "curve.h"

#include <corecrypto/ccder_decode_eckey.h>
#include <corecrypto/ccmem.h>

struct ec_key {
    const uint8_t *number;
    size_t number_len;
    ccoid_t oid;          /* or NULL */
    const uint8_t *point; /* or NULL */
    size_t point_len;
};

/* An optional [tag] with exactly one element in it: its inside, or NULL when
   there is no [tag]. Moves *der past it; -1 when it is malformed. */
static int decode_explicit(unsigned tag, ccder_tag element, const uint8_t **der, const uint8_t *end,
                           const uint8_t **inside, size_t *len)
{
    const uint8_t *body_end = NULL;
    const uint8_t *p = *der;

    *inside = NULL;
    *len = 0;
    if (p == end || p[0] != (0xa0 | tag)) {
        return 0;
    }
    p = ccder_decode_constructed_tl(CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED | tag, &body_end, p,
                                    end);
    p = ccder_decode_tl(element, len, p, body_end);
    if (p == NULL || *len == 0 || *len != (size_t)(body_end - p)) {
        return -1;
    }
    *inside = p;
    *der = body_end;
    return 0;
}

static int decode_key(struct ec_key *key, size_t len, const uint8_t *data)
{
    const uint8_t *const data_end = data + len;
    const uint8_t *end = NULL;
    const uint8_t *oid;
    const uint8_t *p;
    size_t size = 0;

    p = ccder_decode_sequence_tl(&end, data, data_end);
    if (p == NULL || end != data_end) {
        return -1;
    }
    p = ccder_decode_tl(CCDER_INTEGER, &size, p, end);
    if (p == NULL || size != 1 || p[0] != 1) {
        return -1;
    }
    p = ccder_decode_tl(CCDER_OCTET_STRING, &key->number_len, p + 1, end);
    if (p == NULL || key->number_len == 0) {
        return -1;
    }
    key->number = p;
    p += key->number_len;
    if (decode_explicit(0, CCDER_OBJECT_IDENTIFIER, &p, end, &oid, &size) != 0 || size > 127) {
        return -1;
    }
    key->oid = oid == NULL ? NULL : oid - 2;
    if (decode_explicit(1, CCDER_BIT_STRING, &p, end, &key->point, &key->point_len) != 0) {
        return -1;
    }
    if (key->point != NULL) {
        if (key->point[0] != 0) {
            return -1; /* a point is whole bytes */
        }
        key->point++;
        key->point_len--;
    }
    return p == end ? 0 : -1;
}

int ccec_der_import_priv_keytype(size_t len, const uint8_t *data, ccoid_t *oid, size_t *n)
{
    struct ec_key key;

    if (data == NULL || oid == NULL || n == NULL || decode_key(&key, len, data) != 0) {
        return CCERR_PARAMETER;
    }
    *oid = key.oid;
    *n = key.number_len;
    return CCERR_OK;
}

static bool names_curve(ccoid_t oid, ccec_const_cp_t cp)
{
    switch (cp->bits) {
    case 192:
        return ccoid_equal(oid, CC_EC_OID_SECP192R1);
    case 224:
        return ccoid_equal(oid, CC_EC_OID_SECP224R1);
    case 256:
        return ccoid_equal(oid, CC_EC_OID_SECP256R1);
    case 384:
        return ccoid_equal(oid, CC_EC_OID_SECP384R1) ||
               ccoid_equal(oid, (ccoid_t) "\x06\x04\x2b\x84\x00\x22");
    case 521:
        return ccoid_equal(oid, CC_EC_OID_SECP521R1) ||
               ccoid_equal(oid, (ccoid_t) "\x06\x04\x2b\x84\x00\x23");
    default:
        return false;
    }
}

int ccec_der_import_priv(ccec_const_cp_t cp, size_t len, const uint8_t *data, ccec_full_ctx_t key)
{
    uint8_t x963[1 + 3 * CURVE_MAX_BYTES];
    struct ec_key parts;
    size_t bytes;
    int status;

    if (cp == NULL || data == NULL || key == NULL || decode_key(&parts, len, data) != 0) {
        return CCERR_PARAMETER;
    }
    bytes = curve_bytes(cp);
    if (parts.number_len != bytes || (parts.oid != NULL && !names_curve(parts.oid, cp)) ||
        (parts.point != NULL && parts.point_len != 1 + 2 * bytes)) {
        return CCERR_PARAMETER;
    }
    if (parts.point == NULL) {
        return ccec_set_priv(cp, parts.number, key);
    }
    memcpy(x963, parts.point, parts.point_len);
    memcpy(x963 + parts.point_len, parts.number, bytes);
    status = ccec_x963_import_priv(cp, parts.point_len + bytes, x963, key);
    cc_clear(sizeof(x963), x963);
    return status;
}
