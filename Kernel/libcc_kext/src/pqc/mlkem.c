/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ML-KEM (FIPS 203), all three parameter sets, written from the standard's
 * algorithms:
 *
 *   Algorithm 4/5   ByteEncode_d / ByteDecode_d
 *   Algorithm 6     SampleNTT (rejection sampling from the XOF stream)
 *   Algorithm 7     SamplePolyCBD_eta
 *   Algorithm 8     NTT^{-1}
 *   Algorithm 9     NTT
 *   Algorithm 10    MultiplyNTTs
 *   Algorithm 11    BaseCaseMultiply
 *   Algorithm 12    Compress_d
 *   Algorithm 13    Decompress_d
 *   Algorithm 14    K-PKE.KeyGen, 15 Encrypt, 16 Decrypt
 *   Algorithm 19    ML-KEM.KeyGen, 20 Encaps, 21 Decaps
 *
 * Coefficients are int16_t. Encodings and compression see them in [0, q);
 * between those points the transforms let them grow to a few multiples of q
 * and reduce once. Products use Montgomery reduction with R = 2^16, so the
 * zeta tables hold zeta * R mod q; `ccmlkem_arith_matches` regenerates them
 * from 17 as the standard defines and checks every reduction against plain
 * modular arithmetic. No reduction divides or branches on a coefficient.
 *
 * The one place this differs from a straight reading of the standard is that
 * the matrix A is never stored: a row is generated, multiplied into the
 * accumulator and dropped, so peak stack is a few polynomials rather than k^2
 * of them (a kernel stack cannot carry 16 KiB of matrix).
 */

#include <corecrypto/ccmlkem.h>

#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha3.h>

#define MLK_N 256
#define MLK_Q 3329

/* FIPS 203 Table 2: k, eta1, eta2, du, dv. */
struct mlk_params {
    unsigned k;
    unsigned eta1;
    unsigned eta2;
    unsigned du;
    unsigned dv;
    size_t pk_nbytes;
    size_t sk_nbytes;
    size_t ct_nbytes;
};

static const struct mlk_params mlk_table[3] = {
    /* 512 */ {2, 3, 2, 10, 4, 800, 1632, 768},
    /* 768 */ {3, 2, 2, 10, 4, 1184, 2400, 1088},
    /* 1024 */ {4, 2, 2, 11, 5, 1568, 3168, 1568},
};

static const struct mlk_params *mlk_get(enum ccmlkem_param param)
{
    unsigned i = (unsigned)param;

    if (i >= sizeof(mlk_table) / sizeof(mlk_table[0])) {
        return 0;
    }
    return &mlk_table[i];
}

size_t ccmlkem_pk_nbytes(enum ccmlkem_param param)
{
    const struct mlk_params *p = mlk_get(param);

    return p ? p->pk_nbytes : 0;
}

size_t ccmlkem_sk_nbytes(enum ccmlkem_param param)
{
    const struct mlk_params *p = mlk_get(param);

    return p ? p->sk_nbytes : 0;
}

size_t ccmlkem_ct_nbytes(enum ccmlkem_param param)
{
    const struct mlk_params *p = mlk_get(param);

    return p ? p->ct_nbytes : 0;
}

/* ---- arithmetic in Z_q -------------------------------------------------- */

#define MLK_QINV 62209u
#define MLK_R2 1353
#define MLK_INV_SCALE 1441
#define MLK_BARRETT 20159

static inline int16_t mlk_fqmul(int16_t a, int16_t b)
{
    const int32_t p = (int32_t)a * b;
    const int16_t t = (int16_t)((uint32_t)p * MLK_QINV);

    return (int16_t)((p - (int32_t)t * MLK_Q) >> 16);
}

static inline int16_t mlk_barrett(int16_t a)
{
    const int16_t t = (int16_t)(((int32_t)a * MLK_BARRETT) >> 26);

    return (int16_t)(a - t * MLK_Q);
}

static inline int16_t mlk_canon(int16_t a)
{
    int16_t r = (int16_t)(mlk_barrett(a) - MLK_Q);

    r = (int16_t)(r + ((r >> 15) & MLK_Q));
    return r;
}

/* ---- the zeta tables: 17^BitRev7(i) and 17^(2 BitRev7(i) + 1), times R ---- */

