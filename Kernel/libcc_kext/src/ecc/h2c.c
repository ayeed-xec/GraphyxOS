/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Hash to curve (RFC 9380) on the curves of curve.h whose prime is 3 modulo 4.
 * What is hashed may be a password, so nothing here branches on it: the map is
 * the straight-line one of appendix F.2.
 */

#include "curve.h"

#include <corecrypto/ccdigest_priv.h>
#include <corecrypto/cch2c.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha.h>

#define MAX_DIGEST 64
#define MAX_BLOCK 128
#define MAX_DST 255
#define MAX_ELEMENT 98 /* L of P-521 */

struct cch2c_info {
    ccec_const_cp_t (*cp)(void);
    const struct ccdigest_info *(*di)(void);
    size_t element; /* L = ceil((bits of p + k) / 8) of section 5.1 */
};

const struct cch2c_info cch2c_p256_sha256_sswu_ro_info = {ccec_cp_256, ccsha256_di, 48};
const struct cch2c_info cch2c_p384_sha384_sswu_ro_info = {ccec_cp_384, ccsha384_di, 72};
const struct cch2c_info cch2c_p384_sha512_sswu_ro_info = {ccec_cp_384, ccsha512_di, 72};
const struct cch2c_info cch2c_p521_sha512_sswu_ro_info = {ccec_cp_521, ccsha512_di, 98};

/* Section 5.3.1, for a tag of up to 255 bytes: out_len bytes, at most 255 digests. */
static void expand_message(const struct ccdigest_info *di, size_t dst_len, const void *dst,
                           size_t msg_len, const void *msg, size_t out_len, uint8_t *out)
{
    static const uint8_t zeros[MAX_BLOCK];
    const size_t hash = di->output_size;
    const uint8_t dst_size = (uint8_t)dst_len;
    const uint8_t header[3] = {(uint8_t)(out_len >> 8), (uint8_t)out_len, 0};
    uint8_t first[MAX_DIGEST];
    uint8_t block[MAX_DIGEST] = {0};
    ccdigest_di_decl(di, ctx);

    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, di->block_size, zeros);
    ccdigest_update(di, ctx, msg_len, msg);
    ccdigest_update(di, ctx, sizeof(header), header);
    ccdigest_update(di, ctx, dst_len, dst);
    ccdigest_update(di, ctx, 1, &dst_size);
    ccdigest_final(di, ctx, first);
    for (uint8_t i = 1; out_len != 0; i++) {
        const size_t take = out_len < hash ? out_len : hash;

        for (size_t j = 0; j < hash; j++) {
            block[j] ^= first[j];
        }
        ccdigest_init(di, ctx);
        ccdigest_update(di, ctx, hash, block);
        ccdigest_update(di, ctx, 1, &i);
        ccdigest_update(di, ctx, dst_len, dst);
        ccdigest_update(di, ctx, 1, &dst_size);
        ccdigest_final(di, ctx, block);
        memcpy(out, block, take);
        out += take;
        out_len -= take;
    }
    ccdigest_di_clear(di, ctx);
    cc_clear(sizeof(first), first);
    cc_clear(sizeof(block), block);
}

/* `count` field elements in Montgomery form (section 5.2). */
static int hash_to_field(const struct cch2c_info *info, size_t dst_len, const void *dst,
                         size_t msg_len, const void *msg, int count, cc_unit u[2][CURVE_MAX_N])
{
    const struct ccdigest_info *di = info->di();
    cczp_const_t p = info->cp()->p;
    uint8_t uniform[2 * MAX_ELEMENT];
    uint8_t short_dst[MAX_DIGEST];
    cc_unit number[2 * CURVE_MAX_N];
    cc_unit ws[CCZP_MUL_WS(CURVE_MAX_N)];

    if (dst_len == 0 || dst == NULL || (msg == NULL && msg_len != 0)) {
        return CCERR_PARAMETER;
    }
    if (dst_len > MAX_DST) {
        ccdigest_di_decl(di, ctx);

        ccdigest_init(di, ctx);
        ccdigest_update(di, ctx, 17, "H2C-OVERSIZE-DST-");
        ccdigest_update(di, ctx, dst_len, dst);
        ccdigest_final(di, ctx, short_dst);
        ccdigest_di_clear(di, ctx);
        dst = short_dst;
        dst_len = di->output_size;
    }
    expand_message(di, dst_len, dst, msg_len, msg, (size_t)count * info->element, uniform);
    for (int i = 0; i < count; i++) {
        const cc_size n = ccn_nof_size(info->element);

        (void)ccn_read_uint(n, number, info->element, uniform + (size_t)i * info->element);
        cczp_reduce_to_mont(p, u[i], n, number, ws);
    }
    cc_clear(sizeof(uniform), uniform);
    cc_clear(sizeof(number), number);
    cc_clear(sizeof(ws), ws);
    return CCERR_OK;
}

