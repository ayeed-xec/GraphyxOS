/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The random generator of a user process, behind ccrng_get() in
 * libcorecrypto.dylib and so behind arc4random(): one CTR_DRBG/AES-256 (NIST
 * SP 800-90A Rev 1) that seeds itself from getentropy(2) on first use and
 * takes new entropy every RESEED_REFILLS refills.
 *
 * Small requests, nearly all of arc4random()'s, are cut from a pool of output
 * drawn in one go, so most cost a lock and a copy. What is handed out is wiped
 * from the pool, so that memory read later does not tell what was drawn.
 *
 * arc4random() cannot report a failure, and random bytes that are not random
 * end up as keys. A process the kernel gives no entropy is therefore stopped.
 */

#if defined(CC_USERSPACE)

#include <corecrypto/cc.h>
#include <corecrypto/cc_priv.h>
#include <corecrypto/ccctrdrbg.h>
#include <corecrypto/ccmem.h>
#include <os/lock.h>

#include "user_rng.h"

extern int getentropy(void *buffer, size_t size);

#define POOL_BYTES 512u
/* A longer request goes straight to the generator. */
#define POOLED_MAX 128u
#define RESEED_REFILLS 4096u
#define ENTROPY_BYTES 48u
#define NONCE_BYTES 16u

static const unsigned char personalization[] = "GRAPHYX user rng";

static struct {
    os_unfair_lock lock;
    int seeded;
    unsigned refills;
    /* Unused output is pool[POOL_BYTES - available .. POOL_BYTES). */
    size_t available;
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state drbg;
    unsigned char pool[POOL_BYTES];
} generator = {.lock = OS_UNFAIR_LOCK_INIT};

__attribute__((noreturn, noinline, cold)) static void no_entropy(void)
{
    __builtin_trap();
}

/* Called with the lock held, as are the functions below. */
static void generator_seed(void)
{
    unsigned char seed[ENTROPY_BYTES + NONCE_BYTES];
    int status;

    if (getentropy(seed, sizeof(seed)) != 0) {
        no_entropy();
    }
    if (generator.seeded) {
        status = ccctrdrbg_reseed(&generator.info, &generator.drbg, sizeof(seed), seed, 0, NULL);
    }
    else {
        ccctrdrbg_init_info(&generator.info, CCCTRDRBG_AES256_KEY_SIZE);
        status = ccctrdrbg_init(&generator.info, &generator.drbg, ENTROPY_BYTES, seed, NONCE_BYTES,
                                seed + ENTROPY_BYTES, sizeof(personalization) - 1,
                                personalization);
    }
    cc_clear(sizeof(seed), seed);
    if (status != 0) {
        no_entropy();
    }
    generator.seeded = 1;
    generator.refills = 0;
}

static void generator_draw(size_t length, unsigned char *out)
{
    if (!generator.seeded || generator.refills >= RESEED_REFILLS) {
        generator_seed();
    }
    generator.refills++;
    while (length != 0) {
        size_t take = length < CCCTRDRBG_MAX_REQUEST_BYTES ? length : CCCTRDRBG_MAX_REQUEST_BYTES;

        if (ccctrdrbg_generate(&generator.info, &generator.drbg, take, out, 0, NULL) != 0) {
            no_entropy();
        }
        out += take;
        length -= take;
    }
}

static int user_generate(struct ccrng_state *rng, size_t length, void *out)
{
    (void)rng;
    if (length == 0) {
        return 0;
    }
    os_unfair_lock_lock(&generator.lock);
    if (length > POOLED_MAX) {
        generator_draw(length, out);
    }
    else {
        unsigned char *next;

        if (generator.available < length) {
            generator_draw(POOL_BYTES, generator.pool);
            generator.available = POOL_BYTES;
        }
        next = generator.pool + (POOL_BYTES - generator.available);
        memcpy(out, next, length);
        cc_clear(length, next);
        generator.available -= length;
    }
    os_unfair_lock_unlock(&generator.lock);
    return 0;
}

struct ccrng_state *user_rng(void)
{
    static struct ccrng_state rng = {user_generate};

    return &rng;
}

__attribute__((visibility("default"))) void cc_atfork_prepare(void)
{
    os_unfair_lock_lock(&generator.lock);
}

__attribute__((visibility("default"))) void cc_atfork_parent(void)
{
    os_unfair_lock_unlock(&generator.lock);
}

__attribute__((visibility("default"))) void cc_atfork_child(void)
{
    /* The lock names a thread of the parent, so it cannot be unlocked here. */
    cc_clear(sizeof(generator.pool), generator.pool);
    cc_clear(sizeof(generator.drbg), &generator.drbg);
    generator.available = 0;
    generator.seeded = 0;
    generator.lock = OS_UNFAIR_LOCK_INIT;
}

#endif /* CC_USERSPACE */
