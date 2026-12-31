/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DER encoding and decoding, written from ITU-T X.690 clauses 8.1 (tag), 8.1.3
 * (length), 8.3 (INTEGER), 8.6 (BIT STRING), 8.7 (OCTET STRING), 8.8 (NULL),
 * 8.19 (OID) and 8.9 (SEQUENCE). No allocation; no input is trusted.
 */

#include "der_priv.h"

#include <corecrypto/ccmem.h>

/* ------------------------------------------------------------------ */
/* Decoding                                                            */
/* ------------------------------------------------------------------ */

int cck_der_decode_tag(struct cck_der_tag *tag, const uint8_t **der, const uint8_t *der_end)
{
    const uint8_t *p = *der;
    uint8_t first;
    uint32_t number;
    int more;

    if (p == der_end) {
        return -1;
    }
    first = *p++;
    number = (uint32_t)(first & 0x1fu);
    more = number == 0x1fu;
    if (more) {
        int group = 0;

        number = 0;
        for (;;) {
            uint8_t c;

            if (p == der_end) {
                return -1;
            }
            c = *p++;
            /* The first group may not be a leading zero group. */
            if (group == 0 && c == 0x80u) {
                return -1;
            }
            if (number > (UINT32_MAX >> 7)) {
                return -1;
            }
            number = (number << 7) | (uint32_t)(c & 0x7fu);
            group = 1;
            if ((c & 0x80u) == 0) {
                break;
            }
        }
        if (number < 31u) {
            return -1; /* would have fitted in the low five bits */
        }
    }
    tag->cls = (uint8_t)(first >> 6);
    tag->constructed = (uint8_t)((first >> 5) & 1u);
    tag->number = number;
    *der = p;
    return 0;
}

int cck_der_decode_len_max(size_t *len, const uint8_t **der, const uint8_t *der_end, unsigned most)
{
    const uint8_t *p = *der;
    uint8_t first;
    size_t value = 0;
    unsigned count;
    unsigned i;

    if (p == der_end) {
        return -1;
    }
    first = *p++;
    if (first < 0x80u) {
        *len = (size_t)first;
        *der = p;
        return 0;
    }
    if (first == 0x80u) {
        return -1; /* indefinite length is not DER */
    }
    count = (unsigned)(first & 0x7fu);
    if (count > most) {
        return -1;
    }
    if ((size_t)(der_end - p) < (size_t)count) {
        return -1;
    }
    for (i = 0; i < count; i++) {
        uint8_t c = *p++;

        if (i == 0 && c == 0) {
            return -1; /* non-minimal */
        }
        value = (value << 8) | (size_t)c;
    }
    if (value < 0x80u) {
        return -1; /* should have used the short form */
    }
    *len = value;
    *der = p;
    return 0;
}

/* Four bytes of length are more than any object this kernel handles. */
int cck_der_decode_len(size_t *len, const uint8_t **der, const uint8_t *der_end)
{
    return cck_der_decode_len_max(len, der, der_end, 4);
}

int cck_der_decode_tl(struct cck_der_tag *tag, size_t *len, const uint8_t **der,
                      const uint8_t *der_end)
{
    const uint8_t *p = *der;

    if (cck_der_decode_tag(tag, &p, der_end) != 0) {
        return -1;
    }
    if (cck_der_decode_len(len, &p, der_end) != 0) {
        return -1;
    }
    *der = p;
    return 0;
}

static int is_tag(const struct cck_der_tag *tag, uint32_t number, uint8_t constructed)
{
    uint32_t diff = (uint32_t)tag->cls ^ (uint32_t)CCK_DER_CLASS_UNIVERSAL;

    diff |= (uint32_t)tag->number ^ number;
    diff |= (uint32_t)tag->constructed ^ (uint32_t)constructed;
    /* (diff - 1) >> 31 is 1 only when diff is zero; no branch, no early exit. */
    return (int)((diff - 1u) >> 31);
}

