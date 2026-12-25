/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <cckem.h>, the KEM interface Apple's headers and consumers use. An info
 * describes one KEM's wire sizes and carries the operations; a full context
 * holds a key pair (or an encapsulation key only, in the pub form). The two
 * infos are ML-KEM-768 and ML-KEM-1024 (FIPS 203), the parameter sets
 * Kyber768 and Kyber1024 name on the wire, driven through our ccmlkem.
 */

#ifndef _CORECRYPTO_CCKEM_H_
#define _CORECRYPTO_CCKEM_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccmlkem.h>
#include <corecrypto/ccrng.h>
#include <stddef.h>
#include <stdint.h>

/* The context buffers are fixed-size and carry the largest parameter set,
 * ML-KEM-1024: its encapsulation key and decapsulation key. */
#define KEM_PK_MAX 1568
#define KEM_SK_MAX 3168

struct cckem_info;

/* A context holding a key pair. */
struct cckem_full_ctx {
    const struct cckem_info *info;
    /* The wire forms FIPS 203 ships: the encapsulation key and the
     * decapsulation key (which for ccmlkem is the 64-byte seed pair plus the
     * expanded secret, sized by ccmlkem_sk_nbytes). */
    uint8_t sk[KEM_SK_MAX];
    uint8_t pk[KEM_PK_MAX];
};

/* A context holding an encapsulation key only. */
struct cckem_pub_ctx {
    const struct cckem_info *info;
    uint8_t pk[KEM_PK_MAX];
};

typedef struct cckem_full_ctx *cckem_full_ctx_t;
typedef struct cckem_pub_ctx *cckem_pub_ctx_t;

/* ML-KEM-768 (Kyber768 on the wire). */
const struct cckem_info *cckem_kyber768_info(void);
/* ML-KEM-1024 (Kyber1024 on the wire). */
const struct cckem_info *cckem_kyber1024_info(void);

size_t cckem_sizeof_full_ctx(const struct cckem_info *info);
size_t cckem_sizeof_pub_ctx(const struct cckem_info *info);

void cckem_full_ctx_init(cckem_full_ctx_t ctx, const struct cckem_info *info);
void cckem_pub_ctx_init(cckem_pub_ctx_t ctx, const struct cckem_info *info);

/* Key generation: explicit randomness (d, z) or an rng for it. */
int cckem_generate_key(cckem_full_ctx_t ctx, struct ccrng_state *rng);
int cckem_generate_key_with_seed(cckem_full_ctx_t ctx, const uint8_t d[CCMLKEM_SEED_NBYTES],
                                 const uint8_t z[CCMLKEM_SEED_NBYTES]);

/*
 * Encapsulation: `ek` is the ciphertext, `k` the shared secret. `m` is the
 * 32 bytes of randomness FIPS 203 calls m; an rng fills it when given.
 */
int cckem_encapsulate(const cckem_pub_ctx_t ctx, uint8_t *ek, uint8_t *k, struct ccrng_state *rng);
int cckem_encapsulate_with_randomness(const cckem_pub_ctx_t ctx, uint8_t *ek, uint8_t *k,
                                      const uint8_t m[CCMLKEM_MSG_NBYTES]);

/* Decapsulation: the implicit rejection FIPS 203 requires is ccmlkem's. */
int cckem_decapsulate(const cckem_full_ctx_t ctx, const uint8_t *ek, uint8_t *k);

/* Wire sizes of the info's parameter set. */
size_t cckem_encapsulated_key_nbytes_info(const struct cckem_info *info);
size_t cckem_shared_key_nbytes_info(const struct cckem_info *info);
size_t cckem_pubkey_nbytes_info(const struct cckem_info *info);
size_t cckem_privkey_nbytes_info(const struct cckem_info *info);
size_t cckem_seed_nbytes_info(const struct cckem_info *info);

size_t cckem_encapsulated_key_nbytes_ctx(const cckem_pub_ctx_t ctx);
size_t cckem_shared_key_nbytes_ctx(const cckem_pub_ctx_t ctx);
size_t cckem_pubkey_nbytes_ctx(const cckem_pub_ctx_t ctx);
size_t cckem_privkey_nbytes_ctx(const cckem_full_ctx_t ctx);
size_t cckem_seed_nbytes_ctx(const cckem_full_ctx_t ctx);

#endif /* _CORECRYPTO_CCKEM_H_ */
