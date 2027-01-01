/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The DER of ccder.h, over the tag and length readers of der.c.
 */

#include "der_priv.h"

#include <corecrypto/ccder.h>
#include <corecrypto/ccmem.h>

#define TOP_SHIFT (8 * sizeof(ccder_tag) - 8)

/* ---- sizes -------------------------------------------------------------- */

static size_t sizeof_tag(ccder_tag tag)
{
    ccder_tag number = tag & CCDER_TAG_NUMBER_;
    size_t size = 1;

    if (number >= 31) {
        for (; number != 0; number >>= 7) {
            size++;
        }
    }
    return size;
}

static size_t sizeof_len(size_t len)
{
    size_t size = 1;

    if (len > 127) {
        for (; len != 0; len >>= 8) {
            size++;
        }
    }
    return size;
}

size_t ccder_sizeof(ccder_tag tag, size_t len)
{
    const size_t header = sizeof_tag(tag) + sizeof_len(len);

    return len > SIZE_MAX - header ? SIZE_MAX : header + len;
}

size_t ccder_sizeof_integer(cc_size n, const cc_unit *s)
{
    return ccder_sizeof(CCDER_INTEGER, ccn_write_int_size(n, s));
}

/* ---- writing ------------------------------------------------------------ */

/* The start of the last `size` bytes before der_end, if they are there. */
static uint8_t *room_for(size_t size, const uint8_t *der, uint8_t *der_end)
{
    if (der == NULL || der_end == NULL || der_end < der || size > (size_t)(der_end - der)) {
        return NULL;
    }
    return der_end - size;
}

uint8_t *ccder_encode_tl(ccder_tag tag, size_t len, const uint8_t *der, uint8_t *der_end)
{
    const size_t tag_size = sizeof_tag(tag);
    const size_t len_size = sizeof_len(len);
    const uint8_t top = (uint8_t)(tag >> TOP_SHIFT & 0xe0);
    ccder_tag number = tag & CCDER_TAG_NUMBER_;
    uint8_t *out = room_for(tag_size + len_size, der, der_end);
    uint8_t *p;

    if (out == NULL) {
        return NULL;
    }
    if (tag_size == 1) {
        out[0] = (uint8_t)(top | number);
    }
    else {
        out[0] = top | 0x1f;
        for (size_t i = tag_size - 1; i > 0; i--, number >>= 7) {
            out[i] = (uint8_t)((number & 0x7f) | (i == tag_size - 1 ? 0 : 0x80));
        }
    }
    p = out + tag_size;
    if (len_size == 1) {
        p[0] = (uint8_t)len;
    }
    else {
        p[0] = (uint8_t)(0x80 | (len_size - 1));
        for (size_t i = len_size - 1; i > 0; i--, len >>= 8) {
            p[i] = (uint8_t)len;
        }
    }
    return out;
}

uint8_t *ccder_encode_body(size_t size, const uint8_t *body, const uint8_t *der, uint8_t *der_end)
{
    uint8_t *out = room_for(size, der, der_end);

    if (out == NULL || (body == NULL && size != 0)) {
        return NULL;
    }
    if (size != 0) {
        memcpy(out, body, size);
    }
    return out;
}

uint8_t *ccder_encode_integer(cc_size n, const cc_unit *s, const uint8_t *der, uint8_t *der_end)
{
    const size_t size = ccn_write_int_size(n, s);
    uint8_t *out = room_for(size, der, der_end);

    if (out == NULL) {
        return NULL;
    }
    ccn_write_int(n, s, size, out);
    return ccder_encode_tl(CCDER_INTEGER, size, der, out);
}

uint8_t *ccder_encode_constructed_tl(ccder_tag tag, const uint8_t *body_end, const uint8_t *der,
                                     uint8_t *body_start)
{
    if (body_start == NULL || body_end == NULL || body_end < body_start) {
        return NULL;
    }
    return ccder_encode_tl(tag, (size_t)(body_end - body_start), der, body_start);
}

/* ---- reading ------------------------------------------------------------ */

const uint8_t *ccder_decode_tl(ccder_tag tag, size_t *len, const uint8_t *der,
                               const uint8_t *der_end)
{
    struct cck_der_tag found;
    size_t size;

    if (der == NULL || der_end == NULL || der_end < der ||
        cck_der_decode_tag(&found, &der, der_end) != 0) {
        return NULL;
    }
    if ((CCDER_TAG_TOP_(found.cls * 2 + found.constructed) | found.number) != tag ||
        cck_der_decode_len_max(&size, &der, der_end, sizeof(size)) != 0 ||
        size > (size_t)(der_end - der)) {
        return NULL;
    }
    *len = size;
    return der;
}

const uint8_t *ccder_decode_constructed_tl(ccder_tag tag, const uint8_t **body_end,
                                           const uint8_t *der, const uint8_t *der_end)
{
    size_t len;

    der = ccder_decode_tl(tag, &len, der, der_end);
    if (der != NULL) {
        *body_end = der + len;
    }
    return der;
}

const uint8_t *ccder_decode_sequence_tl(const uint8_t **body_end, const uint8_t *der,
                                        const uint8_t *der_end)
{
    return ccder_decode_constructed_tl(CCDER_CONSTRUCTED_SEQUENCE, body_end, der, der_end);
}

/* An INTEGER in its shortest form that is not negative and fits n limbs. */
static const uint8_t *decode_uint(cc_size n, cc_unit *r, const uint8_t *der, const uint8_t *der_end)
{
    size_t len;

    der = ccder_decode_tl(CCDER_INTEGER, &len, der, der_end);
    if (der == NULL || len == 0 || (der[0] & 0x80) != 0 ||
        (len > 1 && der[0] == 0 && (der[1] & 0x80) == 0)) {
        return NULL;
    }
    if (der[0] == 0) {
        /* The sign, which need not fit. */
        der++;
        len--;
    }
    return ccn_read_uint(n, r, len, der) == 0 ? der + len : NULL;
}

const uint8_t *ccder_decode_seqii(cc_size n, cc_unit *r, cc_unit *s, const uint8_t *der,
                                  const uint8_t *der_end)
{
    const uint8_t *end = NULL;

    der = ccder_decode_sequence_tl(&end, der, der_end);
    der = decode_uint(n, r, der, end);
    der = decode_uint(n, s, der, end);
    if (der == NULL || der != end) {
        ccn_seti(n, r, 0);
        ccn_seti(n, s, 0);
        return NULL;
    }
    return der;
}
