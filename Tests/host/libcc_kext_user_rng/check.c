/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The generator behind arc4random(), as libSystem uses it: nobody seeds it,
 * threads share it, and fork() goes through the cc_atfork_*() hooks.
 */

#include <corecrypto/cc_priv.h>
#include <corecrypto/ccrng.h>

#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/wait.h>
#include <unistd.h>

static int passed;
static int failed;
static int entropy_calls;
static bool entropy_missing;
static bool entropy_fixed;

/* Stands in for getentropy(2), which the library calls. */
int getentropy(void *buffer, size_t size)
{
    __atomic_add_fetch(&entropy_calls, 1, __ATOMIC_RELAXED);
    if (entropy_missing) {
        return -1;
    }
    if (entropy_fixed) {
        for (size_t i = 0; i < size; i++) {
            ((unsigned char *)buffer)[i] = (unsigned char)i;
        }
        return 0;
    }
    return getrandom(buffer, size, 0) == (ssize_t)size ? 0 : -1;
}

static void check(bool ok, const char *what)
{
    if (ok) {
        passed++;
        return;
    }
    failed++;
    printf("FAIL: %s\n", what);
}

static void draw(void *out, size_t length)
{
    if (ccrng_generate(ccrng_get(), length, out) != 0) {
        check(false, "a draw succeeds");
    }
}

static void check_first_use(void)
{
    unsigned char zero[32] = {0};
    unsigned char a[32] = {0};
    unsigned char b[32] = {0};

    check(ccrng_get() != NULL, "there is a generator before anybody seeds one");
    check(entropy_calls == 0, "asking for the generator costs no entropy");
    draw(a, sizeof(a));
    draw(b, sizeof(b));
    check(entropy_calls == 1, "the first draw takes entropy, the second does not");
    check(memcmp(a, zero, sizeof(a)) != 0, "a draw is not zeros");
    check(memcmp(a, b, sizeof(a)) != 0, "two draws differ");
}

/*
 * Every length around the pool's size and the pooled limit is filled to its
 * end and not beyond: over 24 draws, a byte that is written is not always 0xA5.
 */
static void check_lengths(void)
{
    static const size_t lengths[] = {0,   1,   3,   4,   8,     127,   128,
                                     129, 511, 512, 513, 65536, 65537, 200001};
    unsigned char *buffer = malloc(200001 + 16);
    bool filled = true;
    bool bounded = true;

    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        size_t length = lengths[i];
        bool last = length == 0;
        bool first = length == 0;

        for (int round = 0; round < 24; round++) {
            memset(buffer, 0xa5, length + 16);
            draw(buffer, length);
            first = first || buffer[0] != 0xa5;
            last = last || buffer[length - 1] != 0xa5;
            for (size_t j = 0; j < 16; j++) {
                bounded = bounded && buffer[length + j] == 0xa5;
            }
        }
        filled = filled && first && last;
    }
    check(filled, "every length is filled to its end");
    check(bounded, "nothing is written past the end");
    free(buffer);
}

static void check_distribution(void)
{
    enum { DRAWS = 1 << 18 };
    unsigned counts[256] = {0};
    double chi = 0;

    for (int i = 0; i < DRAWS; i++) {
        unsigned char byte;

        draw(&byte, 1);
        counts[byte]++;
    }
    for (int i = 0; i < 256; i++) {
        double expected = DRAWS / 256.0;

        chi += (counts[i] - expected) * (counts[i] - expected) / expected;
    }
    /* 255 degrees of freedom: outside this once in about 10^9 runs. */
    check(chi > 140 && chi < 410, "single bytes are uniform");
}

static void check_reseed(void)
{
    int before = entropy_calls;
    unsigned char block[256];

    for (int i = 0; i < 4097; i++) {
        draw(block, sizeof(block));
    }
    check(entropy_calls > before, "a long-lived process takes new entropy");
}

enum { THREADS = 4, DRAWS_EACH = 20000 };

static void *thread_draw(void *argument)
{
    uint64_t *out = argument;

    for (int i = 0; i < DRAWS_EACH; i++) {
        draw(&out[i], sizeof(out[i]));
    }
    return NULL;
}

static int compare(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;

    return x < y ? -1 : x > y;
}

static void check_threads(void)
{
    uint64_t *all = calloc((size_t)THREADS * DRAWS_EACH, sizeof(*all));
    pthread_t threads[THREADS];
    bool unique = true;

    for (int i = 0; i < THREADS; i++) {
        pthread_create(&threads[i], NULL, thread_draw, all + (ptrdiff_t)i * DRAWS_EACH);
    }
    for (int i = 0; i < THREADS; i++) {
        pthread_join(threads[i], NULL);
    }
    qsort(all, (size_t)THREADS * DRAWS_EACH, sizeof(*all), compare);
    for (int i = 1; i < THREADS * DRAWS_EACH; i++) {
        unique = unique && all[i] != all[i - 1];
    }
    check(unique, "threads never draw the same bytes");
    free(all);
}

/* What the child draws after a fork, with or without the hooks. */
static void child_draw(bool hooks, unsigned char out[32])
{
    int ends[2];
    pid_t child;

    if (pipe(ends) != 0) {
        abort();
    }
    if (hooks) {
        cc_atfork_prepare();
    }
    child = fork();
    if (child == 0) {
        if (hooks) {
            cc_atfork_child();
        }
        alarm(20);
        draw(out, 32);
        _exit(write(ends[1], out, 32) == 32 ? 0 : 1);
    }
    if (hooks) {
        cc_atfork_parent();
    }
    close(ends[1]);
    if (read(ends[0], out, 32) != 32) {
        check(false, "the child draws");
    }
    close(ends[0]);
    waitpid(child, NULL, 0);
}

static void check_fork(void)
{
    unsigned char parent[32];
    unsigned char child[32];

    child_draw(false, child);
    draw(parent, sizeof(parent));
    check(memcmp(parent, child, sizeof(parent)) == 0,
          "without the hooks a child repeats its parent, so this check can fail");
    child_draw(true, child);
    draw(parent, sizeof(parent));
    check(memcmp(parent, child, sizeof(parent)) != 0, "a child draws its own bytes");
}

static bool forked_dies(void (*body)(void))
{
    pid_t child = fork();
    int status = 0;

    if (child == 0) {
        alarm(20);
        body();
        _exit(0);
    }
    waitpid(child, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) != SIGALRM;
}

static void draw_without_entropy(void)
{
    unsigned char out[16];

    cc_atfork_child();
    entropy_missing = true;
    draw(out, sizeof(out));
}

static void check_no_entropy(void)
{
    check(forked_dies(draw_without_entropy), "no entropy stops the process");
}

/*
 * The output for a known seed, from OpenSSL's CTR-DRBG (AES-256-CTR, with the
 * derivation function), which run.sh passes in: the first POOL_BYTES drawn.
 */
static void check_known(const char *expected)
{
    unsigned char out[64];
    char hex[sizeof(out) * 2 + 1];

    entropy_fixed = true;
    cc_atfork_child();
    draw(out, 32);
    draw(out + 32, 32);
    for (size_t i = 0; i < sizeof(out); i++) {
        snprintf(hex + 2 * i, 3, "%02x", out[i]);
    }
    check(strcmp(hex, expected) == 0, "a known seed gives OpenSSL's output");
}

int main(int argc, char **argv)
{
    check_first_use();
    check_lengths();
    check_distribution();
    check_reseed();
    check_threads();
    check_fork();
    check_no_entropy();
    if (argc > 1) {
        check_known(argv[1]);
    }
    printf("libcc_kext_user_rng: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
