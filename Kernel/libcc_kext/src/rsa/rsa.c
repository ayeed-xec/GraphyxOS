/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA keys and the two raw operations (RFC 8017 section 5.1).
 *
 * The private operation uses the Chinese remainder theorem. A fault in one half
 * of it would give a result whose difference from the right one has a common
 * factor with the modulus (Boneh, DeMillo and Lipton, 1997), so nothing leaves
 * before it has been raised to the public exponent and compared.
 */

#include "rsa_priv.h"

#include <corecrypto/ccmem.h>

static int fits(cc_size n)
{
    return n != 0 && n <= ccn_nof(CCRSA_MAX_MODULUS_BITS);
}

/* ---- public keys -------------------------------------------------------- */

int ccrsa_set_pub(ccrsa_pub_ctx_t pubk, cc_size nm, const cc_unit *m, cc_size ne, const cc_unit *e)
{
    const cc_size n = ccn_n(nm, m);

    ne = ccn_n(ne, e);
    if (!fits(n) || n > ccrsa_ctx_n(pubk) || ne == 0 || (e[0] & 1) == 0 || (ne == 1 && e[0] == 1) ||
        ccn_cmpn(ne, e, n, m) >= 0) {
        return CCERR_PARAMETER;
    }
    ccrsa_ctx_n(pubk) = n;
    ccn_set(n, ccrsa_ctx_m(pubk), m);
    ccn_seti(n, ccrsa_ctx_e(pubk), 0);
    ccn_set(ne, ccrsa_ctx_e(pubk), e);
    return cczp_init(ccrsa_ctx_zm(pubk));
}

int ccrsa_init_pub(ccrsa_pub_ctx_t pubk, const cc_unit *m, const cc_unit *e)
{
    const cc_size n = ccrsa_ctx_n(pubk);

    return ccrsa_set_pub(pubk, n, m, n, e);
}

/* A big-endian number into n limbs. What does not fit has to be zeros. */
static int read_number(cc_size n, cc_unit *r, size_t len, const uint8_t *bytes)
{
    const size_t room = ccn_sizeof_n(n);
    uint8_t above = 0;

    if (bytes == NULL) {
        return CCERR_PARAMETER;
    }
    for (; len > room; len--) {
        above |= *bytes++;
    }
    cc_declassify(sizeof(above), &above);
    if (above != 0 || ccn_read_uint(n, r, len, bytes) != 0) {
        return CCERR_PARAMETER;
    }
    return CCERR_OK;
}

int ccrsa_make_pub(ccrsa_pub_ctx_t pubk, size_t e_nbytes, const uint8_t *e, size_t m_nbytes,
                   const uint8_t *m)
{
    cc_size room;

    if (pubk == NULL || ccrsa_ctx_n(pubk) == 0) {
        return CCERR_PARAMETER;
    }
    room = ccrsa_ctx_n(pubk) < CCZP_MAX_N ? ccrsa_ctx_n(pubk) : CCZP_MAX_N;
    {
        ccn_ws_decl(2 * room, mu);
        cc_unit *eu = mu + room;

        if (read_number(room, mu, m_nbytes, m) != CCERR_OK ||
            read_number(room, eu, e_nbytes, e) != CCERR_OK) {
            return CCERR_PARAMETER;
        }
        return ccrsa_set_pub(pubk, room, mu, room, eu);
    }
}

int ccrsa_pub_crypt(ccrsa_pub_ctx_t pubk, cc_unit *out, const cc_unit *in)
{
    const cczp_const_t zm = ccrsa_ctx_zm(pubk);
    const cc_size n = cczp_n(zm);
    int order;

    if (!fits(n)) {
        return CCERR_PARAMETER;
    }
    /* What is encrypted may be a secret; that it is below the modulus is not. */
    order = ccn_cmp(n, in, cczp_prime(zm));
    cc_declassify(sizeof(order), &order);
    if (order >= 0) {
        return CCERR_PARAMETER;
    }
    {
        ccn_ws_decl(n + CCZP_POW_VARTIME_WS(n), ws);
        cc_unit *x = ws + CCZP_POW_VARTIME_WS(n);

        cczp_to_mont(zm, x, in, ws);
        cczp_pow_vartime(zm, x, x, ccn_bitsof_n(n), ccrsa_ctx_e(pubk), ws);
        cczp_from_mont(zm, out, x, ws);
        ccn_clear(n + CCZP_POW_VARTIME_WS(n), ws);
    }
    return CCERR_OK;
}

