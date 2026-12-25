/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Hash to curve on NIST P-256: RFC 9380 section 8.2's suites
 * P256_XMD:SHA-256_SSWU_RO_ and P256_XMD:SHA-256_SSWU_NU_.
 *
 * The three stages are exported separately because the standard's own test
 * vectors print them separately (uniform bytes, field elements, the mapped
 * points and the sum), so a suite can say which stage is wrong. `u` and the
 * output point are big-endian; a point is SEC 1's uncompressed form,
 * 0x04 || X || Y.
 */

#ifndef _CORECRYPTO_CCH2C_H_
#define _CORECRYPTO_CCH2C_H_

#include <corecrypto/cc.h>
#include <stddef.h>
#include <stdint.h>

#define CCH2C_P256_FIELD_NBYTES 32
#define CCH2C_P256_POINT_NBYTES 65

/*
 * expand_message_xmd over SHA-256 (section 5.3.1) and the field elements of
 * section 5.2. `dst` is at most 255 bytes, which the standard fixes. Returns 0,
 * or -1 for a domain separation tag that is too long.
 */
int cch2c_p256_hash_to_field(const void *dst, size_t dst_len, const void *msg, size_t msg_len,
                             uint8_t u0[CCH2C_P256_FIELD_NBYTES],
                             uint8_t u1[CCH2C_P256_FIELD_NBYTES]);

/* The simplified SWU map of section 6.6.2 for P-256 (A = -3, Z = -10). */
int cch2c_p256_map_to_curve(const uint8_t u[CCH2C_P256_FIELD_NBYTES],
                            uint8_t out[CCH2C_P256_POINT_NBYTES]);

/* The uniform suite: two field elements, two points, their sum. */
int cch2c_p256_hash_to_curve(const void *dst, size_t dst_len, const void *msg, size_t msg_len,
                             uint8_t out[CCH2C_P256_POINT_NBYTES]);

/* The non-uniform suite: one field element, one point. */
int cch2c_p256_encode_to_curve(const void *dst, size_t dst_len, const void *msg, size_t msg_len,
                               uint8_t out[CCH2C_P256_POINT_NBYTES]);

#endif /* _CORECRYPTO_CCH2C_H_ */
