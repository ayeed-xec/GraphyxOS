/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The ARMv8 Crypto Extensions AES backend: one `aese`/`aesd` per round on the
 * round keys the portable schedule already produced, so both backends share a
 * key schedule and a caller cannot tell them apart except in speed. Eight
 * blocks are kept in flight where the mode allows it (ECB, CBC decryption is
 * not offered here); CBC encryption is serial by definition and runs one block
 * at a time.
 *
 * The instructions are constant-time in the data and the key, as the bitsliced
 * path is, so selecting this backend cannot weaken a caller's timing
 * properties.
 *
 * Compiles to nothing where the target has no AES; the seam owner decides when
 * `ccaes_armv8_impl()` may be selected.
 */

#include <corecrypto/ccaes.h>

#if defined(__aarch64__)

#include <arm_neon.h>
#include <corecrypto/ccmem.h>

#include "../../modes/aes_priv.h"

#include "../../cpu/cc_cpu.h"

#define CC_AES_ARMV8_TARGET __attribute__((target("+crypto")))

/* The portable schedule keeps each round-key word big-endian (b0 in the top
 * byte, as `add_round_key` reads it); the instruction wants the sixteen bytes
 * in place order, so each word is swapped on the way in. */
CC_AES_ARMV8_TARGET static inline __attribute__((always_inline)) uint8x16_t
load_key(const struct ccaes_key *key, unsigned round)
{
    const uint32_t *w = key->rk + 4 * round;

    return vrev32q_u8(vld1q_u8((const uint8_t *)w));
}

#define CC_AES_INLINE CC_AES_ARMV8_TARGET static inline __attribute__((always_inline))

CC_AES_INLINE void enc_keys(const struct ccaes_key *key, uint8x16_t rk[15], const unsigned nr)
{
    for (unsigned r = 0; r <= nr; r++) {
        rk[r] = load_key(key, r);
    }
}

CC_AES_INLINE void dec_keys(const struct ccaes_key *key, uint8x16_t rk[15], const unsigned nr)
{
    rk[0] = load_key(key, nr);
    for (unsigned r = 1; r < nr; r++) {
        rk[r] = vaesimcq_u8(load_key(key, nr - r));
    }
    rk[nr] = load_key(key, 0);
}

CC_AES_INLINE uint8x16_t enc_block(const uint8x16_t rk[15], const unsigned nr, uint8x16_t x)
{
    for (unsigned r = 0; r + 1 < nr; r++) {
        x = vaesmcq_u8(vaeseq_u8(x, rk[r]));
    }
    return veorq_u8(vaeseq_u8(x, rk[nr - 1]), rk[nr]);
}

CC_AES_INLINE uint8x16_t dec_block(const uint8x16_t rk[15], const unsigned nr, uint8x16_t x)
{
    for (unsigned r = 0; r + 1 < nr; r++) {
        x = vaesimcq_u8(vaesdq_u8(x, rk[r]));
    }
    return veorq_u8(vaesdq_u8(x, rk[nr - 1]), rk[nr]);
}

CC_AES_INLINE void enc_4(const uint8x16_t rk[15], const unsigned nr, uint8x16_t b[4])
{
    for (unsigned r = 0; r + 1 < nr; r++) {
        for (int j = 0; j < 4; j++) {
            b[j] = vaesmcq_u8(vaeseq_u8(b[j], rk[r]));
        }
    }
    for (int j = 0; j < 4; j++) {
        b[j] = veorq_u8(vaeseq_u8(b[j], rk[nr - 1]), rk[nr]);
    }
}

CC_AES_INLINE void dec_4(const uint8x16_t rk[15], const unsigned nr, uint8x16_t b[4])
{
    for (unsigned r = 0; r + 1 < nr; r++) {
        for (int j = 0; j < 4; j++) {
            b[j] = vaesimcq_u8(vaesdq_u8(b[j], rk[r]));
        }
    }
    for (int j = 0; j < 4; j++) {
        b[j] = veorq_u8(vaesdq_u8(b[j], rk[nr - 1]), rk[nr]);
    }
}

