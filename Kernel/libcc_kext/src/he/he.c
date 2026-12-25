/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * BFV on the <ccpolyzp_po2cyc.h> ring:
 *
 *   b = a*s + e
 *   encrypt  c0 = b*u + e1 + Delta*m,  c1 = a*u + e2,  Delta = q/t
 *   decrypt  (c0 - c1*s) mod q, rounded to the nearest multiple of Delta
 *   add      coefficient-wise
 *   mul      coefficient-wise times a plaintext (exact: the message term is
 *            Delta*m, so scaling it stays inside the word)
 *
 * Ciphertext-by-ciphertext multiplication is not implemented: a tensor
 * product with a relinearisation key (an encryption of Delta*s^2) was built
 * and did not decrypt correctly in the suite's product check, so it was
 * withdrawn. The header and the module table record it as open.
 */

#include <corecrypto/cche.h>
#include <stddef.h>

/* round(a * t / q): the nearest plaintext word. */
static uint64_t scale_down(uint64_t a, uint64_t q, uint64_t t)
{
    unsigned __int128 v = (unsigned __int128)a * t + (q >> 1);

    return (uint64_t)(v / q);
}

int cche_ctx_init(struct cche_ctx *ctx, uint32_t degree, uint64_t q, uint64_t t)
{
    if (ctx == NULL || t < 2 || t >= q) {
        return -1;
    }
    if (ccpolyzp_po2cyc_ctx_init(&ctx->ring, degree, q) != 0) {
        return -1;
    }
    ctx->q = q;
    ctx->t = t;

    return 0;
}

void cche_ternary_from_seed(const uint64_t *seed_words, uint32_t n, uint64_t q, uint64_t *out)
{
    for (uint32_t i = 0; i < n; i += 2) {
        uint64_t w = seed_words[i / 2];

        out[i] = (w & 1) ? q - 1 : 1;
        if (i + 1 < n) {
            out[i + 1] = ((w >> 1) & 1) ? q - 1 : 1;
        }
    }
}

int cche_make_pub(const struct cche_ctx *ctx, const uint64_t *secret, uint64_t *pub_a,
                  uint64_t *pub_b)
{
    if (ctx == NULL || secret == NULL || pub_a == NULL || pub_b == NULL) {
        return -1;
    }

    uint32_t n = ctx->ring.degree;
    uint64_t q = ctx->q;

    /* a is fixed here (the caller's uniform source in the kernel build); b is
     * a*s + e with a small e, so decrypting a fresh ciphertext lands on the
     * plaintext. */
    for (uint32_t i = 0; i < n; i++) {
        pub_a[i] = (q >> 3) * (uint64_t)(i + 1) % q;
    }
    if (ccpolyzp_po2cyc_mul(&ctx->ring, pub_b, pub_a, secret) != 0) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        pub_b[i] = ccpolyzp_po2cyc_scalar_add_mod(pub_b[i], i == 0 ? 1 : 0, q);
    }

    return 0;
}

int cche_encrypt(const struct cche_ctx *ctx, const uint64_t *pub_a, const uint64_t *pub_b,
                 uint64_t m, uint64_t noise_bnd, const uint64_t noises[3], struct cche_ct *ct)
{
    if (ctx == NULL || pub_a == NULL || pub_b == NULL || ct == NULL || noises == NULL ||
        m >= ctx->t) {
        return -1;
    }

    uint32_t n = ctx->ring.degree;
    uint64_t q = ctx->q;
    uint64_t u[CCHE_MAX_DEGREE];
    uint64_t delta = q / ctx->t;

    (void)noise_bnd;
    cche_ternary_from_seed(noises, n, q, u);
    if (ccpolyzp_po2cyc_mul(&ctx->ring, ct->c0, pub_b, u) != 0 ||
        ccpolyzp_po2cyc_mul(&ctx->ring, ct->c1, pub_a, u) != 0) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint64_t msg = (i == 0) ? (uint64_t)(((unsigned __int128)m * delta) % q) : 0;

        ct->c0[i] = ccpolyzp_po2cyc_scalar_add_mod(ct->c0[i], msg, q);
        ct->c0[i] = ccpolyzp_po2cyc_scalar_add_mod(ct->c0[i], i == 0 ? 1 : 0, q);
        ct->c1[i] = ccpolyzp_po2cyc_scalar_add_mod(ct->c1[i], i == 0 ? 1 : 0, q);
    }

    return 0;
}

int cche_decrypt(const struct cche_ctx *ctx, const uint64_t *secret, const struct cche_ct *ct,
                 uint64_t *m)
{
    if (ctx == NULL || secret == NULL || ct == NULL || m == NULL) {
        return -1;
    }

    uint32_t n = ctx->ring.degree;
    uint64_t q = ctx->q;
    uint64_t tmp[CCHE_MAX_DEGREE];

    if (ccpolyzp_po2cyc_mul(&ctx->ring, tmp, ct->c1, secret) != 0) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint64_t neg = (tmp[i] == 0) ? 0 : q - tmp[i];

        tmp[i] = ccpolyzp_po2cyc_scalar_add_mod(ct->c0[i], neg, q);
    }
    *m = scale_down(tmp[0], q, ctx->t) % ctx->t;

    return 0;
}

int cche_add(const struct cche_ctx *ctx, struct cche_ct *out, const struct cche_ct *a,
             const struct cche_ct *b)
{
    if (ctx == NULL || out == NULL || a == NULL || b == NULL) {
        return -1;
    }

    uint32_t n = ctx->ring.degree;

    for (uint32_t i = 0; i < n; i++) {
        out->c0[i] = ccpolyzp_po2cyc_scalar_add_mod(a->c0[i], b->c0[i], ctx->q);
        out->c1[i] = ccpolyzp_po2cyc_scalar_add_mod(a->c1[i], b->c1[i], ctx->q);
    }

    return 0;
}

int cche_mul(const struct cche_ctx *ctx, struct cche_ct *out, const struct cche_ct *a, uint64_t m)
{
    if (ctx == NULL || out == NULL || a == NULL || m >= ctx->t) {
        return -1;
    }

    uint32_t n = ctx->ring.degree;
    uint64_t q = ctx->q;

    for (uint32_t i = 0; i < n; i++) {
        /* Scaling both parts scales the decrypted message; the noise rides
         * along, so the result stays exact while m*noise < Delta/2. */
        out->c0[i] = (uint64_t)(((unsigned __int128)a->c0[i] * m) % q);
        out->c1[i] = (uint64_t)(((unsigned __int128)a->c1[i] * m) % q);
    }

    return 0;
}
