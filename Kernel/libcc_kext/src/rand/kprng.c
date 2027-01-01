/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/cc.h>
#include <corecrypto/ccctrdrbg.h>
#include <corecrypto/cckext.h>
#include <corecrypto/cckprng.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccrand.h>

#define KPRNG_MAX_GENS 256u
#define KPRNG_KEY_NBYTES CCCTRDRBG_AES256_KEY_SIZE
#define KPRNG_SEED_NBYTES (CCCTRDRBG_AES256_KEY_SIZE + CCCTRDRBG_BLOCK_SIZE)
#define KPRNG_ENTROPY_NBYTES 64u
#define KPRNG_RESEED_SAMPLES 128u
#define KPRNG_MAX_HEALTH_FAILURES 4u
#define KPRNG_MASTER_RESEED_AT (CCCTRDRBG_MAX_RESEED_INTERVAL - 4096u)

struct kprng_gen {
    struct ccctrdrbg_state drbg;
    uint64_t epoch;
    uint32_t lock;
    uint32_t ready;
} __attribute__((aligned(64)));

struct cckprng_ctx {
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state master;
    cckprng_getentropy_fn getentropy;
    void *getentropy_arg;
    uint64_t epoch;
    uint64_t pending_samples;
    uint32_t health_failures;
    uint32_t lock;
    uint32_t ready;
    unsigned ngens;
    struct kprng_gen gens[KPRNG_MAX_GENS];
};

static struct cckprng_ctx kprng_storage;

static const unsigned char kprng_personalization[] = "GRAPHYX cckprng";

__attribute__((noreturn)) static void kprng_fail(void)
{
    __builtin_trap();
}

static void kprng_pause(void)
{
#if defined(__x86_64__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#endif
}

static uint32_t kprng_swap_acquire(uint32_t *word, uint32_t value)
{
#if defined(__aarch64__) && !defined(__ARM_FEATURE_ATOMICS)
    uint32_t old;
    uint32_t busy;

    __asm__ __volatile__("1: ldaxr %w0, [%2]\n"
                         "   stxr %w1, %w3, [%2]\n"
                         "   cbnz %w1, 1b\n"
                         : "=&r"(old), "=&r"(busy)
                         : "r"(word), "r"(value)
                         : "memory");
    return old;
#else
    return __atomic_exchange_n(word, value, __ATOMIC_ACQUIRE);
#endif
}

/*
 * A spinning lock's holder must not lose its CPU: a higher-priority thread or
 * an interrupt handler that wants the lock there would spin for ever. The
 * kernel build therefore masks interrupts while one is held, the master's and
 * a generator's alike. The master's sections are a few AES blocks long; a
 * generator is held for one piece of 4 KiB at most, and never across a
 * call of the entropy source, which may sleep.
 */
#if defined(__x86_64__) && (defined(KERNEL) || defined(__KERNEL__))
static uint64_t kprng_mask(void)
{
    uint64_t state;

    __asm__ __volatile__("pushfq; popq %0; cli" : "=r"(state) : : "memory");
    return state;
}

static void kprng_unmask(uint64_t state)
{
    if ((state & (1u << 9)) != 0) { /* RFLAGS.IF */
        __asm__ __volatile__("sti" : : : "memory");
    }
}
#elif defined(__aarch64__) && (defined(KERNEL) || defined(__KERNEL__))
static uint64_t kprng_mask(void)
{
    uint64_t state;

    /* Two lines: for Mach-O the arm64 assembler takes ';' for a comment. */
    __asm__ __volatile__("mrs %0, daif\n"
                         "msr daifset, #3"
                         : "=r"(state)
                         :
                         : "memory");
    return state;
}

static void kprng_unmask(uint64_t state)
{
    __asm__ __volatile__("msr daif, %0" : : "r"(state) : "memory");
}
#elif defined(__riscv) && (defined(KERNEL) || defined(__KERNEL__))
static uint64_t kprng_mask(void)
{
    uint64_t state;

    __asm__ __volatile__("csrrci %0, sstatus, 2" : "=r"(state) : : "memory");
    return state & 2u;
}

static void kprng_unmask(uint64_t state)
{
    __asm__ __volatile__("csrs sstatus, %0" : : "r"(state) : "memory");
}
#else
static uint64_t kprng_mask(void)
{
    return 0;
}

static void kprng_unmask(uint64_t state)
{
    (void)state;
}
#endif

