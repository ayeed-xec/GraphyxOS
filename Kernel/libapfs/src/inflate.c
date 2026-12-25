/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/inflate.h>

#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define FIXLCODES 288

struct inf {
    const uint8_t *src;
    size_t src_len;
    size_t s;
    uint32_t bitbuf;
    uint32_t bitcnt;
    uint8_t *dst;
    size_t dst_len;
    size_t d;
};

struct huff {
    uint16_t count[MAXBITS + 1];
    uint16_t symbol[FIXLCODES];
};

static int bits(struct inf *st, uint32_t need, uint32_t *out)
{
    uint32_t val = st->bitbuf;

    while (st->bitcnt < need) {
        if (st->s >= st->src_len)
            return APFS_ERR_CORRUPT;
        val |= (uint32_t)st->src[st->s++] << st->bitcnt;
        st->bitcnt += 8;
    }
    st->bitbuf = need < 32 ? val >> need : 0;
    st->bitcnt -= need;
    *out = need < 32 ? val & ((1u << need) - 1) : val;
    return APFS_ERR_OK;
}

static int stored(struct inf *st)
{
    uint32_t len;
    uint32_t nlen;

    st->bitbuf = 0;
    st->bitcnt = 0;
    if (st->src_len - st->s < 4)
        return APFS_ERR_CORRUPT;
    len = st->src[st->s] | ((uint32_t)st->src[st->s + 1] << 8);
    nlen = st->src[st->s + 2] | ((uint32_t)st->src[st->s + 3] << 8);
    st->s += 4;
    if (len != (~nlen & 0xffffu))
        return APFS_ERR_CORRUPT;
    if (len > st->src_len - st->s || len > st->dst_len - st->d)
        return APFS_ERR_CORRUPT;
    while (len--)
        st->dst[st->d++] = st->src[st->s++];
    return APFS_ERR_OK;
}

static int decode(struct inf *st, const struct huff *h, int *sym)
{
    int code = 0;
    int first = 0;
    int index = 0;
    int len;

    for (len = 1; len <= MAXBITS; len++) {
        uint32_t b;
        int count;

        if (bits(st, 1, &b) != APFS_ERR_OK)
            return APFS_ERR_CORRUPT;
        code |= (int)b;
        count = h->count[len];
        if (code - count < first) {
            *sym = h->symbol[index + (code - first)];
            return APFS_ERR_OK;
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return APFS_ERR_CORRUPT;
}

static int construct(struct huff *h, const uint16_t *length, int n)
{
    uint16_t offs[MAXBITS + 1];
    int symbol;
    int len;
    int left;

    for (len = 0; len <= MAXBITS; len++)
        h->count[len] = 0;
    for (symbol = 0; symbol < n; symbol++)
        h->count[length[symbol]]++;
    if (h->count[0] == n)
        return 0;
    left = 1;
    for (len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0)
            return left;
    }
    offs[1] = 0;
    for (len = 1; len < MAXBITS; len++)
        offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    for (symbol = 0; symbol < n; symbol++) {
        if (length[symbol] != 0)
            h->symbol[offs[length[symbol]]++] = (uint16_t)symbol;
    }
    return left;
}

static const uint16_t lbase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint16_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dbase[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                   33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint16_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                  6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static int codes(struct inf *st, const struct huff *lencode, const struct huff *distcode)
{
    int symbol;

    for (;;) {
        uint32_t e;
        size_t len;
        size_t dist;

        if (decode(st, lencode, &symbol) != APFS_ERR_OK)
            return APFS_ERR_CORRUPT;
        if (symbol < 256) {
            if (st->d >= st->dst_len)
                return APFS_ERR_CORRUPT;
            st->dst[st->d++] = (uint8_t)symbol;
            continue;
        }
        if (symbol == 256)
            return APFS_ERR_OK;
        symbol -= 257;
        if (symbol >= 29)
            return APFS_ERR_CORRUPT;
        if (bits(st, lext[symbol], &e) != APFS_ERR_OK)
            return APFS_ERR_CORRUPT;
        len = lbase[symbol] + e;
        if (decode(st, distcode, &symbol) != APFS_ERR_OK || symbol >= 30)
            return APFS_ERR_CORRUPT;
        if (bits(st, dext[symbol], &e) != APFS_ERR_OK)
            return APFS_ERR_CORRUPT;
        dist = dbase[symbol] + e;
        if (dist > st->d || len > st->dst_len - st->d)
            return APFS_ERR_CORRUPT;
        while (len--) {
            st->dst[st->d] = st->dst[st->d - dist];
            st->d++;
        }
    }
}

static int fixed(struct inf *st)
{
    struct huff lencode;
    struct huff distcode;
    uint16_t lengths[FIXLCODES];
    int symbol;

    for (symbol = 0; symbol < 144; symbol++)
        lengths[symbol] = 8;
    for (; symbol < 256; symbol++)
        lengths[symbol] = 9;
    for (; symbol < 280; symbol++)
        lengths[symbol] = 7;
    for (; symbol < FIXLCODES; symbol++)
        lengths[symbol] = 8;
    construct(&lencode, lengths, FIXLCODES);
    for (symbol = 0; symbol < MAXDCODES; symbol++)
        lengths[symbol] = 5;
    construct(&distcode, lengths, MAXDCODES);
    return codes(st, &lencode, &distcode);
}

static int dynamic(struct inf *st)
{
    static const uint8_t order[19] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                      11, 4,  12, 3, 13, 2, 14, 1, 15};
    uint16_t lengths[MAXLCODES + MAXDCODES];
    struct huff lencode;
    struct huff distcode;
    uint32_t nlen;
    uint32_t ndist;
    uint32_t ncode;
    uint32_t v;
    uint32_t index;
    int err;

    if (bits(st, 5, &nlen) || bits(st, 5, &ndist) || bits(st, 4, &ncode))
        return APFS_ERR_CORRUPT;
    nlen += 257;
    ndist += 1;
    ncode += 4;
    if (nlen > MAXLCODES || ndist > MAXDCODES)
        return APFS_ERR_CORRUPT;
    for (index = 0; index < ncode; index++) {
        if (bits(st, 3, &v))
            return APFS_ERR_CORRUPT;
        lengths[order[index]] = (uint16_t)v;
    }
    for (; index < 19; index++)
        lengths[order[index]] = 0;
    if (construct(&lencode, lengths, 19) != 0)
        return APFS_ERR_CORRUPT;
    index = 0;
    while (index < nlen + ndist) {
        int symbol;
        uint16_t len;
        uint32_t rep;

        if (decode(st, &lencode, &symbol) != APFS_ERR_OK)
            return APFS_ERR_CORRUPT;
        if (symbol < 16) {
            lengths[index++] = (uint16_t)symbol;
            continue;
        }
        len = 0;
        if (symbol == 16) {
            if (index == 0)
                return APFS_ERR_CORRUPT;
            len = lengths[index - 1];
            if (bits(st, 2, &rep))
                return APFS_ERR_CORRUPT;
            rep += 3;
        }
        else if (symbol == 17) {
            if (bits(st, 3, &rep))
                return APFS_ERR_CORRUPT;
            rep += 3;
        }
        else {
            if (bits(st, 7, &rep))
                return APFS_ERR_CORRUPT;
            rep += 11;
        }
        if (index + rep > nlen + ndist)
            return APFS_ERR_CORRUPT;
        while (rep--)
            lengths[index++] = len;
    }
    if (lengths[256] == 0)
        return APFS_ERR_CORRUPT;
    err = construct(&lencode, lengths, (int)nlen);
    if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1))
        return APFS_ERR_CORRUPT;
    err = construct(&distcode, lengths + nlen, (int)ndist);
    if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1))
        return APFS_ERR_CORRUPT;
    return codes(st, &lencode, &distcode);
}