static const int16_t mlk_zetas[128] = {
    2285, 2571, 2970, 1812, 1493, 1422, 287,  202,  3158, 622,  1577, 182,  962,  2127, 1855, 1468,
    573,  2004, 264,  383,  2500, 1458, 1727, 3199, 2648, 1017, 732,  608,  1787, 411,  3124, 1758,
    1223, 652,  2777, 1015, 2036, 1491, 3047, 1785, 516,  3321, 3009, 2663, 1711, 2167, 126,  1469,
    2476, 3239, 3058, 830,  107,  1908, 3082, 2378, 2931, 961,  1821, 2604, 448,  2264, 677,  2054,
    2226, 430,  555,  843,  2078, 871,  1550, 105,  422,  587,  177,  3094, 3038, 2869, 1574, 1653,
    3083, 778,  1159, 3182, 2552, 1483, 2727, 1119, 1739, 644,  2457, 349,  418,  329,  3173, 3254,
    817,  1097, 603,  610,  1322, 2044, 1864, 384,  2114, 3193, 1218, 1994, 2455, 220,  2142, 1670,
    2144, 1799, 2051, 794,  1819, 2475, 2459, 478,  3221, 3021, 996,  991,  958,  1869, 1522, 1628,
};

static const int16_t mlk_gammas[128] = {
    2226, 1103, 430,  2899, 555,  2774, 843,  2486, 2078, 1251, 871,  2458, 1550, 1779, 105,  3224,
    422,  2907, 587,  2742, 177,  3152, 3094, 235,  3038, 291,  2869, 460,  1574, 1755, 1653, 1676,
    3083, 246,  778,  2551, 1159, 2170, 3182, 147,  2552, 777,  1483, 1846, 2727, 602,  1119, 2210,
    1739, 1590, 644,  2685, 2457, 872,  349,  2980, 418,  2911, 329,  3000, 3173, 156,  3254, 75,
    817,  2512, 1097, 2232, 603,  2726, 610,  2719, 1322, 2007, 2044, 1285, 1864, 1465, 384,  2945,
    2114, 1215, 3193, 136,  1218, 2111, 1994, 1335, 2455, 874,  220,  3109, 2142, 1187, 1670, 1659,
    2144, 1185, 1799, 1530, 2051, 1278, 794,  2535, 1819, 1510, 2475, 854,  2459, 870,  478,  2851,
    3221, 108,  3021, 308,  996,  2333, 991,  2338, 958,  2371, 1869, 1460, 1522, 1807, 1628, 1701,
};

/* ---- NTT, Algorithms 8 to 11 -------------------------------------------- */

static inline void mlk_fwd(int16_t *restrict lo, int16_t *restrict hi, int16_t zeta, unsigned len)
{
    for (unsigned j = 0; j < len; j++) {
        const int16_t t = mlk_fqmul(zeta, hi[j]);

        hi[j] = (int16_t)(lo[j] - t);
        lo[j] = (int16_t)(lo[j] + t);
    }
}

static inline void mlk_inv(int16_t *restrict lo, int16_t *restrict hi, int16_t zeta, unsigned len)
{
    for (unsigned j = 0; j < len; j++) {
        const int16_t t = lo[j];

        lo[j] = mlk_barrett((int16_t)(t + hi[j]));
        hi[j] = mlk_fqmul(zeta, (int16_t)(hi[j] - t));
    }
}

static void mlk_ntt(int16_t f[MLK_N])
{
    unsigned i = 1;

    for (unsigned len = 128; len >= 2; len >>= 1) {
        for (unsigned start = 0; start < MLK_N; start += 2 * len) {
            mlk_fwd(f + start, f + start + len, mlk_zetas[i++], len);
        }
    }
    for (unsigned c = 0; c < MLK_N; c++) {
        f[c] = mlk_canon(f[c]);
    }
}

static void mlk_invntt(int16_t f[MLK_N])
{
    unsigned i = 127;

    for (unsigned c = 0; c < MLK_N; c++) {
        f[c] = mlk_canon(f[c]);
    }
    for (unsigned len = 2; len <= 128; len <<= 1) {
        for (unsigned start = 0; start < MLK_N; start += 2 * len) {
            mlk_inv(f + start, f + start + len, mlk_zetas[i--], len);
        }
    }
    for (unsigned c = 0; c < MLK_N; c++) {
        f[c] = mlk_canon(mlk_fqmul(f[c], MLK_INV_SCALE));
    }
}

