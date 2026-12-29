/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES in ECB, CBC and CTR (SP 800-38A). Each mode is a `struct ccmode_*`
 * filled once and returned by its accessor, the way `ccaes_cbc_encrypt_mode()`
 * is called at `bsd/...`. CBC keeps its IV in the caller's buffer and writes
 * the last ciphertext block back into it, as the kernel expects across
 * `cccbc_update` calls; CTR keeps the counter block the same way and carries
 * a partial block's position in the bytes it has not consumed.
 */

#include "../cpu/cc_cpu.h"
#include <corecrypto/ccaes.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccpad_compat.h>

#if defined(__x86_64__) || defined(__i386__)
#include <emmintrin.h>
#include <tmmintrin.h>
#endif

static int ecb_init(const struct ccmode_ecb *mode, void *ctx, size_t key_len, const void *key)
{
    (void)mode;
    ccaes_expand_key((struct ccaes_key *)ctx, key_len, key);
    return 0;
}

static int ecb_encrypt(const void *ctx, size_t nblocks, const void *in, void *out)
{
    const struct ccaes_key *key = (const struct ccaes_key *)ctx;

    ccaes_impl()->encrypt_blocks(key, nblocks, in, out);
    return 0;
}

static int ecb_decrypt(const void *ctx, size_t nblocks, const void *in, void *out)
{
    const struct ccaes_key *key = (const struct ccaes_key *)ctx;

    ccaes_impl()->decrypt_blocks(key, nblocks, in, out);
    return 0;
}

static int cbc_init(const struct ccmode_cbc *mode, void *ctx, size_t key_len, const void *key)
{
    (void)mode;
    ccaes_expand_key((struct ccaes_key *)ctx, key_len, key);
    return 0;
}

static int cbc_set_iv(const struct ccmode_cbc *mode, void *iv, const void *raw_iv)
{
    (void)mode;
    if (raw_iv == NULL) {
        return 0;
    }
    memcpy(iv, raw_iv, 16);
    return 0;
}

/* CBC encryption is serial by definition, so the chain stays in the backend and
 * the caller's IV buffer is updated in place, as the kernel expects across
 * `cccbc_update` calls. */
static int cbc_encrypt(const struct ccmode_cbc *mode, const void *ctx, const void *iv,
                       size_t nblocks, const void *in, void *out)
{
    const struct ccaes_key *key = (const struct ccaes_key *)ctx;
    unsigned char chain[16];

    (void)mode;
    memcpy(chain, iv, sizeof(chain));
    ccaes_impl()->cbc_encrypt(key, chain, nblocks, in, out);
    memcpy((unsigned char *)iv, chain, sizeof(chain));
    return 0;
}

/*
 * CBC decryption has no chaining dependency forward, so blocks are decrypted a
 * batch at a time and the ciphertext is XORed in afterwards. The kernel
 * decrypts in place, so each batch's ciphertext is copied out before the
 * backend writes over it, and the previous batch's last ciphertext block is
 * carried in `prev` for the first block of the next one.
 *
 * A backend with `cbc_decrypt` does the whole run itself in one pass; this loop
 * stays as the oracle every backend is measured against.
 */
#define CBC_DEC_BATCH 8

static int cbc_decrypt(const struct ccmode_cbc *mode, const void *ctx, const void *iv,
                       size_t nblocks, const void *in, void *out)
{
    if (nblocks == 0) {
        return 0;
    }
    if (ccaes_impl()->cbc_decrypt != 0) {
        ccaes_impl()->cbc_decrypt((const struct ccaes_key *)ctx, (unsigned char *)iv, nblocks, in,
                                  out);
        return 0;
    }

    const struct ccaes_key *key = (const struct ccaes_key *)ctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char prev[16];
    unsigned char ct[16 * CBC_DEC_BATCH];
    unsigned char pt[16 * CBC_DEC_BATCH];
    size_t i = 0;

    (void)mode;
    memcpy(prev, iv, sizeof(prev));
    while (i < nblocks) {
        size_t batch = nblocks - i;

        if (batch > CBC_DEC_BATCH) {
            batch = CBC_DEC_BATCH;
        }
        memcpy(ct, src + 16 * i, 16 * batch);
        ccaes_impl()->decrypt_blocks(key, batch, ct, pt);
        for (size_t b = 0; b < batch; b++) {
            const unsigned char *chain = b == 0 ? prev : ct + 16 * (b - 1);

            for (size_t j = 0; j < 16; j++) {
                dst[16 * (i + b) + j] = (unsigned char)(pt[16 * b + j] ^ chain[j]);
            }
        }
        memcpy(prev, ct + 16 * (batch - 1), sizeof(prev));
        i += batch;
    }
    memcpy((unsigned char *)iv, prev, sizeof(prev));
    cc_clear(sizeof(ct), ct);
    cc_clear(sizeof(pt), pt);
    return 0;
}