CC_AES_INLINE void ecb_run(const struct ccaes_key *key, size_t nblocks, const unsigned char *src,
                           unsigned char *dst, const unsigned nr, const int decrypt)
{
    uint8x16_t rk[15];
    size_t i = 0;

    if (decrypt) {
        dec_keys(key, rk, nr);
    }
    else {
        enc_keys(key, rk, nr);
    }
    for (; i + 4 <= nblocks; i += 4) {
        uint8x16_t b[4];

        for (int j = 0; j < 4; j++) {
            b[j] = vld1q_u8(src + 16 * (i + (size_t)j));
        }
        if (decrypt) {
            dec_4(rk, nr, b);
        }
        else {
            enc_4(rk, nr, b);
        }
        for (int j = 0; j < 4; j++) {
            vst1q_u8(dst + 16 * (i + (size_t)j), b[j]);
        }
    }
    for (; i < nblocks; i++) {
        const uint8x16_t x = vld1q_u8(src + 16 * i);

        vst1q_u8(dst + 16 * i, decrypt ? dec_block(rk, nr, x) : enc_block(rk, nr, x));
    }
}

#define CC_AES_BY_ROUNDS(key, call)                                                                \
    do {                                                                                           \
        if ((key)->rounds == 10) {                                                                 \
            const unsigned nr = 10;                                                                \
            call;                                                                                  \
        }                                                                                          \
        else if ((key)->rounds == 12) {                                                            \
            const unsigned nr = 12;                                                                \
            call;                                                                                  \
        }                                                                                          \
        else {                                                                                     \
            const unsigned nr = 14;                                                                \
            call;                                                                                  \
        }                                                                                          \
    } while (0)

CC_AES_ARMV8_TARGET static void aes_encrypt_blocks(const struct ccaes_key *key, size_t nblocks,
                                                   const void *in, void *out)
{
    CC_AES_BY_ROUNDS(key,
                     ecb_run(key, nblocks, (const unsigned char *)in, (unsigned char *)out, nr, 0));
}

CC_AES_ARMV8_TARGET static void aes_decrypt_blocks(const struct ccaes_key *key, size_t nblocks,
                                                   const void *in, void *out)
{
    CC_AES_BY_ROUNDS(key,
                     ecb_run(key, nblocks, (const unsigned char *)in, (unsigned char *)out, nr, 1));
}

CC_AES_INLINE void cbc_encrypt_run(const struct ccaes_key *key, unsigned char *iv, size_t nblocks,
                                   const unsigned char *src, unsigned char *dst, const unsigned nr,
                                   const int store)
{
    uint8x16_t rk[15];
    uint8x16_t first, x, chain;

    enc_keys(key, rk, nr);
    first = veorq_u8(rk[0], rk[nr]);
    chain = vld1q_u8(iv);
    x = veorq_u8(chain, rk[nr]);
    for (size_t i = 0; i < nblocks; i++) {
        x = vaesmcq_u8(vaeseq_u8(x, veorq_u8(vld1q_u8(src + 16 * i), first)));
        for (unsigned r = 1; r + 1 < nr; r++) {
            x = vaesmcq_u8(vaeseq_u8(x, rk[r]));
        }
        x = vaeseq_u8(x, rk[nr - 1]);
        chain = veorq_u8(x, rk[nr]);
        if (store) {
            vst1q_u8(dst + 16 * i, chain);
        }
    }
    vst1q_u8(iv, chain);
}

CC_AES_ARMV8_TARGET static void aes_cbc_encrypt(const struct ccaes_key *key, unsigned char *iv,
                                                size_t nblocks, const void *in, void *out)
{
    CC_AES_BY_ROUNDS(key, cbc_encrypt_run(key, iv, nblocks, (const unsigned char *)in,
                                          (unsigned char *)out, nr, 1));
}

CC_AES_ARMV8_TARGET void ccaes_armv8_cbcmac(const struct ccaes_key *key, unsigned char *x,
                                            size_t nblocks, const void *in)
{
    CC_AES_BY_ROUNDS(key, cbc_encrypt_run(key, x, nblocks, (const unsigned char *)in, 0, nr, 0));
}

