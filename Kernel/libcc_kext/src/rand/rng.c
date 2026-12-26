/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The kernel-facing random interface. In a kernel whose PRNG is running,
 * ccrng_get() is that PRNG (kprng.c), which the kernel seeds and keeps fed.
 * In a user process it is that process's own generator (user_rng.c). Everywhere
 * else it is the instance in this file: a single CTR_DRBG/AES-256
 * (NIST SP 800-90A Rev 1 section 10.2.1 with the derivation function) behind
 * `struct ccrng_state`, plus unbiased ranged draws. The entropy is supplied by
 * the caller (`ccrng_seed`/`ccrng_reseed`); this file only expands it. No
 * allocation, and `ccrng_get()` is NULL until one of the two is seeded. The
 * instance here has no lock; its caller serialises access.
 *
 * Requests larger than the CTR_DRBG per-request limit are served in chunks, so
 * a caller asking for a megabyte is not refused. The leading block of every
 * chunk is compared with the leading block of the previous one: two equal
 * blocks mean the instance has stopped producing fresh output, which
 * uninstantiates it and fails closed (the continuous test of FIPS 140-3).
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccctrdrbg.h>
#include <corecrypto/cckext.h>
#include <corecrypto/ccrand.h>

#include <corecrypto/ccmem.h>

#include "user_rng.h"

#if defined(CC_USERSPACE)

struct ccrng_state *ccrng_get(void)
{
    return user_rng();
}

#else

static struct ccctrdrbg_info system_info;
static struct ccctrdrbg_state system_drbg;
static unsigned char system_last[CCCTRDRBG_BLOCK_SIZE];
static int system_seeded;

/* Returns non-zero when the leading block of `out` repeats the previous
 * chunk's; `out` becomes the new reference either way. A request shorter than
 * a block is not tested: one byte equals the last one in 256 times by chance. */
static int repetition_test(const void *out, size_t len)
{
    int repeat;

    if (len < sizeof(system_last)) {
        return 0;
    }
    repeat = memcmp(out, system_last, sizeof(system_last)) == 0;
    memcpy(system_last, out, sizeof(system_last));
    return repeat;
}

static int system_generate(struct ccrng_state *rng, size_t out_len, void *out)
{
    unsigned char *dst = (unsigned char *)out;
    size_t done = 0;

    (void)rng;
    if (!system_seeded) {
        return -1;
    }
    while (done < out_len) {
        size_t take = out_len - done;

        if (take > CCCTRDRBG_MAX_REQUEST_BYTES) {
            take = CCCTRDRBG_MAX_REQUEST_BYTES;
        }
        if (ccctrdrbg_generate(&system_info, &system_drbg, take, dst + done, 0, NULL) != 0) {
            return -1;
        }
        if (repetition_test(dst + done, take) != 0) {
            ccctrdrbg_uninstantiate(&system_drbg);
            system_seeded = 0;
            return -1;
        }
        done += take;
    }
    return 0;
}

static struct ccrng_state system_rng = {system_generate};

struct ccrng_state *ccrng_get(void)
{
    struct ccrng_state *kernel = cckeckext_kprng_rng();

    if (kernel != NULL) {
        return kernel;
    }
    return system_seeded ? &system_rng : NULL;
}

int ccrng_seed(size_t entropy_len, const void *entropy, size_t nonce_len, const void *nonce,
               size_t personalization_len, const void *personalization)
{
    struct ccctrdrbg_info *info = &system_info;
    int status;

    ccctrdrbg_init_info(info, CCCTRDRBG_AES256_KEY_SIZE);
    status = ccctrdrbg_init(info, &system_drbg, entropy_len, entropy, nonce_len, nonce,
                            personalization_len, personalization);
    memset(system_last, 0, sizeof(system_last));
    if (status != 0) {
        ccctrdrbg_uninstantiate(&system_drbg);
        system_seeded = 0;
        return status;
    }
    system_seeded = 1;
    return 0;
}

int ccrng_reseed(size_t entropy_len, const void *entropy, size_t additional_len,
                 const void *additional)
{
    if (!system_seeded) {
        return -1;
    }
    return ccctrdrbg_reseed(&system_info, &system_drbg, entropy_len, entropy, additional_len,
                            additional);
}

#endif /* CC_USERSPACE */

uint64_t ccrng_uniform(struct ccrng_state *rng, uint64_t bound)
{
    unsigned char buf[8];
    uint64_t threshold;
    unsigned attempt;

    if (bound <= 1) {
        return 0;
    }

    /*
     * Lemire's multiply-and-reject method. For a full-width draw x the product
     * x * bound is taken in 128 bits; its high 64 bits are floor(x*bound/2^64),
     * an unbiased map onto [0, bound). The only correction is to reject the
     * `threshold` low fractions where the rounding would favour small outputs,
     * where threshold = 2^64 mod bound. `bound` is public, so the two-draw cap
     * leaks nothing and the probability of a second draw is at most 1/2.
     */
    threshold = (uint64_t)(0 - bound) % bound;

    for (attempt = 0; attempt < 2; attempt++) {
        uint64_t x = 0;
        __uint128_t product;
        uint64_t low;

        if (ccrng_generate(rng, sizeof(buf), buf) != 0) {
            cc_clear(sizeof(buf), buf);
            return 0;
        }
        for (size_t i = 0; i < sizeof(buf); i++) {
            x |= (uint64_t)buf[i] << ((unsigned)i * 8);
        }
        product = (__uint128_t)x * bound;
        low = (uint64_t)product;
        if (low >= threshold || attempt == 1) {
            uint64_t high = (uint64_t)(product >> 64);

            cc_clear(sizeof(buf), buf);
            return high;
        }
    }

    cc_clear(sizeof(buf), buf);
    return 0;
}