/* ---- private keys ------------------------------------------------------- */

int ccrsa_priv_crypt(ccrsa_full_ctx_t fk, cc_unit *out, const cc_unit *in)
{
    const cczp_const_t zm = ccrsa_ctx_zm(fk);
    const cc_size n = cczp_n(zm);
    cczp_const_t zp;
    cczp_const_t zq;
    cc_size np;
    int status;

    if (!fits(n) || ccn_cmp(n, in, cczp_prime(zm)) >= 0) {
        return CCERR_PARAMETER;
    }
    zp = ccrsa_ctx_private_zp(fk);
    zq = ccrsa_ctx_private_zq(fk);
    np = cczp_n(zp);
    if (np == 0 || np > ccrsa_prime_n_(n) || 2 * np < n || cczp_n(zq) != np) {
        return CCERR_PARAMETER;
    }
    {
        const cc_size scratch =
            CCZP_POW_WS(np) > CCZP_POW_VARTIME_WS(n) ? CCZP_POW_WS(np) : CCZP_POW_VARTIME_WS(n);
        const cc_size total = scratch + 4 * np + n;
        ccn_ws_decl(total, ws);
        cc_unit *half_p = ws + scratch;
        cc_unit *half_q = half_p + np;
        cc_unit *result = half_q + np; /* 2 np limbs, which n does not exceed */
        cc_unit *again = result + 2 * np;
        cc_unit carry;

        /* x^dp mod p and x^dq mod q. */
        cczp_reduce_to_mont(zp, half_p, n, in, ws);
        cczp_pow_ws(zp, half_p, half_p, cczp_bitlen(zp), ccrsa_ctx_private_dp(fk), ws);
        cczp_from_mont(zp, half_p, half_p, ws);
        cczp_reduce_to_mont(zq, half_q, n, in, ws);
        cczp_pow_ws(zq, half_q, half_q, cczp_bitlen(zq), ccrsa_ctx_private_dq(fk), ws);
        cczp_from_mont(zq, half_q, half_q, ws);

        /* The one number below p q that agrees with both; q < p. */
        cczp_sub(zp, half_p, half_p, half_q);
        cczp_to_mont(zp, half_p, half_p, ws);
        cczp_mul_ws(zp, half_p, half_p, ccrsa_ctx_private_qinv(fk), ws);
        ccn_mul(np, result, half_p, np, cczp_prime(zq));
        carry = ccn_add(np, result, result, half_q);
        for (cc_size i = np; i < 2 * np; i++) {
            result[i] += carry;
            carry = (cc_unit)(result[i] < carry);
        }

        cczp_to_mont(zm, again, result, ws);
        cczp_pow_vartime(zm, again, again, ccn_bitsof_n(n), ccrsa_ctx_e(fk), ws);
        cczp_from_mont(zm, again, again, ws);
        status = ccn_cmp(n, again, in);
        cc_declassify(sizeof(status), &status);
        status = status == 0 ? CCERR_OK : CCERR_INTEGRITY;
        if (status == CCERR_OK) {
            ccn_set(n, out, result);
        }
        else {
            ccn_clear(n, out);
        }
        ccn_clear(total, ws);
    }
    return status;
}

/* Room of the function below beside its scratch space, in halves of h limbs. */
#define SET_PRIV_HALVES 12

