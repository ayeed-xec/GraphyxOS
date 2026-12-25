/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ML-DSA (FIPS 204), all three parameter sets, written from the standard's
 * algorithms:
 *
 *   Algorithm 6     ML-DSA.KeyGen, 7 Sign, 8 Verify
 *   Algorithm 14    Power2Round, 15 Decompose, 16 HighBits, 17 LowBits
 *   Algorithm 20    MakeHint, 21 UseHint
 *   Algorithm 24    BitPack, 25 BitUnpack, 26 HintBitPack, 27 HintBitUnpack
 *   Algorithm 29    SampleInBall
 *   Algorithm 32    ExpandA, 33 ExpandS, 34 ExpandMask
 *   Algorithm 41    the NTT, 42 its inverse, 43 MultiplyNTTs
 *
 * Products are Montgomery products with R = 2^32 and the zeta table holds the
 * powers of the standard's root 1753 times R. Nothing that touches the secret
 * key or the mask divides or branches on a coefficient: reduction, centring,
 * rounding and the norm checks are shifts, multiplies and masks. The self-test
 * hook rebuilds the table from 1753 and checks every rounding helper against
 * plain division over the whole range of inputs.
 *
 * The matrix A is generated a row at a time; it is never stored.
 */

#include <corecrypto/ccmldsa.h>

#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha3.h>

#define MLD_N 256
#define MLD_Q 8380417
#define MLD_D 13
#define MLD_KMAX 8
#define MLD_LMAX 7

struct mld_params {
    unsigned k;
    unsigned l;
    unsigned eta;
    unsigned tau;
    unsigned beta;
    unsigned gamma1_log2;
    unsigned gamma2; /* (q - 1) / 88 or (q - 1) / 32 */
    unsigned omega;
    unsigned c_tilde; /* lambda / 4 */
    size_t pk_nbytes;
    size_t sk_nbytes;
    size_t sig_nbytes;
};

static const struct mld_params mld_table[3] = {
    /* 44 */ {4, 4, 2, 39, 78, 17, (MLD_Q - 1) / 88, 80, 32, 1312, 2560, 2420},
    /* 65 */ {6, 5, 4, 49, 196, 19, (MLD_Q - 1) / 32, 55, 48, 1952, 4032, 3309},
    /* 87 */ {8, 7, 2, 60, 120, 19, (MLD_Q - 1) / 32, 75, 64, 2592, 4896, 4627},
};

static const struct mld_params *mld_get(enum ccmldsa_param param)
{
    unsigned i = (unsigned)param;

    if (i >= sizeof(mld_table) / sizeof(mld_table[0])) {
        return 0;
    }
    return &mld_table[i];
}

size_t ccmldsa_pk_nbytes(enum ccmldsa_param param)
{
    const struct mld_params *p = mld_get(param);

    return p ? p->pk_nbytes : 0;
}

size_t ccmldsa_sk_nbytes(enum ccmldsa_param param)
{
    const struct mld_params *p = mld_get(param);

    return p ? p->sk_nbytes : 0;
}

size_t ccmldsa_sig_nbytes(enum ccmldsa_param param)
{
    const struct mld_params *p = mld_get(param);

    return p ? p->sig_nbytes : 0;
}

/* ---- arithmetic in Z_q -------------------------------------------------- */

/* ---- Montgomery products, R = 2^32, and the zeta table times R ---------- */

#define MLD_QINV 58728449u
#define MLD_INV_SCALE 41978

static inline int32_t mld_fqmul(int32_t a, int32_t b)
{
    const int64_t p = (int64_t)a * b;
    const int32_t t = (int32_t)((uint32_t)p * MLD_QINV);

    return (int32_t)((p - (int64_t)t * MLD_Q) >> 32);
}

static inline int32_t mld_canon(int32_t a)
{
    int32_t r = a - ((a + (1 << 22)) >> 23) * MLD_Q;

    r += (r >> 31) & MLD_Q;
    return r;
}

static int32_t mld_center(int32_t a)
{
    a = mld_canon(a);
    a -= (((MLD_Q - 1) / 2 - a) >> 31) & MLD_Q;
    return a;
}

static unsigned mld_exceeds(int32_t a, int32_t bound)
{
    const int32_t sign = a >> 31;

    return (uint32_t)(bound - 1 - ((a ^ sign) - sign)) >> 31;
}