static void mlk_mulntt_acc(int16_t h[MLK_N], const int16_t f[MLK_N], const int16_t g[MLK_N])
{
    for (unsigned i = 0; i < 128; i++) {
        const int16_t a0 = f[2 * i];
        const int16_t a1 = f[2 * i + 1];
        const int16_t b0 = g[2 * i];
        const int16_t b1 = g[2 * i + 1];
        const int16_t high = mlk_fqmul(mlk_fqmul(a1, b1), mlk_gammas[i]);

        h[2 * i] = (int16_t)(h[2 * i] + mlk_fqmul(a0, b0) + high);
        h[2 * i + 1] = (int16_t)(h[2 * i + 1] + mlk_fqmul(a0, b1) + mlk_fqmul(a1, b0));
    }
}

/* ---- encoding, Algorithms 4 and 5, and Compress/Decompress 12 and 13 ----- */

static void mlk_byte_encode(uint8_t *out, const int16_t f[MLK_N], unsigned d)
{
    uint32_t acc = 0;
    unsigned bits = 0;
    size_t o = 0;
    unsigned i;

    for (i = 0; i < MLK_N; i++) {
        acc |= ((uint32_t)f[i] & ((1u << d) - 1u)) << bits;
        bits += d;
        while (bits >= 8) {
            out[o++] = (uint8_t)(acc & 0xffu);
            acc >>= 8;
            bits -= 8;
        }
    }
    if (bits != 0) {
        out[o] = (uint8_t)(acc & 0xffu);
    }
}

static void mlk_byte_decode(int16_t f[MLK_N], const uint8_t *in, unsigned d)
{
    uint32_t acc = 0;
    unsigned bits = 0;
    size_t o = 0;
    unsigned i;

    for (i = 0; i < MLK_N; i++) {
        while (bits < d) {
            acc |= (uint32_t)in[o++] << bits;
            bits += 8;
        }
        f[i] = (int16_t)(acc & ((1u << d) - 1u));
        acc >>= d;
        bits -= d;
    }
}

/*
 * Compress_d(x) = round(2^d / q * x) mod 2^d, done in integers so the rounding
 * is the standard's: (x << d) + q/2 over q, the reference's arithmetic. q is
 * odd, so q/2 is the floor.
 */
static inline int16_t mlk_compress(int16_t x, unsigned d)
{
    const uint32_t n = ((uint32_t)x << d) + (uint32_t)(MLK_Q / 2);
    uint32_t v = (uint32_t)(((uint64_t)n * 1290167u) >> 32);
    const int32_t rest = (int32_t)(n - v * (uint32_t)MLK_Q);

    v += (uint32_t)(((int32_t)(MLK_Q - 1) - rest) >> 31) & 1u;
    return (int16_t)(v & ((1u << d) - 1u));
}

static inline int16_t mlk_decompress(int16_t y, unsigned d)
{
    return (int16_t)(((uint32_t)y * (uint32_t)MLK_Q + (1u << (d - 1))) >> d);
}

/* ---- sampling, Algorithms 6 and 7 --------------------------------------- */

/*
 * PRF_eta(s, b) = SHAKE256(s || b, 64 * eta): the single-byte counter is the
 * domain, exactly as the standard writes it.
 */
static void mlk_prf(uint8_t *out, size_t outlen, const uint8_t s[32], uint8_t b)
{
    struct ccsha3_ctx ctx;

    ccshake256_init(&ctx);
    ccshake_update(&ctx, 32, s);
    ccshake_update(&ctx, 1, &b);
    ccshake_final(&ctx);
    ccshake_squeeze(&ctx, outlen, out);
    cc_clear(sizeof(ctx), &ctx);
}

