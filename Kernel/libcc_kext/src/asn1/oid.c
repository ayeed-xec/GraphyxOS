/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DER OBJECT IDENTIFIERs, written from ITU-T X.690 clause 8.19, and the lookup
 * from a digest's OID to its descriptor. The base-128 subidentifier encoding is
 * the one clause 8.19.2 defines; the first two arcs share one subidentifier,
 * 40 * arc[0] + arc[1].
 */

#include <corecrypto/ccasn1.h>

#include <corecrypto/cc.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsha2.h>

/* Bytes one subidentifier needs: one per seven bits, at least one. */
static size_t oid_arc_size(uint32_t value)
{
    size_t size = 1;

    while (value >= 0x80u) {
        value >>= 7;
        size++;
    }
    return size;
}

/* Writes one base-128 subidentifier, continuation bits included. */
static void oid_put_arc(uint8_t *p, uint32_t value)
{
    size_t size = oid_arc_size(value);
    size_t i = size;

    while (i > 0) {
        i--;
        p[i] = (uint8_t)(value & 0x7fu);
        if (i + 1 < size) {
            p[i] |= 0x80u;
        }
        value >>= 7;
    }
}

/* Bytes the definite length octets take. */
static size_t oid_len_size(size_t len)
{
    size_t size = 1;

    while (len >= 0x80u) {
        len >>= 8;
        size++;
    }
    return size;
}

static void oid_put_len(uint8_t *p, size_t len)
{
    size_t size = oid_len_size(len);

    if (size == 1) {
        p[0] = (uint8_t)len;
        return;
    }
    p[0] = (uint8_t)(0x80u | (size - 1));
    for (size_t i = 1; i < size; i++) {
        p[size - i] = (uint8_t)(len & 0xffu);
        len >>= 8;
    }
}

size_t ccasn1_oid_encode(const uint32_t *arcs, size_t narcs, uint8_t *out, size_t out_size)
{
    size_t body = 0;
    size_t len_size;
    size_t total;
    size_t pos;
    uint32_t first;

    if (arcs == NULL || out == NULL || narcs < 2) {
        return 0;
    }
    if (arcs[0] > 2 || (arcs[0] < 2 && arcs[1] > 39)) {
        return 0;
    }

    first = 40 * arcs[0] + arcs[1];
    body = oid_arc_size(first);
    for (size_t i = 2; i < narcs; i++) {
        size_t size = oid_arc_size(arcs[i]);

        if (body > SIZE_MAX - size) {
            return 0;
        }
        body += size;
    }
    len_size = oid_len_size(body);
    if (body > out_size || len_size > out_size - body) {
        return 0;
    }
    total = 1 + len_size + body;
    if (total > out_size) {
        return 0;
    }

    out[0] = 0x06u;
    oid_put_len(out + 1, body);
    pos = 1 + len_size;
    oid_put_arc(out + pos, first);
    pos += oid_arc_size(first);
    for (size_t i = 2; i < narcs; i++) {
        oid_put_arc(out + pos, arcs[i]);
        pos += oid_arc_size(arcs[i]);
    }
    return total;
}

/*
 * Reads one base-128 subidentifier from p[0..len), advancing *pos. Rejects a
 * leading zero group (non-minimal) and a value wider than 32 bits.
 */
static int oid_get_arc(const uint8_t *p, size_t len, size_t *pos, uint32_t *arc)
{
    size_t start = *pos;
    uint64_t value = 0;
    uint8_t byte;

    do {
        if (*pos >= len) {
            return -1;
        }
        byte = p[(*pos)++];
        if (*pos == start + 1 && byte == 0x80u) {
            return -1;
        }
        if (value > (uint64_t)(UINT32_MAX >> 7)) {
            return -1;
        }
        value = (value << 7) | (uint64_t)(byte & 0x7fu);
    } while ((byte & 0x80u) != 0);

    *arc = (uint32_t)value;
    return 0;
}

int ccasn1_oid_decode(const uint8_t *der, size_t der_size, uint32_t *arcs, size_t max_arcs,
                      size_t *narcs)
{
    size_t pos = 0;
    size_t len = 0;
    size_t count = 2;
    uint8_t first_len;

    if (der == NULL || arcs == NULL || narcs == NULL || der_size < 2) {
        return -1;
    }
    if (der[pos++] != 0x06u) {
        return -1;
    }

    first_len = der[pos++];
    if ((first_len & 0x80u) == 0) {
        len = first_len;
    }
    else {
        size_t count_len = first_len & 0x7fu;

        if (count_len == 0 || count_len > 4 || count_len > der_size - pos) {
            return -1;
        }
        if (der[pos] == 0) {
            return -1; /* a leading zero length byte is not minimal */
        }
        for (size_t i = 0; i < count_len; i++) {
            len = (len << 8) | der[pos++];
        }
        if (len < 0x80u) {
            return -1; /* the short form would have done */
        }
    }
    if (len != der_size - pos || len == 0 || max_arcs < 2) {
        return -1;
    }

    {
        uint32_t first;

        if (oid_get_arc(der, der_size, &pos, &first) != 0) {
            return -1;
        }
        arcs[0] = first < 40 ? 0 : first < 80 ? 1 : 2;
        arcs[1] = first - 40 * arcs[0];
    }

    while (pos < der_size) {
        uint32_t arc;

        if (count >= max_arcs || oid_get_arc(der, der_size, &pos, &arc) != 0) {
            return -1;
        }
        arcs[count++] = arc;
    }

    *narcs = count;
    return 0;
}

static int oid_matches(const uint8_t *oid, size_t len, const char *known, size_t known_len)
{
    return len == known_len && cc_memcmp(oid, known, known_len) == 0;
}

bool ccoid_equal(ccoid_t a, ccoid_t b)
{
    /* The second byte is the length, which has to be there and the same before
       anything after it is read. */
    return a != NULL && b != NULL && a[0] == b[0] && a[1] == b[1] &&
           memcmp(a, b, ccoid_size(a)) == 0;
}

const struct ccdigest_info *ccdigest_oid_lookup(const uint8_t *oid, size_t len)
{
    if (oid == NULL) {
        return NULL;
    }
    if (oid_matches(oid, len, CCASN1_OID_SHA1, CCASN1_OID_SHA1_LEN)) {
        return cckeckext_sha1_di();
    }
    if (oid_matches(oid, len, CCASN1_OID_SHA224, CCASN1_OID_SHA224_LEN)) {
        return ccsha224_di();
    }
    if (oid_matches(oid, len, CCASN1_OID_SHA256, CCASN1_OID_SHA256_LEN)) {
        return ccsha256_di();
    }
    if (oid_matches(oid, len, CCASN1_OID_SHA384, CCASN1_OID_SHA384_LEN)) {
        return ccsha384_di();
    }
    if (oid_matches(oid, len, CCASN1_OID_SHA512, CCASN1_OID_SHA512_LEN)) {
        return ccsha512_di();
    }
    return NULL;
}