/* Counter blocks per pass: sixty-four keeps the backend full and the scratch
 * buffer at 1 KB, so a call stays inside the design's 2 KB stack budget. */
#define CTR_BATCH 64

static int ctr_init(const struct ccmode_ctr *mode, void *ctx, size_t key_len, const void *key)
{
    struct ccaes_ctr_ctx *state = (struct ccaes_ctr_ctx *)ctx;

    (void)mode;
    ccaes_expand_key(&state->key, key_len, key);
    state->used = CCAES_BLOCK_SIZE;
    return 0;
}

static void ctr_set_ctr(const struct ccmode_ctr *mode, void *ctr, const void *raw)
{
    (void)mode;
    memcpy(ctr, raw, 16);
}

/*
 * CTR is a stream: a call may end mid-block, and the next one continues from
 * the keystream left over rather than restarting the block. The counter block
 * itself is the caller's; only the position inside a block is ours.
 */
static void ctr_advance(unsigned char ctr[16])
{
    for (int i = 15; i >= 0; i--) {
        if (++ctr[i] != 0) {
            return;
        }
    }
}

/* True while the next `batch` counters all stay inside the low 32-bit field,
 * which is the whole counter a vector batch adds to. */
static int ctr_fits(const unsigned char *ctr, size_t batch)
{
    uint64_t low = 0;

    for (unsigned i = 12; i < 16; i++) {
        low = (low << 8) | ctr[i];
    }
    return low + (uint64_t)batch <= 0xffffffffULL;
}

/* The counter as two big-endian 64-bit halves: this scalar batch costs two
 * stores and a 128-bit increment per block. `ctr_advance` stays for the
 * single-block tail, and this path also covers a vector batch that would carry
 * out of the low 32-bit field. */
