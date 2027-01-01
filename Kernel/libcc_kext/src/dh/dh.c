/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Diffie-Hellman over the number engine (SP 800-56A 5.6.1.1 and 5.7.1.1). */

#include "../ccn/ccn_priv.h"

#include <corecrypto/ccdh.h>

#define RANDOM_TRIES 128

/* Behind the prime and its R^2. */
static const cc_unit *generator(ccdh_const_gp_t gp)
{
    return cczp_r2(&gp->zp) + ccdh_gp_n(gp);
}

/* All ones when 2 <= y <= p - 2. */
static cc_unit in_range(ccdh_const_gp_t gp, const cc_unit *y, cc_unit *ws)
{
    const cc_size n = ccdh_gp_n(gp);
    cc_unit *bound = ws;
    cc_unit good;

    ccn_seti(n, bound, 1);
    good = 0 - (cc_unit)(ccn_cmp(n, y, bound) > 0);
    ccn_set(n, bound, ccdh_gp_prime(gp));
    bound[0] ^= 1; /* p - 1 */
    return good & (0 - (cc_unit)(ccn_cmp(n, y, bound) < 0));
}

int ccdh_generate_key(ccdh_const_gp_t gp, struct ccrng_state *rng, ccdh_full_ctx_t key)
{
    cc_size n;
    cc_size nx;
    int status;

    if (gp == NULL || key == NULL) {
        return CCERR_PARAMETER;
    }
    n = ccdh_gp_n(gp);
    nx = ccn_nof(gp->exponent_bits);
    key->gp = gp;
    {
        ccn_ws_decl(CCZP_POW_WS(n), ws);
        cc_unit *x = ccdh_ctx_x(key);
        cc_unit *y = ccdh_ctx_y(key);

        ccn_seti(n, x, 0);
        for (int i = 0;; i++) {
            cc_unit good;

            status =
                i == RANDOM_TRIES ? CCERR_INTERNAL : ccn_random_bits(gp->exponent_bits, x, rng);
            if (status != CCERR_OK) {
                break;
            }
            /* 0 and 1 are no secrets; a generator that works never gives them. */
            good = (cc_unit)(ccn_bitlen(nx, x) > 1);
            cc_declassify(sizeof(good), &good);
            if (good != 0) {
                break;
            }
        }
        if (status == CCERR_OK) {
            cczp_pow_ws(&gp->zp, y, generator(gp), gp->exponent_bits, x, ws);
            cczp_from_mont(&gp->zp, y, y, ws);
        }
        else {
            ccn_clear(2 * n, y);
        }
        ccn_clear(CCZP_POW_WS(n), ws);
    }
    return status;
}

size_t ccdh_export_pub_size(ccdh_pub_ctx_t key)
{
    return CC_BITLEN_TO_BYTELEN(ccdh_gp_prime_bitlen(ccdh_ctx_gp(key)));
}

void ccdh_export_pub(ccdh_pub_ctx_t key, void *out)
{
    ccn_write_uint(ccdh_ctx_n(key), ccdh_ctx_y(key), ccdh_export_pub_size(key), out);
}

int ccdh_import_pub(ccdh_const_gp_t gp, size_t in_len, const uint8_t *in, ccdh_pub_ctx_t key)
{
    cc_size n;
    int bad;

    if (gp == NULL || key == NULL || in == NULL) {
        return CCERR_PARAMETER;
    }
    n = ccdh_gp_n(gp);
    while (in_len > ccn_sizeof_n(n) && in[0] == 0) {
        in++;
        in_len--;
    }
    key->gp = gp;
    bad = ccn_read_uint(n, ccdh_ctx_y(key), in_len, in) != 0;
    if (!bad) {
        ccn_ws_decl(n, bound);

        bad = in_range(gp, ccdh_ctx_y(key), bound) == 0;
    }
    if (bad) {
        ccn_clear(n, ccdh_ctx_y(key));
        return CCERR_PARAMETER;
    }
    return CCERR_OK;
}

int ccdh_compute_shared_secret(ccdh_full_ctx_t private_key, ccdh_pub_ctx_t public_key,
                               size_t *out_len, uint8_t *out, CC_UNUSED struct ccrng_state *rng)
{
    ccdh_const_gp_t gp;
    cc_size n;
    int status = CCERR_PARAMETER;

    if (private_key == NULL || public_key == NULL || out_len == NULL || out == NULL ||
        ccdh_ctx_gp(private_key) == NULL || ccdh_ctx_gp(private_key) != ccdh_ctx_gp(public_key)) {
        return CCERR_PARAMETER;
    }
    gp = ccdh_ctx_gp(private_key);
    n = ccdh_gp_n(gp);
    {
        ccn_ws_decl(n + CCZP_POW_WS(n), ws);
        cc_unit *z = ws + CCZP_POW_WS(n);

        if (in_range(gp, ccdh_ctx_y(public_key), ws) != 0) {
            cc_unit good;
            size_t size;

            cczp_to_mont(&gp->zp, z, ccdh_ctx_y(public_key), ws);
            cczp_pow_ws(&gp->zp, z, z, gp->exponent_bits, ccdh_ctx_x(private_key), ws);
            cczp_from_mont(&gp->zp, z, z, ws);
            /* 1 is what a private key that was never made gives. */
            good = in_range(gp, z, ws);
            size = ccn_write_uint_size(n, z);
            cc_declassify(sizeof(good), &good);
            cc_declassify(sizeof(size), &size);
            if (good != 0 && size <= *out_len) {
                ccn_write_uint(n, z, size, out);
                *out_len = size;
                status = CCERR_OK;
            }
        }
        ccn_clear(n + CCZP_POW_WS(n), ws);
    }
    return status;
}