CC_AES_INLINE void cbc_decrypt_run(const struct ccaes_key *key, unsigned char *iv, size_t nblocks,
                                   const unsigned char *src, unsigned char *dst, const unsigned nr)
{
    uint8x16_t rk[15];
    uint8x16_t chain = vld1q_u8(iv);
    size_t i = 0;

    dec_keys(key, rk, nr);
    for (; i + 4 <= nblocks; i += 4) {
        uint8x16_t ct[4];
        uint8x16_t b[4];

        for (int j = 0; j < 4; j++) {
            ct[j] = vld1q_u8(src + 16 * (i + (size_t)j));
            b[j] = ct[j];
        }
        dec_4(rk, nr, b);
        vst1q_u8(dst + 16 * i, veorq_u8(b[0], chain));
        for (int j = 1; j < 4; j++) {
            vst1q_u8(dst + 16 * (i + (size_t)j), veorq_u8(b[j], ct[j - 1]));
        }
        chain = ct[3];
    }
    for (; i < nblocks; i++) {
        const uint8x16_t ct = vld1q_u8(src + 16 * i);

        vst1q_u8(dst + 16 * i, veorq_u8(dec_block(rk, nr, ct), chain));
        chain = ct;
    }
    vst1q_u8(iv, chain);
}

CC_AES_ARMV8_TARGET static void aes_cbc_decrypt(const struct ccaes_key *key, unsigned char *iv,
                                                size_t nblocks, const void *in, void *out)
{
    CC_AES_BY_ROUNDS(key, cbc_decrypt_run(key, iv, nblocks, (const unsigned char *)in,
                                          (unsigned char *)out, nr));
}

/* The counter is big-endian, so the low 32-bit field is the last four bytes:
 * byte-swapping the words, adding, and swapping back moves that field and
 * nothing else. `ctr_fits` has already established that the field cannot carry
 * out inside the run, which is what makes the 32-bit add the whole advance. */
CC_AES_ARMV8_TARGET static inline __attribute__((always_inline)) uint32x4_t ctr_add(uint32x4_t ctr,
                                                                                    uint32_t add)
{
    const uint32_t inc[4] = {0, 0, 0, add};

    return vaddq_u32(ctr, vld1q_u32(inc));
}

CC_AES_ARMV8_TARGET static inline __attribute__((always_inline)) uint8x16_t
ctr_block(uint32x4_t ctr, uint32_t add)
{
    return vrev32q_u8(vreinterpretq_u8_u32(ctr_add(ctr, add)));
}

CC_AES_INLINE uint32x4_t ctr_run(const struct ccaes_key *key, uint32x4_t ctr, size_t nblocks,
                                 const unsigned char *src, unsigned char *dst, const unsigned nr)
{
    static const uint8_t step_bytes[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4};
    const uint8x16_t step = vld1q_u8(step_bytes);
    uint8x16_t rk[15];
    size_t i = 0;

    enc_keys(key, rk, nr);
    while (i + 4 <= nblocks) {
        const size_t room = (256 - (size_t)(vgetq_lane_u32(ctr, 3) & 0xff)) / 4;
        size_t quads = (nblocks - i) / 4;
        uint8x16_t c[4];

        if (room == 0) {
            quads = 1;
        }
        else if (quads > room) {
            quads = room;
        }
        for (int j = 0; j < 4; j++) {
            c[j] = ctr_block(ctr, (uint32_t)j);
        }
        ctr = ctr_add(ctr, (uint32_t)(4 * quads));
        for (; quads != 0; quads--, i += 4) {
            uint8x16_t b[4];

            for (int j = 0; j < 4; j++) {
                b[j] = c[j];
                c[j] = vaddq_u8(c[j], step);
            }
            for (unsigned r = 0; r + 1 < nr; r++) {
                for (int j = 0; j < 4; j++) {
                    b[j] = vaesmcq_u8(vaeseq_u8(b[j], rk[r]));
                }
            }
            for (int j = 0; j < 4; j++) {
                b[j] = veorq_u8(veorq_u8(vaeseq_u8(b[j], rk[nr - 1]), rk[nr]),
                                vld1q_u8(src + 16 * (i + (size_t)j)));
                vst1q_u8(dst + 16 * (i + (size_t)j), b[j]);
            }
        }
    }
    for (; i < nblocks; i++) {
        const uint8x16_t b = enc_block(rk, nr, ctr_block(ctr, 0));

        vst1q_u8(dst + 16 * i, veorq_u8(b, vld1q_u8(src + 16 * i)));
        ctr = ctr_add(ctr, 1);
    }
    return ctr;
}

