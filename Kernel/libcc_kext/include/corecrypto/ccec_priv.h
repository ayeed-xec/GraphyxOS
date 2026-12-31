/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Encodings of ccec keys, and blinding. */

#ifndef _CORECRYPTO_CCEC_PRIV_H_
#define _CORECRYPTO_CCEC_PRIV_H_

#include <corecrypto/ccec.h>

/*
 * ANSI X9.63: 4, x and y, then the private number in a private key. The size
 * functions give the curve's bits for a length, 0 for a length of no curve.
 * A private key has to have the point that belongs to its number.
 */
size_t ccec_x963_import_pub_size(size_t in_len);
size_t ccec_x963_import_priv_size(size_t in_len);
int ccec_x963_import_pub(ccec_const_cp_t cp, size_t in_len, const uint8_t *in, ccec_pub_ctx_t key);
int ccec_x963_import_priv(ccec_const_cp_t cp, size_t in_len, const uint8_t *in,
                          ccec_full_ctx_t key);
size_t ccec_x963_export_size(int full, ccec_pub_ctx_t key);
void ccec_x963_export(int full, void *out, ccec_full_ctx_t key);

/*
 * draft-jivsov-ecc-compact: x alone. The y that comes back is the smaller of
 * the two there are, so half of all keys come back negated; what is computed
 * from the x of their products, as ECDH does, is the same.
 */
size_t ccec_compact_import_pub_size(size_t in_len);
int ccec_compact_import_pub(ccec_const_cp_t cp, size_t in_len, const uint8_t *in,
                            ccec_pub_ctx_t key);
size_t ccec_compact_export_size(int full, ccec_pub_ctx_t key);
void ccec_compact_export_pub(void *out, ccec_pub_ctx_t key);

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