static const int32_t mld_zetas[256] = {
    4193792, 25847,   5771523, 7861508, 237124,  7602457, 7504169, 466468,  1826347, 2353451,
    8021166, 6288512, 3119733, 5495562, 3111497, 2680103, 2725464, 1024112, 7300517, 3585928,
    7830929, 7260833, 2619752, 6271868, 6262231, 4520680, 6980856, 5102745, 1757237, 8360995,
    4010497, 280005,  2706023, 95776,   3077325, 3530437, 6718724, 4788269, 5842901, 3915439,
    4519302, 5336701, 3574422, 5512770, 3539968, 8079950, 2348700, 7841118, 6681150, 6736599,
    3505694, 4558682, 3507263, 6239768, 6779997, 3699596, 811944,  531354,  954230,  3881043,
    3900724, 5823537, 2071892, 5582638, 4450022, 6851714, 4702672, 5339162, 6927966, 3475950,
    2176455, 6795196, 7122806, 1939314, 4296819, 7380215, 5190273, 5223087, 4747489, 126922,
    3412210, 7396998, 2147896, 2715295, 5412772, 4686924, 7969390, 5903370, 7709315, 7151892,
    8357436, 7072248, 7998430, 1349076, 1852771, 6949987, 5037034, 264944,  508951,  3097992,
    44288,   7280319, 904516,  3958618, 4656075, 8371839, 1653064, 5130689, 2389356, 8169440,
    759969,  7063561, 189548,  4827145, 3159746, 6529015, 5971092, 8202977, 1315589, 1341330,
    1285669, 6795489, 7567685, 6940675, 5361315, 4499357, 4751448, 3839961, 2091667, 3407706,
    2316500, 3817976, 5037939, 2244091, 5933984, 4817955, 266997,  2434439, 7144689, 3513181,
    4860065, 4621053, 7183191, 5187039, 900702,  1859098, 909542,  819034,  495491,  6767243,
    8337157, 7857917, 7725090, 5257975, 2031748, 3207046, 4823422, 7855319, 7611795, 4784579,
    342297,  286988,  5942594, 4108315, 3437287, 5038140, 1735879, 203044,  2842341, 2691481,
    5790267, 1265009, 4055324, 1247620, 2486353, 1595974, 4613401, 1250494, 2635921, 4832145,
    5386378, 1869119, 1903435, 7329447, 7047359, 1237275, 5062207, 6950192, 7929317, 1312455,
    3306115, 6417775, 7100756, 1917081, 5834105, 7005614, 1500165, 777191,  2235880, 3406031,
    7838005, 5548557, 6709241, 6533464, 5796124, 4656147, 594136,  4603424, 6366809, 2432395,
    2454455, 8215696, 1957272, 3369112, 185531,  7173032, 5196991, 162844,  1616392, 3014001,
    810149,  1652634, 4686184, 6581310, 5341501, 3523897, 3866901, 269760,  2213111, 7404533,
    1717735, 472078,  7953734, 1723600, 6577327, 1910376, 6712985, 7276084, 8119771, 4546524,
    5441381, 6144432, 7959518, 6094090, 183443,  7403526, 1612842, 4834730, 7826001, 3919660,
    8332111, 7018208, 3937738, 1400424, 7534263, 1976782,
};

static inline void mld_fwd(int32_t *restrict lo, int32_t *restrict hi, int32_t zeta, unsigned len)
{
    for (unsigned j = 0; j < len; j++) {
        const int32_t t = mld_fqmul(zeta, hi[j]);

        hi[j] = lo[j] - t;
        lo[j] = lo[j] + t;
    }
}

static inline void mld_inv(int32_t *restrict lo, int32_t *restrict hi, int32_t zeta, unsigned len)
{
    for (unsigned j = 0; j < len; j++) {
        const int32_t t = lo[j];

        lo[j] = t + hi[j];
        hi[j] = mld_fqmul(zeta, hi[j] - t);
    }
}

static void mld_ntt(int32_t a[MLD_N])
{
    unsigned k = 0;

    for (unsigned len = 128; len >= 1; len >>= 1) {
        for (unsigned start = 0; start < MLD_N; start += 2 * len) {
            mld_fwd(a + start, a + start + len, mld_zetas[++k], len);
        }
    }
    for (unsigned c = 0; c < MLD_N; c++) {
        a[c] = mld_canon(a[c]);
    }
}

static void mld_invntt(int32_t a[MLD_N])
{
    unsigned k = 256;

    for (unsigned c = 0; c < MLD_N; c++) {
        a[c] = mld_canon(a[c]);
    }
    for (unsigned len = 1; len < 256; len <<= 1) {
        for (unsigned start = 0; start < MLD_N; start += 2 * len) {
            mld_inv(a + start, a + start + len, mld_zetas[--k], len);
        }
    }
    for (unsigned c = 0; c < MLD_N; c++) {
        a[c] = mld_canon(mld_fqmul(a[c], MLD_INV_SCALE));
    }
}

static void mld_mulntt(int32_t h[MLD_N], const int32_t f[MLD_N], const int32_t g[MLD_N])
{
    for (unsigned i = 0; i < MLD_N; i++) {
        h[i] = mld_fqmul(f[i], g[i]);
    }
}

/* ---- rounding, Algorithms 14 to 17 and 20 to 21 ------------------------- */

static void mld_power2round(int32_t *a1, int32_t *a0, int32_t a)
{
    int32_t r = mld_canon(a);
    int32_t r0 = r & ((1 << MLD_D) - 1);

    r0 -= (((1 << (MLD_D - 1)) - r0) >> 31) & (1 << MLD_D);
    *a0 = r0;
    *a1 = (r - r0) >> MLD_D;
}

#define MLD_GAMMA2_WIDE ((MLD_Q - 1) / 32)
#define MLD_GAMMA2_NARROW ((MLD_Q - 1) / 88)
#define MLD_RECIP_SHIFT 45
#define MLD_RECIP(gamma2) ((((uint64_t)1 << MLD_RECIP_SHIFT) / (2u * (gamma2))) + 1u)

static void mld_decompose(int32_t *a1, int32_t *a0, int32_t a, unsigned gamma2)
{
    const int wide = gamma2 == MLD_GAMMA2_WIDE;
    const uint64_t recip = wide ? MLD_RECIP(MLD_GAMMA2_WIDE) : MLD_RECIP(MLD_GAMMA2_NARROW);
    const int32_t top = wide ? 16 : 44;
    const int32_t span = (int32_t)(2 * gamma2);
    const int32_t r = mld_canon(a);
    int32_t r1 = (int32_t)(((uint64_t)(uint32_t)r * recip) >> MLD_RECIP_SHIFT);
    int32_t r0 = r - r1 * span;
    const int32_t up = ((int32_t)gamma2 - r0) >> 31;
    int32_t wrap;

    r0 -= up & span;
    r1 -= up;
    wrap = ~((r1 - top) >> 31);
    *a1 = r1 & ~wrap;
    *a0 = r0 + wrap;
}

static int32_t mld_highbits(int32_t a, unsigned gamma2)
{
    int32_t a1;
    int32_t a0;

    mld_decompose(&a1, &a0, a, gamma2);
    return a1;
}

static int32_t mld_lowbits(int32_t a, unsigned gamma2)
{
    int32_t a1;
    int32_t a0;

    mld_decompose(&a1, &a0, a, gamma2);
    return a0;
}