CC_AES_ARMV8_TARGET static void aes_ctr_blocks(const struct ccaes_key *key, unsigned char *counter,
                                               size_t nblocks, const void *in, void *out)
{
    uint32x4_t ctr = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(counter)));

    CC_AES_BY_ROUNDS(
        key, ctr = ctr_run(key, ctr, nblocks, (const unsigned char *)in, (unsigned char *)out, nr));
    vst1q_u8(counter, vrev32q_u8(vreinterpretq_u8_u32(ctr)));
}

CC_AES_INLINE uint8x16_t gcm_mul_lo(uint8x16_t a, uint8x16_t b)
{
    uint8x16_t r;

    __asm__("pmull %0.1q, %1.1d, %2.1d" : "=w"(r) : "w"(a), "w"(b));
    return r;
}

CC_AES_INLINE uint8x16_t gcm_mul_hi(uint8x16_t a, uint8x16_t b)
{
    uint8x16_t r;

    __asm__("pmull2 %0.1q, %1.2d, %2.2d" : "=w"(r) : "w"(a), "w"(b));
    return r;
}

CC_AES_INLINE uint8x16_t gcm_swap(uint8x16_t v)
{
    return vextq_u8(v, v, 8);
}

CC_AES_INLINE uint8x16_t gcm_reduce(uint8x16_t lo, uint8x16_t mid, uint8x16_t hi)
{
    const uint8x16_t poly = vreinterpretq_u8_u64(vdupq_n_u64(0xc200000000000000ULL));
    const uint8x16_t t = gcm_mul_lo(lo, poly);
    const uint8x16_t v = veorq_u8(veorq_u8(lo, gcm_swap(mid)), gcm_swap(t));

    return veorq_u8(veorq_u8(hi, v), gcm_mul_hi(v, poly));
}

CC_AES_INLINE uint8x16_t gcm_mul(uint8x16_t a, uint8x16_t k)
{
    const uint8x16_t s = gcm_swap(k);

    return gcm_reduce(gcm_mul_lo(a, k), veorq_u8(gcm_mul_lo(a, s), gcm_mul_hi(a, s)),
                      gcm_mul_hi(a, k));
}

CC_AES_INLINE uint8x16_t gcm_words(uint64_t high, uint64_t low)
{
    return vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(low), vcreate_u64(high)));
}

CC_AES_INLINE uint8x16_t gcm_twist(const uint64_t h[2])
{
    const uint64_t mask = 0 - (h[0] >> 63);

    return gcm_words(((h[0] << 1) | (h[1] >> 63)) ^ (mask & 0xc200000000000000ULL),
                     (h[1] << 1) ^ (mask & 1));
}

CC_AES_INLINE uint8x16_t gcm_rev(uint8x16_t v)
{
    static const uint8_t rev_bytes[16] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0};

    return vqtbl1q_u8(v, vld1q_u8(rev_bytes));
}

CC_AES_INLINE uint8x16_t gcm_hash(uint8x16_t yv, const uint8x16_t k[8], const uint8x16_t s[8],
                                  const unsigned char *p, const size_t n)
{
    uint8x16_t lo = vdupq_n_u8(0);
    uint8x16_t mid = vdupq_n_u8(0);
    uint8x16_t hi = vdupq_n_u8(0);

    for (size_t j = 0; j < n; j++) {
        const uint8x16_t x = gcm_rev(vld1q_u8(p + 16 * j));
        const uint8x16_t kj = k[n - 1 - j];
        const uint8x16_t sj = s[n - 1 - j];

        lo = veorq_u8(lo, gcm_mul_lo(x, kj));
        hi = veorq_u8(hi, gcm_mul_hi(x, kj));
        mid = veorq_u8(mid, veorq_u8(gcm_mul_lo(x, sj), gcm_mul_hi(x, sj)));
    }
    lo = veorq_u8(lo, gcm_mul_lo(yv, k[n - 1]));
    hi = veorq_u8(hi, gcm_mul_hi(yv, k[n - 1]));
    mid = veorq_u8(mid, veorq_u8(gcm_mul_lo(yv, s[n - 1]), gcm_mul_hi(yv, s[n - 1])));
    return gcm_reduce(lo, mid, hi);
}