int ccrsa_set_priv(ccrsa_full_ctx_t fk, cc_size h, const cc_unit *p, const cc_unit *q, cc_size ne,
                   const cc_unit *e, cc_size nd, const cc_unit *d, cc_size nm, const cc_unit *m)
{
    const cc_size room = ccrsa_ctx_n(fk);
    const cc_size scratch = 13 * h; /* the most of what is called below */
    const cc_size total = SET_PRIV_HALVES * h + scratch;
    int status = CCERR_PARAMETER;
    ccn_ws_decl(total, ws);
    cc_unit *high = ws + scratch;
    cc_unit *low = high + h;
    cc_unit *product = low + h;
    cc_unit *p1 = product + 2 * h;
    cc_unit *q1 = p1 + h;
    cc_unit *rest = q1 + h;
    cc_unit *g = rest + h;
    cc_unit *lcm = g + h;
    cc_unit *full = lcm + 2 * h;
    cc_unit p_below;
    size_t bits[4];
    int differ;
    cc_size n;
    cc_size np;
    cc_size nq;
    cczp_t zp;
    cczp_t zq;

    ne = ccn_n(ne, e);
    p_below = 0 - (cc_unit)((unsigned)ccn_cmp(h, p, q) >> 31);
    ccn_select(h, high, p_below, q, p);
    ccn_select(h, low, p_below, p, q);
    ccn_mul(h, product, high, h, low);
    /* The product is public, and so are the lengths of its factors. */
    cc_declassify(2 * h * sizeof(cc_unit), product);
    bits[0] = ccn_bitlen(h, high);
    bits[1] = ccn_bitlen(h, low);
    bits[2] = high[0] & low[0] & 1;
    bits[3] = (size_t)(ccn_cmp(h, high, low) != 0);
    cc_declassify(sizeof(bits), bits);
    n = ccn_nof(ccn_bitlen(2 * h, product));
    np = ccn_nof(bits[0]);
    nq = ccn_nof(bits[1]);
    if (!fits(n) || n > room || np > ccrsa_prime_n_(n) || ne > n || bits[1] < 2 || bits[2] == 0 ||
        bits[3] == 0 || (m != NULL && ccn_cmpn(nm, m, n, product) != 0)) {
        goto out;
    }
    status = ccrsa_set_pub(ccrsa_ctx_public(fk), n, product, ne, e);
    if (status != CCERR_OK) {
        goto out;
    }

    zp = ccrsa_ctx_private_zp(fk);
    zq = ccrsa_ctx_private_zq(fk);
    CCZP_N(zp) = np;
    CCZP_N(zq) = np;
    ccn_set(np, cczp_prime_writable(zp), high);
    ccn_set(np, cczp_prime_writable(zq), low);
    ccn_set(np, p1, high);
    ccn_set(np, q1, low);
    p1[0] ^= 1;
    q1[0] ^= 1;

    /* An exponent with a factor in p - 1 or q - 1 has no inverse. */
    status = CCERR_PARAMETER;
    if (cczp_init_ws(zp, ws) != CCERR_OK || cczp_init_ws(zq, ws) != CCERR_OK) {
        goto out;
    }
    ccn_divmod(ne, NULL, e, np, rest, p1, ws);
    if (ccn_invmod(np, ccrsa_ctx_private_dp(fk), rest, p1, ws) != CCERR_OK) {
        goto out;
    }
    ccn_seti(np, rest, 0);
    ccn_divmod(ne, NULL, e, nq, rest, q1, ws);
    if (ccn_invmod(np, ccrsa_ctx_private_dq(fk), rest, q1, ws) != CCERR_OK ||
        ccn_invmod(np, ccrsa_ctx_private_qinv(fk), low, high, ws) != CCERR_OK) {
        goto out;
    }

    if (d != NULL) {
        /* Any d that undoes e will do, and stays as it was given. */
        ccn_divmod(nd, NULL, d, np, rest, p1, ws);
        differ = ccn_cmp(np, rest, ccrsa_ctx_private_dp(fk));
        ccn_seti(np, rest, 0);
        ccn_divmod(nd, NULL, d, nq, rest, q1, ws);
        differ |= ccn_cmp(np, rest, ccrsa_ctx_private_dq(fk));
        differ |= ccn_cmpn(nd, d, n, product) >= 0;
        cc_declassify(sizeof(differ), &differ);
        if (differ != 0) {
            goto out;
        }
        ccn_seti(n, ccrsa_ctx_d(fk), 0);
        ccn_set(nd < n ? nd : n, ccrsa_ctx_d(fk), d);
    }
    else {
        /* e^-1 mod lcm(p - 1, q - 1). */
        ccn_gcd(np, g, p1, q1, ws);
        ccn_mul(np, full, p1, np, q1);
        ccn_div_slow(2 * np, lcm, full, np, g, ws);
        ccn_seti(n, full, 0);
        ccn_set(ne, full, e);
        bits[0] = ccn_bitlen(n, lcm);
        differ = ccn_cmpn(ne, e, n, lcm);
        cc_declassify(sizeof(bits[0]), &bits[0]);
        cc_declassify(sizeof(differ), &differ);
        if (differ >= 0) {
            ccn_seti(n, full, 0);
            ccn_divmod(ne, NULL, e, ccn_nof(bits[0]), full, lcm, ws);
        }
        if (ccn_invmod(n, ccrsa_ctx_d(fk), full, lcm, ws) != CCERR_OK) {
            goto out;
        }
    }
    status = CCERR_OK;

out:
    ccn_clear(total, ws);
    if (status != CCERR_OK) {
        cc_clear(ccrsa_full_ctx_size(ccn_sizeof_n(room)), fk);
        ccrsa_ctx_n(fk) = room;
    }
    return status;
}