/* Algorithm 20: one bit per coefficient. */
static unsigned mld_make_hint(int32_t *h, const int32_t *z, const int32_t *r, unsigned gamma2)
{
    unsigned i;
    unsigned count = 0;

    for (i = 0; i < MLD_N; i++) {
        h[i] = mld_highbits(r[i], gamma2) != mld_highbits(mld_canon(r[i] + z[i]), gamma2);
        count += (unsigned)h[i];
    }
    return count;
}

/* Algorithm 21. */
static int32_t mld_use_hint(int32_t hint, int32_t r, unsigned gamma2)
{
    int32_t a1;
    int32_t a0;
    int32_t m = (MLD_Q - 1) / (int32_t)(2 * gamma2);

    mld_decompose(&a1, &a0, r, gamma2);
    if (hint == 0) {
        return a1;
    }
    if (a0 > 0) {
        return (a1 + 1) % m;
    }
    return (a1 - 1 + m) % m;
}

/* ---- sampling, Algorithms 29 and 32 to 34 ------------------------------- */

/* Algorithm 29: tau coefficients of +-1, from the challenge seed. */
static void mld_sample_in_ball(int32_t c[MLD_N], const uint8_t *seed, size_t seedlen, unsigned tau)
{
    struct ccsha3_ctx ctx;
    uint8_t s[8];
    unsigned i;

    ccshake256_init(&ctx);
    ccshake_update(&ctx, seedlen, seed);
    ccshake_final(&ctx);
    ccshake_squeeze(&ctx, sizeof(s), s);

    for (i = 0; i < MLD_N; i++) {
        c[i] = 0;
    }
    for (i = MLD_N - tau; i < MLD_N; i++) {
        uint8_t j;
        unsigned bit = i + tau - MLD_N;

        do {
            ccshake_squeeze(&ctx, 1, &j);
        } while (j > i);
        c[i] = c[j];
        c[j] = 1 - 2 * (int32_t)((s[bit >> 3] >> (bit & 7u)) & 1u);
    }
}

/*
 * RejNTTPoly (Algorithm 32): 23-bit values from the SHAKE128 stream, keeping
 * those below q. The stream is squeezed a rate block at a time.
 */
static void mld_rej_ntt(int32_t a[MLD_N], const uint8_t rho[32], uint8_t s, uint8_t r)
{
    struct ccsha3_ctx ctx;
    uint8_t buf[CCSHA3_MAX_RATE];
    size_t have = 0;
    size_t used = 0;
    unsigned k = 0;

    ccshake128_init(&ctx);
    ccshake_update(&ctx, 32, rho);
    ccshake_update(&ctx, 1, &s);
    ccshake_update(&ctx, 1, &r);
    ccshake_final(&ctx);

    while (k < MLD_N) {
        uint32_t v;

        if (have - used < 3) {
            if (used != 0) {
                memmove(buf, buf + used, have - used);
                have -= used;
                used = 0;
            }
            ccshake_squeeze(&ctx, sizeof(buf) - have, buf + have);
            have = sizeof(buf);
        }
        v = ((uint32_t)buf[used] | ((uint32_t)buf[used + 1] << 8) |
             ((uint32_t)buf[used + 2] << 16)) &
            0x7fffffu;
        used += 3;
        if (v < MLD_Q) {
            a[k++] = (int32_t)v;
        }
    }
}

/* RejBoundedPoly (Algorithm 33): nibble sampling for s1 and s2. */
static void mld_rej_bounded(int32_t a[MLD_N], const uint8_t seed[64], uint16_t nonce, unsigned eta)
{
    struct ccsha3_ctx ctx;
    uint8_t n[2];
    unsigned k = 0;

    n[0] = (uint8_t)(nonce & 0xffu);
    n[1] = (uint8_t)(nonce >> 8);
    ccshake256_init(&ctx);
    ccshake_update(&ctx, 64, seed);
    ccshake_update(&ctx, 2, n);
    ccshake_final(&ctx);

    while (k < MLD_N) {
        uint8_t z;
        unsigned z0;
        unsigned z1;

        ccshake_squeeze(&ctx, 1, &z);
        z0 = (unsigned)z & 0x0fu;
        z1 = (unsigned)z >> 4;
        if (eta == 4) {
            if (z0 < 9) {
                a[k++] = 4 - (int32_t)z0;
            }
            if (z1 < 9 && k < MLD_N) {
                a[k++] = 4 - (int32_t)z1;
            }
        }
        else {
            if (z0 < 15) {
                a[k++] = 2 - (int32_t)(z0 % 5u);
            }
            if (z1 < 15 && k < MLD_N) {
                a[k++] = 2 - (int32_t)(z1 % 5u);
            }
        }
    }
    cc_clear(sizeof(ctx), &ctx);
}

/* ---- bit packing, Algorithms 24 to 27 ---------------------------------- */

static void mld_pack(uint8_t *out, const int32_t *a, unsigned bits)
{
    uint32_t acc = 0;
    unsigned have = 0;
    size_t o = 0;
    unsigned i;

    for (i = 0; i < MLD_N; i++) {
        acc |= ((uint32_t)a[i] & ((1u << bits) - 1u)) << have;
        have += bits;
        while (have >= 8) {
            out[o++] = (uint8_t)(acc & 0xffu);
            acc >>= 8;
            have -= 8;
        }
    }
    if (have != 0) {
        out[o] = (uint8_t)(acc & 0xffu);
    }
}

static void mld_unpack(int32_t *a, const uint8_t *in, unsigned bits)
{
    uint32_t acc = 0;
    unsigned have = 0;
    size_t o = 0;
    unsigned i;

    for (i = 0; i < MLD_N; i++) {
        while (have < bits) {
            acc |= (uint32_t)in[o++] << have;
            have += 8;
        }
        a[i] = (int32_t)(acc & ((1u << bits) - 1u));
        acc >>= bits;
        have -= bits;
    }
}

