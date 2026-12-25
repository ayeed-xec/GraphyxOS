/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The random half of the g_crypto_funcs dispatch layer (M8).
 *
 * ccrng_get_fn() is the table's ccrng_fn: a thin, error-reporting adapter over
 * the kernel's already-seeded HMAC_DRBG/SHA-256 singleton in src/rand/rng.c.
 * It sets *error to 0 and returns the instance on success; while the singleton
 * is unseeded it sets *error to -1 and returns NULL, as register_crypto.h
 * requires.
 *
 * random_kmem_*() provide a DRBG context that lives entirely in the memory the
 * kernel's KMEM allocator hands to random_kmem_init(); nothing is allocated
 * here. The entropy is the caller's: init draws a 32-byte seed from the
 * already-seeded ccrng_get() singleton, and if that singleton is not seeded the
 * context stays unseeded. An unseeded or merely seeded-once DRBG is not a
 * kernel CSPRNG until the kernel seeds it; random_generate() therefore fails
 * closed (clears the caller's buffer) rather than emit predictable bytes.
 */

#include <corecrypto/ccmem.h>

#include <corecrypto/cc.h>
#include <corecrypto/ccdrbg.h>
#include <corecrypto/ccrand.h>
#include <corecrypto/ccsha.h>
#include <corecrypto/cryptodispatch.h>

#define CCK_RNG_MAGIC ((uint64_t)0x63636b6b726e6731ULL)
#define CCK_RNG_SEED_LEN ((size_t)32)

/* A ccrng_state (first, so the vtable's `this` pointer is the context) plus
 * the HMAC_DRBG state it drives. Kept under CRYPTO_RANDOM_MAX_CTX_SIZE. */
struct cck_rng {
    struct ccrng_state state;
    struct ccdrbg_info info;
    struct ccdrbg_state drbg;
    uint64_t magic;
};

_Static_assert(sizeof(struct cck_rng) <= CRYPTO_RANDOM_MAX_CTX_SIZE,
               "random_kmem context exceeds CRYPTO_RANDOM_MAX_CTX_SIZE");

static int cck_rng_generate(struct ccrng_state *state, size_t out_len, void *out)
{
    struct cck_rng *rng = (struct cck_rng *)state;

    if (rng == NULL || rng->magic != CCK_RNG_MAGIC) {
        return -1;
    }
    return ccdrbg_generate(&rng->info, &rng->drbg, out_len, out, 0, NULL) == CCDRBG_STATUS_OK ? 0
                                                                                              : -1;
}

size_t random_kmem_ctx_size(void)
{
    return sizeof(struct cck_rng);
}

void random_kmem_init(crypto_random_ctx_t ctx)
{
    struct cck_rng *rng = (struct cck_rng *)ctx;
    struct ccrng_state *system;
    unsigned char seed[CCK_RNG_SEED_LEN];
    int status;

    if (rng == NULL) {
        return;
    }
    cc_clear(sizeof(*rng), rng);
    rng->state.generate = cck_rng_generate;

    /* The caller's entropy source: nothing is seeded here unless the kernel
     * has already seeded the singleton. */
    system = ccrng_get();
    if (system == NULL) {
        return;
    }
    if (ccrng_generate(system, sizeof(seed), seed) != 0) {
        cc_clear(sizeof(seed), seed);
        return;
    }
    ccdrbg_init_info(&rng->info, ccsha256_di());
    status = ccdrbg_init(&rng->info, &rng->drbg, sizeof(seed), seed, 0, NULL, 0, NULL);
    cc_clear(sizeof(seed), seed);
    if (status != CCDRBG_STATUS_OK) {
        ccdrbg_uninstantiate(&rng->drbg);
        cc_clear(sizeof(*rng), rng);
        rng->state.generate = cck_rng_generate;
        return;
    }
    rng->magic = CCK_RNG_MAGIC;
}

void random_generate(crypto_random_ctx_t ctx, void *random, size_t random_size)
{
    struct cck_rng *rng = (struct cck_rng *)ctx;

    if (random == NULL || random_size == 0) {
        return;
    }
    if (rng == NULL || rng->magic != CCK_RNG_MAGIC ||
        ccrng_generate(&rng->state, random_size, random) != 0) {
        cc_clear(random_size, random);
    }
}

void random_uniform(crypto_random_ctx_t ctx, uint64_t bound, uint64_t *random)
{
    struct cck_rng *rng = (struct cck_rng *)ctx;

    if (random == NULL) {
        return;
    }
    if (rng == NULL || rng->magic != CCK_RNG_MAGIC) {
        *random = 0;
        return;
    }
    *random = ccrng_uniform(&rng->state, bound);
}

struct ccrng_state *ccrng_get_fn(int *error)
{
    struct ccrng_state *rng = ccrng_get();

    if (rng == NULL) {
        if (error != NULL) {
            *error = -1;
        }
        return NULL;
    }
    if (error != NULL) {
        *error = 0;
    }
    return rng;
}
