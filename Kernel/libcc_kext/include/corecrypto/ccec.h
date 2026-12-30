/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Keys, ECDSA and ECDH on the NIST curves P-192, P-224, P-256, P-384 and P-521
 * (FIPS 186-5, SP 800-56A, SP 800-186).
 *
 * A key is a context of ccec_pub_ctx_size() or ccec_full_ctx_size() bytes, for
 * a curve of ccec_ccn_size() bytes: the curve, x and y of the public point, and
 * in a full one the private number after them, each of ccec_cp_n() limbs.
 *
 * Functions return CCERR_OK or an error. Lengths go in as the room there is and
 * come back as what was written; when the room is too small they come back as
 * what it takes, with CCERR_BUFFER_TOO_SMALL and nothing written.
 */

#ifndef _CORECRYPTO_CCEC_H_
#define _CORECRYPTO_CCEC_H_

#include <corecrypto/cc.h>
#include <corecrypto/cc_priv.h>
#include <corecrypto/ccn.h>
#include <corecrypto/ccrng.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef const struct ccec_cp *ccec_const_cp_t;

ccec_const_cp_t ccec_cp_192(void);
ccec_const_cp_t ccec_cp_224(void);
ccec_const_cp_t ccec_cp_256(void);
ccec_const_cp_t ccec_cp_384(void);
ccec_const_cp_t ccec_cp_521(void);

/* The curve of a size in bits, NULL for any other size. */
ccec_const_cp_t ccec_get_cp(size_t nbits);
bool ccec_keysize_is_supported(size_t nbits);

cc_size ccec_cp_n(ccec_const_cp_t cp);
size_t ccec_cp_prime_bitlen(ccec_const_cp_t cp);
size_t ccec_cp_order_bitlen(ccec_const_cp_t cp);
size_t ccec_cp_prime_size(ccec_const_cp_t cp); /* bytes of a coordinate */

struct ccec_pub_ctx {
    ccec_const_cp_t cp;
    cc_unit xy[];
};
struct ccec_full_ctx {
    ccec_const_cp_t cp;
    cc_unit xy[]; /* and k */
};
typedef struct ccec_pub_ctx *ccec_pub_ctx_t;
typedef struct ccec_full_ctx *ccec_full_ctx_t;

#define ccec_ccn_size(_cp_) ccn_sizeof_n(ccec_cp_n(_cp_))
#define ccec_pub_ctx_size(_size_) (sizeof(struct ccec_pub_ctx) + 2 * ccn_sizeof_size(_size_))
#define ccec_full_ctx_size(_size_) (sizeof(struct ccec_full_ctx) + 3 * ccn_sizeof_size(_size_))
#define ccec_pub_ctx_decl_cp(_cp_, _name_)                                                         \
    cc_ctx_decl_vla(struct ccec_pub_ctx, ccec_pub_ctx_size(ccec_ccn_size(_cp_)), _name_)
#define ccec_full_ctx_decl_cp(_cp_, _name_)                                                        \
    cc_ctx_decl_vla(struct ccec_full_ctx, ccec_full_ctx_size(ccec_ccn_size(_cp_)), _name_)

/* These take either context, as long as it has the field. */
#define ccec_ctx_cp(_ctx_) ((_ctx_)->cp)
#define ccec_ctx_n(_ctx_) ccec_cp_n(ccec_ctx_cp(_ctx_))
#define ccec_ctx_x(_ctx_) ((_ctx_)->xy)
#define ccec_ctx_y(_ctx_) ((_ctx_)->xy + ccec_ctx_n(_ctx_))
#define ccec_ctx_k(_full_) ((_full_)->xy + 2 * ccec_ctx_n(_full_))
#define ccec_ctx_public(_full_) ((ccec_pub_ctx_t)(void *)(_full_))

static inline void ccec_ctx_init(ccec_const_cp_t cp, ccec_pub_ctx_t key)
{
    key->cp = cp;
}

/* A new key pair (FIPS 186-5 A.2.2). One that cannot be made leaves no private
   number behind. */
int ccec_generate_key(ccec_const_cp_t cp, struct ccrng_state *rng, ccec_full_ctx_t key);

/*
 * The numbers of a key, big-endian and as long as the curve's coordinates.
 * *nbits is the size of the curve.
 */
int ccec_get_pubkey_components(ccec_pub_ctx_t key, size_t *nbits, uint8_t *x, size_t *x_len,
                               uint8_t *y, size_t *y_len);
int ccec_get_fullkey_components(ccec_full_ctx_t key, size_t *nbits, uint8_t *x, size_t *x_len,
                                uint8_t *y, size_t *y_len, uint8_t *k, size_t *k_len);

/* A public key from its coordinates, of any length. A point that is not on the
   curve is refused, here and in the imports below. */
int ccec_make_pub(size_t nbits, size_t x_len, const uint8_t *x, size_t y_len, const uint8_t *y,
                  ccec_pub_ctx_t key);

/*
 * A signature of a digest, as DER (RFC 3279 section 2.2.3). A digest longer
 * than the curve's order counts with its leftmost bits. The nonce comes from
 * the key and the digest (RFC 6979) with bytes of rng mixed in.
 */
size_t ccec_sign_max_size(ccec_const_cp_t cp);
int ccec_sign(ccec_full_ctx_t key, size_t digest_len, const uint8_t *digest, size_t *sig_len,
              uint8_t *sig, struct ccrng_state *rng);

/* *valid is the answer. CCERR_OK means that sig was a signature at all, a good
   one or not; an error always comes with false. */
int ccec_verify(ccec_pub_ctx_t key, size_t digest_len, const uint8_t *digest, size_t sig_len,
                const uint8_t *sig, bool *valid);

/* ECDH: the x coordinate, as long as the curve's coordinates. No randomness is
   needed: the work is the same for every key. */
int ccecdh_compute_shared_secret(ccec_full_ctx_t private_key, ccec_pub_ctx_t public_key,
                                 size_t *out_len, uint8_t *out, struct ccrng_state *rng);

#endif /* _CORECRYPTO_CCEC_H_ */