static void mld_pack_t1(uint8_t *out, const int32_t *t1)
{
    mld_pack(out, t1, 10);
}

static void mld_unpack_t1(int32_t *t1, const uint8_t *in)
{
    mld_unpack(t1, in, 10);
}

/* t0 is signed: pack (2^12 - t0), 13 bits. */
static void mld_pack_t0(uint8_t *out, const int32_t *t0)
{
    int32_t tmp[MLD_N];
    unsigned i;

    for (i = 0; i < MLD_N; i++) {
        tmp[i] = (1 << 12) - mld_center(t0[i]);
    }
    mld_pack(out, tmp, 13);
    cc_clear(sizeof(tmp), tmp);
}

static void mld_unpack_t0(int32_t *t0, const uint8_t *in)
{
    int32_t tmp[MLD_N];
    unsigned i;

    mld_unpack(tmp, in, 13);
    for (i = 0; i < MLD_N; i++) {
        t0[i] = (1 << 12) - tmp[i];
    }
    cc_clear(sizeof(tmp), tmp);
}

static void mld_pack_eta(uint8_t *out, const int32_t *s, unsigned eta)
{
    int32_t tmp[MLD_N];
    unsigned bits = (eta == 2) ? 3 : 4;
    unsigned i;

    for (i = 0; i < MLD_N; i++) {
        tmp[i] = (int32_t)eta - mld_center(s[i]);
    }
    mld_pack(out, tmp, bits);
    cc_clear(sizeof(tmp), tmp);
}

static void mld_unpack_eta(int32_t *s, const uint8_t *in, unsigned eta)
{
    int32_t tmp[MLD_N];
    unsigned bits = (eta == 2) ? 3 : 4;
    unsigned i;

    mld_unpack(tmp, in, bits);
    for (i = 0; i < MLD_N; i++) {
        s[i] = (int32_t)eta - tmp[i];
    }
    cc_clear(sizeof(tmp), tmp);
}

/* z: pack (gamma1 - z), bitlen(2*gamma1 - 1) bits. */
static void mld_pack_z(uint8_t *out, const int32_t *z, unsigned gamma1)
{
    int32_t tmp[MLD_N];
    unsigned bits = gamma1 == (1u << 17) ? 18 : 20;
    unsigned i;

    for (i = 0; i < MLD_N; i++) {
        tmp[i] = (int32_t)gamma1 - mld_center(z[i]);
    }
    mld_pack(out, tmp, bits);
}

static void mld_unpack_z(int32_t *z, const uint8_t *in, unsigned gamma1)
{
    int32_t tmp[MLD_N];
    unsigned bits = gamma1 == (1u << 17) ? 18 : 20;
    unsigned i;

    mld_unpack(tmp, in, bits);
    for (i = 0; i < MLD_N; i++) {
        z[i] = (int32_t)gamma1 - tmp[i];
    }
}

/* w1: 4 or 6 bits, the count of HighBits levels. */
static unsigned mld_w1_bits(unsigned gamma2)
{
    unsigned m = (MLD_Q - 1) / (2 * gamma2);

    return (m <= 16) ? 4 : 6;
}

static void mld_pack_w1(uint8_t *out, const int32_t *w1, unsigned gamma2)
{
    mld_pack(out, w1, mld_w1_bits(gamma2));
}

/* HintBitPack (Algorithm 26): the positions go into the first omega bytes, and
 * the last k bytes hold the cumulative number of hints after each polynomial. */
static void mld_pack_hint(uint8_t *out, int32_t h[MLD_KMAX][MLD_N], unsigned k, unsigned omega)
{
    size_t o = 0;
    unsigned i;
    unsigned j;

    for (i = 0; i < omega; i++) {
        out[i] = 0;
    }
    for (i = 0; i < k; i++) {
        for (j = 0; j < MLD_N; j++) {
            if (h[i][j] != 0 && o < omega) {
                out[o++] = (uint8_t)j;
            }
        }
        out[omega + i] = (uint8_t)o;
    }
}

/* HintBitUnpack (Algorithm 27); returns 0 or -1 on a malformed hint. */
static int mld_unpack_hint(int32_t h[MLD_KMAX][MLD_N], const uint8_t *in, unsigned k,
                           unsigned omega)
{
    size_t index = 0;
    unsigned i;
    unsigned j;
    unsigned t;

    for (i = 0; i < k; i++) {
        size_t end = in[omega + i];

        for (j = 0; j < MLD_N; j++) {
            h[i][j] = 0;
        }
        if (end < index || end > omega) {
            return -1;
        }
        for (t = (unsigned)index; t < (unsigned)end; t++) {
            if (t > index && in[t] <= in[t - 1]) {
                return -1;
            }
            h[i][in[t]] = 1;
        }
        index = end;
    }
    for (t = (unsigned)index; t < omega; t++) {
        if (in[t] != 0) {
            return -1;
        }
    }
    return 0;
}

/* ---- hashing ----------------------------------------------------------- */

static void mld_h(uint8_t *out, size_t outlen, const void *a, size_t alen, const void *b,
                  size_t blen, const void *c, size_t clen)
{
    struct ccsha3_ctx ctx;

    ccshake256_init(&ctx);
    ccshake_update(&ctx, alen, a);
    if (b != 0 && blen != 0) {
        ccshake_update(&ctx, blen, b);
    }
    if (c != 0 && clen != 0) {
        ccshake_update(&ctx, clen, c);
    }
    ccshake_final(&ctx);
    ccshake_squeeze(&ctx, outlen, out);
    cc_clear(sizeof(ctx), &ctx);
}

/* ---- the matrix, a row at a time --------------------------------------- */

