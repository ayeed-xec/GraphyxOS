/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * XOF: Keccak-based extendable-output functions, FIPS 202 section 6.4 plus
 * the absorb/squeeze state machine Apple exposes as ccxof. SHAKE128 and
 * SHAKE256 are the two instances; the caller carries the `struct ccxof_info`
 * (the rate) and a context sized by CCXOF_CTX_SIZE.
 *
 * `ccxof_squeeze` finalizes the sponge on its first call (FIPS 202 pad10*1
 * with the SHAKE domain byte) and then produces output from the permutation
 * in rate-sized blocks; later calls continue the same stream. Once squeezing
 * has begun, absorbing is refused and `ccxof_squeezing` reports it.
 */

#ifndef _CORECRYPTO_CCXOF_H_
#define _CORECRYPTO_CCXOF_H_

#include <corecrypto/ccsha3.h>
#include <stddef.h>
#include <stdint.h>

struct ccxof_info {
    size_t rate; /* bytes absorbed (and squeezed) per permutation */
};

/* The two FIPS 202 XOF instances. */
const struct ccxof_info *ccxof_shake128_info(void);
const struct ccxof_info *ccxof_shake256_info(void);

/* The context is a Keccak sponge plus the phase flag. */
struct ccxof_ctx {
    struct ccsha3_ctx sponge;
    int squeezing;
};

#define CCXOF_CTX_SIZE(xi) (sizeof(struct ccxof_ctx))
#define CCXOF_CTX_DECL(_xi_, _name_) struct ccxof_ctx _name_
#define CCXOF_CTX_CLEAR(_xi_, _name_) cc_clear(sizeof(struct ccxof_ctx), &(_name_))

/* Starts a fresh absorb phase. */
void ccxof_init(const struct ccxof_info *xi, struct ccxof_ctx *ctx);

/* Absorbs input; refused once squeezing has begun (a no-op then). */
void ccxof_absorb(const struct ccxof_info *xi, struct ccxof_ctx *ctx, size_t in_nbytes,
                  const void *in);

/* Nonzero once the first squeeze has finalized the sponge. */
int ccxof_squeezing(const struct ccxof_info *xi, const struct ccxof_ctx *ctx);

/* Produces the next out_nbytes of output, finalizing on the first call. */
void ccxof_squeeze(const struct ccxof_info *xi, struct ccxof_ctx *ctx, size_t out_nbytes,
                   void *out);

/* One-shot convenience: absorb everything, squeeze everything. */
void ccxof(const struct ccxof_info *xi, size_t out_nbytes, void *out, size_t in_nbytes,
           const void *in);

#endif /* _CORECRYPTO_CCXOF_H_ */