static uint64_t kprng_lock(uint32_t *lock)
{
    uint64_t state = kprng_mask();

    while (kprng_swap_acquire(lock, 1u) != 0) {
        kprng_pause();
    }
    return state;
}

static int kprng_trylock(uint32_t *lock)
{
    return __atomic_load_n(lock, __ATOMIC_RELAXED) == 0 && kprng_swap_acquire(lock, 1u) == 0;
}

static void kprng_unlock(uint32_t *lock, uint64_t state)
{
    __atomic_store_n(lock, 0u, __ATOMIC_RELEASE);
    kprng_unmask(state);
}

/*
 * What one hold of a generator gives: interrupts are masked for as long as
 * this takes. 4 KiB is under a microsecond with the AES instructions and some
 * tens of microseconds without them; 64 KiB, the DRBG's own limit, would be
 * sixteen times that. Requests up to this size, which is nearly all of them,
 * cost what they did; 1 MiB in one call comes a third slower (8.0 to 5.3 GB/s
 * on the x86_64 it was measured on).
 */
#define KPRNG_PIECE_NBYTES ((size_t)4096)

/*
 * A free generator, from gen_idx on, held with interrupts masked; *state is for
 * kprng_unlock(). Nobody waits for one generator: the search moves on to the
 * next, with interrupts as the caller had them. A holder cannot lose its CPU,
 * so every generator is free again after one request, whatever the caller of
 * this is: a thread, an interrupt handler, or the holder of a spinlock.
 */
static struct kprng_gen *kprng_claim(struct cckprng_ctx *ctx, unsigned gen_idx, uint64_t *state)
{
    for (unsigned i = 0;; i++) {
        struct kprng_gen *gen = &ctx->gens[(gen_idx + i) % ctx->ngens];

        *state = kprng_mask();
        if (kprng_trylock(&gen->lock)) {
            return gen;
        }
        kprng_unmask(*state);
        kprng_pause();
    }
}

static void kprng_check(const struct cckprng_ctx *ctx)
{
    if (ctx == NULL || __atomic_load_n(&ctx->ready, __ATOMIC_ACQUIRE) == 0) {
        kprng_fail();
    }
}

static void kprng_master_mix(struct cckprng_ctx *ctx, size_t nbytes, const void *entropy,
                             int new_epoch)
{
    int rc = 0;

    if (nbytes >= KPRNG_KEY_NBYTES) {
        rc = ccctrdrbg_reseed(&ctx->info, &ctx->master, nbytes, entropy, 0, NULL);
    }
    else if (nbytes != 0) {
        rc = ccctrdrbg_generate(&ctx->info, &ctx->master, 0, NULL, nbytes, entropy);
    }
    if (rc != 0) {
        kprng_fail();
    }
    if (new_epoch) {
        __atomic_store_n(&ctx->epoch, ctx->epoch + 1, __ATOMIC_RELEASE);
    }
}

static int32_t kprng_fetch(struct cckprng_ctx *ctx, size_t *nbytes, unsigned char *entropy)
{
    int32_t samples = ctx->getentropy(nbytes, entropy, ctx->getentropy_arg);
    uint32_t failures;
    uint64_t state;

    state = kprng_lock(&ctx->lock);
    ctx->health_failures = samples < 0 ? ctx->health_failures + 1u : 0u;
    failures = ctx->health_failures;
    kprng_unlock(&ctx->lock, state);
    if (failures >= KPRNG_MAX_HEALTH_FAILURES) {
        kprng_fail();
    }
    if (samples <= 0 || *nbytes < KPRNG_KEY_NBYTES || *nbytes > KPRNG_ENTROPY_NBYTES) {
        return 0;
    }
    return samples;
}

static void kprng_master_renew(struct cckprng_ctx *ctx)
{
    unsigned char entropy[KPRNG_ENTROPY_NBYTES];
    size_t nbytes = sizeof(entropy);
    uint64_t state;

    if (ctx->getentropy != NULL && kprng_fetch(ctx, &nbytes, entropy) > 0) {
        state = kprng_lock(&ctx->lock);
        kprng_master_mix(ctx, nbytes, entropy, 0);
        kprng_unlock(&ctx->lock, state);
    }
    cc_clear(sizeof(entropy), entropy);
}

/* True when the generator cannot give bytes before it has a seed from the master. */
static int kprng_gen_stale(struct cckprng_ctx *ctx, const struct kprng_gen *gen)
{
    return gen->ready == 0 || gen->epoch != __atomic_load_n(&ctx->epoch, __ATOMIC_ACQUIRE) ||
           gen->drbg.reseed_counter >= CCCTRDRBG_MAX_RESEED_INTERVAL;
}

