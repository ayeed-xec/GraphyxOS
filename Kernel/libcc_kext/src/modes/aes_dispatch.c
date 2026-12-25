/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Which AES backend this CPU runs on. The choice is made once, on first use,
 * and never revisited: `ccaes_impl()` is the single place in the library that
 * asks. A kext has no way to fail at load time over an optional accelerator, so
 * a machine without AES-NI simply gets the bitsliced path.
 *
 * The one write to `selected` is idempotent — every thread that races here
 * computes the same pointer value — so no lock is needed and none is taken in
 * a path a caller may reach with interrupts masked.
 */

#include <corecrypto/ccaes.h>

#include "../cpu/cc_cpu.h"
#include "aes_priv.h"

#if defined(__x86_64__) || defined(__i386__)
/* Weak: a build that leaves `aes_vaes.c` out of its unit list still links,
 * and the dispatch falls back to the narrow backend. */
const struct ccaes_impl *ccaes_vaes_impl(void) __attribute__((weak));
const struct ccaes_impl *ccaes_ni_impl(void);
#endif

#if defined(__aarch64__)
const struct ccaes_impl *ccaes_armv8_impl(void);
#endif

static void portable_encrypt_blocks(const struct ccaes_key *key, size_t nblocks, const void *in,
                                    void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;

    for (size_t i = 0; i < nblocks; i++) {
        ccaes_raw_encrypt_block(key, src + 16 * i, dst + 16 * i);
    }
}

static void portable_decrypt_blocks(const struct ccaes_key *key, size_t nblocks, const void *in,
                                    void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;

    for (size_t i = 0; i < nblocks; i++) {
        ccaes_raw_decrypt_block(key, src + 16 * i, dst + 16 * i);
    }
}

static void portable_cbc_encrypt(const struct ccaes_key *key, unsigned char *iv, size_t nblocks,
                                 const void *in, void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;

    for (size_t i = 0; i < nblocks; i++) {
        unsigned char block[16];

        for (size_t b = 0; b < 16; b++) {
            block[b] = (unsigned char)(src[16 * i + b] ^ iv[b]);
        }
        ccaes_raw_encrypt_block(key, block, iv);
        for (size_t b = 0; b < 16; b++) {
            dst[16 * i + b] = iv[b];
        }
        cc_clear(sizeof(block), block);
    }
}

static const struct ccaes_impl portable = {
    .name = "portable-bitsliced",
    .encrypt_blocks = portable_encrypt_blocks,
    .decrypt_blocks = portable_decrypt_blocks,
    .cbc_encrypt = portable_cbc_encrypt,
};

const struct ccaes_impl *ccaes_portable_impl(void)
{
    return &portable;
}

const struct ccaes_impl *ccaes_impl(void)
{
    static const struct ccaes_impl *selected;

    if (selected == 0) {
        const struct ccaes_impl *impl = 0;

#if defined(__x86_64__) || defined(__i386__)
        /* Weak: a build that leaves `aes_vaes.c` out of its unit list links
         * and gets the narrow backend instead. */
        const struct ccaes_impl *(*const vaes)(void) = ccaes_vaes_impl;

        if (vaes != 0 && cc_cpu_has(CC_CPU_AVX512F) && cc_cpu_has(CC_CPU_VAES) &&
            cc_cpu_has(CC_CPU_VPCLMUL)) {
            impl = vaes();
        }
        else if (cc_cpu_has(CC_CPU_AES) && cc_cpu_has(CC_CPU_SSSE3)) {
            impl = ccaes_ni_impl();
        }
        if (cc_cpu_has(CC_CPU_AES) && cc_cpu_has(CC_CPU_SSSE3)) {
            ccaes_sub_word = ccaes_ni_sub_word;
        }
#endif

#if defined(__aarch64__)
        if (cc_cpu_has(CC_CPU_ARM_AES)) {
            impl = ccaes_armv8_impl();
            ccaes_sub_word = ccaes_armv8_sub_word;
        }
#endif

        selected = impl != 0 ? impl : &portable;
    }
    return selected;
}

#define CBCMAC_BATCH 32

void ccaes_cbcmac(const struct ccaes_key *key, unsigned char x[16], size_t nblocks, const void *in)
{
    const struct ccaes_impl *impl = ccaes_impl();
    const unsigned char *p = (const unsigned char *)in;
    unsigned char scratch[CCAES_BLOCK_SIZE * CBCMAC_BATCH];

#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_AES)) {
        ccaes_armv8_cbcmac(key, x, nblocks, in);
        return;
    }
#endif
    while (nblocks > 0) {
        const size_t n = nblocks < CBCMAC_BATCH ? nblocks : CBCMAC_BATCH;

        impl->cbc_encrypt(key, x, n, p, scratch);
        p += n * CCAES_BLOCK_SIZE;
        nblocks -= n;
    }
    cc_clear(sizeof(scratch), scratch);
}

void ccaes_encrypt_block(const struct ccaes_key *key, const void *in, void *out)
{
    ccaes_impl()->encrypt_blocks(key, 1, in, out);
}

void ccaes_decrypt_block(const struct ccaes_key *key, const void *in, void *out)
{
    ccaes_impl()->decrypt_blocks(key, 1, in, out);
}
