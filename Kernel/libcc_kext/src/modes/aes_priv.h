/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The bitsliced block functions, by name, for the portable backend. Only
 * `src/modes`, the arch backends and CMAC, for the shared CBC-MAC chain,
 * include this: a caller of <corecrypto/ccaes.h> uses
 * `ccaes_encrypt_block()`, which goes through the dispatch seam, and the
 * portable backend is what that seam returns when there is no AES-NI.
 */

#ifndef LIBCC_KEXT_AES_PRIV_H
#define LIBCC_KEXT_AES_PRIV_H

#include <corecrypto/ccaes.h>

void ccaes_raw_encrypt_block(const struct ccaes_key *key, const void *in, void *out);
void ccaes_raw_decrypt_block(const struct ccaes_key *key, const void *in, void *out);

/* A mode's `init`: `ccaes_expand_key()`, with a refused length reported rather
 * than fatal. */
static inline int ccaes_mode_key(struct ccaes_key *key, size_t key_len, const void *raw)
{
    if (key_len != CCAES_KEY_SIZE_128 && key_len != CCAES_KEY_SIZE_192 &&
        key_len != CCAES_KEY_SIZE_256) {
        return CCERR_PARAMETER;
    }
    ccaes_expand_key(key, key_len, raw);
    return CCERR_OK;
}

/*
 * SubWord of the key schedule. It starts as the bitsliced circuit, which is
 * both the oracle and what a CPU without AES instructions keeps; the one-time
 * backend choice in `ccaes_impl()` swaps in the instruction version where the
 * ISA has one. Both return the FIPS 197 S-box byte for each of `w`'s four
 * bytes, in place of the word's byte order.
 */
extern uint32_t (*ccaes_sub_word)(uint32_t w);

void ccaes_cbcmac(const struct ccaes_key *key, unsigned char x[16], size_t nblocks, const void *in);

#if defined(__x86_64__) || defined(__i386__)
uint32_t ccaes_ni_sub_word(uint32_t w);
#endif

#if defined(__aarch64__)
uint32_t ccaes_armv8_sub_word(uint32_t w);
void ccaes_armv8_cbcmac(const struct ccaes_key *key, unsigned char *x, size_t nblocks,
                        const void *in);
void ccaes_armv8_kw(const struct ccaes_key *key, size_t n, unsigned char *a, unsigned char *r,
                    int wrap);
#endif

#if defined(__x86_64__) || defined(__i386__)
/* The VAES backend: the same seam, with four blocks per instruction. */
const struct ccaes_impl *ccaes_vaes_impl(void);
#endif

#endif /* LIBCC_KEXT_AES_PRIV_H */
