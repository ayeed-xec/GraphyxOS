/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DER OBJECT IDENTIFIERs (ITU-T X.690 clause 8.19) and the digest OID table.
 *
 * An OID is a non-empty sequence of arcs, at least two. The first two are
 * packed into one subidentifier, 40 * arc[0] + arc[1]; every subidentifier is
 * written base-128, most significant group first, with the continuation bit set
 * on all but the last group. `ccasn1_oid_encode` emits the complete DER element
 * -- identifier octet 0x06, the definite length, then the value -- and
 * `ccasn1_oid_decode` accepts exactly one such element and no trailing bytes.
 *
 * Both reject non-minimal forms: a leading 0x80 group, a long-form length that
 * would have fitted the short form, and an arc wider than 32 bits. The decoders
 * never allocate and never assert on input. Encoding returns the element size or
 * 0; decoding returns 0 or -1.
 *
 * The OID constants below are complete DER elements, at the same shape as the
 * `oid` field of `struct ccdigest_info`, which `ccdigest_oid_lookup` expects.
 * That lookup compares exact bytes and returns NULL for an OID it does not know
 * (hmacWithSHA1, for one).
 */

#ifndef _CORECRYPTO_CCASN1_H_
#define _CORECRYPTO_CCASN1_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <corecrypto/ccdigest.h>

/* 1.3.14.3.2.26 */
#define CCASN1_OID_SHA1 "\x06\x05\x2b\x0e\x03\x02\x1a"
#define CCASN1_OID_SHA1_LEN 7
/* 2.16.840.1.101.3.4.2.4 */
#define CCASN1_OID_SHA224 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x04"
#define CCASN1_OID_SHA224_LEN 11
/* 2.16.840.1.101.3.4.2.1 */
#define CCASN1_OID_SHA256 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x01"
#define CCASN1_OID_SHA256_LEN 11
/* 2.16.840.1.101.3.4.2.2 */
#define CCASN1_OID_SHA384 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x02"
#define CCASN1_OID_SHA384_LEN 11
/* 2.16.840.1.101.3.4.2.3 */
#define CCASN1_OID_SHA512 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x03"
#define CCASN1_OID_SHA512_LEN 11
/* 2.16.840.1.101.3.4.2.5 */
#define CCASN1_OID_SHA512_224 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x05"
#define CCASN1_OID_SHA512_224_LEN 11
/* 2.16.840.1.101.3.4.2.6 */
#define CCASN1_OID_SHA512_256 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x06"
#define CCASN1_OID_SHA512_256_LEN 11
/* 2.16.840.1.101.3.4.2.7 */
#define CCASN1_OID_SHA3_224 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x07"
#define CCASN1_OID_SHA3_224_LEN 11
/* 2.16.840.1.101.3.4.2.8 */
#define CCASN1_OID_SHA3_256 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x08"
#define CCASN1_OID_SHA3_256_LEN 11
/* 2.16.840.1.101.3.4.2.9 */
#define CCASN1_OID_SHA3_384 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x09"
#define CCASN1_OID_SHA3_384_LEN 11
/* 2.16.840.1.101.3.4.2.10 */
#define CCASN1_OID_SHA3_512 "\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x0a"
#define CCASN1_OID_SHA3_512_LEN 11
/* 1.2.840.113549.2.2 */
#define CCASN1_OID_MD2 "\x06\x08\x2a\x86\x48\x86\xf7\x0d\x02\x02"
#define CCASN1_OID_MD2_LEN 10
/* 1.2.840.113549.2.4 */
#define CCASN1_OID_MD4 "\x06\x08\x2a\x86\x48\x86\xf7\x0d\x02\x04"
#define CCASN1_OID_MD4_LEN 10
/* 1.2.840.113549.2.5 */
#define CCASN1_OID_MD5 "\x06\x08\x2a\x86\x48\x86\xf7\x0d\x02\x05"
#define CCASN1_OID_MD5_LEN 10
/* 1.3.36.3.2.1 */
#define CCASN1_OID_RIPEMD160 "\x06\x05\x2b\x24\x03\x02\x01"
#define CCASN1_OID_RIPEMD160_LEN 7

/* An OID as DER, tag and length included, with less than 128 bytes in it. */
typedef const unsigned char *ccoid_t;
#define ccoid_size(_oid_) ((size_t)(_oid_)[1] + 2)

bool ccoid_equal(ccoid_t a, ccoid_t b);

/*
 * Encode arcs[0..narcs) as a DER OID into out. The first arc must be 0, 1 or 2,
 * and an arc below 2 must be followed by one at most 39. Returns the number of
 * bytes written, or 0 on a bad arc list or a buffer that cannot hold the
 * element.
 */
size_t ccasn1_oid_encode(const uint32_t *arcs, size_t narcs, uint8_t *out, size_t out_size);

/*
 * Decode one DER OID from der[0..der_size) into at most max_arcs arcs. Returns 0
 * and sets *narcs on success, -1 on a malformed or truncated element, trailing
 * bytes, or too little arc space. `arcs` may be partially written on failure;
 * *narcs is not.
 */
int ccasn1_oid_decode(const uint8_t *der, size_t der_size, uint32_t *arcs, size_t max_arcs,
                      size_t *narcs);

/* The digest whose OID this DER element names, or NULL. */
const struct ccdigest_info *ccdigest_oid_lookup(const uint8_t *oid, size_t len);

#endif /* _CORECRYPTO_CCASN1_H_ */
