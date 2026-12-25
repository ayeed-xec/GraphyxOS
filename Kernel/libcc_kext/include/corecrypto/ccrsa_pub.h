/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Table-facing RSA public-key import (Kernel/libcc_kext, milestone M8).
 *
 * `ccrsa_make_pub()` takes a DER `SubjectPublicKeyInfo` (the `openssl rsa
 * -pubout` form, rsaEncryption OID 1.2.840.113549.1.1.1) or a bare PKCS#1
 * `RSAPublicKey`, and fills a caller-owned `struct ccrsa_pub_ctx`.  Deriving
 * the modulus bit count, rejecting a non-RSA algorithm, a modulus wider than
 * CCRSA_MAX_MODULUS_BITS, and trailing bytes all happen here; the context
 * itself is filled by `ccrsa_pub_ctx_init()`.
 *
 * `ccrsa_make_pub_exp_mod()` is the exact shape of the `ccrsa_make_pub_fn`
 * slot in `Kernel/xnu/libkern/libkern/crypto/register_crypto.h`: a
 * big-endian exponent and modulus, no DER.  That header is the authority for
 * the table field; the DER importer above is the requested convenience.
 *
 * Neither function allocates.
 */

#ifndef _CORECRYPTO_CCRSA_PUB_H_
#define _CORECRYPTO_CCRSA_PUB_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccrsa.h>

#include <stddef.h>
#include <stdint.h>

typedef struct ccrsa_pub_ctx *ccrsa_pub_ctx_t;

/* Parses a DER SubjectPublicKeyInfo and fills the caller-owned context.
   Returns -1 on a malformed or unsupported key; `pubk` is unusable then. */
int ccrsa_make_pub(struct ccrsa_pub_ctx *pubk, const uint8_t *der, size_t der_nbytes);

/* The same from a raw big-endian exponent and modulus; -1 when either is
   empty or the pair does not fit the caller's context. */
int ccrsa_make_pub_exp_mod(ccrsa_pub_ctx_t pubk, size_t exp_nbytes, const uint8_t *exp,
                           size_t mod_nbytes, const uint8_t *mod);

#endif /* _CORECRYPTO_CCRSA_PUB_H_ */
