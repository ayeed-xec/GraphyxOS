/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/lzfse.h>
#include <apfs/lzvn.h>

#define MAGIC_END 0x24787662u
#define MAGIC_RAW 0x2d787662u
#define MAGIC_V2 0x32787662u
#define MAGIC_LZVN 0x6e787662u

#define L_SYMBOLS 20
#define M_SYMBOLS 20
#define D_SYMBOLS 64
#define LIT_SYMBOLS 256
#define L_STATES 64
#define M_STATES 64
#define D_STATES 256
#define LIT_STATES 1024
#define MATCHES_PER_BLOCK 10000
#define LITERALS_PER_BLOCK (4 * MATCHES_PER_BLOCK)

struct lit_entry {
    int8_t k;
    uint8_t symbol;
    int16_t delta;
};

struct val_entry {
    uint8_t total_bits;
    uint8_t value_bits;
    int16_t delta;
    int32_t vbase;
};

struct scratch {
    struct lit_entry lit[LIT_STATES];
    struct val_entry l[L_STATES];
    struct val_entry m[M_STATES];
    struct val_entry d[D_STATES];
    uint16_t freq[L_SYMBOLS + M_SYMBOLS + D_SYMBOLS + LIT_SYMBOLS];
    uint8_t literals[LITERALS_PER_BLOCK + 64];
};

struct bitin {
    uint64_t accum;
    int32_t nbits;
};

static const uint8_t l_extra[L_SYMBOLS] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                           0, 0, 0, 0, 0, 0, 2, 3, 5, 8};
static const int32_t l_base[L_SYMBOLS] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
                                          10, 11, 12, 13, 14, 15, 16, 20, 28, 60};
static const uint8_t m_extra[M_SYMBOLS] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                           0, 0, 0, 0, 0, 0, 3, 5, 8, 11};
static const int32_t m_base[M_SYMBOLS] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
                                          10, 11, 12, 13, 14, 15, 16, 24, 56, 312};

