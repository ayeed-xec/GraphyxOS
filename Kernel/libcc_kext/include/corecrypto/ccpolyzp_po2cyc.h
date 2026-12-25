/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <ccpolyzp_po2cyc.h>, polynomial arithmetic over Z_p[x]/(x^n + 1) with n a
 * power of two — the ring Apple's lattice layers sit on. The scope here is
 * the scalar layer (modular add/sub/mul on 64-bit moduli, Shoup precomputed
 * multiplication) and the forward/inverse negacyclic NTT with its pointwise
 * product, the pieces ML-KEM and ML-DSA carry privately today.
 *
 * A context pins the degree (4..CCPOLYZP_PO2CYC_MAX_DEGREE) and the modulus
 * (odd, below 2^62 so lazy butterflies cannot overflow); the root of unity is
 * derived by finding a generator of Z_p^* and raising it to (p-1)/n.
 */

#ifndef _CORECRYPTO_CCPOLYZP_PO2CYC_H_
#define _CORECRYPTO_CCPOLYZP_PO2CYC_H_

#include <corecrypto/cc.h>
#include <stddef.h>
#include <stdint.h>

#define CCPOLYZP_PO2CYC_MAX_DEGREE 4096u

/* Context for one (degree, modulus) ring. */
struct ccpolyzp_po2cyc_ctx {
    uint32_t degree;
    uint64_t modulus;
    uint64_t rou;     /* the principal n-th root of unity */
    uint64_t rou_inv; /* its inverse */
    uint64_t n_inv;   /* n^-1 mod modulus, for the inverse transform */
};

#define CCPOLYZP_PO2CYC_CTX_SIZE (sizeof(struct ccpolyzp_po2cyc_ctx))
#define CCPOLYZP_PO2CYC_CTX_DECL(_name_) struct ccpolyzp_po2cyc_ctx _name_

/* Scalar layer: one value each, mod a 64-bit modulus. */
uint64_t ccpolyzp_po2cyc_scalar_add_mod(uint64_t a, uint64_t b, uint64_t modulus);
uint64_t ccpolyzp_po2cyc_scalar_sub_mod(uint64_t a, uint64_t b, uint64_t modulus);
uint64_t ccpolyzp_po2cyc_scalar_mul_mod(uint64_t a, uint64_t b, uint64_t modulus);
uint64_t ccpolyzp_po2cyc_scalar_cond_sub(uint64_t a, uint64_t modulus);

/* Shoup form: precompute bar_v = floor(v * 2^64 / modulus), then multiply. */
uint64_t ccpolyzp_po2cyc_scalar_shoup(uint64_t v, uint64_t modulus);
uint64_t ccpolyzp_po2cyc_scalar_shoup_mul_mod(uint64_t a, uint64_t bar_v, uint64_t modulus);

/* Builds the context; returns -1 on a degree or modulus it cannot take. */
int ccpolyzp_po2cyc_ctx_init(struct ccpolyzp_po2cyc_ctx *ctx, uint32_t degree, uint64_t modulus);

/* In-place transforms; coefficients are words in [0, modulus). */
int ccpolyzp_po2cyc_fwd_ntt(const struct ccpolyzp_po2cyc_ctx *ctx, uint64_t *poly);
int ccpolyzp_po2cyc_inv_ntt(const struct ccpolyzp_po2cyc_ctx *ctx, uint64_t *poly);

/* The negacyclic pointwise product: c = a (X) b in the ring. All three
 * polynomials have degree words; a and b may alias c. */
int ccpolyzp_po2cyc_mul(const struct ccpolyzp_po2cyc_ctx *ctx, uint64_t *c, const uint64_t *a,
                        const uint64_t *b);

#endif /* _CORECRYPTO_CCPOLYZP_PO2CYC_H_ */