static void mlk_cbd_ref(int16_t f[MLK_N], const uint8_t *b, unsigned eta)
{
    unsigned i;

    for (i = 0; i < MLK_N; i++) {
        int32_t x = 0;
        int32_t y = 0;
        unsigned j;

        for (j = 0; j < eta; j++) {
            size_t bit = 2 * (size_t)i * eta + j;

            x += (int32_t)((b[bit >> 3] >> (bit & 7u)) & 1u);
        }
        for (j = 0; j < eta; j++) {
            size_t bit = 2 * (size_t)i * eta + eta + j;

            y += (int32_t)((b[bit >> 3] >> (bit & 7u)) & 1u);
        }
        f[i] = (int16_t)(x - y);
    }
}

static void mlk_cbd(int16_t f[MLK_N], const uint8_t *b, unsigned eta)
{
    if (eta == 2) {
        for (unsigned i = 0; i < MLK_N / 8; i++) {
            const uint32_t t = (uint32_t)b[4 * i] | ((uint32_t)b[4 * i + 1] << 8) |
                               ((uint32_t)b[4 * i + 2] << 16) | ((uint32_t)b[4 * i + 3] << 24);
            const uint32_t d = (t & 0x55555555u) + ((t >> 1) & 0x55555555u);

            for (unsigned j = 0; j < 8; j++) {
                f[8 * i + j] =
                    (int16_t)((int16_t)((d >> (4 * j)) & 3u) - (int16_t)((d >> (4 * j + 2)) & 3u));
            }
        }
    }
    else {
        for (unsigned i = 0; i < MLK_N / 4; i++) {
            const uint32_t t =
                (uint32_t)b[3 * i] | ((uint32_t)b[3 * i + 1] << 8) | ((uint32_t)b[3 * i + 2] << 16);
            const uint32_t d = (t & 0x249249u) + ((t >> 1) & 0x249249u) + ((t >> 2) & 0x249249u);

            for (unsigned j = 0; j < 4; j++) {
                f[4 * i + j] =
                    (int16_t)((int16_t)((d >> (6 * j)) & 7u) - (int16_t)((d >> (6 * j + 3)) & 7u));
            }
        }
    }
}

/*
 * SampleNTT (Algorithm 6): read three bytes at a time from the SHAKE128 stream
 * and keep the two 12-bit halves that are below q. The XOF stream is squeezed a
 * rate block at a time so one call does not cost 256 squeezes.
 */
static void mlk_uniform(int16_t a[MLK_N], const uint8_t rho[32], uint8_t x, uint8_t y)
{
    struct ccsha3_ctx ctx;
    uint8_t buf[CCSHA3_MAX_RATE];
    size_t have = 0;
    size_t used = 0;
    unsigned j = 0;

    ccshake128_init(&ctx);
    ccshake_update(&ctx, 32, rho);
    ccshake_update(&ctx, 1, &x);
    ccshake_update(&ctx, 1, &y);
    ccshake_final(&ctx);

    while (j < MLK_N) {
        unsigned d1, d2;

        if (have - used < 3) {
            if (used != 0) {
                memmove(buf, buf + used, have - used);
                have -= used;
                used = 0;
            }
            ccshake_squeeze(&ctx, sizeof(buf) - have, buf + have);
            have = sizeof(buf);
        }
        d1 = (unsigned)buf[used] + 256u * ((unsigned)buf[used + 1] & 0x0fu);
        d2 = ((unsigned)buf[used + 1] >> 4) + 16u * (unsigned)buf[used + 2];
        used += 3;
        if (d1 < MLK_Q) {
            a[j++] = (int16_t)d1;
        }
        if (d2 < MLK_Q && j < MLK_N) {
            a[j++] = (int16_t)d2;
        }
    }
}

/* ---- K-PKE, Algorithms 14 to 16 ----------------------------------------- */

/*
 * The shared body of key generation and encryption: A is generated a row at a
 * time. `transposed` selects Â[i][j] = SampleNTT(rho || j || i) or the
 * transpose Â^T[i][j] = SampleNTT(rho || i || j) (Algorithm 15 uses A^T).
 */
static void mlk_gen_row(int16_t row[MLK_N], const uint8_t rho[32], unsigned i, unsigned j,
                        int transposed)
{
    if (transposed) {
        mlk_uniform(row, rho, (uint8_t)i, (uint8_t)j);
    }
    else {
        mlk_uniform(row, rho, (uint8_t)j, (uint8_t)i);
    }
}