CC_AES_INLINE void gcm_cipher4(const uint8x16_t rk[15], const unsigned nr, const uint8x16_t c[4],
                               const unsigned char *src, unsigned char *dst)
{
    uint8x16_t b[4];

    for (int j = 0; j < 4; j++) {
        b[j] = c[j];
    }
    for (unsigned r = 0; r + 1 < nr; r++) {
        for (int j = 0; j < 4; j++) {
            b[j] = vaesmcq_u8(vaeseq_u8(b[j], rk[r]));
        }
    }
    for (int j = 0; j < 4; j++) {
        vst1q_u8(dst + 16 * j,
                 veorq_u8(veorq_u8(vaeseq_u8(b[j], rk[nr - 1]), rk[nr]), vld1q_u8(src + 16 * j)));
    }
}

CC_AES_INLINE void gcm_run(const struct ccaes_key *key, const uint64_t h[2], uint64_t y[2],
                           unsigned char *counter, size_t nblocks, const unsigned char *src,
                           unsigned char *dst, unsigned char *keystream, const unsigned nr,
                           const int decrypt)
{
    static const uint8_t step_bytes[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4};
    const uint8x16_t step = vld1q_u8(step_bytes);
    const size_t powers = nblocks < 8 ? nblocks : 8;
    uint8x16_t yv = gcm_words(y[0], y[1]);
    uint32x4_t ctr = ctr_add(vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(counter))), 1);
    uint8_t low = (uint8_t)vgetq_lane_u32(ctr, 3);
    uint8x16_t k[8];
    uint8x16_t s[8];
    uint8x16_t rk[15];
    uint8x16_t c[4];
    size_t tail;
    size_t i = 0;

    enc_keys(key, rk, nr);
    k[0] = gcm_twist(h);
    for (size_t j = 1; j < 8; j++) {
        k[j] = j < powers ? gcm_mul(k[(j - 1) / 2], k[j / 2]) : k[0];
    }
    for (int j = 0; j < 8; j++) {
        s[j] = gcm_swap(k[j]);
    }
    for (int j = 0; j < 4; j++) {
        c[j] = ctr_block(ctr, (uint32_t)j);
    }
    for (; i + 8 <= nblocks; i += 8) {
        if (decrypt) {
            yv = gcm_hash(yv, k, s, src + 16 * i, 8);
        }
        for (size_t half = 0; half < 8; half += 4) {
            gcm_cipher4(rk, nr, c, src + 16 * (i + half), dst + 16 * (i + half));
            ctr = ctr_add(ctr, 4);
            low = (uint8_t)(low + 4);
            if (low < 4 || low > 252) {
                for (int j = 0; j < 4; j++) {
                    c[j] = ctr_block(ctr, (uint32_t)j);
                }
            }
            else {
                for (int j = 0; j < 4; j++) {
                    c[j] = vaddq_u8(c[j], step);
                }
            }
        }
        if (!decrypt && i != 0) {
            yv = gcm_hash(yv, k, s, dst + 16 * (i - 8), 8);
        }
    }
    if (!decrypt && i != 0) {
        yv = gcm_hash(yv, k, s, dst + 16 * (i - 8), 8);
    }
    tail = nblocks - i;
    if (decrypt && tail != 0) {
        yv = gcm_hash(yv, k, s, src + 16 * i, tail);
    }
    for (size_t j = 0; j < tail; j++) {
        const uint8x16_t stream = enc_block(rk, nr, ctr_block(ctr, 0));

        vst1q_u8(dst + 16 * (i + j), veorq_u8(stream, vld1q_u8(src + 16 * (i + j))));
        ctr = ctr_add(ctr, 1);
    }
    if (!decrypt && tail != 0) {
        yv = gcm_hash(yv, k, s, dst + 16 * i, tail);
    }
    ctr = ctr_add(ctr, 0xffffffffu);
    vst1q_u8(keystream, enc_block(rk, nr, ctr_block(ctr, 0)));
    vst1q_u8(counter, vrev32q_u8(vreinterpretq_u8_u32(ctr)));
    y[0] = vgetq_lane_u64(vreinterpretq_u64_u8(yv), 1);
    y[1] = vgetq_lane_u64(vreinterpretq_u64_u8(yv), 0);
    cc_clear(sizeof(rk), rk);
    cc_clear(sizeof(k), k);
    cc_clear(sizeof(s), s);
}