/* True when the master has given so many seeds that it wants entropy first. */
static int kprng_master_worn(struct cckprng_ctx *ctx)
{
    const uint64_t state = kprng_lock(&ctx->lock);
    const int worn = ctx->master.reseed_counter >= KPRNG_MASTER_RESEED_AT;

    kprng_unlock(&ctx->lock, state);
    return worn;
}

/*
 * A generator to draw from, held with interrupts masked. When it needs a seed
 * and the master is worn, the master is renewed first, and for that the
 * generator is let go: the entropy source is not called with anything held.
 * That happens once; a source that has nothing leaves the master as it is.
 */
static struct kprng_gen *kprng_take(struct cckprng_ctx *ctx, unsigned gen_idx, uint64_t *state)
{
    struct kprng_gen *gen = kprng_claim(ctx, gen_idx, state);

    if (kprng_gen_stale(ctx, gen) && kprng_master_worn(ctx)) {
        kprng_unlock(&gen->lock, *state);
        kprng_master_renew(ctx);
        gen = kprng_claim(ctx, gen_idx, state);
    }
    return gen;
}

/* A new seed from the master for a generator the caller holds. */
static void kprng_gen_seed(struct cckprng_ctx *ctx, struct kprng_gen *gen)
{
    unsigned char seed[KPRNG_SEED_NBYTES];
    uint32_t index = (uint32_t)(gen - ctx->gens);
    uint64_t epoch;
    uint64_t state;
    int rc;

    state = kprng_lock(&ctx->lock);
    epoch = ctx->epoch;
    rc = ccctrdrbg_generate(&ctx->info, &ctx->master, sizeof(seed), seed, 0, NULL);
    kprng_unlock(&ctx->lock, state);
    if (rc == 0) {
        if (gen->ready != 0) {
            rc =
                ccctrdrbg_reseed(&ctx->info, &gen->drbg, sizeof(seed), seed, sizeof(index), &index);
        }
        else {
            rc = ccctrdrbg_init(&ctx->info, &gen->drbg, sizeof(seed), seed, sizeof(index), &index,
                                0, NULL);
        }
    }
    cc_clear(sizeof(seed), seed);
    if (rc != 0) {
        kprng_fail();
    }
    gen->epoch = epoch;
    gen->ready = 1;
}

static struct kprng_gen *kprng_gen_at(struct cckprng_ctx *ctx, unsigned gen_idx)
{
    return &ctx->gens[gen_idx % ctx->ngens];
}

static void kprng_refresh(struct cckprng_ctx *ctx);

static void kprng_init_with_getentropy(struct cckprng_ctx *ctx, unsigned max_ngens,
                                       size_t seed_nbytes, const void *seed, size_t nonce_nbytes,
                                       const void *nonce, cckprng_getentropy_fn getentropy,
                                       void *getentropy_arg)
{
    if (ctx == NULL || seed == NULL || seed_nbytes < KPRNG_KEY_NBYTES ||
        (nonce_nbytes != 0 && nonce == NULL)) {
        kprng_fail();
    }
    cc_clear(sizeof(*ctx), ctx);
    ccctrdrbg_init_info(&ctx->info, KPRNG_KEY_NBYTES);
    if (ccctrdrbg_init(&ctx->info, &ctx->master, seed_nbytes, seed, nonce_nbytes, nonce,
                       sizeof(kprng_personalization), kprng_personalization) != 0) {
        kprng_fail();
    }
    ctx->getentropy = getentropy;
    ctx->getentropy_arg = getentropy_arg;
    ctx->ngens = max_ngens == 0 ? 1 : (max_ngens < KPRNG_MAX_GENS ? max_ngens : KPRNG_MAX_GENS);
    __atomic_store_n(&ctx->ready, 1u, __ATOMIC_RELEASE);
    kprng_refresh(ctx);
}

static void kprng_initgen(struct cckprng_ctx *ctx, unsigned gen_idx)
{
    struct kprng_gen *gen;
    uint64_t state;

    kprng_check(ctx);
    gen = kprng_gen_at(ctx, gen_idx);
    if (kprng_master_worn(ctx)) {
        kprng_master_renew(ctx);
    }
    /* One in use is not waited for: kprng_generate() seeds it before it gives
       any output. */
    state = kprng_mask();
    if (kprng_trylock(&gen->lock)) {
        if (gen->ready == 0) {
            kprng_gen_seed(ctx, gen);
        }
        kprng_unlock(&gen->lock, state);
    }
    else {
        kprng_unmask(state);
    }
}

