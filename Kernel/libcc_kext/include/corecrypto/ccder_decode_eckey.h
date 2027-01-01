/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Private keys of elliptic curves as SEC 1 C.4 and RFC 5915 have them, and the
 * identifiers of the curves (RFC 5480 section 2.1.1.1).
 *
 *     ECPrivateKey ::= SEQUENCE {
 *         version        INTEGER { ecPrivkeyVer1(1) },
 *         privateKey     OCTET STRING,
 *         parameters [0] OBJECT IDENTIFIER OPTIONAL,
 *         publicKey  [1] BIT STRING OPTIONAL
 *     }
 */

#ifndef _CORECRYPTO_CCDER_DECODE_ECKEY_H_
#define _CORECRYPTO_CCDER_DECODE_ECKEY_H_

#include <corecrypto/ccasn1.h>
#include <corecrypto/ccder.h>
#include <corecrypto/ccec.h>

#define CC_EC_OID_SECP192R1 ((ccoid_t) "\x06\x08\x2a\x86\x48\xce\x3d\x03\x01\x01")
#define CC_EC_OID_SECP224R1 ((ccoid_t) "\x06\x05\x2b\x81\x04\x00\x21")
#define CC_EC_OID_SECP256R1 ((ccoid_t) "\x06\x08\x2a\x86\x48\xce\x3d\x03\x01\x07")
#define CC_EC_OID_SECP384R1 ((ccoid_t) "\x06\x05\x2b\x81\x04\x00\x22")
#define CC_EC_OID_SECP521R1 ((ccoid_t) "\x06\x05\x2b\x81\x04\x00\x23")

/*
 * Which curve a key is for: the identifier, where it stands in the key, or NULL
 * when the key has none, and the bytes of its private number. The whole
 * structure is checked, and nothing may follow it.
 */
int ccec_der_import_priv_keytype(size_t len, const uint8_t *data, ccoid_t *oid, size_t *n);

/*
 * The key, if it is one of this curve in every part: a private number as long
 * as the curve's order and in its range, no other identifier, and no public
 * point but the one that belongs to the number, uncompressed. A key without a
 * point gets it. libDER once wrote 2B 84 00 22 and 2B 84 00 23 for P-384 and
 * P-521; keys with these are read too (ADR-642).
 */
int ccec_der_import_priv(ccec_const_cp_t cp, size_t len, const uint8_t *data, ccec_full_ctx_t key);

#endif /* _CORECRYPTO_CCDER_DECODE_ECKEY_H_ */