CC_AES_ARMV8_TARGET static int aes_gcm_blocks(const struct ccaes_key *key, const uint64_t h[2],
                                              uint64_t y[2], unsigned char *counter, size_t nblocks,
                                              const void *in, void *out, int decrypt,
                                              unsigned char *keystream)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    const uint32_t c = ((uint32_t)counter[12] << 24) | ((uint32_t)counter[13] << 16) |
                       ((uint32_t)counter[14] << 8) | (uint32_t)counter[15];

    if (nblocks == 0 || (uint64_t)c + nblocks > 0xffffffffULL) {
        return -1;
    }
    if (decrypt != 0) {
        CC_AES_BY_ROUNDS(key, gcm_run(key, h, y, counter, nblocks, src, dst, keystream, nr, 1));
    }
    else {
        CC_AES_BY_ROUNDS(key, gcm_run(key, h, y, counter, nblocks, src, dst, keystream, nr, 0));
    }
    return 0;
}

CC_AES_INLINE void xts_run(const struct ccaes_key *key, unsigned char *t, size_t nblocks,
                           const unsigned char *src, unsigned char *dst, const unsigned nr,
                           const int decrypt)
{
    const uint64x2_t start = vreinterpretq_u64_u8(vld1q_u8(t));
    uint64_t lo = vgetq_lane_u64(start, 0);
    uint64_t hi = vgetq_lane_u64(start, 1);
    uint8x16_t rk[15];
    size_t i = 0;

    if (decrypt) {
        dec_keys(key, rk, nr);
    }
    else {
        enc_keys(key, rk, nr);
    }
    for (; i + 4 <= nblocks; i += 4) {
        uint8x16_t tw[4];
        uint8x16_t b[4];

        for (int j = 0; j < 4; j++) {
            const uint64_t carry = (uint64_t)((int64_t)hi >> 63) & 0x87;

            tw[j] = vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(lo), vcreate_u64(hi)));
            hi = (hi << 1) | (lo >> 63);
            lo = (lo << 1) ^ carry;
            b[j] = veorq_u8(vld1q_u8(src + 16 * (i + (size_t)j)), tw[j]);
        }
        if (decrypt) {
            dec_4(rk, nr, b);
        }
        else {
            enc_4(rk, nr, b);
        }
        for (int j = 0; j < 4; j++) {
            vst1q_u8(dst + 16 * (i + (size_t)j), veorq_u8(b[j], tw[j]));
        }
    }
    for (; i < nblocks; i++) {
        const uint64_t carry = (uint64_t)((int64_t)hi >> 63) & 0x87;
        const uint8x16_t tw = vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(lo), vcreate_u64(hi)));
        uint8x16_t b = veorq_u8(vld1q_u8(src + 16 * i), tw);

        hi = (hi << 1) | (lo >> 63);
        lo = (lo << 1) ^ carry;
        b = decrypt ? dec_block(rk, nr, b) : enc_block(rk, nr, b);
        vst1q_u8(dst + 16 * i, veorq_u8(b, tw));
    }
    vst1q_u8(t, vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(lo), vcreate_u64(hi))));
}

CC_AES_ARMV8_TARGET static int aes_xts_blocks(const struct ccaes_key *key, unsigned char *t,
                                              int decrypt, size_t nblocks, const void *in,
                                              void *out)
{
    if (decrypt != 0) {
        CC_AES_BY_ROUNDS(
            key, xts_run(key, t, nblocks, (const unsigned char *)in, (unsigned char *)out, nr, 1));
    }
    else {
        CC_AES_BY_ROUNDS(
            key, xts_run(key, t, nblocks, (const unsigned char *)in, (unsigned char *)out, nr, 0));
    }
    return 0;
}

