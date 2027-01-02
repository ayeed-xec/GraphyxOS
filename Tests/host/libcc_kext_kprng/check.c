/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/ccctrdrbg.h>
#include <corecrypto/cckext.h>
#include <corecrypto/cckprng.h>
#include <corecrypto/ccrand.h>

#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int passed;
static int failed;

static void check(int ok, const char *what)
{
    if (ok) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

static unsigned char seed[64];
static const uint64_t nonce = 0x0123456789abcdefULL;

static int32_t source_samples;
static unsigned char source_byte;
static int source_calls;
static size_t source_nbytes = 64;
static int source_draws;

static const struct cckprng_funcs *funcs;
static struct cckprng_ctx *ctx;

static int32_t source(size_t *nbytes, void *out, void *arg)
{
    (void)arg;
    source_calls++;
    /* An entropy source may sleep, and may itself want random bytes. */
    if (source_draws) {
        unsigned char drawn[8];

        source_draws = 0;
        funcs->generate(ctx, 0, sizeof(drawn), drawn);
    }
    if (*nbytes < 64) {
        abort();
    }
    memset(out, source_byte, 64);
    *nbytes = source_nbytes;
    return source_samples;
}

static void boot(unsigned ngens, int32_t samples)
{
    source_samples = samples;
    source_byte = 0x5a;
    funcs->init_with_getentropy(ctx, ngens, sizeof(seed), seed, sizeof(nonce), &nonce, source,
                                NULL);
}

static void model_gen(struct ccctrdrbg_info *info, struct ccctrdrbg_state *master,
                      struct ccctrdrbg_state *gen, uint32_t index)
{
    unsigned char s[48];

    if (ccctrdrbg_generate(info, master, sizeof(s), s, 0, NULL) != 0 ||
        ccctrdrbg_init(info, gen, sizeof(s), s, sizeof(index), &index, 0, NULL) != 0) {
        abort();
    }
}

static void model_reseed_gen(struct ccctrdrbg_info *info, struct ccctrdrbg_state *master,
                             struct ccctrdrbg_state *gen, uint32_t index)
{
    unsigned char s[48];

    if (ccctrdrbg_generate(info, master, sizeof(s), s, 0, NULL) != 0 ||
        ccctrdrbg_reseed(info, gen, sizeof(s), s, sizeof(index), &index) != 0) {
        abort();
    }
}

static void model_boot(struct ccctrdrbg_info *info, struct ccctrdrbg_state *master)
{
    static const unsigned char ps[] = "GRAPHYX cckprng";

    ccctrdrbg_init_info(info, 32);
    if (ccctrdrbg_init(info, master, sizeof(seed), seed, sizeof(nonce), &nonce, sizeof(ps), ps) !=
        0) {
        abort();
    }
}

static void test_model(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state master, gen0, gen3;
    unsigned char want[3000], got[3000], extra[100];
    size_t lens[] = {0, 1, 15, 16, 17, 31, 32, 33, 64, 1000, 3000};

    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
        boot(8, 0);
        funcs->initgen(ctx, 0);
        funcs->generate(ctx, 0, lens[i], got);
        model_boot(&info, &master);
        model_gen(&info, &master, &gen0, 0);
        if (ccctrdrbg_generate(&info, &gen0, lens[i], want, 0, NULL) != 0) {
            abort();
        }
        check(memcmp(want, got, lens[i]) == 0, "generator 0 matches the CTR_DRBG model");
    }

    boot(8, 0);
    funcs->initgen(ctx, 3);
    funcs->initgen(ctx, 0);
    funcs->generate(ctx, 0, 100, got);
    funcs->generate(ctx, 3, 100, extra);
    model_boot(&info, &master);
    model_gen(&info, &master, &gen3, 3);
    model_gen(&info, &master, &gen0, 0);
    ccctrdrbg_generate(&info, &gen0, 100, want, 0, NULL);
    check(memcmp(want, got, 100) == 0, "seeding order follows initgen order (gen 0)");
    ccctrdrbg_generate(&info, &gen3, 100, want, 0, NULL);
    check(memcmp(want, extra, 100) == 0, "seeding order follows initgen order (gen 3)");
    check(memcmp(got, extra, 100) != 0, "generators differ");

    boot(8, 0);
    funcs->generate(ctx, 5, 64, got);
    model_boot(&info, &master);
    model_gen(&info, &master, &gen0, 5);
    ccctrdrbg_generate(&info, &gen0, 64, want, 0, NULL);
    check(memcmp(want, got, 64) == 0, "generate seeds a generator initgen never saw");

    {
        unsigned char e[64];

        memset(e, 0xc3, sizeof(e));
        boot(8, 0);
        funcs->generate(ctx, 1, 32, got);
        funcs->reseed(ctx, sizeof(e), e);
        funcs->generate(ctx, 1, 32, got + 32);
        model_boot(&info, &master);
        model_gen(&info, &master, &gen0, 1);
        ccctrdrbg_generate(&info, &gen0, 32, want, 0, NULL);
        ccctrdrbg_reseed(&info, &master, sizeof(e), e, 0, NULL);
        model_reseed_gen(&info, &master, &gen0, 1);
        ccctrdrbg_generate(&info, &gen0, 32, want + 32, 0, NULL);
        check(memcmp(want, got, 64) == 0, "reseed of 64 bytes reaches the generator");

        boot(8, 0);
        funcs->generate(ctx, 1, 32, got);
        funcs->reseed(ctx, 16, e);
        funcs->generate(ctx, 1, 32, got + 32);
        model_boot(&info, &master);
        model_gen(&info, &master, &gen0, 1);
        ccctrdrbg_generate(&info, &gen0, 32, want, 0, NULL);
        ccctrdrbg_generate(&info, &master, 0, NULL, 16, e);
        model_reseed_gen(&info, &master, &gen0, 1);
        ccctrdrbg_generate(&info, &gen0, 32, want + 32, 0, NULL);
        check(memcmp(want, got, 64) == 0, "reseed shorter than a key is mixed as input");

        boot(8, 0);
        funcs->generate(ctx, 1, 32, got);
        funcs->reseed(ctx, 0, NULL);
        funcs->generate(ctx, 1, 32, got + 32);
        model_boot(&info, &master);
        model_gen(&info, &master, &gen0, 1);
        ccctrdrbg_generate(&info, &gen0, 32, want, 0, NULL);
        model_reseed_gen(&info, &master, &gen0, 1);
        ccctrdrbg_generate(&info, &gen0, 32, want + 32, 0, NULL);
        check(memcmp(want, got, 64) == 0, "empty reseed still moves the generators on");
    }

    {
        unsigned char e[64];

        memset(e, 0x5a, sizeof(e));
        boot(8, 200);
        funcs->generate(ctx, 2, 48, got);
        model_boot(&info, &master);
        ccctrdrbg_reseed(&info, &master, sizeof(e), e, 0, NULL);
        model_gen(&info, &master, &gen0, 2);
        ccctrdrbg_generate(&info, &gen0, 48, want, 0, NULL);
        check(memcmp(want, got, 48) == 0, "boot mixes the entropy source");

        boot(8, 0);
        funcs->generate(ctx, 2, 32, got);
        source_samples = 10;
        source_calls = 0;
        funcs->refresh(ctx);
        check(source_calls == 1, "refresh asks the entropy source once");
        funcs->generate(ctx, 2, 32, got + 32);
        model_boot(&info, &master);
        model_gen(&info, &master, &gen0, 2);
        ccctrdrbg_generate(&info, &gen0, 32, want, 0, NULL);
        ccctrdrbg_generate(&info, &gen0, 32, want + 32, 0, NULL);
        check(memcmp(want, got, 64) == 0, "few samples leave the generator alone");

        source_samples = 200;
        funcs->refresh(ctx);
        funcs->generate(ctx, 2, 32, got);
        ccctrdrbg_reseed(&info, &master, sizeof(e), e, 0, NULL);
        ccctrdrbg_reseed(&info, &master, sizeof(e), e, 0, NULL);
        model_reseed_gen(&info, &master, &gen0, 2);
        ccctrdrbg_generate(&info, &gen0, 32, want, 0, NULL);
        check(memcmp(want, got, 32) == 0, "enough samples reseed the generator");

        boot(8, 0);
        funcs->generate(ctx, 2, 32, got);
        source_samples = -1;
        funcs->refresh(ctx);
        funcs->generate(ctx, 2, 32, got + 32);
        funcs->reseed(ctx, 0, NULL);
        funcs->generate(ctx, 2, 32, got + 64);
        model_boot(&info, &master);
        model_gen(&info, &master, &gen0, 2);
        ccctrdrbg_generate(&info, &gen0, 32, want, 0, NULL);
        ccctrdrbg_generate(&info, &gen0, 32, want + 32, 0, NULL);
        model_reseed_gen(&info, &master, &gen0, 2);
        ccctrdrbg_generate(&info, &gen0, 32, want + 64, 0, NULL);
        check(memcmp(want, got, 96) == 0, "failed health test: entropy not used");
    }
}