static void mld_gen_row(int32_t row[MLD_N], const uint8_t rho[32], unsigned i, unsigned j)
{
    /* Algorithm 32: A[i][j] = RejNTTPoly(rho, i, j), which absorbs (j, i). */
    mld_rej_ntt(row, rho, (uint8_t)j, (uint8_t)i);
}

static void mld_matvec(int32_t out[MLD_KMAX][MLD_N], const uint8_t rho[32],
                       const int32_t v[MLD_LMAX][MLD_N], unsigned k, unsigned l)
{
    int32_t row[MLD_N];

    for (unsigned i = 0; i < k; i++) {
        memset(out[i], 0, sizeof(out[i]));
        for (unsigned j = 0; j < l; j++) {
            mld_gen_row(row, rho, i, j);
            for (unsigned c = 0; c < MLD_N; c++) {
                out[i][c] += mld_fqmul(row[c], v[j][c]);
            }
        }
    }
}

/* ---- key generation, Algorithm 6 --------------------------------------- */

int ccmldsa_keygen(enum ccmldsa_param param, const uint8_t xi[CCMLDSA_SEED_NBYTES], uint8_t *pk,
                   uint8_t *sk)
{
    const struct mld_params *p = mld_get(param);
    int32_t s1[MLD_LMAX][MLD_N];
    int32_t s2[MLD_KMAX][MLD_N];
    int32_t t[MLD_KMAX][MLD_N];
    int32_t t1[MLD_N];
    int32_t t0[MLD_N];
    uint8_t out[128];
    uint8_t tr[64];
    size_t o;
    unsigned i;
    unsigned c;

    if (p == 0 || xi == 0 || pk == 0 || sk == 0) {
        return -1;
    }
    /* H(xi || k || l, 128): the rank bytes are k then l. */
    {
        uint8_t seed2[34];

        memcpy(seed2, xi, 32);
        seed2[32] = (uint8_t)p->k;
        seed2[33] = (uint8_t)p->l;
        mld_h(out, sizeof(out), seed2, 34, 0, 0, 0, 0);
        cc_clear(sizeof(seed2), seed2);
    }
    /* rho = out[0..32), rho' = out[32..96), K = out[96..128). */
    for (i = 0; i < p->l; i++) {
        mld_rej_bounded(s1[i], out + 32, (uint16_t)i, p->eta);
    }
    for (i = 0; i < p->k; i++) {
        mld_rej_bounded(s2[i], out + 32, (uint16_t)(p->l + i), p->eta);
    }
    /* t = A s1 + s2 */
    {
        int32_t s1_hat[MLD_LMAX][MLD_N];

        for (i = 0; i < p->l; i++) {
            for (c = 0; c < MLD_N; c++) {
                s1_hat[i][c] = s1[i][c];
            }
            mld_ntt(s1_hat[i]);
        }
        mld_matvec(t, out, s1_hat, p->k, p->l);
        for (i = 0; i < p->k; i++) {
            mld_invntt(t[i]);
            for (c = 0; c < MLD_N; c++) {
                t[i][c] = mld_canon(t[i][c] + s2[i][c]);
            }
        }
        cc_clear(sizeof(s1_hat), s1_hat);
    }

    /* pk = rho || t1 */
    memcpy(pk, out, 32);
    o = 32;
    for (i = 0; i < p->k; i++) {
        for (c = 0; c < MLD_N; c++) {
            int32_t a0;

            mld_power2round(&t1[c], &a0, t[i][c]);
            t0[c] = a0;
        }
        mld_pack_t1(pk + o, t1);
        o += 320;
        for (c = 0; c < MLD_N; c++) {
            t[i][c] = t0[c]; /* keep t0 for the secret key below */
        }
    }

    mld_h(tr, sizeof(tr), pk, p->pk_nbytes, 0, 0, 0, 0);

    /* sk = rho || K || tr || s1 || s2 || t0 */
    memcpy(sk, out, 32);
    memcpy(sk + 32, out + 96, 32);
    memcpy(sk + 64, tr, 64);
    o = 128;
    for (i = 0; i < p->l; i++) {
        mld_pack_eta(sk + o, s1[i], p->eta);
        o += p->eta == 2 ? 96 : 128;
    }
    for (i = 0; i < p->k; i++) {
        mld_pack_eta(sk + o, s2[i], p->eta);
        o += p->eta == 2 ? 96 : 128;
    }
    for (i = 0; i < p->k; i++) {
        mld_pack_t0(sk + o, t[i]);
        o += 416;
    }
    cc_clear(sizeof(s1), s1);
    cc_clear(sizeof(s2), s2);
    cc_clear(sizeof(t), t);
    cc_clear(sizeof(t0), t0);
    cc_clear(sizeof(out), out);
    return 0;
}

/* ---- signing, Algorithm 7 ---------------------------------------------- */