int cck_der_decode_integer(const uint8_t **der, const uint8_t *der_end, int *negative, uint8_t *out,
                           size_t cap, size_t *out_len)
{
    const uint8_t *p = *der;
    const uint8_t *content;
    struct cck_der_tag tag;
    size_t len;

    if (cck_der_decode_tl(&tag, &len, &p, der_end) != 0 || !is_tag(&tag, CCK_DER_TAG_INTEGER, 0u)) {
        return -1;
    }
    if (len == 0 || (size_t)(der_end - p) < len) {
        return -1;
    }
    content = p;
    if (len >= 2) {
        uint32_t c0 = content[0];
        uint32_t c1 = content[1];
        uint32_t zero = ((c0 | (0u - c0)) >> 31) ^ 1u; /* 1 when c0 == 0 */
        uint32_t ones = ((c0 - 0xffu) >> 31) ^ 1u;     /* 1 when c0 == 0xff */
        uint32_t top = (c1 >> 7) & 1u;                 /* bit 7 of c1 */

        /* No redundant 0x00 before a positive value or 0xFF before a
         * negative one, decided with masks so the check has one cost. */
        if ((zero & (top ^ 1u)) | (ones & top)) {
            return -1;
        }
    }
    if ((content[0] & 0x80u) == 0) {
        size_t start = (content[0] == 0x00u) ? 1u : 0u;
        size_t mag_len = len - start;

        if (mag_len > cap) {
            return -1;
        }
        if (mag_len > 0) {
            if (out == NULL) {
                return -1;
            }
            memcpy(out, content + start, mag_len);
        }
        *negative = 0;
        *out_len = mag_len;
    }
    else {
        unsigned carry = 1;
        size_t i;
        size_t start = 0;

        if (len > cap || out == NULL) {
            return -1;
        }
        /* Magnitude = 2^(8*len) - value, in two's complement steps. */
        for (i = len; i > 0; i--) {
            unsigned t = (unsigned)(uint8_t)~content[i - 1] + carry;

            out[i - 1] = (uint8_t)t;
            carry = t >> 8;
        }
        while (start < len && out[start] == 0x00u) {
            start++;
        }
        if (start > 0) {
            memmove(out, out + start, len - start);
        }
        *negative = 1;
        *out_len = len - start;
    }
    *der = p + len;
    return 0;
}

int cck_der_decode_octet_string(const uint8_t **der, const uint8_t *der_end, uint8_t *out,
                                size_t cap, size_t *out_len)
{
    const uint8_t *p = *der;
    struct cck_der_tag tag;
    size_t len;

    if (cck_der_decode_tl(&tag, &len, &p, der_end) != 0 ||
        !is_tag(&tag, CCK_DER_TAG_OCTET_STRING, 0u)) {
        return -1;
    }
    if ((size_t)(der_end - p) < len || len > cap) {
        return -1;
    }
    if (len > 0) {
        if (out == NULL) {
            return -1;
        }
        memcpy(out, p, len);
    }
    *out_len = len;
    *der = p + len;
    return 0;
}

int cck_der_decode_bit_string(const uint8_t **der, const uint8_t *der_end, uint8_t *out, size_t cap,
                              size_t *out_len, unsigned *unused_bits)
{
    const uint8_t *p = *der;
    const uint8_t *content;
    struct cck_der_tag tag;
    size_t len;
    size_t bytes;
    unsigned unused;

    if (cck_der_decode_tl(&tag, &len, &p, der_end) != 0 ||
        !is_tag(&tag, CCK_DER_TAG_BIT_STRING, 0u)) {
        return -1;
    }
    if (len == 0 || (size_t)(der_end - p) < len) {
        return -1;
    }
    content = p;
    unused = (unsigned)content[0];
    if (unused > 7u || (len == 1 && unused != 0u)) {
        return -1;
    }
    bytes = len - 1;
    if (unused != 0u) {
        unsigned mask = (1u << unused) - 1u;

        if (((unsigned)content[len - 1] & mask) != 0u) {
            return -1;
        }
    }
    if (bytes > cap) {
        return -1;
    }
    if (bytes > 0) {
        if (out == NULL) {
            return -1;
        }
        memcpy(out, content + 1, bytes);
    }
    *out_len = bytes;
    *unused_bits = unused;
    *der = p + len;
    return 0;
}

int cck_der_decode_null(const uint8_t **der, const uint8_t *der_end)
{
    const uint8_t *p = *der;
    struct cck_der_tag tag;
    size_t len;

    if (cck_der_decode_tl(&tag, &len, &p, der_end) != 0 || !is_tag(&tag, CCK_DER_TAG_NULL, 0u)) {
        return -1;
    }
    if (len != 0) {
        return -1;
    }
    *der = p;
    return 0;
}

int cck_der_decode_sequence(const uint8_t **der, const uint8_t *der_end, const uint8_t **content,
                            const uint8_t **content_end)
{
    const uint8_t *p = *der;
    struct cck_der_tag tag;
    size_t len;

    if (cck_der_decode_tl(&tag, &len, &p, der_end) != 0 ||
        !is_tag(&tag, CCK_DER_TAG_SEQUENCE, 1u)) {
        return -1;
    }
    if ((size_t)(der_end - p) < len) {
        return -1; /* truncated or "unterminated": content runs past the buffer */
    }
    *content = p;
    *content_end = p + len;
    *der = p + len;
    return 0;
}