static void mlk_matvec(int16_t out[4][MLK_N], const uint8_t rho[32], const int16_t s_hat[4][MLK_N],
                       const struct mlk_params *p, int transposed)
{
    for (unsigned i = 0; i < p->k; i++) {
        int16_t row[MLK_N];

        memset(out[i], 0, sizeof(out[i]));
        for (unsigned j = 0; j < p->k; j++) {
            mlk_gen_row(row, rho, i, j, transposed);
            mlk_mulntt_acc(out[i], row, s_hat[j]);
        }
    }
}

/* K-PKE.KeyGen (Algorithm 14). Writes ek (encapsulation key) and dk (PKE key). */
static void mlk_pke_keygen(const struct mlk_params *p, const uint8_t d[32], uint8_t *ek,
                           uint8_t *dk)
{
    uint8_t g[64];
    uint8_t dk_in[33];
    int16_t s[4][MLK_N];
    int16_t e[4][MLK_N];
    int16_t t[4][MLK_N];
    int16_t prf[64 * 3];
    unsigned i;
    unsigned c;
    uint8_t n = 0;

    memcpy(dk_in, d, 32);
    dk_in[32] = (uint8_t)p->k;
    ccsha3_digest(ccsha3_512_di(), sizeof(dk_in), dk_in, g);

    for (i = 0; i < p->k; i++) {
        mlk_prf((uint8_t *)prf, 64 * p->eta1, g + 32, n++);
        mlk_cbd(s[i], (const uint8_t *)prf, p->eta1);
    }
    for (i = 0; i < p->k; i++) {
        mlk_prf((uint8_t *)prf, 64 * p->eta1, g + 32, n++);
        mlk_cbd(e[i], (const uint8_t *)prf, p->eta1);
    }

    for (i = 0; i < p->k; i++) {
        mlk_ntt(s[i]);
        mlk_ntt(e[i]);
    }

    /* t_hat = A o s_hat + e_hat, in the NTT domain. */
    mlk_matvec(t, g, s, p, 0);
    for (i = 0; i < p->k; i++) {
        for (c = 0; c < MLK_N; c++) {
            t[i][c] = mlk_canon((int16_t)(mlk_fqmul(t[i][c], MLK_R2) + e[i][c]));
        }
        mlk_byte_encode(dk + i * 384, s[i], 12);
        mlk_byte_encode(ek + i * 384, t[i], 12);
    }
    memcpy(ek + p->k * 384, g, 32);

    cc_clear(sizeof(g), g);
    cc_clear(sizeof(dk_in), dk_in);
    cc_clear(sizeof(s), s);
    cc_clear(sizeof(e), e);
    cc_clear(sizeof(prf), prf);
}