/* Whether both factors look prime. Nothing else tells of a damaged one when the
   modulus is made of them. */
static int primes_are_prime(ccrsa_full_ctx_t fk)
{
    const cc_size n = cczp_n(ccrsa_ctx_private_zp(fk));
    int good = 1;
    ccn_ws_decl(CCPRIME_TEST_WS(n), ws);

    for (int i = 0; i < 2 && good; i++) {
        cczp_const_t prime = i == 0 ? ccrsa_ctx_private_zp(fk) : ccrsa_ctx_private_zq(fk);

        good = ccprime_trial_division(n, cczp_prime(prime)) != 0 &&
               ccprime_fixed_bases(prime, 1, ws) != 0;
    }
    ccn_clear(CCPRIME_TEST_WS(n), ws);
    return good;
}

int ccrsa_make_priv(ccrsa_full_ctx_t fk, size_t e_nbytes, const uint8_t *e, size_t p_nbytes,
                    const uint8_t *p, size_t q_nbytes, const uint8_t *q)
{
    cc_size room;
    cc_size h;
    int status = CCERR_PARAMETER;

    if (fk == NULL || !fits(ccrsa_ctx_n(fk))) {
        return CCERR_PARAMETER;
    }
    room = ccrsa_ctx_n(fk);
    h = ccrsa_prime_n_(room);
    {
        const cc_size total = room + 2 * h;
        ccn_ws_decl(total, ws);
        cc_unit *eu = ws;
        cc_unit *pu = eu + room;
        cc_unit *qu = pu + h;

        if (read_number(room, eu, e_nbytes, e) == CCERR_OK &&
            read_number(h, pu, p_nbytes, p) == CCERR_OK &&
            read_number(h, qu, q_nbytes, q) == CCERR_OK) {
            status = ccrsa_set_priv(fk, h, pu, qu, room, eu, 0, NULL, 0, NULL);
            if (status == CCERR_OK && !primes_are_prime(fk)) {
                cc_clear(ccrsa_full_ctx_size(ccn_sizeof_n(room)), fk);
                ccrsa_ctx_n(fk) = room;
                status = CCERR_PARAMETER;
            }
        }
        ccn_clear(total, ws);
    }
    return status;
}

/*
 * The primes from e and d (SP 800-56B appendix C): e d - 1 = 2^s r is a multiple
 * of every order modulo m, so among g^r, g^2r, g^4r, ... the last one before 1
 * is a square root of 1. For half of all g it is neither 1 nor -1, and then its
 * distance from 1 has exactly one of the primes in common with m.
 */
#define RECOVER_TRIES 128