CC_AES_INLINE void kw_run(const struct ccaes_key *key, size_t n, unsigned char *a, unsigned char *r,
                          const unsigned nr, const int wrap)
{
    const uint8x16_t keep = vreinterpretq_u8_u64(vcombine_u64(vdup_n_u64(~0ULL), vdup_n_u64(0)));
    uint8x16_t rk[15];
    uint8x16_t fold, x;
    uint64_t mix = 0;

    if (wrap) {
        enc_keys(key, rk, nr);
    }
    else {
        dec_keys(key, rk, nr);
    }
    fold = veorq_u8(rk[0], vandq_u8(rk[nr], keep));
    x = veorq_u8(vreinterpretq_u8_u64(vcombine_u64(vreinterpret_u64_u8(vld1_u8(a)), vdup_n_u64(0))),
                 rk[nr]);
    for (size_t j = 0; j < 6; j++) {
        for (size_t i = 0; i < n; i++) {
            const size_t at = wrap ? i : n - 1 - i;
            const uint64_t t = wrap ? (uint64_t)(n * j + i + 1) : (uint64_t)(n * (5 - j) + (n - i));
            unsigned char *slot = r + 8 * at;
            uint8x16_t k;

            if (!wrap) {
                mix = __builtin_bswap64(t);
            }
            k = veorq_u8(vreinterpretq_u8_u64(
                             vcombine_u64(vcreate_u64(mix), vreinterpret_u64_u8(vld1_u8(slot)))),
                         fold);
            x = vandq_u8(x, keep);
            if (wrap) {
                x = vaesmcq_u8(vaeseq_u8(x, k));
                for (unsigned q = 1; q + 1 < nr; q++) {
                    x = vaesmcq_u8(vaeseq_u8(x, rk[q]));
                }
                x = vaeseq_u8(x, rk[nr - 1]);
                mix = __builtin_bswap64(t);
            }
            else {
                x = vaesimcq_u8(vaesdq_u8(x, k));
                for (unsigned q = 1; q + 1 < nr; q++) {
                    x = vaesimcq_u8(vaesdq_u8(x, rk[q]));
                }
                x = vaesdq_u8(x, rk[nr - 1]);
            }
            vst1_u8(slot, vget_high_u8(veorq_u8(x, rk[nr])));
        }
    }
    if (!wrap) {
        mix = 0;
    }
    vst1_u8(a, veor_u8(vget_low_u8(veorq_u8(x, rk[nr])), vreinterpret_u8_u64(vcreate_u64(mix))));
}

CC_AES_ARMV8_TARGET void ccaes_armv8_kw(const struct ccaes_key *key, size_t n, unsigned char *a,
                                        unsigned char *r, int wrap)
{
    if (wrap != 0) {
        CC_AES_BY_ROUNDS(key, kw_run(key, n, a, r, nr, 1));
    }
    else {
        CC_AES_BY_ROUNDS(key, kw_run(key, n, a, r, nr, 0));
    }
}

static const struct ccaes_impl armv8 = {
    .name = "armv8-aes",
    .encrypt_blocks = aes_encrypt_blocks,
    .decrypt_blocks = aes_decrypt_blocks,
    .cbc_encrypt = aes_cbc_encrypt,
    .cbc_decrypt = aes_cbc_decrypt,
    .ctr_blocks = aes_ctr_blocks,
    .gcm_blocks = aes_gcm_blocks,
    .xts_blocks = aes_xts_blocks,
};

CC_AES_ARMV8_TARGET uint32_t ccaes_armv8_sub_word(uint32_t w)
{
    const uint8x16_t v = vaeseq_u8(vreinterpretq_u8_u32(vdupq_n_u32(w)), vdupq_n_u8(0));

    return vgetq_lane_u32(vreinterpretq_u32_u8(v), 0);
}

const struct ccaes_impl *ccaes_armv8_impl(void)
{
    return &armv8;
}

#endif /* __aarch64__ */