/* What a map keeps, so that one line wipes it. */
struct map {
    cc_unit t1[CURVE_MAX_N], t2[CURVE_MAX_N], t3[CURVE_MAX_N], t4[CURVE_MAX_N];
    cc_unit t5[CURVE_MAX_N], t6[CURVE_MAX_N], y[CURVE_MAX_N], y1[CURVE_MAX_N];
    cc_unit a[CURVE_MAX_N], one[CURVE_MAX_N], zero[CURVE_MAX_N];
    cc_unit pow[CCZP_POW_WS(CURVE_MAX_N)];
};

#define ADD(_r_, _a_, _b_) cczp_add(p, _r_, _a_, _b_)
#define SUB(_r_, _a_, _b_) cczp_sub(p, _r_, _a_, _b_)
#define MUL(_r_, _a_, _b_) cczp_mul_ws(p, _r_, _a_, _b_, m->pow)
#define SQR(_r_, _a_) cczp_sqr_ws(p, _r_, _a_, m->pow)

/*
 * y = sqrt(u / v) and all ones, or y = sqrt(Z u / v) and 0 when u / v has no
 * root (appendix F.2.1.2, for p = 3 modulo 4). Uses t1 and t3.
 */
static cc_unit square_root_ratio(ccec_const_cp_t cp, cc_unit *y, const cc_unit *u, const cc_unit *v,
                                 struct map *m)
{
    const cc_size n = curve_n(cp);
    cczp_const_t p = cp->p;
    cc_unit e[CURVE_MAX_N];
    cc_unit *uv = m->a;
    cc_unit same;

    ccn_set(n, e, cczp_prime(p));
    ccn_shr(n, e, 2); /* (p - 3) / 4 */
    SQR(m->t1, v);
    MUL(uv, u, v);
    MUL(m->t1, m->t1, uv);
    cczp_pow_ws(p, m->t1, m->t1, cp->bits - 2, e, m->pow);
    MUL(m->t1, m->t1, uv);
    MUL(y, m->t1, cp->root);
    SQR(m->t3, m->t1);
    MUL(m->t3, m->t3, v);
    same = 0 - (cc_unit)(ccn_cmp(n, m->t3, u) == 0);
    ccn_select(n, y, same, m->t1, y);
    return same;
}

/* Appendix F.2 with A = -3, and the division left to the point's z. */
static void map_to_curve(ccec_const_cp_t cp, struct curve_point *r, const cc_unit *u, struct map *m)
{
    const cc_size n = curve_n(cp);
    cczp_const_t p = cp->p;
    cc_unit root, sign;

    cczp_one(p, m->one, m->pow);
    ccn_seti(n, m->zero, 0);
    SQR(m->y1, u);
    MUL(m->y1, m->y1, cp->z); /* Z u^2 */
    SQR(m->t2, m->y1);
    ADD(m->t2, m->t2, m->y1);
    ADD(m->t5, m->t2, m->one);
    MUL(m->t5, m->t5, cp->b); /* the numerator of x1 */
    SUB(m->t4, m->zero, m->t2);
    ccn_select(n, m->t4, 0 - (cc_unit)ccn_zero(n, m->t2), cp->z, m->t4);
    /* A t4, the denominator */
    ADD(m->t6, m->t4, m->t4);
    ADD(m->t4, m->t4, m->t6);
    SUB(m->t4, m->zero, m->t4);

    /* g(x1) = t2 / t6 */
    SQR(m->t2, m->t5);
    SQR(m->t6, m->t4);
    SUB(m->t2, m->t2, m->t6);
    SUB(m->t2, m->t2, m->t6);
    SUB(m->t2, m->t2, m->t6);
    MUL(m->t2, m->t2, m->t5);
    MUL(m->t6, m->t6, m->t4);
    MUL(m->t1, m->t6, cp->b);
    ADD(m->t2, m->t2, m->t1);
    root = square_root_ratio(cp, m->y, m->t2, m->t6, m);

    /* x1 when it has a y, else Z u^2 x1 and Z u^3 y */
    MUL(r->x, m->y1, m->t5);
    ccn_select(n, r->x, root, m->t5, r->x);
    MUL(m->y1, m->y1, u);
    MUL(m->y1, m->y1, m->y);
    ccn_select(n, m->y, root, m->y, m->y1);

    /* y takes the sign of u, which is the lowest bit. */
    cczp_from_mont(p, m->t1, u, m->pow);
    cczp_from_mont(p, m->t2, m->y, m->pow);
    sign = 0 - ((m->t1[0] ^ m->t2[0]) & 1);
    SUB(m->t1, m->zero, m->y);
    ccn_select(n, m->y, sign, m->t1, m->y);
    MUL(r->y, m->y, m->t4);
    ccn_set(n, r->z, m->t4);
}

