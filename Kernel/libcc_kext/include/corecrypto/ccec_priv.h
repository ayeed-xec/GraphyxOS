/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Blinding of ccec keys. */

#ifndef _CORECRYPTO_CCEC_PRIV_H_
#define _CORECRYPTO_CCEC_PRIV_H_

#include <corecrypto/ccec.h>

/*
 * Blinding: a random number k and its inverse modulo the order, each as a full
 * key, and [k] key, which the inverse turns back into the key.
 */
int ccec_generate_blinding_keys(ccec_const_cp_t cp, struct ccrng_state *rng, ccec_full_ctx_t blind,
                                ccec_full_ctx_t unblind);
int ccec_blind(struct ccrng_state *rng, ccec_full_ctx_t blind, ccec_pub_ctx_t key,
               ccec_pub_ctx_t blinded);
int ccec_unblind(struct ccrng_state *rng, ccec_full_ctx_t unblind, ccec_pub_ctx_t key,
                 ccec_pub_ctx_t unblinded);

#endif /* _CORECRYPTO_CCEC_PRIV_H_ */