static void test_no_source(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state master, gen;
    unsigned char want[64], got[64];

    funcs->init_with_getentropy(ctx, 8, sizeof(seed), seed, sizeof(nonce), &nonce, NULL, NULL);
    funcs->refresh(ctx);
    funcs->generate(ctx, 0, sizeof(got), got);
    model_boot(&info, &master);
    model_gen(&info, &master, &gen, 0);
    ccctrdrbg_generate(&info, &gen, sizeof(want), want, 0, NULL);
    check(memcmp(want, got, sizeof(got)) == 0, "no entropy source: refresh does nothing");
}

static void test_wrap(void)
{
    unsigned char a[64], b[64];

    boot(4, 0);
    funcs->generate(ctx, 1, sizeof(a), a);
    boot(4, 0);
    funcs->generate(ctx, 5, sizeof(b), b);
    check(memcmp(a, b, sizeof(a)) == 0, "generator index wraps at the count");

    boot(0, 0);
    funcs->generate(ctx, 7, sizeof(a), a);
    boot(1, 0);
    funcs->generate(ctx, 0, sizeof(b), b);
    check(memcmp(a, b, sizeof(a)) == 0, "zero generators means one");

    boot(100000, 0);
    funcs->generate(ctx, 99999, sizeof(a), a);
    check(1, "huge generator count is capped");
}