static void kprng_reseed(struct cckprng_ctx *ctx, size_t entropy_nbytes, const void *entropy)
{
    uint64_t state;

    kprng_check(ctx);
    if (entropy_nbytes != 0 && entropy == NULL) {
        kprng_fail();
    }
    state = kprng_lock(&ctx->lock);
    kprng_master_mix(ctx, entropy_nbytes, entropy, 1);
    kprng_unlock(&ctx->lock, state);
}

static void kprng_refresh(struct cckprng_ctx *ctx)
{
    unsigned char entropy[KPRNG_ENTROPY_NBYTES];
    size_t nbytes = sizeof(entropy);
    int32_t samples;
    uint64_t state;

    kprng_check(ctx);
    if (ctx->getentropy == NULL) {
        return;
    }
    samples = kprng_fetch(ctx, &nbytes, entropy);
    if (samples > 0) {
        state = kprng_lock(&ctx->lock);
        ctx->pending_samples += (uint64_t)samples;
        kprng_master_mix(ctx, nbytes, entropy, ctx->pending_samples >= KPRNG_RESEED_SAMPLES);
        if (ctx->pending_samples >= KPRNG_RESEED_SAMPLES) {
            ctx->pending_samples = 0;
        }
        kprng_unlock(&ctx->lock, state);
    }
    cc_clear(sizeof(entropy), entropy);
}

static void kprng_generate(struct cckprng_ctx *ctx, unsigned gen_idx, size_t out_nbytes, void *out)
{
    unsigned char *p = out;

    kprng_check(ctx);
    if (out_nbytes > CCKPRNG_GENERATE_MAX_NBYTES || (out_nbytes != 0 && out == NULL)) {
        kprng_fail();
    }
    gen_idx %= ctx->ngens;
    /* One piece for each time a generator is held; the next one starts its
       search at the generator that served the last. */
    while (out_nbytes > 0) {
        const size_t n = out_nbytes < KPRNG_PIECE_NBYTES ? out_nbytes : KPRNG_PIECE_NBYTES;
        uint64_t state;
        struct kprng_gen *gen = kprng_take(ctx, gen_idx, &state);

        if (kprng_gen_stale(ctx, gen)) {
            kprng_gen_seed(ctx, gen);
        }
        if (ccctrdrbg_generate(&ctx->info, &gen->drbg, n, p, 0, NULL) != 0) {
            kprng_fail();
        }
        gen_idx = (unsigned)(gen - ctx->gens);
        kprng_unlock(&gen->lock, state);
        p += n;
        out_nbytes -= n;
    }
}

static const struct cckprng_funcs kprng_funcs = {
    .init_with_getentropy = kprng_init_with_getentropy,
    .initgen = kprng_initgen,
    .reseed = kprng_reseed,
    .refresh = kprng_refresh,
    .generate = kprng_generate,
};

const struct cckprng_funcs *cckeckext_kprng_funcs(struct cckprng_ctx **ctx)
{
    if (ctx != NULL) {
        *ctx = &kprng_storage;
    }
    return &kprng_funcs;
}

/*
 * The same generators behind the ccrng interface. kprng_generate() takes a
 * free generator, so callers on several CPUs need no lock of their own. It
 * does not refresh from the entropy source: a ccrng caller may hold a
 * spinlock, and the source takes a mutex. read_random() does the refreshing,
 * and new entropy reaches this path through the shared epoch.
 */
static int kprng_rng_generate(struct ccrng_state *rng, size_t out_len, void *out)
{
    unsigned char *p = out;

    (void)rng;
    if (out_len != 0 && out == NULL) {
        return -1;
    }
    while (out_len > 0) {
        size_t n = out_len < CCKPRNG_GENERATE_MAX_NBYTES ? out_len : CCKPRNG_GENERATE_MAX_NBYTES;

        kprng_generate(&kprng_storage, 0, n, p);
        p += n;
        out_len -= n;
    }
    return 0;
}

static struct ccrng_state kprng_rng = {kprng_rng_generate};

struct ccrng_state *cckeckext_kprng_rng(void)
{
    return __atomic_load_n(&kprng_storage.ready, __ATOMIC_ACQUIRE) != 0 ? &kprng_rng : NULL;
}