static int find_primes(cczp_const_t zm, cc_size nk, cc_unit *k, cc_unit *p, struct ccrng_state *rng,
                       cc_unit *ws)
{
    const cc_size n = cczp_n(zm);
    cc_unit *one = ws;
    cc_unit *minus_one = ws + n;
    cc_unit *x = ws + 2 * n;
    cc_unit *next = ws + 3 * n;
    cc_unit *root = ws + 4 * n;
    cc_unit *scratch = ws + 5 * n;
    size_t squarings;
    size_t twos;
    cc_unit unusable;

    k[0] ^= 1; /* e d is odd */
    unusable = (k[0] & 1) | (cc_unit)ccn_zero(nk, k);
    cc_declassify(sizeof(unusable), &unusable);
    if (unusable != 0) {
        return CCERR_PARAMETER;
    }
    twos = ccn_trailing_zeros(nk, k);
    ccn_shr(nk, k, twos);
    /* How often 2 divides e d - 1 shows only from 128 on. */
    squarings = twos > 128 ? twos : 128;
    cc_declassify(sizeof(squarings), &squarings);
    cczp_one(zm, one, scratch);
    (void)ccn_sub(n, minus_one, cczp_prime(zm), one);
    for (int i = 0; i < RECOVER_TRIES; i++) {
        cc_unit found = 0;
        int status = ccn_random_below(n, x, cczp_prime(zm), rng);

        if (status != CCERR_OK) {
            return status;
        }
        cczp_pow_ws(zm, x, x, ccn_bitsof_n(nk), k, scratch);
        ccn_seti(n, root, 0);
        for (size_t j = 0; j < squarings; j++) {
            cc_unit hit;

            cczp_sqr_ws(zm, next, x, scratch);
            hit = 0 - (cc_unit)(ccn_cmp(n, next, one) == 0);
            hit &= 0 - (cc_unit)(ccn_cmp(n, x, one) != 0);
            hit &= 0 - (cc_unit)(ccn_cmp(n, x, minus_one) != 0);
            hit &= ~found;
            ccn_select(n, root, hit, x, root);
            found |= hit;
            ccn_set(n, x, next);
        }
        cc_declassify(sizeof(found), &found);
        if (found != 0) {
            cczp_from_mont(zm, root, root, scratch);
            /* Not 1, and not 0 since its square is 1: neither is the difference. */
            for (cc_size at = 0, borrow = 1; at < n; at++) {
                const cc_unit limb = root[at];

                root[at] = limb - borrow;
                borrow = (cc_unit)(limb < borrow);
            }
            ccn_gcd(n, p, root, cczp_prime(zm), scratch);
            return CCERR_OK;
        }
        /* e d - 1 is a multiple of the order of every x, so the last square is 1.
           If it is not, d is of another key, and every further try would only take
           time: at 8192 bits half a minute for a file that is refused anyway. Of a
           small modulus x may have a factor, and then another x is needed. */
        if (cczp_bitlen(zm) >= 256) {
            cc_unit other = (cc_unit)(ccn_cmp(n, x, one) != 0);

            cc_declassify(sizeof(other), &other);
            if (other != 0) {
                return CCERR_PARAMETER;
            }
        }
    }
    return CCERR_PARAMETER;
}

/* p and q, each `room` long, of the modulus m that fk has already and of e, d.
   What this takes is given back before the key is made of them. */
static int recover_primes(ccrsa_full_ctx_t fk, cc_size room, const cc_unit *m, const cc_unit *e,
                          const cc_unit *d, cc_unit *p, cc_unit *q, struct ccrng_state *rng)
{
    const cc_size n = ccrsa_ctx_n(fk);
    /* e d; and the functions called. */
    const cc_size scratch = 5 * room + CCZP_POW_WS(room);
    ccn_ws_decl(2 * room + scratch, ws);
    cc_unit *k = ws + scratch;
    int status;

    ccn_mul(room, k, e, room, d);
    status = find_primes(ccrsa_ctx_zm(fk), 2 * room, k, p, rng, ws);
    if (status == CCERR_OK) {
        const cc_size h = ccrsa_prime_n_(room);
        size_t bits[2] = {ccn_bitlen(n, p), 0};

        /* Both are zero above their own limbs. */
        ccn_seti(room - n, p + n, 0);
        ccn_seti(room, q, 0);
        cc_declassify(sizeof(bits), bits);
        ccn_divmod(n, q, m, ccn_nof(bits[0]), NULL, p, ws);
        bits[1] = ccn_bitlen(room, q);
        cc_declassify(sizeof(bits), bits);
        if (h > room || ccn_nof(bits[0]) > h || ccn_nof(bits[1]) > h) {
            status = CCERR_PARAMETER;
        }
    }
    ccn_clear(2 * room + scratch, ws);
    return status;
}

