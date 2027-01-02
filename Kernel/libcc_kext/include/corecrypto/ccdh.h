/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Diffie-Hellman modulo a prime (SP 800-56A). The groups are in ccdh_gp.h.
 *
 * A key is a context of ccdh_pub_ctx_size() or ccdh_full_ctx_size() bytes, for
 * a prime of so many bytes: the group, y, and in a full one x after it, both as
 * long as the prime. Functions return CCERR_OK or an error.
 */

#ifndef _CORECRYPTO_CCDH_H_
#define _CORECRYPTO_CCDH_H_

#include <corecrypto/cc.h>
#include <corecrypto/cc_priv.h>
#include <corecrypto/ccn.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/cczp.h>

#include <stddef.h>
#include <stdint.h>

/* The prime follows with its R^2, and then the generator in Montgomery form. */
struct ccdh_gp {
    size_t exponent_bits; /* of a private key */
    struct cczp zp;
};
typedef struct ccdh_gp *ccdh_gp_t;
typedef const struct ccdh_gp *ccdh_const_gp_t;

struct ccdh_pub_ctx {
    ccdh_const_gp_t gp;
    cc_unit y[];
};
struct ccdh_full_ctx {
    ccdh_const_gp_t gp;
    cc_unit y[]; /* and x */
};
typedef struct ccdh_pub_ctx *ccdh_pub_ctx_t;
typedef struct ccdh_full_ctx *ccdh_full_ctx_t;

static inline cczp_const_t ccdh_gp_zp(ccdh_const_gp_t gp)
{
    return &gp->zp;
}

static inline cc_size ccdh_gp_n(ccdh_const_gp_t gp)
{
    return cczp_n(&gp->zp);
}

static inline const cc_unit *ccdh_gp_prime(ccdh_const_gp_t gp)
{
    return cczp_prime(&gp->zp);
}

static inline size_t ccdh_gp_prime_bitlen(ccdh_const_gp_t gp)
{
    return cczp_bitlen(&gp->zp);
}

/* Bytes of the prime in whole limbs, which the sizes below take. */
#define ccdh_ccn_size(_gp_) ccn_sizeof_n(ccdh_gp_n(_gp_))
#define ccdh_pub_ctx_size(_size_) (sizeof(struct ccdh_pub_ctx) + ccn_sizeof_size(_size_))
#define ccdh_full_ctx_size(_size_) (sizeof(struct ccdh_full_ctx) + 2 * ccn_sizeof_size(_size_))
#define ccdh_pub_ctx_decl_gp(_gp_, _name_)                                                         \
    cc_ctx_decl_vla(struct ccdh_pub_ctx, ccdh_pub_ctx_size(ccdh_ccn_size(_gp_)), _name_)
#define ccdh_full_ctx_decl_gp(_gp_, _name_)                                                        \
    cc_ctx_decl_vla(struct ccdh_full_ctx, ccdh_full_ctx_size(ccdh_ccn_size(_gp_)), _name_)

/* These take either context, as long as it has the field. */
#define ccdh_ctx_gp(_ctx_) ((_ctx_)->gp)
#define ccdh_ctx_n(_ctx_) ccdh_gp_n(ccdh_ctx_gp(_ctx_))
#define ccdh_ctx_y(_ctx_) ((_ctx_)->y)
#define ccdh_ctx_x(_full_) ((_full_)->y + ccdh_ctx_n(_full_))
#define ccdh_ctx_public(_full_) ((ccdh_pub_ctx_t)(void *)(_full_))

static inline void ccdh_ctx_init(ccdh_const_gp_t gp, ccdh_pub_ctx_t pub)
{
    pub->gp = gp;
}

/* A new key pair. One that cannot be made leaves no private key behind. */
int ccdh_generate_key(ccdh_const_gp_t gp, struct ccrng_state *rng, ccdh_full_ctx_t key);

/* y as big-endian bytes, always as many as the prime has. */
size_t ccdh_export_pub_size(ccdh_pub_ctx_t key);
void ccdh_export_pub(ccdh_pub_ctx_t key, void *out);

/* The other way, of any length; a y that is not below p is refused. The shared
   secret below also refuses 0, 1 and p - 1, which would make it known. */
int ccdh_import_pub(ccdh_const_gp_t gp, size_t in_len, const uint8_t *in, ccdh_pub_ctx_t key);

/*
 * The secret of a private key and the peer's public one, without leading zero
 * bytes. *out_len is the room at out and becomes the secret's length. An error
 * leaves out alone. No randomness is needed: the work is the same for every key.
 */
int ccdh_compute_shared_secret(ccdh_full_ctx_t private_key, ccdh_pub_ctx_t public_key,
                               size_t *out_len, uint8_t *out, struct ccrng_state *rng);

#endif /* _CORECRYPTO_CCDH_H_ */