static void test_large(void)
{
    size_t n = CCKPRNG_GENERATE_MAX_NBYTES;
    unsigned char *a = malloc(n);
    unsigned char *b = malloc(n);
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state master, gen;
    int same = 1;

    if (a == NULL || b == NULL) {
        abort();
    }
    boot(8, 0);
    funcs->generate(ctx, 0, n, a);
    model_boot(&info, &master);
    model_gen(&info, &master, &gen, 0);
    /* One generator is held for 4 KiB at a time. */
    for (size_t off = 0; off < n; off += 4096) {
        if (ccctrdrbg_generate(&info, &gen, 4096, b + off, 0, NULL) != 0) {
            abort();
        }
    }
    same = memcmp(a, b, n) == 0;
    check(same, "1 MiB is 256 pieces of 4 KiB");
    free(a);
    free(b);
}

static int traps(void (*fn)(void))
{
    pid_t pid = fork();
    int status = 0;

    if (pid < 0) {
        abort();
    }
    if (pid == 0) {
        fn();
        _exit(0);
    }
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && (WTERMSIG(status) == SIGILL || WTERMSIG(status) == SIGTRAP);
}

static void before_init(void)
{
    unsigned char b[16];

    funcs->generate(ctx, 0, sizeof(b), b);
}

static void too_long(void)
{
    static unsigned char b[CCKPRNG_GENERATE_MAX_NBYTES + 1];

    boot(8, 0);
    funcs->generate(ctx, 0, sizeof(b), b);
}

static void null_out(void)
{
    boot(8, 0);
    funcs->generate(ctx, 0, 16, NULL);
}

static void short_seed(void)
{
    funcs->init_with_getentropy(ctx, 8, 31, seed, 0, NULL, source, NULL);
}

static void null_seed(void)
{
    funcs->init_with_getentropy(ctx, 8, 64, NULL, 0, NULL, source, NULL);
}

static void null_nonce(void)
{
    funcs->init_with_getentropy(ctx, 8, 64, seed, 8, NULL, source, NULL);
}

static void null_reseed(void)
{
    boot(8, 0);
    funcs->reseed(ctx, 16, NULL);
}