/* One base-128 OID subidentifier; the last group has no continuation bit. */
static int oid_subid(uint64_t *value, const uint8_t **p, const uint8_t *end)
{
    uint64_t x = 0;
    int first = 1;

    for (;;) {
        uint8_t c;

        if (*p == end) {
            return -1;
        }
        c = *(*p)++;
        if (first && c == 0x80u) {
            return -1; /* non-minimal */
        }
        if (x > (UINT64_MAX >> 7)) {
            return -1;
        }
        x = (x << 7) | (uint64_t)(c & 0x7fu);
        first = 0;
        if ((c & 0x80u) == 0) {
            break;
        }
    }
    *value = x;
    return 0;
}

static int oid_arcs(uint64_t *a0, uint64_t *a1, const uint8_t **p, const uint8_t *end)
{
    uint64_t v;

    if (oid_subid(&v, p, end) != 0) {
        return -1;
    }
    if (v < 40u) {
        *a0 = 0;
        *a1 = v;
    }
    else if (v < 80u) {
        *a0 = 1;
        *a1 = v - 40u;
    }
    else {
        *a0 = 2;
        *a1 = v - 80u;
    }
    return 0;
}

/*
 * Writes `v` in decimal at out[0..cap) and returns the digit count, or 0 when
 * the buffer cannot hold it. There is no <stdio.h> on the kernel target, so the
 * OID formatter carries its own; the widest uint64 is 20 digits.
 */
static size_t der_u64_dec(char *out, size_t cap, uint64_t v)
{
    char tmp[20];
    size_t n = 0;
    size_t i;

    do {
        tmp[n++] = (char)('0' + (int)(v % 10u));
        v /= 10u;
    } while (v != 0);
    if (n > cap) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        out[i] = tmp[n - 1 - i];
    }
    return n;
}