/* K-PKE.Encrypt (Algorithm 15): c1 = Compress_du(u), c2 = Compress_dv(v). */
static void mlk_pke_encrypt(const struct mlk_params *p, const uint8_t *ek, const uint8_t m[32],
                            const uint8_t r[32], uint8_t *ct)
{
    int16_t t_hat[4][MLK_N];
    int16_t y[4][MLK_N];
    int16_t u[4][MLK_N];
    int16_t v[MLK_N];
    int16_t mu[MLK_N];
    int16_t prf[64 * 3];
    int16_t tmp[MLK_N];
    const uint8_t *rho = ek + p->k * 384;
    uint8_t n = 0;
    unsigned i;
    unsigned c;

    for (i = 0; i < p->k; i++) {
        mlk_byte_decode(t_hat[i], ek + i * 384, 12);
    }
    for (i = 0; i < p->k; i++) {
        mlk_prf((uint8_t *)prf, 64 * p->eta1, r, n++);
        mlk_cbd(y[i], (const uint8_t *)prf, p->eta1);
        mlk_ntt(y[i]);
    }

    /* u = NTT^-1(A^T o y_hat) + e1, e1 sampled in the same loop. */
    mlk_matvec(u, rho, y, p, 1);
    for (i = 0; i < p->k; i++) {
        mlk_prf((uint8_t *)prf, 64 * p->eta2, r, n++);
        mlk_cbd(tmp, (const uint8_t *)prf, p->eta2);
        mlk_invntt(u[i]);
        /* The encoding reads d bits per coefficient: compress first. */
        for (c = 0; c < MLK_N; c++) {
            u[i][c] = mlk_compress(mlk_canon((int16_t)(u[i][c] + tmp[c])), p->du);
        }
        mlk_byte_encode(ct + i * 32 * p->du, u[i], p->du);
    }

    /* v = NTT^-1(t_hat . y_hat) + e2 + Decompress_1(ByteDecode_1(m)). */
    memset(v, 0, sizeof(v));
    for (i = 0; i < p->k; i++) {
        mlk_mulntt_acc(v, t_hat[i], y[i]);
    }
    mlk_invntt(v);

    for (i = 0; i < MLK_N; i++) {
        size_t bit = i; /* ByteDecode_1: one bit per coefficient */

        mu[i] = mlk_decompress((int16_t)((m[bit >> 3] >> (bit & 7u)) & 1u), 1);
    }
    mlk_prf((uint8_t *)prf, 64 * p->eta2, r, n++);
    mlk_cbd(tmp, (const uint8_t *)prf, p->eta2);
    for (c = 0; c < MLK_N; c++) {
        v[c] = mlk_compress(mlk_canon((int16_t)(v[c] + tmp[c] + mu[c])), p->dv);
    }
    mlk_byte_encode(ct + p->k * 32 * p->du, v, p->dv);

    cc_clear(sizeof(y), y);
    cc_clear(sizeof(u), u);
    cc_clear(sizeof(v), v);
    cc_clear(sizeof(mu), mu);
    cc_clear(sizeof(prf), prf);
    cc_clear(sizeof(tmp), tmp);
}

/* K-PKE.Decrypt (Algorithm 16): m = ByteEncode_1(Compress_1(v - s_hat . u)). */
static void mlk_pke_decrypt(const struct mlk_params *p, const uint8_t *dk, const uint8_t *ct,
                            uint8_t m[32])
{
    int16_t s_hat[4][MLK_N];
    int16_t u[MLK_N];
    int16_t w[MLK_N];
    unsigned i;
    unsigned c;

    memset(w, 0, sizeof(w));
    for (i = 0; i < p->k; i++) {
        mlk_byte_decode(s_hat[i], dk + i * 384, 12);
        mlk_byte_decode(u, ct + i * 32 * p->du, p->du);
        for (c = 0; c < MLK_N; c++) {
            u[c] = mlk_decompress(u[c], p->du);
        }
        mlk_ntt(u);
        mlk_mulntt_acc(w, s_hat[i], u);
    }
    mlk_invntt(w);
    mlk_byte_decode(u, ct + p->k * 32 * p->du, p->dv);
    for (c = 0; c < MLK_N; c++) {
        u[c] = mlk_decompress(u[c], p->dv);
    }
    memset(m, 0, 32);
    for (c = 0; c < MLK_N; c++) {
        const int16_t bit = mlk_compress(mlk_canon((int16_t)(u[c] - w[c])), 1);

        m[c >> 3] |= (uint8_t)((unsigned)bit << (c & 7u));
    }

    cc_clear(sizeof(s_hat), s_hat);
    cc_clear(sizeof(u), u);
    cc_clear(sizeof(w), w);
}

/* ---- ML-KEM, Algorithms 19 to 21 ---------------------------------------- */

/*
 * mlk_h computes H(x) = SHA3-256(x), and mlk_g the pair (K, r) = G(x) =
 * SHA3-512(x), both split as the standard does.
 */
static void mlk_h(uint8_t out[32], size_t len, const void *in)
{
    ccsha3_digest(ccsha3_256_di(), len, in, out);
}

static void mlk_g(uint8_t out[64], size_t len, const void *in)
{
    ccsha3_digest(ccsha3_512_di(), len, in, out);
}

/* A mask that is all ones when the two sides differ, without a branch. */
static uint8_t mlk_ct_diff(const uint8_t *a, const uint8_t *b, size_t len)
{
    uint8_t acc = 0;
    size_t i;

    for (i = 0; i < len; i++) {
        acc |= (uint8_t)(a[i] ^ b[i]);
    }
    /* 0 -> 0x00, non-zero -> 0xff: the sign bit is set for any non-zero acc. */
    return (uint8_t)(0u - (((uint32_t)acc | (0u - (uint32_t)acc)) >> 31));
}