static uint64_t load_be64(const unsigned char *p)
{
    uint64_t v = 0;

    for (unsigned i = 0; i < 8; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}

static void store_be64(unsigned char *p, uint64_t v)
{
    for (unsigned i = 8; i-- > 0;) {
        p[i] = (unsigned char)(v & 0xffu);
        v >>= 8;
    }
}

static void ctr_batch_scalar(unsigned char *blocks, size_t batch, unsigned char *counter)
{
    uint64_t hi = load_be64(counter);
    uint64_t lo = load_be64(counter + 8);

    for (size_t k = 0; k < batch; k++) {
        store_be64(blocks + 16 * k, hi);
        store_be64(blocks + 16 * k + 8, lo);
        if (++lo == 0) {
            hi++;
        }
    }
    store_be64(counter, hi);
    store_be64(counter + 8, lo);
}

#if defined(__x86_64__) || defined(__i386__)
/*
 * A batch's counter blocks share their top 96 bits and differ only in the low
 * 32-bit field. The lane holds that field as a plain integer, `_mm_add_epi32`
 * steps it (the carry stays in the lane, matching the 128-bit counter as long
 * as the field does not leave 2^32, which `ctr_batch` checks), and one
 * `_mm_shuffle_epi8` per counter puts the four big-endian bytes back. Eight
 * counters leave per step, counters 8..15 of the batch from `base + 8`, so
 * each group must start where the last one ended — a base that never advances
 * repeats the first group's counters and keystream (CVE-class keystream reuse).
 * SSSE3 is asked once through the shared cc_cpu probe, so CC_NO_ACCEL=1 keeps
 * the scalar oracle; a CPU without it stays scalar too.
 */
#define CTR_SSSE3 __attribute__((target("ssse3,sse2")))

static int ctr_have_ssse3(void)
{
    return cc_cpu_has(CC_CPU_SSSE3) ? 1 : 0;
}

CTR_SSSE3 static __m128i ctr_vector_block(__m128i prefix, __m128i base, __m128i bswap, int n)
{
    __m128i v = _mm_add_epi32(base, _mm_setr_epi32(0, 0, 0, n));

    return _mm_or_si128(prefix, _mm_shuffle_epi8(v, bswap));
}

CTR_SSSE3 static void ctr_batch_vector(unsigned char *blocks, size_t batch, unsigned char *counter)
{
    const __m128i bswap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    uint32_t c = (uint32_t)counter[12] << 24 | (uint32_t)counter[13] << 16 |
                 (uint32_t)counter[14] << 8 | (uint32_t)counter[15];
    __m128i prefix = _mm_and_si128(_mm_loadu_si128((const __m128i *)(const void *)counter),
                                   _mm_setr_epi32(-1, -1, -1, 0));
    __m128i base = _mm_setr_epi32(0, 0, 0, (int)c);
    const __m128i step8 = _mm_setr_epi32(0, 0, 0, 8);
    size_t k = 0;
    size_t grouped;

    for (; k + 8 <= batch; k += 8) {
        _mm_storeu_si128((__m128i *)(void *)(blocks + 16 * k),
                         ctr_vector_block(prefix, base, bswap, 0));
        _mm_storeu_si128((__m128i *)(void *)(blocks + 16 * (k + 1)),
                         ctr_vector_block(prefix, base, bswap, 1));
        _mm_storeu_si128((__m128i *)(void *)(blocks + 16 * (k + 2)),
                         ctr_vector_block(prefix, base, bswap, 2));
        _mm_storeu_si128((__m128i *)(void *)(blocks + 16 * (k + 3)),
                         ctr_vector_block(prefix, base, bswap, 3));
        _mm_storeu_si128((__m128i *)(void *)(blocks + 16 * (k + 4)),
                         ctr_vector_block(prefix, base, bswap, 4));
        _mm_storeu_si128((__m128i *)(void *)(blocks + 16 * (k + 5)),
                         ctr_vector_block(prefix, base, bswap, 5));
        _mm_storeu_si128((__m128i *)(void *)(blocks + 16 * (k + 6)),
                         ctr_vector_block(prefix, base, bswap, 6));
        _mm_storeu_si128((__m128i *)(void *)(blocks + 16 * (k + 7)),
                         ctr_vector_block(prefix, base, bswap, 7));
        base = _mm_add_epi32(base, step8);
    }
    grouped = k;
    /* `base` already carries the counters of the full groups, so the tail is
     * addressed from it, not from the batch start. */
    for (; k < batch; k++) {
        _mm_storeu_si128((__m128i *)(void *)(blocks + 16 * k),
                         ctr_vector_block(prefix, base, bswap, (int)(k - grouped)));
    }
    base = _mm_add_epi32(base, _mm_setr_epi32(0, 0, 0, (int)(batch - grouped)));
    _mm_storeu_si128((__m128i *)(void *)counter,
                     _mm_or_si128(prefix, _mm_shuffle_epi8(base, bswap)));
}

static void ctr_batch(unsigned char *blocks, size_t batch, unsigned char *counter)
{
    uint32_t c = (uint32_t)counter[12] << 24 | (uint32_t)counter[13] << 16 |
                 (uint32_t)counter[14] << 8 | (uint32_t)counter[15];

    /* The vector add keeps its carry inside the low 32-bit lane; a batch that
     * leaves that field needs the scalar path to propagate into the upper
     * 96 bits. */
    if ((uint64_t)c + (uint64_t)batch > 0xffffffffu || !ctr_have_ssse3()) {
        ctr_batch_scalar(blocks, batch, counter);
        return;
    }
    ctr_batch_vector(blocks, batch, counter);
}
#else
static void ctr_batch(unsigned char *blocks, size_t batch, unsigned char *counter)
{
    ctr_batch_scalar(blocks, batch, counter);
}
#endif

/* Eight bytes at a time; the byte loop the compiler leaves scalar here is a
 * measurable share of a CTR call at these speeds. */
static void xor_bytes_scalar(unsigned char *dst, const unsigned char *src, const unsigned char *ks,
                             size_t n)
{
    size_t i = 0;

    for (; i + 8 <= n; i += 8) {
        uint64_t a;
        uint64_t b;

        memcpy(&a, src + i, 8);
        memcpy(&b, ks + i, 8);
        a ^= b;
        memcpy(dst + i, &a, 8);
    }
    for (; i < n; i++) {
        dst[i] = (unsigned char)(src[i] ^ ks[i]);
    }
}

#if defined(__x86_64__) || defined(__i386__)
/* Four 16-byte vectors per step. Every load in a step happens before the
 * stores, which keeps an in-place call (dst == src) correct. */
static void xor_bytes_vector(unsigned char *dst, const unsigned char *src, const unsigned char *ks,
                             size_t n)
{
    size_t i = 0;

    for (; i + 64 <= n; i += 64) {
        __m128i a0 = _mm_loadu_si128((const __m128i *)(const void *)(src + i));
        __m128i a1 = _mm_loadu_si128((const __m128i *)(const void *)(src + i + 16));
        __m128i a2 = _mm_loadu_si128((const __m128i *)(const void *)(src + i + 32));
        __m128i a3 = _mm_loadu_si128((const __m128i *)(const void *)(src + i + 48));
        __m128i k0 = _mm_loadu_si128((const __m128i *)(const void *)(ks + i));
        __m128i k1 = _mm_loadu_si128((const __m128i *)(const void *)(ks + i + 16));
        __m128i k2 = _mm_loadu_si128((const __m128i *)(const void *)(ks + i + 32));
        __m128i k3 = _mm_loadu_si128((const __m128i *)(const void *)(ks + i + 48));

        _mm_storeu_si128((__m128i *)(void *)(dst + i), _mm_xor_si128(a0, k0));
        _mm_storeu_si128((__m128i *)(void *)(dst + i + 16), _mm_xor_si128(a1, k1));
        _mm_storeu_si128((__m128i *)(void *)(dst + i + 32), _mm_xor_si128(a2, k2));
        _mm_storeu_si128((__m128i *)(void *)(dst + i + 48), _mm_xor_si128(a3, k3));
    }
    for (; i + 16 <= n; i += 16) {
        __m128i a = _mm_loadu_si128((const __m128i *)(const void *)(src + i));
        __m128i k = _mm_loadu_si128((const __m128i *)(const void *)(ks + i));

        _mm_storeu_si128((__m128i *)(void *)(dst + i), _mm_xor_si128(a, k));
    }
    for (; i < n; i++) {
        dst[i] = (unsigned char)(src[i] ^ ks[i]);
    }
}

/* Every x86_64 CPU has SSE2, but the kernel may not use it (ADR-313), so this
 * asks like all other vector code. */
static void xor_bytes(unsigned char *dst, const unsigned char *src, const unsigned char *ks,
                      size_t n)
{
    if (ctr_have_ssse3()) {
        xor_bytes_vector(dst, src, ks, n);
        return;
    }
    xor_bytes_scalar(dst, src, ks, n);
}
#else
static void xor_bytes(unsigned char *dst, const unsigned char *src, const unsigned char *ks,
                      size_t n)
{
    xor_bytes_scalar(dst, src, ks, n);
}
#endif

static int ctr_crypt(const struct ccmode_ctr *mode, void *ctx, void *ctr, size_t nbytes,
                     const void *in, void *out)
{
    struct ccaes_ctr_ctx *state = (struct ccaes_ctr_ctx *)ctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char *counter = (unsigned char *)ctr;
    size_t i = 0;

    (void)mode;
    while (i < nbytes && state->used < CCAES_BLOCK_SIZE) {
        dst[i] = (unsigned char)(src[i] ^ state->keystream[state->used]);
        state->used++;
        i++;
    }
    while (nbytes - i >= 16) {
        unsigned char blocks[16 * CTR_BATCH];
        size_t batch = (nbytes - i) / 16;

        if (ccaes_impl()->ctr_blocks != 0 && ctr_fits(counter, batch)) {
            ccaes_impl()->ctr_blocks(&state->key, counter, batch, src + i, dst + i);
            i += 16 * batch;
            state->used = CCAES_BLOCK_SIZE;
            continue;
        }
        if (batch > CTR_BATCH) {
            batch = CTR_BATCH;
        }
        /* A backend with the fused kernel does counters, AES and the XOR in
         * one pass. It owns the counter advance, and it is used only while the
         * low 32-bit field cannot carry out, which the scalar batch covers. */
        if (ccaes_impl()->ctr_blocks != 0 && ctr_fits(counter, batch)) {
            ccaes_impl()->ctr_blocks(&state->key, counter, batch, src + i, dst + i);
            i += 16 * batch;
            state->used = CCAES_BLOCK_SIZE;
            continue;
        }
        ctr_batch(blocks, batch, counter);
        ccaes_impl()->encrypt_blocks(&state->key, batch, blocks, blocks);
        xor_bytes(dst + i, src + i, blocks, 16 * batch);
        i += 16 * batch;
        state->used = CCAES_BLOCK_SIZE;
        cc_clear(16 * batch, blocks);
    }
    while (i < nbytes) {
        if (state->used == CCAES_BLOCK_SIZE) {
            ccaes_encrypt_block(&state->key, counter, state->keystream);
            ctr_advance(counter);
            state->used = 0;
        }
        dst[i] = (unsigned char)(src[i] ^ state->keystream[state->used]);
        state->used++;
        i++;
    }
    return 0;
}

static const struct ccmode_ecb ecb_encrypt_mode = {
    .size = sizeof(struct ccaes_key),
    .block_size = CCAES_BLOCK_SIZE,
    .key_size = 32,
    .custom = 0,
    .init = ecb_init,
    .ecb = ecb_encrypt,
};

static const struct ccmode_ecb ecb_decrypt_mode = {
    .size = sizeof(struct ccaes_key),
    .block_size = CCAES_BLOCK_SIZE,
    .key_size = 32,
    .custom = 0,
    .init = ecb_init,
    .ecb = ecb_decrypt,
};

static const struct ccmode_cbc cbc_encrypt_mode = {
    .size = sizeof(struct cccbc_ctx),
    .block_size = CCAES_BLOCK_SIZE,
    .key_size = 32,
    .custom = 0,
    .init = cbc_init,
    .set_iv = cbc_set_iv,
    .crypt = cbc_encrypt,
};

static const struct ccmode_cbc cbc_decrypt_mode = {
    .size = sizeof(struct cccbc_ctx),
    .block_size = CCAES_BLOCK_SIZE,
    .key_size = 32,
    .custom = 0,
    .init = cbc_init,
    .set_iv = cbc_set_iv,
    .crypt = cbc_decrypt,
};

static const struct ccmode_ctr ctr_mode = {
    .size = sizeof(struct ccaes_ctr_ctx),
    .block_size = CCAES_BLOCK_SIZE,
    .key_size = 32,
    .custom = 0,
    .init = ctr_init,
    .set_ctr = ctr_set_ctr,
    .crypt = ctr_crypt,
};

const struct ccmode_ecb *ccaes_ecb_encrypt_mode(void)
{
    return &ecb_encrypt_mode;
}

const struct ccmode_ecb *ccaes_ecb_decrypt_mode(void)
{
    return &ecb_decrypt_mode;
}

const struct ccmode_cbc *cckeckext_aes_cbc_encrypt_mode(void)
{
    return &cbc_encrypt_mode;
}

const struct ccmode_cbc *cckeckext_aes_cbc_decrypt_mode(void)
{
    return &cbc_decrypt_mode;
}

#if !defined(KERNEL) && !defined(__KERNEL__)
const struct ccmode_cbc *ccaes_cbc_encrypt_mode(void)
{
    return cckeckext_aes_cbc_encrypt_mode();
}

const struct ccmode_cbc *ccaes_cbc_decrypt_mode(void)
{
    return cckeckext_aes_cbc_decrypt_mode();
}
#endif

const struct ccmode_ctr *ccaes_ctr_crypt_mode(void)
{
    return &ctr_mode;
}