int cck_der_decode_oid(const uint8_t **der, const uint8_t *der_end, char *out, size_t cap,
                       size_t *out_len)
{
    const uint8_t *p = *der;
    struct cck_der_tag tag;
    const uint8_t *content;
    const uint8_t *content_end;
    size_t len;
    size_t used;
    uint64_t a0;
    uint64_t a1;
    size_t n;

    if (cck_der_decode_tl(&tag, &len, &p, der_end) != 0 || !is_tag(&tag, CCK_DER_TAG_OID, 0u)) {
        return -1;
    }
    if (len == 0 || (size_t)(der_end - p) < len || out == NULL || cap == 0) {
        return -1;
    }
    content = p;
    content_end = content + len;
    p = content;
    if (oid_arcs(&a0, &a1, &p, content_end) != 0) {
        return -1;
    }
    used = der_u64_dec(out, cap - 1, a0);
    if (used == 0 || cap - used < 3) {
        return -1;
    }
    out[used++] = '.';
    n = der_u64_dec(out + used, cap - used - 1, a1);
    if (n == 0) {
        return -1;
    }
    used += n;
    while (p < content_end) {
        uint64_t arc;

        if (oid_subid(&arc, &p, content_end) != 0) {
            return -1;
        }
        if (cap - used < 3) {
            return -1;
        }
        out[used++] = '.';
        n = der_u64_dec(out + used, cap - used - 1, arc);
        if (n == 0) {
            return -1;
        }
        used += n;
    }
    /*
     * Every write above reserved one byte, so out[] always has room for the
     * terminator the caller expects from this string-returning decode.
     */
    out[used] = '\0';
    *out_len = used;
    *der = content_end;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Encoding (write-backwards)                                          */
/* ------------------------------------------------------------------ */

uint8_t *cck_der_encode_tag(struct cck_der_tag tag, uint8_t *der, uint8_t *der_end)
{
    uint8_t first;

    if (tag.cls > 3u || tag.constructed > 1u) {
        return NULL;
    }
    first = (uint8_t)((tag.cls << 6) | (tag.constructed << 5));
    if (tag.number < 31u) {
        if (der_end == der) {
            return NULL;
        }
        *--der_end = (uint8_t)(first | (uint8_t)tag.number);
        return der_end;
    }
    {
        uint32_t n = tag.number;
        uint8_t *p = der_end;
        uint8_t *q;

        for (;;) {
            if (p == der) {
                return NULL;
            }
            *--p = (uint8_t)(n & 0x7fu);
            n >>= 7;
            if (n == 0) {
                break;
            }
        }
        /* Every group but the most significant one carries the continuation
         * bit; marking them from the low end after the fact is what a first
         * version got wrong, since it left the top group unflagged. */
        for (q = p; q + 1 < der_end; q++) {
            *q |= 0x80u;
        }
        if (p == der) {
            return NULL;
        }
        *--p = (uint8_t)(first | 0x1fu);
        return p;
    }
}

uint8_t *cck_der_encode_len(size_t len, uint8_t *der, uint8_t *der_end)
{
    size_t value = len;
    size_t n = 0;
    size_t i;

    if (len < 0x80u) {
        if (der_end == der) {
            return NULL;
        }
        *--der_end = (uint8_t)len;
        return der_end;
    }
    while (value != 0) {
        n++;
        value >>= 8;
    }
    if ((size_t)(der_end - der) < n + 1u) {
        return NULL;
    }
    for (i = 0; i < n; i++) {
        *--der_end = (uint8_t)(len & 0xffu);
        len >>= 8;
    }
    *--der_end = (uint8_t)(0x80u | (uint8_t)n);
    return der_end;
}

uint8_t *cck_der_encode_tl(struct cck_der_tag tag, size_t len, uint8_t *der, uint8_t *der_end)
{
    uint8_t *p = cck_der_encode_len(len, der, der_end);

    if (p == NULL) {
        return NULL;
    }
    return cck_der_encode_tag(tag, der, p);
}

uint8_t *cck_der_encode_body(const uint8_t *body, size_t len, uint8_t *der, uint8_t *der_end)
{
    if (len > (size_t)(der_end - der)) {
        return NULL;
    }
    der_end -= len;
    if (len > 0) {
        memmove(der_end, body, len);
    }
    return der_end;
}

uint8_t *cck_der_encode_constructed(struct cck_der_tag tag, uint8_t *der, uint8_t *body_start,
                                    uint8_t *der_end)
{
    size_t len;
    uint8_t *p;

    if (body_start > der_end) {
        return NULL;
    }
    len = (size_t)(der_end - body_start);
    p = cck_der_encode_len(len, der, body_start);
    if (p == NULL) {
        return NULL;
    }
    return cck_der_encode_tag(tag, der, p);
}

uint8_t *cck_der_encode_integer(int negative, const uint8_t *magnitude, size_t magnitude_len,
                                uint8_t *der, uint8_t *der_end)
{
    struct cck_der_tag tag;
    uint8_t *p;

    while (magnitude_len > 0 && magnitude[0] == 0x00u) {
        magnitude++;
        magnitude_len--;
    }
    tag.cls = CCK_DER_CLASS_UNIVERSAL;
    tag.constructed = 0;
    tag.number = CCK_DER_TAG_INTEGER;
    if (magnitude_len == 0) {
        p = cck_der_encode_body((const uint8_t *)"\x00", 1, der, der_end);
        if (p == NULL) {
            return NULL;
        }
        return cck_der_encode_tl(tag, 1, der, p);
    }
    if (!negative) {
        size_t extra = (magnitude[0] & 0x80u) != 0 ? 1u : 0u;
        size_t len = magnitude_len + extra;

        p = cck_der_encode_body(magnitude, magnitude_len, der, der_end);
        if (p == NULL) {
            return NULL;
        }
        if (extra != 0) {
            if (p == der) {
                return NULL;
            }
            *--p = 0x00u;
        }
        return cck_der_encode_tl(tag, len, der, p);
    }
    else {
        size_t i;
        unsigned carry = 1;
        size_t len = magnitude_len;

        p = cck_der_encode_body(magnitude, magnitude_len, der, der_end);
        if (p == NULL) {
            return NULL;
        }
        for (i = magnitude_len; i > 0; i--) {
            unsigned t = (unsigned)(uint8_t)~p[i - 1] + carry;

            p[i - 1] = (uint8_t)t;
            carry = t >> 8;
        }
        if ((p[0] & 0x80u) == 0) {
            if (p == der) {
                return NULL;
            }
            *--p = 0xffu;
            len++;
        }
        return cck_der_encode_tl(tag, len, der, p);
    }
}

uint8_t *cck_der_encode_octet_string(const uint8_t *body, size_t len, uint8_t *der,
                                     uint8_t *der_end)
{
    struct cck_der_tag tag;
    uint8_t *p = cck_der_encode_body(body, len, der, der_end);

    if (p == NULL) {
        return NULL;
    }
    tag.cls = CCK_DER_CLASS_UNIVERSAL;
    tag.constructed = 0;
    tag.number = CCK_DER_TAG_OCTET_STRING;
    return cck_der_encode_tl(tag, len, der, p);
}

uint8_t *cck_der_encode_bit_string(const uint8_t *body, size_t len, unsigned unused_bits,
                                   uint8_t *der, uint8_t *der_end)
{
    struct cck_der_tag tag;
    uint8_t *p;

    if (unused_bits > 7u || (len == 0 && unused_bits != 0u)) {
        return NULL;
    }
    if (unused_bits != 0u) {
        unsigned mask = (1u << unused_bits) - 1u;

        if (((unsigned)body[len - 1] & mask) != 0u) {
            return NULL;
        }
    }
    p = cck_der_encode_body(body, len, der, der_end);
    if (p == NULL || p == der) {
        return NULL;
    }
    *--p = (uint8_t)unused_bits;
    tag.cls = CCK_DER_CLASS_UNIVERSAL;
    tag.constructed = 0;
    tag.number = CCK_DER_TAG_BIT_STRING;
    return cck_der_encode_tl(tag, len + 1u, der, p);
}

uint8_t *cck_der_encode_null(uint8_t *der, uint8_t *der_end)
{
    struct cck_der_tag tag;

    tag.cls = CCK_DER_CLASS_UNIVERSAL;
    tag.constructed = 0;
    tag.number = CCK_DER_TAG_NULL;
    return cck_der_encode_tl(tag, 0, der, der_end);
}

/* "0" to "18446744073709551615"; no sign, no leading zero. */
static int parse_arc(uint64_t *value, const char **s)
{
    const char *p = *s;
    uint64_t v = 0;
    int digits = 0;

    while (*p >= '0' && *p <= '9') {
        unsigned d = (unsigned)(*p - '0');

        if (digits == 1 && v == 0) {
            return -1; /* leading zero */
        }
        if (v > (UINT64_MAX - d) / 10u) {
            return -1;
        }
        v = v * 10u + d;
        digits++;
        p++;
    }
    if (digits == 0) {
        return -1;
    }
    *value = v;
    *s = p;
    return 0;
}

static size_t subid_size(uint64_t v)
{
    size_t n = 1;

    while (v >= 0x80u) {
        v >>= 7;
        n++;
    }
    return n;
}

static void write_subid(uint8_t *out, uint64_t v)
{
    size_t n = subid_size(v);
    size_t i = n;

    while (i > 0) {
        i--;
        out[i] = (uint8_t)(v & 0x7fu);
        v >>= 7;
        if (i + 1u < n) {
            out[i] |= 0x80u;
        }
    }
}

uint8_t *cck_der_encode_oid(const char *dotted, uint8_t *der, uint8_t *der_end)
{
    struct cck_der_tag tag;
    const char *s = dotted;
    uint64_t a0;
    uint64_t a1;
    uint64_t first;
    size_t total;
    uint8_t *out;
    size_t used;

    if (dotted == NULL || parse_arc(&a0, &s) != 0 || *s != '.' || a0 > 2u) {
        return NULL;
    }
    s++;
    if (parse_arc(&a1, &s) != 0) {
        return NULL;
    }
    if (a0 < 2u && a1 > 39u) {
        return NULL;
    }
    if (a1 > UINT64_MAX - a0 * 40u) {
        return NULL;
    }
    first = a0 * 40u + a1;
    total = subid_size(first);
    for (;;) {
        uint64_t v;

        if (*s == 0) {
            break;
        }
        if (*s != '.') {
            return NULL;
        }
        s++;
        if (parse_arc(&v, &s) != 0) {
            return NULL;
        }
        if (total > SIZE_MAX - subid_size(v)) {
            return NULL;
        }
        total += subid_size(v);
    }
    if (total > (size_t)(der_end - der)) {
        return NULL;
    }
    out = der_end - total;
    write_subid(out, first);
    used = subid_size(first);
    s = dotted;
    (void)parse_arc(&a0, &s);
    s++;
    (void)parse_arc(&a1, &s);
    for (;;) {
        uint64_t v;

        if (*s == 0) {
            break;
        }
        s++;
        (void)parse_arc(&v, &s);
        write_subid(out + used, v);
        used += subid_size(v);
    }
    tag.cls = CCK_DER_CLASS_UNIVERSAL;
    tag.constructed = 0;
    tag.number = CCK_DER_TAG_OID;
    return cck_der_encode_tl(tag, total, der, out);
}