int apfs_inflate_raw(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len,
                     size_t *out_len, size_t *used)
{
    struct inf st;
    uint32_t last;
    uint32_t type;
    int err;

    if (src == NULL || out_len == NULL || used == NULL || (dst == NULL && dst_len != 0))
        return APFS_ERR_INVAL;
    st.src = src;
    st.src_len = src_len;
    st.s = 0;
    st.bitbuf = 0;
    st.bitcnt = 0;
    st.dst = dst;
    st.dst_len = dst_len;
    st.d = 0;
    do {
        if (bits(&st, 1, &last) || bits(&st, 2, &type))
            return APFS_ERR_CORRUPT;
        if (type == 0)
            err = stored(&st);
        else if (type == 1)
            err = fixed(&st);
        else if (type == 2)
            err = dynamic(&st);
        else
            err = APFS_ERR_CORRUPT;
        if (err != APFS_ERR_OK)
            return err;
    } while (!last);
    *out_len = st.d;
    *used = st.s;
    return APFS_ERR_OK;
}

int apfs_zlib_decode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len,
                     size_t *out_len)
{
    size_t used;
    size_t n;
    size_t i;
    uint32_t a = 1;
    uint32_t b = 0;
    uint32_t want;
    int rc;

    if (src == NULL || out_len == NULL)
        return APFS_ERR_INVAL;
    if (src_len < 6 || (src[0] & 0x0f) != 8 || (src[0] >> 4) > 7 ||
        (((uint32_t)src[0] << 8) | src[1]) % 31 != 0 || (src[1] & 0x20))
        return APFS_ERR_CORRUPT;
    rc = apfs_inflate_raw(src + 2, src_len - 2, dst, dst_len, &n, &used);
    if (rc != APFS_ERR_OK)
        return rc;
    if (src_len - 2 - used < 4)
        return APFS_ERR_CORRUPT;
    for (i = 0; i < n; i++) {
        a = (a + dst[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    want = ((uint32_t)src[2 + used] << 24) | ((uint32_t)src[3 + used] << 16) |
           ((uint32_t)src[4 + used] << 8) | src[5 + used];
    if (((b << 16) | a) != want)
        return APFS_ERR_CORRUPT;
    *out_len = n;
    return APFS_ERR_OK;
}