int ccmlkem_keygen(enum ccmlkem_param param, const uint8_t d[CCMLKEM_SEED_NBYTES],
                   const uint8_t z[CCMLKEM_SEED_NBYTES], uint8_t *pk, uint8_t *sk)
{
    const struct mlk_params *p = mlk_get(param);
    uint8_t *dk = sk;

    if (p == 0 || d == 0 || z == 0 || pk == 0 || sk == 0) {
        return -1;
    }
    /* dk = dk_PKE || ek || H(ek) || z */
    mlk_pke_keygen(p, d, dk + p->k * 384, dk);
    memcpy(pk, dk + p->k * 384, p->pk_nbytes);
    mlk_h(dk + p->k * 384 + p->pk_nbytes, p->pk_nbytes, dk + p->k * 384);
    memcpy(dk + p->k * 384 + p->pk_nbytes + 32, z, 32);
    return 0;
}

static int mlk_key_in_range(const uint8_t *pk, unsigned k)
{
    for (size_t i = 0; i < (size_t)k * 384; i += 3) {
        const unsigned lo = (unsigned)pk[i] | (((unsigned)pk[i + 1] & 0x0fu) << 8);
        const unsigned hi = ((unsigned)pk[i + 1] >> 4) | ((unsigned)pk[i + 2] << 4);

        if (lo >= MLK_Q || hi >= MLK_Q) {
            return 0;
        }
    }
    return 1;
}

int ccmlkem_encaps(enum ccmlkem_param param, const uint8_t *pk, const uint8_t m[CCMLKEM_MSG_NBYTES],
                   uint8_t *ct, uint8_t ss[CCMLKEM_SS_NBYTES])
{
    const struct mlk_params *p = mlk_get(param);
    uint8_t buf[64];
    uint8_t kr[64];

    if (p == 0 || pk == 0 || m == 0 || ct == 0 || ss == 0) {
        return -1;
    }
    if (!mlk_key_in_range(pk, p->k)) {
        return -1;
    }
    memcpy(buf, m, 32);
    mlk_h(buf + 32, p->pk_nbytes, pk);
    mlk_g(kr, sizeof(buf), buf);
    memcpy(ss, kr, 32);
    mlk_pke_encrypt(p, pk, m, kr + 32, ct);
    cc_clear(sizeof(buf), buf);
    cc_clear(sizeof(kr), kr);
    return 0;
}

int ccmlkem_decaps(enum ccmlkem_param param, const uint8_t *sk, const uint8_t *ct,
                   uint8_t ss[CCMLKEM_SS_NBYTES])
{
    const struct mlk_params *p = mlk_get(param);
    const uint8_t *dk;
    const uint8_t *ek;
    const uint8_t *h;
    const uint8_t *z;
    uint8_t buf[64];
    uint8_t kr[64];
    uint8_t ct2[1568];
    uint8_t kbar[32];
    uint8_t mask;
    size_t ctlen;
    size_t i;

    if (p == 0 || sk == 0 || ct == 0 || ss == 0) {
        return -1;
    }
    ctlen = p->ct_nbytes;
    dk = sk;
    ek = sk + p->k * 384;
    h = ek + p->pk_nbytes;
    z = h + 32;

    mlk_pke_decrypt(p, dk, ct, buf);
    memcpy(buf + 32, h, 32);
    mlk_g(kr, sizeof(buf), buf);

    /* c' = Encrypt(ek, m', r'); K_bar = J(z || c). */
    mlk_pke_encrypt(p, ek, buf, kr + 32, ct2);
    {
        struct ccsha3_ctx ctx;

        ccshake256_init(&ctx);
        ccshake_update(&ctx, 32, z);
        ccshake_update(&ctx, ctlen, ct);
        ccshake_final(&ctx);
        ccshake_squeeze(&ctx, 32, kbar);
        cc_clear(sizeof(ctx), &ctx);
    }

    /* K = K' when c == c', K_bar otherwise, selected without a branch. */
    mask = mlk_ct_diff(ct, ct2, ctlen);
    for (i = 0; i < 32; i++) {
        ss[i] = (uint8_t)((kr[i] & (uint8_t)~mask) | (kbar[i] & mask));
    }
    cc_clear(sizeof(buf), buf);
    cc_clear(sizeof(kr), kr);
    cc_clear(sizeof(ct2), ct2);
    cc_clear(sizeof(kbar), kbar);
    return 0;
}

