/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Prime testing and candidate generation.
 *
 * ccprime_is_probable() is Miller-Rabin over the big-endian byte string the
 * caller supplies: trial division by the primes through 43 first, then the
 * fixed bases 2, 3, 5, ..., 43, and random bases beyond that when `rounds`
 * asks for more than the deterministic list holds. It never writes to `n`.
 *
 * ccprime_random() produces an odd candidate with its two most significant
 * bits set, the usual shape for a probable prime handed to a key generator.
 * Randomness comes from the system DRBG (ccrng_get()), which the caller seeds
 * with ccrng_seed(); an unseeded DRBG is an error rather than a silent
 * fallback to something weaker.
 */

#ifndef _CORECRYPTO_CCPRIME_H_
#define _CORECRYPTO_CCPRIME_H_

#include <corecrypto/ccdigest.h>
#include <corecrypto/cczp.h>

#include <stddef.h>
#include <stdint.h>

/*
 * 1 if `n` is a probable prime, 0 if it is composite, -1 for a bad argument
 * (NULL, zero length, over CCZP_MAX_MODULUS_BYTES) or an even n above two.
 *
 * The bases 2 through 43 are always tried (a `rounds` below their count just
 * uses the first `rounds` of them; zero means the whole list). When `rounds`
 * is larger, the remaining rounds draw a random base in [2, n-2] from the
 * system DRBG; if that has not been seeded the call returns -1.
 */
int ccprime_is_probable(const uint8_t *n, size_t n_len, size_t rounds);

/*
 * Fill `out` with (bits + 7) / 8 big-endian bytes: an odd candidate whose two
 * most significant bits, counting from bit `bits` - 1 down, are set. `bits`
 * must be at least 2 and at most CCZP_MAX_MODULUS_BYTES * 8. The digest
 * descriptor is part of the interface for callers that generate candidates
 * alongside a hash; the entropy itself comes from the system DRBG.
 */
int ccprime_random(const struct ccdigest_info *di, size_t bits, uint8_t *out);

#endif /* _CORECRYPTO_CCPRIME_H_ */