static void null_ctx(void)
{
    unsigned char b[16];

    boot(8, 0);
    funcs->generate(NULL, 0, sizeof(b), b);
}

static void test_refusals(void)
{
    unsigned char b[1];

    check(traps(before_init), "generate before init stops");
    check(traps(too_long), "more than 1 MiB stops");
    check(traps(null_out), "NULL output stops");
    check(traps(short_seed), "seed shorter than a key stops");
    check(traps(null_seed), "NULL seed stops");
    check(traps(null_nonce), "NULL nonce with a length stops");
    check(traps(null_reseed), "NULL reseed with a length stops");
    check(traps(null_ctx), "NULL context stops");
    boot(8, 0);
    funcs->generate(ctx, 0, 0, NULL);
    funcs->generate(ctx, 0, 0, b);
    check(1, "zero-length generate is fine");
}

struct kprng_prefix {
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state master;
};

static uint64_t *master_counter(void)
{
    return &((struct kprng_prefix *)(void *)ctx)->master.reseed_counter;
}

/* One generator of kprng.c, and where the first of them is. */
struct kprng_gen_view {
    struct ccctrdrbg_state drbg;
    uint64_t epoch;
    uint32_t lock;
    uint32_t ready;
} __attribute__((aligned(64)));

struct kprng_view {
    struct kprng_prefix prefix;
    cckprng_getentropy_fn getentropy;
    void *getentropy_arg;
    uint64_t epoch;
    uint64_t pending_samples;
    uint32_t health_failures;
    uint32_t lock;
    uint32_t ready;
    unsigned ngens;
    struct kprng_gen_view gens[];
};

static void initgen_taken(void)
{
    alarm(5);
    funcs->initgen(ctx, 1);
    /* The answer "it came back"; SIGALRM is the other one. */
    __builtin_trap();
}

/*
 * A thread that draws from a generator may lose its CPU with the generator
 * claimed. The thread that took the CPU must not wait for it in initgen.
 */
static void test_initgen_taken(void)
{
    struct kprng_gen_view *gens = ((struct kprng_view *)(void *)ctx)->gens;
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state master, gen;
    unsigned char want[16], got[16];

    boot(4, 0);
    funcs->initgen(ctx, 0);
    check(gens[0].ready == 1 && gens[0].lock == 0 && gens[1].ready == 0,
          "initgen seeds its generator and no other");
    gens[1].lock = 1;
    check(traps(initgen_taken), "initgen does not wait for a generator in use");
    gens[1].lock = 0;
    funcs->generate(ctx, 1, sizeof(got), got);
    model_boot(&info, &master);
    model_gen(&info, &master, &gen, 0);
    model_gen(&info, &master, &gen, 1);
    ccctrdrbg_generate(&info, &gen, sizeof(want), want, 0, NULL);
    check(memcmp(want, got, sizeof(got)) == 0,
          "a generator initgen left is seeded when it is used");
}

static void unhealthy(void)
{
    boot(8, -1);
    funcs->refresh(ctx);
    funcs->refresh(ctx);
    funcs->refresh(ctx);
}

static void test_health(void)
{
    unsigned char b[16];

    boot(8, -1);
    funcs->refresh(ctx);
    funcs->refresh(ctx);
    source_samples = 1;
    funcs->refresh(ctx);
    source_samples = -1;
    funcs->refresh(ctx);
    funcs->refresh(ctx);
    funcs->refresh(ctx);
    funcs->generate(ctx, 0, sizeof(b), b);
    check(1, "three failed health tests in a row are tolerated");
    check(traps(unhealthy), "four failed health tests in a row stop");
}

static void test_bad_lengths(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state master, gen;
    unsigned char want[16], got[16];

    boot(8, 0);
    source_samples = 200;
    source_nbytes = 31;
    funcs->refresh(ctx);
    source_nbytes = 65;
    funcs->refresh(ctx);
    source_nbytes = 64;
    funcs->generate(ctx, 0, sizeof(got), got);
    model_boot(&info, &master);
    model_gen(&info, &master, &gen, 0);
    ccctrdrbg_generate(&info, &gen, sizeof(want), want, 0, NULL);
    check(memcmp(want, got, sizeof(got)) == 0, "short or oversized entropy is ignored");
}

