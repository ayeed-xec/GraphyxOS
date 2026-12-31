/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Arithmetic modulo an odd number, over `cc_unit` limbs.
 *
 * A `struct cczp` is followed in memory by the modulus and by the constant its
 * Montgomery arithmetic needs, n limbs each. The caller sets the number of
 * limbs with CCZP_N() and writes the modulus at cczp_prime(); cczp_init() does
 * the rest. The RSA contexts hold three of them, which is where the callers of
 * this library meet it.
 *
 * Operands are n limbs and below the modulus, results too, and a result may be
 * any of the operands. Time and memory accesses depend on lengths alone. No
 * function allocates; each uses stack for the size it is given, up to
 * CCZP_MAX_N limbs, and refuses or never sees more.
 */

#ifndef _CORECRYPTO_CCZP_H_
#define _CORECRYPTO_CCZP_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccn.h>

/* The widest modulus the functions below take: 8192 bits, and in the kernel,
   which has small stacks and no longer key, 4096 (ADR-646). */
#if defined(KERNEL) || defined(__KERNEL__)
#define CCZP_MAX_N ((cc_size)64)
#else
#define CCZP_MAX_N ((cc_size)128)
#endif
#define CCZP_MAX_MODULUS_BYTES ccn_sizeof_n(CCZP_MAX_N)

struct cczp {
    cc_size n;      /* limbs of the modulus */
    cc_size bitlen; /* bits up to its highest one */
    cc_unit n0;     /* -modulus^-1 mod 2^64 */
    cc_unit reserved;
};

typedef struct cczp *cczp_t;
typedef const struct cczp *cczp_const_t;

/* Limbs and bytes a modulus of _n_ limbs takes, header included. */
#define cczp_nof_n(_n_) (sizeof(struct cczp) / sizeof(cc_unit) + 2 * (_n_))
#define cczp_size(_size_) ccn_sizeof_n(cczp_nof_n(ccn_nof_size(_size_)))
#define cczp_decl_n(_n_, _name_) cc_ctx_decl(struct cczp, ccn_sizeof_n(cczp_nof_n(_n_)), _name_)

#define CCZP_N(_zp_) ((_zp_)->n)

static inline cc_size cczp_n(cczp_const_t zp)
{
    return zp->n;
}

static inline cc_size cczp_bitlen(cczp_const_t zp)
{
    return zp->bitlen;
}

/* The modulus, and R^2 modulo it after it. */
static inline const cc_unit *cczp_prime(cczp_const_t zp)
{
    return (const cc_unit *)(const void *)(zp + 1);
}

static inline cc_unit *cczp_prime_writable(cczp_t zp)
{
    return (cc_unit *)(void *)(zp + 1);
}

static inline const cc_unit *cczp_r2(cczp_const_t zp)
{
    return cczp_prime(zp) + zp->n;
}

/* CCERR_PARAMETER for an even modulus, for 1 and for a length out of range. */
int cczp_init(cczp_t zp);

/* r = a + b, a - b, a b, a^2, a^-1 mod p. */
void cczp_add(cczp_const_t zp, cc_unit *r, const cc_unit *a, const cc_unit *b);
void cczp_sub(cczp_const_t zp, cc_unit *r, const cc_unit *a, const cc_unit *b);
void cczp_mul(cczp_const_t zp, cc_unit *r, const cc_unit *a, const cc_unit *b);
void cczp_sqr(cczp_const_t zp, cc_unit *r, const cc_unit *a);

/* CCERR_PARAMETER when a and the modulus have a common factor, zero included. */
int cczp_inv(cczp_const_t zp, cc_unit *r, const cc_unit *a);

/* r = a^e mod p for an exponent of ebits bits. */
void cczp_power(cczp_const_t zp, cc_unit *r, const cc_unit *a, size_t ebits, const cc_unit *e);

/* r = a mod p for an a of up to 2 CCZP_MAX_N limbs. */
int cczp_modn(cczp_const_t zp, cc_unit *r, cc_size na, const cc_unit *a);

#endif /* _CORECRYPTO_CCZP_H_ */
