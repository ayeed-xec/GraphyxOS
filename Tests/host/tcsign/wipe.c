/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ed25519_sign() leaves nothing of the private key behind. The signature is
 * made on a stack of this program's own, and afterwards that stack has no
 * eight bytes in a row of the seed, of its SHA-512 (the secret scalar before
 * and after clamping, and the nonce prefix), in either byte order: the hash
 * works on big-endian words.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

#include "ed25519.h"

extern void ed25519_sign(const uint8_t seed[32], const uint8_t *message, size_t message_length,
                         uint8_t signature[64], uint8_t public_key[32]);

#define STACK_SIZE ((size_t)1 << 18)

static uint8_t seed[32];
static uint8_t signature[64], public_key[32];
static ucontext_t home, away;

static void sign(void)
{
    static const uint8_t message[] = "a trust cache";

    ed25519_sign(seed, message, sizeof(message) - 1, signature, public_key);
}

/* How many of the 8-byte runs of `secret`, as they are and reversed, are in the stack. */
static unsigned found(const uint8_t *stack, const uint8_t *secret, size_t length)
{
    unsigned hits = 0;

    for (size_t at = 0; at + 8 <= length; at++) {
        uint8_t run[8], back[8];

        for (unsigned i = 0; i < 8; i++) {
            run[i] = secret[at + i];
            back[i] = secret[at + 7 - i];
        }
        for (size_t i = 0; i + 8 <= STACK_SIZE; i++) {
            if (memcmp(stack + i, run, 8) == 0 || memcmp(stack + i, back, 8) == 0) {
                hits++;
                break;
            }
        }
    }
    return hits;
}

int main(void)
{
    uint8_t *stack = malloc(STACK_SIZE);
    uint8_t hash[64], scalar[32];
    sha512_ctx_t sha;
    unsigned left = 0, used = 0;

    if (stack == NULL || getcontext(&away) != 0) {
        return 2;
    }
    for (unsigned i = 0; i < 32; i++) {
        seed[i] = (uint8_t)(0x61 + 7 * i);
    }
    sha512_init(&sha);
    sha512_update(&sha, seed, sizeof(seed));
    sha512_final(&sha, hash);
    memcpy(scalar, hash, 32);
    scalar[0] &= 248;
    scalar[31] &= 127;
    scalar[31] |= 64;

    memset(stack, 0xa5, STACK_SIZE);
    away.uc_stack.ss_sp = stack;
    away.uc_stack.ss_size = STACK_SIZE;
    away.uc_link = &home;
    makecontext(&away, sign, 0);
    if (swapcontext(&home, &away) != 0) {
        return 2;
    }
    for (size_t i = 0; i < STACK_SIZE; i++) {
        used += stack[i] != 0xa5;
    }
    left += found(stack, seed, sizeof(seed));
    left += found(stack, hash, sizeof(hash));
    left += found(stack, scalar, sizeof(scalar));
    /* The scan looked at a stack that the signature did use. */
    if (used < 1024 ||
        !ed25519_verify(signature, (const uint8_t *)"a trust cache", 13, public_key)) {
        printf("wipe: the signature was not made on the stack that was searched\n");
        return 2;
    }
    printf("wipe: %u runs of the private key left on the stack\n", left);
    free(stack);
    return left == 0 ? 0 : 1;
}
