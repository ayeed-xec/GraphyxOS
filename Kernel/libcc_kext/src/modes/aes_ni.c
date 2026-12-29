/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The AES-NI backend: one `aesenc` per round on the round keys the portable
 * schedule already produced, so both backends share a key schedule and a
 * caller cannot tell them apart except in speed. Eight blocks are kept in
 * flight where the mode allows it (ECB, CTR, CBC decrypt); CBC encryption is
 * serial by definition and runs one block at a time.
 *
 * The portable schedule keeps each round-key word big-endian, so turning it
 * into a vector costs one byte shuffle, which is why this backend needs SSSE3
 * as well as AES. A run of blocks shuffles the keys once into a stack array
 * (`load_round_keys`); a single block shuffles each key as it is used and
 * keeps no copy.
 *
 * The instruction is constant-time in the data and the key, as the bitsliced
 * path is, so selecting it cannot weaken a caller's timing properties.
 *
 * Compiles to nothing where the assembler has no AES; `ccaes_ni_impl()`
 * returns NULL there and `ccaes_impl()` falls back to the portable path.
 */

#include <corecrypto/ccaes.h>

#if defined(__x86_64__) || defined(__i386__)

#include <tmmintrin.h>
#include <wmmintrin.h>

#include "../cpu/cc_cpu.h"
#include "aes_priv.h"

#define CC_AES_TARGET __attribute__((target("aes,ssse3")))

#define CC_NI_MAX_ROUNDS 14

/* The portable schedule keeps each round-key word big-endian (b0 in the top
 * byte, as `add_round_key` reads it); the instruction wants the sixteen bytes
 * in place order, so each word is swapped on the way in. */
CC_AES_TARGET static __m128i load_key(const struct ccaes_key *key, unsigned round)
{
    const __m128i flip = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);

    return _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(key->rk + 4 * round)),
                            flip);
}

/* Round keys in instruction order, once per call. */
CC_AES_TARGET static void load_round_keys(const struct ccaes_key *key,
                                          __m128i rk[CC_NI_MAX_ROUNDS + 1])
{
    for (unsigned r = 0; r <= key->rounds; r++) {
        rk[r] = load_key(key, r);
    }
}

/* The same, with the InvMixColumns the decrypt round expects folded into the
 * middle rounds. */
CC_AES_TARGET static void load_decrypt_keys(const struct ccaes_key *key,
                                            __m128i dk[CC_NI_MAX_ROUNDS + 1])
{
    load_round_keys(key, dk);
    for (unsigned r = 1; r < key->rounds; r++) {
        dk[r] = _mm_aesimc_si128(dk[r]);
    }
}

CC_AES_TARGET static __m128i encrypt_with(__m128i block, const __m128i *rk, unsigned rounds)
{
    __m128i x = _mm_xor_si128(block, rk[0]);

    for (unsigned round = 1; round < rounds; round++) {
        x = _mm_aesenc_si128(x, rk[round]);
    }
    return _mm_aesenclast_si128(x, rk[rounds]);
}

CC_AES_TARGET static __m128i decrypt_with(__m128i block, const __m128i *dk, unsigned rounds)
{
    __m128i x = _mm_xor_si128(block, dk[rounds]);

    for (unsigned round = rounds; round-- > 1;) {
        x = _mm_aesdec_si128(x, dk[round]);
    }
    return _mm_aesdeclast_si128(x, dk[0]);
}

CC_AES_TARGET static void ni_encrypt_blocks(const struct ccaes_key *key, size_t nblocks,
                                            const void *in, void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    __m128i rk[CC_NI_MAX_ROUNDS + 1];
    const unsigned rounds = key->rounds;
    size_t i = 0;

    if (nblocks == 1) {
        __m128i x =
            _mm_xor_si128(_mm_loadu_si128((const __m128i *)(const void *)src), load_key(key, 0));

        for (unsigned round = 1; round < rounds; round++) {
            x = _mm_aesenc_si128(x, load_key(key, round));
        }
        _mm_storeu_si128((__m128i *)(void *)dst, _mm_aesenclast_si128(x, load_key(key, rounds)));
        return;
    }
    load_round_keys(key, rk);
    for (; i + 8 <= nblocks; i += 8) {
        __m128i b0 = encrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 0))), rk, rounds);
        __m128i b1 = encrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 1))), rk, rounds);
        __m128i b2 = encrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 2))), rk, rounds);
        __m128i b3 = encrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 3))), rk, rounds);
        __m128i b4 = encrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 4))), rk, rounds);
        __m128i b5 = encrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 5))), rk, rounds);
        __m128i b6 = encrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 6))), rk, rounds);
        __m128i b7 = encrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 7))), rk, rounds);

        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 0)), b0);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 1)), b1);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 2)), b2);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 3)), b3);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 4)), b4);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 5)), b5);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 6)), b6);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 7)), b7);
    }
    for (; i < nblocks; i++) {
        __m128i b = _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * i));

        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * i), encrypt_with(b, rk, rounds));
    }
}