int ccmldsa_sign(enum ccmldsa_param param, const uint8_t *sk, const uint8_t rnd[CCMLDSA_RND_NBYTES],
                 const void *msg, size_t msg_len, uint8_t *sig)
{
    const struct mld_params *p = mld_get(param);
    int32_t y[MLD_LMAX][MLD_N];
    int32_t z[MLD_LMAX][MLD_N];
    int32_t w[MLD_KMAX][MLD_N];
    int32_t h[MLD_KMAX][MLD_N];
    int32_t c[MLD_N];
    int32_t c_hat[MLD_N];
    int32_t tmp[MLD_N];
    int32_t tmp_hat[MLD_N];
    int32_t w1[MLD_N];
    int32_t cs2[MLD_N];
    int32_t ct0[MLD_N];
    int32_t s1_hat[MLD_LMAX][MLD_N];
    int32_t s2_hat[MLD_KMAX][MLD_N];
    int32_t t0_hat[MLD_KMAX][MLD_N];
    uint8_t mu[64];
    uint8_t rho_prime[64];
    uint8_t c_tilde[64];
    static const uint8_t no_rnd[CCMLDSA_RND_NBYTES];
    size_t o;
    size_t pack_bytes;
    unsigned attempt = 0;
    unsigned i;
    unsigned cidx;
    unsigned gamma1;

    if (p == 0 || sk == 0 || sig == 0 || (msg == 0 && msg_len != 0)) {
        return -1;
    }
    if (rnd == 0) {
        rnd = no_rnd;
    }
    pack_bytes = p->eta == 2 ? 96 : 128;
    gamma1 = 1u << p->gamma1_log2;
    /* Algorithm 2: the message is signed as IntegerToBytes(0,1) ||
     * IntegerToBytes(0,1) || M, the empty context string. */
    mld_h(mu, sizeof(mu), sk + 64, 64, (const uint8_t[]){0x00, 0x00}, 2, msg, msg_len);
    mld_h(rho_prime, sizeof(rho_prime), sk + 32, 32, rnd, 32, mu, 64);

    for (i = 0; i < p->l; i++) {
        mld_unpack_eta(s1_hat[i], sk + 128 + i * pack_bytes, p->eta);
        mld_ntt(s1_hat[i]);
    }
    for (i = 0; i < p->k; i++) {
        const size_t sk_off = 128 + (size_t)p->l * pack_bytes;

        mld_unpack_eta(s2_hat[i], sk + sk_off + i * pack_bytes, p->eta);
        mld_ntt(s2_hat[i]);
        mld_unpack_t0(t0_hat[i], sk + sk_off + (size_t)p->k * pack_bytes + i * 416);
        mld_ntt(t0_hat[i]);
    }

    for (;;) {
        /* y <- ExpandMask(rho', kappa), kappa = attempt * l */
        for (i = 0; i < p->l; i++) {
            uint8_t nonce[2];
            uint8_t buf[32 * 20];
            struct ccsha3_ctx ctx;
            unsigned bits = p->gamma1_log2 + 1;

            nonce[0] = (uint8_t)((attempt * p->l + i) & 0xffu);
            nonce[1] = (uint8_t)(((attempt * p->l + i) >> 8) & 0xffu);
            ccshake256_init(&ctx);
            ccshake_update(&ctx, 64, rho_prime);
            ccshake_update(&ctx, 2, nonce);
            ccshake_final(&ctx);
            ccshake_squeeze(&ctx, 32 * bits, buf);
            mld_unpack(z[i], buf, bits); /* reuse z[] as the unpacked mask */
            for (cidx = 0; cidx < MLD_N; cidx++) {
                y[i][cidx] = (int32_t)gamma1 - z[i][cidx];
            }
            cc_clear(sizeof(ctx), &ctx);
            cc_clear(sizeof(buf), buf);
        }

        /* w = A y */
        {
            int32_t y_hat[MLD_LMAX][MLD_N];

            for (i = 0; i < p->l; i++) {
                for (cidx = 0; cidx < MLD_N; cidx++) {
                    y_hat[i][cidx] = y[i][cidx];
                }
                mld_ntt(y_hat[i]);
            }
            mld_matvec(w, sk, y_hat, p->k, p->l);
            for (i = 0; i < p->k; i++) {
                mld_invntt(w[i]);
            }
            cc_clear(sizeof(y_hat), y_hat);
        }

        /* c~ = H(mu || w1Encode(w1), c_tilde) */
        {
            struct ccsha3_ctx ctx;

            ccshake256_init(&ctx);
            ccshake_update(&ctx, 64, mu);
            for (i = 0; i < p->k; i++) {
                uint8_t packed[192];
                size_t nbytes = MLD_N * mld_w1_bits(p->gamma2) / 8;

                for (cidx = 0; cidx < MLD_N; cidx++) {
                    w1[cidx] = mld_highbits(w[i][cidx], p->gamma2);
                }
                mld_pack_w1(packed, w1, p->gamma2);
                ccshake_update(&ctx, nbytes, packed);
            }
            ccshake_final(&ctx);
            ccshake_squeeze(&ctx, p->c_tilde, c_tilde);
        }

        /* c = SampleInBall(c~), then z = y + c*s1 and c*s2 */
        mld_sample_in_ball(c, c_tilde, p->c_tilde, p->tau);
        for (i = 0; i < MLD_N; i++) {
            c_hat[i] = c[i];
        }
        mld_ntt(c_hat);

        for (i = 0; i < p->l; i++) {
            mld_mulntt(tmp_hat, c_hat, s1_hat[i]);
            mld_invntt(tmp_hat);
            for (cidx = 0; cidx < MLD_N; cidx++) {
                /* The centred residue: c*s1 is small, so its reduction into
                 * [0, q) must be undone before it is added to y. */
                z[i][cidx] = y[i][cidx] + mld_center(tmp_hat[cidx]);
            }
        }

        /* ||z||_inf < gamma1 - beta */
        {
            int reject = 0;

            for (i = 0; i < p->l; i++) {
                for (cidx = 0; cidx < MLD_N; cidx++) {
                    reject |= (int)mld_exceeds(z[i][cidx], (int32_t)(gamma1 - p->beta));
                }
            }
            if (reject) {
                attempt++;
                continue;
            }
        }

        /* r0 = LowBits(w - c*s2) and the hint from -c*t0 */
        {
            int reject = 0;
            unsigned ones = 0;

            for (i = 0; i < p->k; i++) {
                mld_mulntt(tmp_hat, c_hat, s2_hat[i]);
                mld_invntt(tmp_hat);
                for (cidx = 0; cidx < MLD_N; cidx++) {
                    cs2[cidx] = mld_canon(tmp_hat[cidx]);
                }
                for (cidx = 0; cidx < MLD_N; cidx++) {
                    reject |= (int)mld_exceeds(mld_lowbits(w[i][cidx] - cs2[cidx], p->gamma2),
                                               (int32_t)(p->gamma2 - p->beta));
                }
                {
                    mld_mulntt(tmp_hat, c_hat, t0_hat[i]);
                    mld_invntt(tmp_hat);
                    for (cidx = 0; cidx < MLD_N; cidx++) {
                        ct0[cidx] = mld_canon(-tmp_hat[cidx]);
                        reject |= (int)mld_exceeds(mld_center(ct0[cidx]), (int32_t)p->gamma2);
                    }
                    {
                        int32_t rz[MLD_N];
                        int32_t rr[MLD_N];

                        for (cidx = 0; cidx < MLD_N; cidx++) {
                            rz[cidx] = ct0[cidx];
                            rr[cidx] = mld_canon(w[i][cidx] - cs2[cidx] - ct0[cidx]);
                        }
                        ones += mld_make_hint(h[i], rz, rr, p->gamma2);
                        cc_clear(sizeof(rz), rz);
                        cc_clear(sizeof(rr), rr);
                    }
                }
            }
            if (reject || ones > p->omega) {
                attempt++;
                continue;
            }
        }

        /* sig = c~ || z || h */
        memcpy(sig, c_tilde, p->c_tilde);
        o = p->c_tilde;
        for (i = 0; i < p->l; i++) {
            for (cidx = 0; cidx < MLD_N; cidx++) {
                tmp[cidx] = mld_canon(z[i][cidx]);
            }
            mld_pack_z(sig + o, tmp, gamma1);
            o += (p->gamma1_log2 == 17) ? 576 : 640;
        }
        mld_pack_hint(sig + o, h, p->k, p->omega);
        cc_clear(sizeof(y), y);
        cc_clear(sizeof(w), w);
        cc_clear(sizeof(tmp_hat), tmp_hat);
        cc_clear(sizeof(cs2), cs2);
        cc_clear(sizeof(ct0), ct0);
        cc_clear(sizeof(s1_hat), s1_hat);
        cc_clear(sizeof(s2_hat), s2_hat);
        cc_clear(sizeof(t0_hat), t0_hat);
        cc_clear(sizeof(rho_prime), rho_prime);
        cc_clear(sizeof(z), z);
        cc_clear(sizeof(tmp), tmp);
        return 0;
    }
}