/* The point of one element, or the sum of the points of two, as bytes. */
static int elements_to_curve(ccec_const_cp_t cp, uint8_t *xy, int count, cc_unit u[2][CURVE_MAX_N])
{
    struct curve_scratch scratch;
    struct curve_point point[2];
    struct map m;
    int status;

    for (int i = 0; i < count; i++) {
        map_to_curve(cp, &point[i], u[i], &m);
    }
    if (count == 2) {
        curve_add(cp, &point[0], &point[0], &point[1], &scratch);
    }
    status = curve_write_point(cp, xy, &point[0], &scratch) == 0 ? CCERR_OK : CCERR_INTERNAL;
    cc_clear(sizeof(scratch), &scratch);
    cc_clear(sizeof(point), point);
    cc_clear(sizeof(m), &m);
    return status;
}

static int hash_to_curve(const struct cch2c_info *info, size_t dst_len, const void *dst,
                         size_t msg_len, const void *msg, int count, uint8_t *xy)
{
    cc_unit u[2][CURVE_MAX_N];
    int status = hash_to_field(info, dst_len, dst, msg_len, msg, count, u);

    if (status == CCERR_OK) {
        status = elements_to_curve(info->cp(), xy, count, u);
        cc_clear(sizeof(u), u);
    }
    return status;
}

int cch2c(const struct cch2c_info *info, size_t dst_len, const void *dst, size_t msg_len,
          const void *msg, ccec_pub_ctx_t key)
{
    uint8_t xy[2 * CURVE_MAX_BYTES];
    int status;

    if (info == NULL || key == NULL) {
        return CCERR_PARAMETER;
    }
    status = hash_to_curve(info, dst_len, dst, msg_len, msg, 2, xy);
    if (status == CCERR_OK) {
        const cc_size n = curve_n(info->cp());
        const size_t bytes = curve_bytes(info->cp());

        ccec_ctx_init(info->cp(), key);
        (void)ccn_read_uint(n, ccec_ctx_x(key), bytes, xy);
        (void)ccn_read_uint(n, ccec_ctx_y(key), bytes, xy + bytes);
        cc_clear(sizeof(xy), xy);
    }
    return status;
}

/* ---- P-256 on bytes ---- */

int cch2c_p256_hash_to_field(const void *dst, size_t dst_len, const void *msg, size_t msg_len,
                             uint8_t u0[CCH2C_P256_FIELD_NBYTES],
                             uint8_t u1[CCH2C_P256_FIELD_NBYTES])
{
    cczp_const_t p = ccec_cp_256()->p;
    cc_unit ws[CCZP_MUL_WS(CURVE_MAX_N)];
    cc_unit u[2][CURVE_MAX_N];

    if (u0 == NULL || u1 == NULL || dst_len > MAX_DST ||
        hash_to_field(&cch2c_p256_sha256_sswu_ro_info, dst_len, dst, msg_len, msg, 2, u) !=
            CCERR_OK) {
        return -1;
    }
    for (int i = 0; i < 2; i++) {
        cczp_from_mont(p, u[i], u[i], ws);
        ccn_write_uint_padded(cczp_n(p), u[i], CCH2C_P256_FIELD_NBYTES, i == 0 ? u0 : u1);
    }
    cc_clear(sizeof(u), u);
    cc_clear(sizeof(ws), ws);
    return 0;
}

int cch2c_p256_map_to_curve(const uint8_t u[CCH2C_P256_FIELD_NBYTES],
                            uint8_t out[CCH2C_P256_POINT_NBYTES])
{
    ccec_const_cp_t cp = ccec_cp_256();
    cc_unit ws[CCZP_MUL_WS(CURVE_MAX_N)];
    cc_unit element[2][CURVE_MAX_N];
    int status;

    if (u == NULL || out == NULL) {
        return -1;
    }
    (void)ccn_read_uint(curve_n(cp), element[0], CCH2C_P256_FIELD_NBYTES, u);
    cczp_reduce_to_mont(cp->p, element[0], curve_n(cp), element[0], ws);
    out[0] = 4;
    status = elements_to_curve(cp, out + 1, 1, element);
    cc_clear(sizeof(element), element);
    cc_clear(sizeof(ws), ws);
    return status == CCERR_OK ? 0 : -1;
}

/* The two suites, which differ in the number of elements. */
static int p256_suite(const void *dst, size_t dst_len, const void *msg, size_t msg_len, int count,
                      uint8_t *out)
{
    if (out == NULL || dst_len > MAX_DST) {
        return -1;
    }
    out[0] = 4;
    return hash_to_curve(&cch2c_p256_sha256_sswu_ro_info, dst_len, dst, msg_len, msg, count,
                         out + 1) == CCERR_OK
               ? 0
               : -1;
}

int cch2c_p256_hash_to_curve(const void *dst, size_t dst_len, const void *msg, size_t msg_len,
                             uint8_t out[CCH2C_P256_POINT_NBYTES])
{
    return p256_suite(dst, dst_len, msg, msg_len, 2, out);
}

int cch2c_p256_encode_to_curve(const void *dst, size_t dst_len, const void *msg, size_t msg_len,
                               uint8_t out[CCH2C_P256_POINT_NBYTES])
{
    return p256_suite(dst, dst_len, msg, msg_len, 1, out);
}