static uint32_t mlk_plain_pow17(unsigned e)
{
    uint32_t acc = 1;

    while (e-- != 0) {
        acc = acc * 17u % MLK_Q;
    }
    return acc;
}

static unsigned mlk_bitrev7(unsigned i)
{
    unsigned r = 0;

    for (unsigned b = 0; b < 7; b++) {
        r |= ((i >> b) & 1u) << (6 - b);
    }
    return r;
}

int ccmlkem_arith_matches(void)
{
    static const unsigned widths[5] = {1, 4, 5, 10, 11};
    int16_t a[MLK_N], b[MLK_N], ha[MLK_N], hb[MLK_N], prod[MLK_N], want[MLK_N];
    uint8_t bytes[192];
    uint32_t seed = 0x2545f491u;
    int same = 1;

    same &= ((uint32_t)MLK_Q * MLK_QINV & 0xffffu) == 1u;
    for (unsigned i = 0; i < 128; i++) {
        same &= (uint32_t)mlk_zetas[i] == (mlk_plain_pow17(mlk_bitrev7(i)) << 16) % MLK_Q;
        same &= (uint32_t)mlk_gammas[i] == (mlk_plain_pow17(2 * mlk_bitrev7(i) + 1) << 16) % MLK_Q;
    }
    for (int32_t x = -32768; x <= 32767; x++) {
        same &= mlk_canon((int16_t)x) == ((x % MLK_Q) + MLK_Q) % MLK_Q;
    }
    for (int32_t x = 0; x < MLK_Q; x++) {
        for (int32_t y = -32768; y <= 32767; y += (x % 16 == 0) ? 1 : 37) {
            const int64_t got = (int64_t)mlk_canon(mlk_fqmul((int16_t)x, (int16_t)y)) << 16;
            const int64_t plain = (int64_t)x * y;

            same &= ((got - plain) % MLK_Q) == 0;
        }
        for (unsigned w = 0; w < 5; w++) {
            const unsigned d = widths[w];
            const uint32_t plain =
                ((((uint32_t)x << d) + (uint32_t)(MLK_Q / 2)) / (uint32_t)MLK_Q) & ((1u << d) - 1u);

            same &= (uint32_t)mlk_compress((int16_t)x, d) == plain;
        }
    }
    for (unsigned round = 0; round < 64; round++) {
        for (unsigned i = 0; i < sizeof(bytes); i++) {
            seed = seed * 1664525u + 1013904223u;
            bytes[i] = (uint8_t)(round == 0 ? 0xffu : seed >> 24);
        }
        for (unsigned eta = 2; eta <= 3; eta++) {
            mlk_cbd(a, bytes, eta);
            mlk_cbd_ref(b, bytes, eta);
            same &= memcmp(a, b, sizeof(a)) == 0;
        }
        for (unsigned i = 0; i < MLK_N; i++) {
            seed = seed * 1664525u + 1013904223u;
            a[i] = (int16_t)((round == 1 ? MLK_Q - 1 : seed >> 8) % MLK_Q);
            seed = seed * 1664525u + 1013904223u;
            b[i] = (int16_t)((round == 1 ? MLK_Q - 1 : seed >> 8) % MLK_Q);
        }
        for (unsigned i = 0; i < MLK_N; i++) {
            int64_t acc = 0;

            for (unsigned j = 0; j < MLK_N; j++) {
                const int64_t term = (int64_t)a[j] * b[(i - j) & 255u];

                acc += j <= i ? term : -term;
            }
            want[i] = (int16_t)(((acc % MLK_Q) + MLK_Q) % MLK_Q);
        }
        memcpy(ha, a, sizeof(a));
        memcpy(hb, b, sizeof(b));
        mlk_ntt(ha);
        mlk_ntt(hb);
        memset(prod, 0, sizeof(prod));
        mlk_mulntt_acc(prod, ha, hb);
        mlk_invntt(prod);
        same &= memcmp(prod, want, sizeof(want)) == 0;
    }
    return same;
}