/* ---- verification, Algorithm 8 ----------------------------------------- */

int ccmldsa_verify(enum ccmldsa_param param, const uint8_t *pk, const void *msg, size_t msg_len,
                   const uint8_t *sig)
{
    const struct mld_params *p = mld_get(param);
    int32_t t1[MLD_KMAX][MLD_N];
    int32_t z[MLD_LMAX][MLD_N];
    int32_t h[MLD_KMAX][MLD_N];
    int32_t c[MLD_N];
    int32_t c_hat[MLD_N];
    int32_t w_approx[MLD_KMAX][MLD_N];
    int32_t w1[MLD_N];
    uint8_t mu[64];
    uint8_t pk_hash[64];
    uint8_t c_tilde[64];
    unsigned gamma1;
    size_t o;
    unsigned i;
    unsigned cidx;

    if (p == 0 || pk == 0 || sig == 0 || (msg == 0 && msg_len != 0)) {
        return -1;
    }
    gamma1 = 1u << p->gamma1_log2;
    /* mu = H(H(pk, 64) || M, 64) */
    mld_h(pk_hash, sizeof(pk_hash), pk, p->pk_nbytes, 0, 0, 0, 0);
    /* Algorithm 2: mu = H(tr || 0 || 0 || M). */
    mld_h(mu, sizeof(mu), pk_hash, 64, (const uint8_t[]){0x00, 0x00}, 2, msg, msg_len);

    /* Unpack the signature: c~, z, h. */
    memcpy(c_tilde, sig, p->c_tilde);
    o = p->c_tilde;
    for (i = 0; i < p->l; i++) {
        int32_t tmp[MLD_N];

        mld_unpack_z(tmp, sig + o, gamma1);
        for (cidx = 0; cidx < MLD_N; cidx++) {
            z[i][cidx] = tmp[cidx];
            /* ||z||_inf < gamma1 - beta */
            if (tmp[cidx] >= (int32_t)(gamma1 - p->beta) ||
                -tmp[cidx] >= (int32_t)(gamma1 - p->beta)) {
                return -2;
            }
        }
        o += (p->gamma1_log2 == 17) ? 576 : 640;
    }
    if (mld_unpack_hint(h, sig + o, p->k, p->omega) != 0) {
        return -2;
    }

    /* w' = A z - c t1 2^13 */
    {
        int32_t z_hat[MLD_LMAX][MLD_N];

        for (i = 0; i < p->l; i++) {
            for (cidx = 0; cidx < MLD_N; cidx++) {
                z_hat[i][cidx] = mld_canon(z[i][cidx]);
            }
            mld_ntt(z_hat[i]);
        }
        mld_matvec(w_approx, pk, z_hat, p->k, p->l);
    }
    mld_sample_in_ball(c, c_tilde, p->c_tilde, p->tau);
    for (i = 0; i < MLD_N; i++) {
        c_hat[i] = c[i];
    }
    mld_ntt(c_hat);

    for (i = 0; i < p->k; i++) {
        int32_t t1p[MLD_N];
        int32_t t1_hat[MLD_N];
        int32_t tmp_hat[MLD_N];

        mld_unpack_t1(t1[i], pk + 32 + i * 320);
        for (cidx = 0; cidx < MLD_N; cidx++) {
            t1p[cidx] = mld_canon(t1[i][cidx] * (1 << MLD_D));
            t1_hat[cidx] = t1p[cidx];
        }
        mld_ntt(t1_hat);
        mld_mulntt(tmp_hat, c_hat, t1_hat);
        mld_invntt(tmp_hat);
        mld_invntt(w_approx[i]);
        for (cidx = 0; cidx < MLD_N; cidx++) {
            w_approx[i][cidx] = mld_canon(w_approx[i][cidx] - tmp_hat[cidx]);
        }
    }

    /* w1' = UseHint(h, w'), then recompute the challenge. */
    {
        struct ccsha3_ctx ctx;
        uint8_t recomputed[64];

        ccshake256_init(&ctx);
        ccshake_update(&ctx, 64, mu);
        for (i = 0; i < p->k; i++) {
            uint8_t packed[192];
            size_t nbytes = MLD_N * mld_w1_bits(p->gamma2) / 8;

            for (cidx = 0; cidx < MLD_N; cidx++) {
                w1[cidx] = mld_use_hint(h[i][cidx], w_approx[i][cidx], p->gamma2);
            }
            mld_pack_w1(packed, w1, p->gamma2);
            ccshake_update(&ctx, nbytes, packed);
        }
        ccshake_final(&ctx);
        ccshake_squeeze(&ctx, p->c_tilde, recomputed);

        {
            unsigned diff = 0;

            for (i = 0; i < p->c_tilde; i++) {
                diff |= (unsigned)(recomputed[i] ^ c_tilde[i]);
            }
            return diff == 0 ? 0 : -2;
        }
    }
}

