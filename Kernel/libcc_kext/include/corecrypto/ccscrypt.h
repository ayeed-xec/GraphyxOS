/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * scrypt (RFC 7914), in the shape Apple's `ccscrypt` has: the caller owns the
 * memory. ROMix needs 128*r*N bytes of it, which at the parameters people
 * actually use (N = 2^15, r = 8) is 32 MiB — far more than a kext should take
 * off its own stack, and a kext cannot call malloc, so the workspace is the
 * caller's to supply and this header says how much.
 *
 * `struct ccscrypt_ctx` is that pointer, nothing else: the function never keeps
 * state between calls, so one context serves every derivation on a CPU.
 */

#ifndef _CORECRYPTO_CCSCRYPT_H_
#define _CORECRYPTO_CCSCRYPT_H_

#include <stddef.h>
#include <stdint.h>

struct ccscrypt_ctx {
    void *buf;
};

/* Bytes `ccscrypt` will touch at these parameters: 128*r*(N + p + 2). 0 if
 * the parameters are outside RFC 7914's limits (N a power of two above 1, r
 * and p at least 1, 128*r*p below 2^30). */
size_t ccscrypt_workspace_nbytes(uint64_t N, unsigned r, unsigned p);

/*
 * scrypt(password, salt, N, r, p) into `key_nbytes` of `key`. The context must
 * already point at `ccscrypt_workspace_nbytes(N, r)` bytes. Returns 0, or -1
 * for invalid parameters or a NULL buffer, in which case `key` is cleared.
 */
int ccscrypt(struct ccscrypt_ctx *ctx, size_t password_nbytes, const void *password,
             size_t salt_nbytes, const void *salt, uint64_t N, unsigned r, unsigned p,
             size_t key_nbytes, void *key);

#endif /* _CORECRYPTO_CCSCRYPT_H_ */