CC_AES_TARGET static void ni_decrypt_blocks(const struct ccaes_key *key, size_t nblocks,
                                            const void *in, void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    __m128i dk[CC_NI_MAX_ROUNDS + 1];
    const unsigned rounds = key->rounds;
    size_t i = 0;

    if (nblocks == 1) {
        __m128i x = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(const void *)src),
                                  load_key(key, rounds));

        for (unsigned round = rounds; round-- > 1;) {
            x = _mm_aesdec_si128(x, _mm_aesimc_si128(load_key(key, round)));
        }
        _mm_storeu_si128((__m128i *)(void *)dst, _mm_aesdeclast_si128(x, load_key(key, 0)));
        return;
    }
    load_decrypt_keys(key, dk);
    for (; i + 8 <= nblocks; i += 8) {
        __m128i b0 = decrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 0))), dk, rounds);
        __m128i b1 = decrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 1))), dk, rounds);
        __m128i b2 = decrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 2))), dk, rounds);
        __m128i b3 = decrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 3))), dk, rounds);
        __m128i b4 = decrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 4))), dk, rounds);
        __m128i b5 = decrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 5))), dk, rounds);
        __m128i b6 = decrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 6))), dk, rounds);
        __m128i b7 = decrypt_with(
            _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + 7))), dk, rounds);

        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 0)), b0);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 1)), b1);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 2)), b2);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 3)), b3);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 4)), b4);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 5)), b5);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 6)), b6);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + 7)), b7);
    }
    for (; i < nblocks; i++) {
        __m128i b = _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * i));

        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * i), decrypt_with(b, dk, rounds));
    }
}

CC_AES_TARGET static void ni_cbc_encrypt(const struct ccaes_key *key, unsigned char *iv,
                                         size_t nblocks, const void *in, void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    __m128i rk[CC_NI_MAX_ROUNDS + 1];
    __m128i chain = _mm_loadu_si128((const __m128i *)(const void *)iv);
    const unsigned rounds = key->rounds;

    load_round_keys(key, rk);
    for (size_t i = 0; i < nblocks; i++) {
        __m128i b = _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * i));

        chain = encrypt_with(_mm_xor_si128(b, chain), rk, rounds);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * i), chain);
    }
    _mm_storeu_si128((__m128i *)(void *)iv, chain);
}

int ccaes_vaes256_gcm_blocks(const struct ccaes_key *key, const uint64_t h[2], uint64_t y[2],
                             unsigned char *counter, size_t nblocks, const void *in, void *out,
                             int decrypt, unsigned char *keystream) __attribute__((weak));
int ccaes_ni_gcm_blocks(const struct ccaes_key *key, const uint64_t h[2], uint64_t y[2],
                        unsigned char *counter, size_t nblocks, const void *in, void *out,
                        int decrypt, unsigned char *keystream) __attribute__((weak));

/* The fused GCM batch, chosen once per call for the run of whole blocks the
 * mode hands over. VAES256 folds two blocks per instruction where the CPU has
 * it; AES-NI with PCLMULQDQ and SSSE3 folds eight blocks through the 128-bit
 * kernel otherwise. Below eight blocks the mode's own batch loop is kept, so
 * a short message pays neither kernel's setup. */
static int ni_gcm_blocks(const struct ccaes_key *key, const uint64_t h[2], uint64_t y[2],
                         unsigned char *counter, size_t nblocks, const void *in, void *out,
                         int decrypt, unsigned char *keystream)
{
    if (nblocks < 8) {
        return -1;
    }
    if (ccaes_vaes256_gcm_blocks != 0 && cc_cpu_has(CC_CPU_VAES256) &&
        cc_cpu_has(CC_CPU_VPCLMUL) && cc_cpu_has(CC_CPU_AVX2)) {
        return ccaes_vaes256_gcm_blocks(key, h, y, counter, nblocks, in, out, decrypt, keystream);
    }
    if (ccaes_ni_gcm_blocks != 0 && cc_cpu_has(CC_CPU_AES) && cc_cpu_has(CC_CPU_CLMUL) &&
        cc_cpu_has(CC_CPU_SSSE3)) {
        return ccaes_ni_gcm_blocks(key, h, y, counter, nblocks, in, out, decrypt, keystream);
    }
    return -1;
}

static const struct ccaes_impl ni = {
    .name = "aes-ni",
    .encrypt_blocks = ni_encrypt_blocks,
    .decrypt_blocks = ni_decrypt_blocks,
    .cbc_encrypt = ni_cbc_encrypt,
    .gcm_blocks = ni_gcm_blocks,
};

CC_AES_TARGET uint32_t ccaes_ni_sub_word(uint32_t w)
{
    return (uint32_t)_mm_cvtsi128_si32(_mm_aeskeygenassist_si128(_mm_set1_epi32((int)w), 0));
}

const struct ccaes_impl *ccaes_ni_impl(void)
{
    return &ni;
}

#endif /* __x86_64__ || __i386__ */