static void test_master_renew(void)
{
    const uint64_t near = CCCTRDRBG_MAX_RESEED_INTERVAL - 4096u;
    unsigned char b[16];
    int calls;

    boot(8, 0);
    *master_counter() = near;
    calls = source_calls;
    funcs->generate(ctx, 0, sizeof(b), b);
    check(source_calls == calls + 1 && *master_counter() == near + 1,
          "no fresh entropy leaves the master counter running");
    boot(8, 1);
    *master_counter() = near - 1;
    funcs->generate(ctx, 0, sizeof(b), b);
    check(*master_counter() == near, "master below the mark is not reseeded");
    funcs->reseed(ctx, 0, NULL);
    calls = source_calls;
    funcs->generate(ctx, 0, sizeof(b), b);
    check(source_calls == calls + 1 && *master_counter() == 2,
          "master near its reseed limit is reseeded from the source");
    funcs->init_with_getentropy(ctx, 8, sizeof(seed), seed, sizeof(nonce), &nonce, NULL, NULL);
    *master_counter() = near;
    funcs->generate(ctx, 0, sizeof(b), b);
    check(*master_counter() == near + 1, "no source leaves the master counter running");
}

static void drawing_source(void)
{
    unsigned char b[16];

    boot(1, 0);
    *master_counter() = CCCTRDRBG_MAX_RESEED_INTERVAL - 4096u;
    source_draws = 1;
    funcs->generate(ctx, 0, sizeof(b), b);
}

