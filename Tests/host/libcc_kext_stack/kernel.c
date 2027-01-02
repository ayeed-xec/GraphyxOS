/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The stack of the operations that raise to a power modulo the whole modulus,
 * at the longest modulus the kernel takes (4096 bits, ADR-646), in a library
 * compiled as the kernel compiles it. A kernel thread has 16 KiB; the bound here
 * is half of it. check.c has RSA, which works modulo the primes.
 *
 * The narrow window that keeps this stack small is used by nothing else, so its
 * result is checked here against the square-and-multiply of public exponents.
 */

#include "../../../Kernel/libcc_kext/src/ccn/ccn_priv.h"

#include <corecrypto/ccdh.h>
#include <corecrypto/ccrng.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

#define STACK (1u << 20)
#define PATTERN 0xa5
#define N ((cc_size)64)
#define BITS (64 * N)
#define BOUND 8192

static int passed;
static int failed;

static void check(bool good, const char *what)
{
    if (good) {
        passed++;
    }
    else {
        failed++;
        fprintf(stderr, "failed: %s\n", what);
    }
}

/* A group of the layout ccdh.h gives: the modulus, its R^2, the generator. */
static struct {
    struct ccdh_gp gp;
    cc_unit numbers[3 * N];
} group;
static cczp_t zp = &group.gp.zp;

static cc_unit base[N], exponent[N], power[N], expected[N];
static struct ccrng_state *rng;
static int status;

static union {
    struct ccdh_full_ctx key;
    cc_unit room[2 * N + 2];
} ours, theirs;
static uint8_t secret[8 * N];
static size_t secret_len;

static void nothing(void)
{
    status = 0;
}

static void raise(void)
{
    cczp_power(zp, power, base, BITS, exponent);
    status = 0;
}

static void generate(void)
{
    status = ccdh_generate_key(&group.gp, rng, &ours.key);
}

static void agree(void)
{
    secret_len = sizeof(secret);
    status = ccdh_compute_shared_secret(&ours.key, ccdh_ctx_public(&theirs.key), &secret_len,
                                        secret, rng);
}

/* The number of bytes of its stack that `operation` wrote to. */
static size_t stack_of(void (*operation)(void))
{
    static ucontext_t here, there;
    uint8_t *stack = malloc(STACK);
    size_t low = 0;

    if (stack == NULL || getcontext(&there) != 0) {
        abort();
    }
    memset(stack, PATTERN, STACK);
    there.uc_stack.ss_sp = stack;
    there.uc_stack.ss_size = STACK;
    there.uc_link = &here;
    makecontext(&there, operation, 0);
    if (swapcontext(&here, &there) != 0) {
        abort();
    }
    while (low < STACK && stack[low] == PATTERN) {
        low++;
    }
    free(stack);
    return STACK - low;
}

static void measure(const char *name, void (*operation)(void), size_t least)
{
    const size_t used = stack_of(operation) - least;

    check(status == 0, name);
    printf("%6zu  %s, %u bits\n", used, name, (unsigned)BITS);
    if (used > BOUND) {
        fprintf(stderr, "above %d: ", BOUND);
    }
    check(used <= BOUND, name);
}

int main(void)
{
    static const uint8_t seed[48] = "the seed of this test";
    static cc_unit ws[CCZP_INIT_WS(N) + CCZP_POW_VARTIME_WS(N) + N];
    size_t least;

    check(CCZP_MAX_N == N, "the library was compiled for the kernel");
    check(ccrng_seed(sizeof(seed), seed, 0, NULL, 0, NULL) == 0, "the generator takes a seed");
    rng = ccrng_get();

    /* An odd modulus of full length; a stack does not ask for a prime. */
    group.gp.exponent_bits = BITS;
    CCZP_N(zp) = N;
    for (cc_size i = 0; i < N; i++) {
        cczp_prime_writable(zp)[i] = 0x9e3779b97f4a7c15ULL * (i + 1) | 1;
        base[i] = 0xc2b2ae3d27d4eb4fULL * (i + 3);
        exponent[i] = 0x165667b19e3779f9ULL * (i + 7);
    }
    cczp_prime_writable(zp)[N - 1] |= (cc_unit)1 << 63;
    base[N - 1] >>= 1;
    check(cczp_init(zp) == 0, "the modulus");
    ccn_seti(N, ws, 2);
    cczp_to_mont(zp, group.numbers + 2 * N, ws, ws + N);

    /* Once before it counts: the first call of a function of the C library
       goes through the dynamic linker, on this stack. */
    raise();
    generate();
    theirs.key.gp = &group.gp;
    ccn_set(N, ccdh_ctx_y(&theirs.key), base);
    agree();

    least = stack_of(nothing);
    measure("cczp_power", raise, least);
    cczp_to_mont(zp, expected, base, ws);
    cczp_pow_vartime(zp, expected, expected, BITS, exponent, ws);
    cczp_from_mont(zp, expected, expected, ws);
    check(ccn_cmp(N, power, expected) == 0, "cczp_power gives the power");

    measure("ccdh_generate_key", generate, least);
    measure("ccdh_compute_shared_secret", agree, least);
    cczp_to_mont(zp, expected, base, ws);
    cczp_pow_vartime(zp, expected, expected, BITS, ccdh_ctx_x(&ours.key), ws);
    cczp_from_mont(zp, expected, expected, ws);
    check(secret_len == ccn_write_uint_size(N, expected), "the length of the secret");
    ccn_write_uint(N, expected, secret_len, (uint8_t *)ws);
    check(memcmp(secret, ws, secret_len) == 0, "ccdh_compute_shared_secret gives the power");

    printf("libcc_kext_stack kernel: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
