/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The random half of the g_crypto_funcs dispatch layer (M8).
 *
 * random_kmem_*() provide a DRBG context that lives entirely in the memory the
 * kernel's KMEM allocator hands to random_kmem_init(); nothing is allocated
 * here. The entropy is the caller's: init draws a 32-byte seed from the
 * already-seeded ccrng_get() singleton.
 *
 * None of these functions can report an error, and what they give places
 * things in memory so that they cannot be guessed. Bytes that are always zero
 * would be taken for random ones and nobody would see it; so a context that
 * cannot be seeded, and a draw from one that was not, stop the system through
 * cc_abort(). The kernel registers its generator before the first init
 * (PE_init_iokit before the EARLY_BOOT startup phase), so neither happens in a
 * system that is put together right.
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

    /* The entropy is the kernel's: the generator it registered. */
    system = ccrng_get();
    if (system == NULL || ccrng_generate(system, sizeof(seed), seed) != 0) {
        cc_clear(sizeof(seed), seed);
        cc_abort("random_kmem_init: the system generator gave no seed");
    }
    ccdrbg_init_info(&rng->info, ccsha256_di());
    status = ccdrbg_init(&rng->info, &rng->drbg, sizeof(seed), seed, 0, NULL, 0, NULL);
    cc_clear(sizeof(seed), seed);
    if (status != CCDRBG_STATUS_OK) {
        cc_clear(sizeof(*rng), rng);
        cc_abort("random_kmem_init: the generator took no seed");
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
        cc_abort("random_generate: the generator has no seed");
    }
}

void random_uniform(crypto_random_ctx_t ctx, uint64_t bound, uint64_t *random)
{
    struct cck_rng *rng = (struct cck_rng *)ctx;

    if (random == NULL) {
        return;
    }
    *random = 0;
    if (rng == NULL || rng->magic != CCK_RNG_MAGIC) {
        cc_abort("random_uniform: the generator has no seed");
    }
    /* No number is below 0; that is the caller's mistake, and stays 0. */
    if (bound != 0 && ccrng_uniform(&rng->state, bound, random) != 0) {
        *random = 0;
        cc_abort("random_uniform: the generator failed");
    }
}