static unsigned mld_bitrev8(unsigned i)
{
    unsigned r = 0;

    for (unsigned b = 0; b < 8; b++) {
        r |= ((i >> b) & 1u) << (7 - b);
    }
    return r;
}

int ccmldsa_arith_matches(void)
{
    static int32_t a[MLD_N], b[MLD_N], ha[MLD_N], hb[MLD_N], want[MLD_N];
    int64_t power[256];
    uint32_t seed = 0x9e3779b9u;
    int same = 1;

    same &= (uint32_t)MLD_Q * MLD_QINV == 1u;
    power[0] = 1;
    for (unsigned e = 1; e < 256; e++) {
        power[e] = power[e - 1] * 1753 % MLD_Q;
    }
    for (unsigned i = 0; i < 256; i++) {
        same &= mld_zetas[i] == (int32_t)((power[mld_bitrev8(i)] << 32) % MLD_Q);
    }
    for (int64_t x = INT32_MIN; x <= INT32_MAX - (1 << 22); x += 1009) {
        same &= mld_canon((int32_t)x) == (int32_t)(((x % MLD_Q) + MLD_Q) % MLD_Q);
    }
    for (int64_t x = -3 * (int64_t)MLD_Q; x <= 3 * (int64_t)MLD_Q; x++) {
        same &= mld_canon((int32_t)x) == (int32_t)(((x % MLD_Q) + MLD_Q) % MLD_Q);
    }
    for (unsigned round = 0; round < 2000000; round++) {
        int64_t x, y, got;

        seed = seed * 1664525u + 1013904223u;
        x = (int32_t)seed;
        seed = seed * 1664525u + 1013904223u;
        y = (int64_t)(seed >> 8) % MLD_Q;
        if (round < 8) {
            x = (round & 1u) != 0 ? INT32_MAX : INT32_MIN;
            y = (round & 2u) != 0 ? MLD_Q - 1 : (round & 4u) != 0 ? 1 : 0;
        }
        got = (int64_t)mld_canon(mld_fqmul((int32_t)x, (int32_t)y)) << 32;
        same &= ((got - x * y) % MLD_Q) == 0;
    }
    for (unsigned round = 0; round < 24; round++) {
        for (unsigned i = 0; i < MLD_N; i++) {
            seed = seed * 1664525u + 1013904223u;
            a[i] = (int32_t)((round == 0 ? MLD_Q - 1 : seed >> 8) % MLD_Q);
            seed = seed * 1664525u + 1013904223u;
            b[i] = (int32_t)((round == 0 ? MLD_Q - 1 : seed >> 8) % MLD_Q);
        }
        for (unsigned i = 0; i < MLD_N; i++) {
            int64_t acc = 0;

            for (unsigned j = 0; j < MLD_N; j++) {
                const int64_t term = (int64_t)a[j] * b[(i - j) & 255u] % MLD_Q;

                acc += j <= i ? term : -term;
            }
            want[i] = (int32_t)(((acc % MLD_Q) + MLD_Q) % MLD_Q);
        }
        memcpy(ha, a, sizeof(a));
        memcpy(hb, b, sizeof(b));
        mld_ntt(ha);
        mld_ntt(hb);
        mld_mulntt(ha, ha, hb);
        mld_invntt(ha);
        same &= memcmp(ha, want, sizeof(want)) == 0;
    }
    for (int32_t r = -MLD_Q; r < 2 * MLD_Q; r++) {
        const int32_t c = ((r % MLD_Q) + MLD_Q) % MLD_Q;
        const int32_t centred = c > (MLD_Q - 1) / 2 ? c - MLD_Q : c;
        int32_t low = c % (1 << MLD_D);
        int32_t a1;
        int32_t a0;

        if (low > (1 << (MLD_D - 1))) {
            low -= 1 << MLD_D;
        }
        mld_power2round(&a1, &a0, r);
        same &= a0 == low && a1 == (c - low) / (1 << MLD_D);
        same &= mld_center(r) == centred;
        same &=
            mld_exceeds(centred, 1 << 17) == (unsigned)(centred >= 1 << 17 || -centred >= 1 << 17);
        for (unsigned set = 0; set < 2; set++) {
            const int32_t gamma2 = set == 0 ? MLD_GAMMA2_NARROW : MLD_GAMMA2_WIDE;
            int32_t want1;
            int32_t want0 = c % (2 * gamma2);

            if (want0 > gamma2) {
                want0 -= 2 * gamma2;
            }
            if (c - want0 == MLD_Q - 1) {
                want1 = 0;
                want0 -= 1;
            }
            else {
                want1 = (c - want0) / (2 * gamma2);
            }
            mld_decompose(&a1, &a0, r, (unsigned)gamma2);
            same &= a1 == want1 && a0 == want0;
        }
    }
    return same;
}