int ccrsa_recover_priv(ccrsa_full_ctx_t fk, size_t m_nbytes, const uint8_t *m, size_t e_nbytes,
                       const uint8_t *e, size_t d_nbytes, const uint8_t *d, struct ccrng_state *rng)
{
    const cc_size given = fk == NULL ? 0 : ccrsa_ctx_n(fk);
    cc_size room;
    int status;

    if (!fits(given) || m == NULL) {
        return CCERR_PARAMETER;
    }
    /* The work is for the modulus there is, not for the room. */
    while (m_nbytes != 0 && m[0] == 0) {
        m++;
        m_nbytes--;
    }
    room = ccn_nof_size(m_nbytes);
    if (room == 0 || room > given) {
        return CCERR_PARAMETER;
    }
    ccrsa_ctx_n(fk) = room;
    {
        ccn_ws_decl(5 * room, ws);
        cc_unit *mu = ws;
        cc_unit *eu = mu + room;
        cc_unit *du = eu + room;
        cc_unit *p = du + room;
        cc_unit *q = p + room;

        status = CCERR_PARAMETER;
        if (read_number(room, mu, m_nbytes, m) == CCERR_OK &&
            read_number(room, eu, e_nbytes, e) == CCERR_OK &&
            read_number(room, du, d_nbytes, d) == CCERR_OK) {
            status = ccrsa_set_pub(ccrsa_ctx_public(fk), room, mu, room, eu);
        }
        if (status == CCERR_OK) {
            status = recover_primes(fk, room, mu, eu, du, p, q, rng);
            ccrsa_ctx_n(fk) = room;
        }
        if (status == CCERR_OK) {
            status = ccrsa_set_priv(fk, ccrsa_prime_n_(room), p, q, room, eu, room, du, room, mu);
        }
        ccn_clear(5 * room, ws);
    }
    if (status != CCERR_OK) {
        cc_clear(ccrsa_full_ctx_size(ccn_sizeof_n(given)), fk);
        ccrsa_ctx_n(fk) = given;
    }
    return status;
}

/* ---- the numbers of a key ----------------------------------------------- */

static int write_number(cc_size n, const cc_unit *s, uint8_t *out, size_t *len)
{
    size_t size = ccn_write_uint_size(n, s);

    cc_declassify(sizeof(size), &size);
    if (out == NULL || len == NULL || *len < size) {
        return CCERR_PARAMETER;
    }
    ccn_write_uint(n, s, size, out);
    *len = size;
    return CCERR_OK;
}

int ccrsa_get_pubkey_components(ccrsa_pub_ctx_t pubk, uint8_t *modulus, size_t *modulus_len,
                                uint8_t *exponent, size_t *exponent_len)
{
    const cc_size n = ccrsa_ctx_n(pubk);

    if (write_number(n, ccrsa_ctx_m(pubk), modulus, modulus_len) != CCERR_OK) {
        return CCERR_PARAMETER;
    }
    return write_number(n, ccrsa_ctx_e(pubk), exponent, exponent_len);
}

int ccrsa_get_fullkey_components(ccrsa_full_ctx_t fk, uint8_t *modulus, size_t *modulus_len,
                                 uint8_t *exponent, size_t *exponent_len, uint8_t *p, size_t *p_len,
                                 uint8_t *q, size_t *q_len)
{
    const cc_size n = ccrsa_ctx_n(fk);
    const cczp_const_t zp = ccrsa_ctx_private_zp(fk);
    const cczp_const_t zq = ccrsa_ctx_private_zq(fk);

    if (write_number(n, ccrsa_ctx_m(fk), modulus, modulus_len) != CCERR_OK ||
        write_number(n, ccrsa_ctx_d(fk), exponent, exponent_len) != CCERR_OK ||
        write_number(cczp_n(zp), cczp_prime(zp), p, p_len) != CCERR_OK) {
        return CCERR_PARAMETER;
    }
    return write_number(cczp_n(zq), cczp_prime(zq), q, q_len);
}
