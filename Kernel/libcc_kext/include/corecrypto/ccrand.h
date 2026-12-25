/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The random interface of corecrypto: anything that produces random bytes
 * implements `struct ccrng_state`, and consumers call only through the
 * vtable. The entropy source belongs to the caller: this library never reads
 * a hardware RNG or a pool of its own. `ccrng_get()` returns the kernel's
 * DRBG-backed instance, which the kernel must seed with `ccrng_seed()` first;
 * until then it returns NULL and no bytes can be drawn.
 *
 * Instances are single-threaded; the caller serialises access.
 */

#ifndef _CORECRYPTO_CCRAND_H_
#define _CORECRYPTO_CCRAND_H_

#include <stddef.h>
#include <stdint.h>

struct ccrng_state {
    /* Fills `out` with `out_len` random bytes; 0 on success, non-zero on failure. */
    int (*generate)(struct ccrng_state *rng, size_t out_len, void *out);
};

typedef struct ccrng_state *ccrng_state_t;

/* Calls the instance's generate method; a NULL instance or method fails. */
static inline int ccrng_generate(struct ccrng_state *rng, size_t out_len, void *out)
{
    if (rng == NULL || rng->generate == NULL) {
        return -1;
    }
    return rng->generate(rng, out_len, out);
}

/*
 * The kernel's singleton instance, backed by CTR_DRBG/AES-256
 * (NIST SP 800-90A section 10.2.1 with the derivation function). NULL until
 * `ccrng_seed()` has succeeded.
 */
struct ccrng_state *ccrng_get(void);

/*
 * Seeds (or reseeds) the singleton from caller-supplied entropy. The entropy
 * input must be at least 32 bytes (the AES-256 key size); `nonce` and
 * `personalization` may be NULL with length 0. Returns 0 on success.
 */
int ccrng_seed(size_t entropy_len, const void *entropy, size_t nonce_len, const void *nonce,
               size_t personalization_len, const void *personalization);
int ccrng_reseed(size_t entropy_len, const void *entropy, size_t additional_len,
                 const void *additional);

/*
 * A uniformly distributed value in [0, bound) with no modulo bias: draws just
 * enough bytes to cover the range, masks off the excess high bits, and rejects
 * values at or above `bound`, drawing again. `bound` of 0 or 1 returns 0. If
 * the instance fails to produce bytes, returns 0.
 */
uint64_t ccrng_uniform(struct ccrng_state *rng, uint64_t bound);

#endif /* _CORECRYPTO_CCRAND_H_ */