size_t apfs_lzfse_scratch_size(void)
{
    return sizeof(struct scratch);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static int clz32(uint32_t v)
{
    return __builtin_clz(v);
}

static int bits_init(struct bitin *in, int32_t n, const uint8_t **p, const uint8_t *start)
{
    if (n < -7 || n > 0)
        return APFS_ERR_CORRUPT;
    if (n != 0) {
        if (*p - start < 8)
            return APFS_ERR_CORRUPT;
        *p -= 8;
        in->accum = rd64(*p);
        in->nbits = n + 64;
    }
    else {
        if (*p - start < 7)
            return APFS_ERR_CORRUPT;
        *p -= 7;
        in->accum = (uint64_t)rd32(*p) | ((uint64_t)(*p)[4] << 32) | ((uint64_t)(*p)[5] << 40) |
                    ((uint64_t)(*p)[6] << 48);
        in->nbits = 56;
    }
    if (in->nbits < 56 || in->nbits >= 64 || (in->accum >> in->nbits) != 0)
        return APFS_ERR_CORRUPT;
    return APFS_ERR_OK;
}

static int bits_flush(struct bitin *in, const uint8_t **p, const uint8_t *start)
{
    int32_t nbits = (63 - in->nbits) & -8;

    if (nbits) {
        const uint8_t *q;
        uint64_t incoming;

        if (*p - start < (nbits >> 3))
            return APFS_ERR_CORRUPT;
        q = *p - (nbits >> 3);
        *p = q;
        incoming = rd64(q);
        in->accum = (in->accum << nbits) | (incoming & ((1ull << nbits) - 1));
        in->nbits += nbits;
    }
    return APFS_ERR_OK;
}

static int bits_pull(struct bitin *in, int32_t n, uint64_t *out)
{
    if (n < 0 || n > in->nbits)
        return APFS_ERR_CORRUPT;
    in->nbits -= n;
    *out = in->accum >> in->nbits;
    in->accum &= in->nbits ? ((1ull << in->nbits) - 1) : 0;
    return APFS_ERR_OK;
}

static int init_lit(struct lit_entry *t, int nstates, int nsymbols, const uint16_t *freq)
{
    int n_clz = clz32((uint32_t)nstates);
    int sum = 0;
    int i;
    int j;
    struct lit_entry *e = t;

    for (i = 0; i < nstates; i++) {
        t[i].k = 0;
        t[i].symbol = 0;
        t[i].delta = 0;
    }
    for (i = 0; i < nsymbols; i++) {
        int f = freq[i];
        int k;
        int j0;

        if (f == 0)
            continue;
        sum += f;
        if (sum > nstates)
            return APFS_ERR_CORRUPT;
        k = clz32((uint32_t)f) - n_clz;
        j0 = ((2 * nstates) >> k) - f;
        for (j = 0; j < f; j++, e++) {
            e->symbol = (uint8_t)i;
            if (j < j0) {
                e->k = (int8_t)k;
                e->delta = (int16_t)(((f + j) << k) - nstates);
            }
            else {
                e->k = (int8_t)(k - 1);
                e->delta = (int16_t)((j - j0) << (k - 1));
            }
        }
    }
    return sum == nstates ? APFS_ERR_OK : APFS_ERR_CORRUPT;
}

static int init_val(struct val_entry *t, int nstates, int nsymbols, const uint16_t *freq,
                    const uint8_t *vbits, const int32_t *vbase)
{
    int n_clz = clz32((uint32_t)nstates);
    int sum = 0;
    int i;
    int j;
    struct val_entry *e = t;

    for (i = 0; i < nstates; i++) {
        t[i].total_bits = 0;
        t[i].value_bits = 0;
        t[i].delta = 0;
        t[i].vbase = 0;
    }
    for (i = 0; i < nsymbols; i++) {
        int f = freq[i];
        int k;
        int j0;

        if (f == 0)
            continue;
        sum += f;
        if (sum > nstates)
            return APFS_ERR_CORRUPT;
        k = clz32((uint32_t)f) - n_clz;
        j0 = ((2 * nstates) >> k) - f;
        for (j = 0; j < f; j++, e++) {
            e->value_bits = vbits[i];
            e->vbase = vbase[i];
            if (j < j0) {
                e->total_bits = (uint8_t)(k + vbits[i]);
                e->delta = (int16_t)(((f + j) << k) - nstates);
            }
            else {
                e->total_bits = (uint8_t)(k - 1 + vbits[i]);
                e->delta = (int16_t)((j - j0) << (k - 1));
            }
        }
    }
    return sum == nstates ? APFS_ERR_OK : APFS_ERR_CORRUPT;
}

static int lit_decode(uint32_t *state, const struct lit_entry *t, struct bitin *in, uint8_t *out)
{
    const struct lit_entry *e;
    uint64_t v;
    int64_t ns;

    if (*state >= LIT_STATES)
        return APFS_ERR_CORRUPT;
    e = &t[*state];
    if (bits_pull(in, e->k, &v) != APFS_ERR_OK)
        return APFS_ERR_CORRUPT;
    ns = (int64_t)e->delta + (int64_t)v;
    if (ns < 0 || ns >= LIT_STATES)
        return APFS_ERR_CORRUPT;
    *state = (uint32_t)ns;
    *out = e->symbol;
    return APFS_ERR_OK;
}

static int val_decode(uint32_t *state, const struct val_entry *t, uint32_t nstates,
                      struct bitin *in, int32_t *out)
{
    const struct val_entry *e;
    uint64_t v;
    int64_t ns;

    if (*state >= nstates)
        return APFS_ERR_CORRUPT;
    e = &t[*state];
    if (bits_pull(in, e->total_bits, &v) != APFS_ERR_OK)
        return APFS_ERR_CORRUPT;
    ns = (int64_t)e->delta + (int64_t)(v >> e->value_bits);
    if (ns < 0 || (uint64_t)ns >= nstates)
        return APFS_ERR_CORRUPT;
    *state = (uint32_t)ns;
    *out = e->vbase + (int32_t)(v & ((1ull << e->value_bits) - 1));
    return APFS_ERR_OK;
}

/*
 * One frequency from a v2 block header. The low bits select the length of the
 * code and the value it starts at:
 *
 *   x0     2 bits   0 + x          x01    3 bits   2 + x
 *   xx011  5 bits   4 + xx         x*4 0111   8 bits   8 + the 4 bits
 *   x*10 1111  14 bits  24 + the 10 bits
 */
static int freq_value(uint32_t bits, int *nbits)
{
    if ((bits & 1) == 0) {
        *nbits = 2;
        return (int)((bits >> 1) & 1);
    }
    if ((bits & 2) == 0) {
        *nbits = 3;
        return 2 + (int)((bits >> 2) & 1);
    }
    if ((bits & 4) == 0) {
        *nbits = 5;
        return 4 + (int)((bits >> 3) & 3);
    }
    if ((bits & 8) == 0) {
        *nbits = 8;
        return 8 + (int)((bits >> 4) & 0xf);
    }
    *nbits = 14;
    return 24 + (int)((bits >> 4) & 0x3ff);
}

static int decode_v2(const uint8_t *blk, size_t avail, uint8_t *dst, size_t dst_len, size_t *d,
                     struct scratch *sc, size_t *consumed)
{
    uint64_t f0;
    uint64_t f1;
    uint64_t f2;
    uint32_t n_raw;
    uint32_t n_lit;
    uint32_t n_lit_bytes;
    uint32_t n_matches;
    uint32_t n_lmd_bytes;
    uint32_t header_size;
    int32_t lit_bits;
    int32_t lmd_bits;
    uint32_t ls[4];
    uint32_t l_state;
    uint32_t m_state;
    uint32_t d_state;
    const uint8_t *p;
    const uint8_t *end;
    uint32_t accum = 0;
    int accum_nbits = 0;
    struct bitin in;
    size_t start_d = *d;
    size_t lit_pos = 0;
    int32_t dist = -1;
    uint32_t i;

    if (avail < 32)
        return APFS_ERR_CORRUPT;
    n_raw = rd32(blk + 4);
    f0 = rd64(blk + 8);
    f1 = rd64(blk + 16);
    f2 = rd64(blk + 24);
    n_lit = (uint32_t)(f0 & 0xfffff);
    n_lit_bytes = (uint32_t)((f0 >> 20) & 0xfffff);
    n_matches = (uint32_t)((f0 >> 40) & 0xfffff);
    lit_bits = (int32_t)((f0 >> 60) & 7) - 7;
    ls[0] = (uint32_t)(f1 & 0x3ff);
    ls[1] = (uint32_t)((f1 >> 10) & 0x3ff);
    ls[2] = (uint32_t)((f1 >> 20) & 0x3ff);
    ls[3] = (uint32_t)((f1 >> 30) & 0x3ff);
    n_lmd_bytes = (uint32_t)((f1 >> 40) & 0xfffff);
    lmd_bits = (int32_t)((f1 >> 60) & 7) - 7;
    header_size = (uint32_t)(f2 & 0xffffffffu);
    l_state = (uint32_t)((f2 >> 32) & 0x3ff);
    m_state = (uint32_t)((f2 >> 42) & 0x3ff);
    d_state = (uint32_t)((f2 >> 52) & 0x3ff);
    if (n_lit > LITERALS_PER_BLOCK || n_matches > MATCHES_PER_BLOCK || header_size < 32 ||
        header_size > avail || n_lit_bytes > avail - header_size ||
        n_lmd_bytes > avail - header_size - n_lit_bytes)
        return APFS_ERR_CORRUPT;
    if (n_raw > dst_len - *d)
        return APFS_ERR_CORRUPT;
    p = blk + 32;
    end = blk + header_size;
    for (i = 0; i < L_SYMBOLS + M_SYMBOLS + D_SYMBOLS + LIT_SYMBOLS; i++) {
        int nbits;
        int v;

        while (accum_nbits + 8 <= 32 && p < end) {
            accum |= (uint32_t)*p++ << accum_nbits;
            accum_nbits += 8;
        }
        v = freq_value(accum, &nbits);
        if (nbits > accum_nbits)
            return APFS_ERR_CORRUPT;
        sc->freq[i] = (uint16_t)v;
        accum >>= nbits;
        accum_nbits -= nbits;
    }
    if (accum_nbits >= 8 || p != end)
        return APFS_ERR_CORRUPT;
    if (init_lit(sc->lit, LIT_STATES, LIT_SYMBOLS, sc->freq + L_SYMBOLS + M_SYMBOLS + D_SYMBOLS))
        return APFS_ERR_CORRUPT;
    if (init_val(sc->l, L_STATES, L_SYMBOLS, sc->freq, l_extra, l_base) ||
        init_val(sc->m, M_STATES, M_SYMBOLS, sc->freq + L_SYMBOLS, m_extra, m_base))
        return APFS_ERR_CORRUPT;
    {
        uint8_t d_extra[D_SYMBOLS];
        int32_t d_base[D_SYMBOLS];
        int32_t base = 0;

        for (i = 0; i < D_SYMBOLS; i++) {
            d_extra[i] = (uint8_t)(i < 4 ? 0 : (i - 4) / 4 + 1);
            d_base[i] = base;
            base += (int32_t)1 << d_extra[i];
        }
        if (init_val(sc->d, D_STATES, D_SYMBOLS, sc->freq + L_SYMBOLS + M_SYMBOLS, d_extra, d_base))
            return APFS_ERR_CORRUPT;
    }
    {
        const uint8_t *lstart = blk + header_size;
        const uint8_t *q = lstart + n_lit_bytes;

        if (bits_init(&in, lit_bits, &q, blk))
            return APFS_ERR_CORRUPT;
        for (i = 0; i < n_lit; i += 4) {
            if (bits_flush(&in, &q, blk) || lit_decode(&ls[0], sc->lit, &in, &sc->literals[i]) ||
                lit_decode(&ls[1], sc->lit, &in, &sc->literals[i + 1]) ||
                lit_decode(&ls[2], sc->lit, &in, &sc->literals[i + 2]) ||
                lit_decode(&ls[3], sc->lit, &in, &sc->literals[i + 3]))
                return APFS_ERR_CORRUPT;
        }
    }
    {
        const uint8_t *mstart = blk + header_size + n_lit_bytes;
        const uint8_t *q = mstart + n_lmd_bytes;

        if (bits_init(&in, lmd_bits, &q, blk))
            return APFS_ERR_CORRUPT;
        for (i = 0; i < n_matches; i++) {
            int32_t L;
            int32_t M;
            int32_t D;
            int32_t j;

            if (bits_flush(&in, &q, blk) || val_decode(&l_state, sc->l, L_STATES, &in, &L) ||
                bits_flush(&in, &q, blk) || val_decode(&m_state, sc->m, M_STATES, &in, &M) ||
                bits_flush(&in, &q, blk) || val_decode(&d_state, sc->d, D_STATES, &in, &D))
                return APFS_ERR_CORRUPT;
            if (D != 0)
                dist = D;
            if ((uint32_t)L > n_lit - lit_pos || (size_t)L + (size_t)M > n_raw - (*d - start_d))
                return APFS_ERR_CORRUPT;
            for (j = 0; j < L; j++)
                dst[*d + (size_t)j] = sc->literals[lit_pos + (size_t)j];
            lit_pos += (size_t)L;
            *d += (size_t)L;
            if (M > 0) {
                if (dist <= 0 || (size_t)dist > *d)
                    return APFS_ERR_CORRUPT;
                for (j = 0; j < M; j++)
                    dst[*d + (size_t)j] = dst[*d + (size_t)j - (size_t)dist];
                *d += (size_t)M;
            }
        }
    }
    if (*d - start_d != n_raw)
        return APFS_ERR_CORRUPT;
    *consumed = header_size + n_lit_bytes + n_lmd_bytes;
    return APFS_ERR_OK;
}

int apfs_lzfse_decode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len,
                      size_t *out_len, void *scratch)
{
    size_t s = 0;
    size_t d = 0;

    if (src == NULL || out_len == NULL || scratch == NULL || (dst == NULL && dst_len != 0))
        return APFS_ERR_INVAL;
    *out_len = 0;
    for (;;) {
        uint32_t magic;

        if (src_len - s < 4)
            return APFS_ERR_CORRUPT;
        magic = rd32(src + s);
        if (magic == MAGIC_END)
            break;
        if (magic == MAGIC_RAW) {
            uint32_t n;
            size_t i;

            if (src_len - s < 8)
                return APFS_ERR_CORRUPT;
            n = rd32(src + s + 4);
            s += 8;
            if (n > src_len - s || n > dst_len - d)
                return APFS_ERR_CORRUPT;
            for (i = 0; i < n; i++)
                dst[d + i] = src[s + i];
            s += n;
            d += n;
        }
        else if (magic == MAGIC_LZVN) {
            uint32_t n_raw;
            uint32_t n_payload;
            size_t got;
            int rc;

            if (src_len - s < 12)
                return APFS_ERR_CORRUPT;
            n_raw = rd32(src + s + 4);
            n_payload = rd32(src + s + 8);
            s += 12;
            if (n_payload > src_len - s || n_raw > dst_len - d)
                return APFS_ERR_CORRUPT;
            rc = apfs_lzvn_decode(src + s, n_payload, dst + d, n_raw, &got);
            if (rc != APFS_ERR_OK)
                return rc;
            if (got != n_raw)
                return APFS_ERR_CORRUPT;
            s += n_payload;
            d += n_raw;
        }
        else if (magic == MAGIC_V2) {
            size_t used;
            int rc = decode_v2(src + s, src_len - s, dst, dst_len, &d, scratch, &used);

            if (rc != APFS_ERR_OK)
                return rc;
            s += used;
        }
        else {
            return magic == 0x31787662u ? APFS_ERR_UNSUPPORTED : APFS_ERR_CORRUPT;
        }
    }
    *out_len = d;
    return APFS_ERR_OK;
}