/* True when `fn` comes back, and does not wait for ever. */
static int finishes(void (*fn)(void))
{
    const pid_t pid = fork();
    int status = 0;

    if (pid < 0) {
        abort();
    }
    if (pid == 0) {
        alarm(10);
        fn();
        _exit(0);
    }
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* With one generator, a source that is called while that one is held and
   draws from it would wait for itself. */
static void test_source_unheld(void)
{
    check(finishes(drawing_source), "the entropy source is called with no generator held");
}

static void draw_with_three_taken(void)
{
    unsigned char b[8192];

    funcs->generate(ctx, 0, sizeof(b), b);
}

/*
 * Generators whose holders are elsewhere are passed over, for every piece of a
 * request: the one that is free serves all of it and is free again afterwards.
 */
static void test_others_taken(void)
{
    struct kprng_gen_view *gens = ((struct kprng_view *)(void *)ctx)->gens;
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state master, gen;
    unsigned char want[8192], got[8192];

    boot(4, 0);
    gens[0].lock = gens[1].lock = gens[2].lock = 1;
    check(finishes(draw_with_three_taken), "a request finds the one generator that is free");
    funcs->generate(ctx, 0, sizeof(got), got);
    check(gens[3].lock == 0 && gens[3].ready == 1 && gens[0].ready == 0 && gens[0].lock == 1,
          "the free generator is let go, and the taken ones are left alone");
    gens[0].lock = gens[1].lock = gens[2].lock = 0;
    model_boot(&info, &master);
    model_gen(&info, &master, &gen, 3);
    ccctrdrbg_generate(&info, &gen, 4096, want, 0, NULL);
    ccctrdrbg_generate(&info, &gen, 4096, want + 4096, 0, NULL);
    check(memcmp(want, got, sizeof(got)) == 0, "and gives both pieces of the request");
}

#define THREADS 8
#define ROUNDS 400
#define CHUNK 48

static unsigned char thread_out[THREADS][ROUNDS][CHUNK];

static void *worker(void *arg)
{
    unsigned t = (unsigned)(uintptr_t)arg;
    unsigned char e[64];

    memset(e, (int)t, sizeof(e));
    for (unsigned r = 0; r < ROUNDS; r++) {
        if (t % 2 == 0) {
            funcs->generate(ctx, t % 3, CHUNK, thread_out[t][r]);
        }
        else if (ccrng_generate(ccrng_get(), CHUNK, thread_out[t][r]) != 0) {
            abort();
        }
        if (r % 50 == 0) {
            funcs->reseed(ctx, sizeof(e), e);
        }
        if (r % 7 == 0) {
            funcs->initgen(ctx, t);
        }
    }
    return NULL;
}

/* The ccrng interface, which cc_rand_generate() uses, draws from the same PRNG. */
static void test_rng(void)
{
    static unsigned char big[CCKPRNG_GENERATE_MAX_NBYTES + 100];
    static unsigned char parts[CCKPRNG_GENERATE_MAX_NBYTES + 100];
    unsigned char e[64];
    unsigned char first[32];
    unsigned char second[32];
    unsigned char reseeded[32];
    int ok = 1;

    boot(4, 0);
    check(ccrng_get() != NULL && ccrng_get() == cckeckext_kprng_rng(),
          "ccrng_get is the kernel PRNG once it is seeded");
    check(ccrng_generate(ccrng_get(), sizeof(big), big) == 0, "ccrng takes a large request");
    boot(4, 0);
    funcs->generate(ctx, 0, CCKPRNG_GENERATE_MAX_NBYTES, parts);
    funcs->generate(ctx, 0, 100, parts + CCKPRNG_GENERATE_MAX_NBYTES);
    check(memcmp(big, parts, sizeof(big)) == 0, "ccrng output is the kernel PRNG's output");

    boot(4, 0);
    ok &= ccrng_generate(ccrng_get(), 32, first) == 0;
    ok &= ccrng_generate(ccrng_get(), 32, second) == 0;
    boot(4, 0);
    ok &= ccrng_generate(ccrng_get(), 32, reseeded) == 0;
    ok &= memcmp(first, reseeded, 32) == 0;
    memset(e, 9, sizeof(e));
    funcs->reseed(ctx, sizeof(e), e);
    ok &= ccrng_generate(ccrng_get(), 32, reseeded) == 0;
    check(ok && memcmp(second, reseeded, 32) != 0, "a kernel reseed reaches ccrng");

    ok = 1;
    for (int i = 0; i < 4096; i++) {
        ok &= ccrng_generate(ccrng_get(), 1, first) == 0;
    }
    check(ok, "one-byte draws never fail");
    check(ccrng_generate(ccrng_get(), 0, NULL) == 0, "ccrng accepts an empty request");
    check(ccrng_generate(ccrng_get(), 1, NULL) != 0, "ccrng refuses a NULL buffer");
}

static int cmp_chunk(const void *a, const void *b)
{
    return memcmp(a, b, CHUNK);
}

static void test_threads(void)
{
    pthread_t th[THREADS];
    int distinct = 1;

    boot(4, 0);
    for (unsigned t = 0; t < THREADS; t++) {
        pthread_create(&th[t], NULL, worker, (void *)(uintptr_t)t);
    }
    for (unsigned t = 0; t < THREADS; t++) {
        pthread_join(th[t], NULL);
    }
    qsort(thread_out, THREADS * ROUNDS, CHUNK, cmp_chunk);
    for (size_t i = 1; i < THREADS * ROUNDS; i++) {
        if (memcmp(((unsigned char *)thread_out) + (i - 1) * CHUNK,
                   ((unsigned char *)thread_out) + i * CHUNK, CHUNK) == 0) {
            distinct = 0;
        }
    }
    check(distinct, "concurrent generate, reseed and initgen never repeat output");
}

int main(void)
{
    struct cckprng_ctx *again = NULL;
    int all;

    for (size_t i = 0; i < sizeof(seed); i++) {
        seed[i] = (unsigned char)(i * 7 + 1);
    }
    funcs = cckeckext_kprng_funcs(&ctx);
    check(funcs != NULL && ctx != NULL, "provider returns a table and a context");
    check(cckeckext_kprng_funcs(NULL) == funcs, "NULL context pointer is accepted");
    cckeckext_kprng_funcs(&again);
    check(again == ctx, "one context for the kernel's lifetime");
    all = funcs->init_with_getentropy != NULL && funcs->initgen != NULL;
    all = all && funcs->reseed != NULL && funcs->refresh != NULL;
    check(all && funcs->generate != NULL, "every entry is set");

    check(cckeckext_kprng_rng() == NULL && ccrng_get() == NULL, "no ccrng before seeding");
    test_refusals();
    test_model();
    test_rng();
    test_no_source();
    test_wrap();
    test_large();
    test_threads();
    test_initgen_taken();
    test_health();
    test_master_renew();
    test_source_unheld();
    test_others_taken();
    test_bad_lengths();

    printf("libcc_kext_kprng: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
