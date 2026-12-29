/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-GCM (NIST SP 800-38D).
 *
 * setkey expands the AES key and precomputes H = E(K, 0^128). set_iv derives
 * the pre-counter J0: for a 96-bit IV it is IV || 0^31 || 1, otherwise
 * J0 = GHASH(IV || 0^s || 0^64 || [len(IV)]_64). crypt runs GCTR from
 * inc32(J0) while GHASH absorbs the ciphertext (the output on encryption, the
 * input on decryption); aad absorbs AAD into the same GHASH state before any
 * ciphertext. finalize pads the last AAD and ciphertext blocks, hashes the
 * two bit lengths, and XORs E(K, J0) to produce the tag; on decryption it then
 * compares that with the received one.
 *
 * The context is caller-owned and fixed size, so no allocation and no VLA.
 */

#include "../cpu/cc_cpu.h"
#include <corecrypto/ccgcm.h>
#include <corecrypto/ccmem.h>

#include "ghash.h"

#if defined(__x86_64__) || defined(__i386__)
#define GCM_X86 1
#include <emmintrin.h>
#include <tmmintrin.h>
#endif

static void store_be64(unsigned char p[8], uint64_t v)
{
    p[0] = (unsigned char)(v >> 56);
    p[1] = (unsigned char)(v >> 48);
    p[2] = (unsigned char)(v >> 40);
    p[3] = (unsigned char)(v >> 32);
    p[4] = (unsigned char)(v >> 24);
    p[5] = (unsigned char)(v >> 16);
    p[6] = (unsigned char)(v >> 8);
    p[7] = (unsigned char)v;
}

/* inc32: the 32-bit rightmost field of a block, modulo 2^32. */
static void inc32(unsigned char block[CCAES_BLOCK_SIZE])
{
    uint32_t v = (uint32_t)block[12] << 24 | (uint32_t)block[13] << 16 | (uint32_t)block[14] << 8 |
                 (uint32_t)block[15];

    v++;
    block[12] = (unsigned char)(v >> 24);
    block[13] = (unsigned char)(v >> 16);
    block[14] = (unsigned char)(v >> 8);
    block[15] = (unsigned char)v;
}

static int gcm_setkey(const struct ccmode_gcm *mode, void *vctx, size_t key_len, const void *key)
{
    struct ccgcm_ctx *ctx = (struct ccgcm_ctx *)vctx;
    unsigned char zero[CCAES_BLOCK_SIZE] = {0};
    unsigned char hbytes[CCAES_BLOCK_SIZE];

    (void)mode;
    /* Clear before validating: a rejected key must leave a defined context
     * ("no key"), not the caller's uninitialised storage. gcm_set_iv reads
     * ctx->flags, so the error path has to write it. */
    memset(ctx, 0, sizeof(*ctx));
    if (key_len != 16 && key_len != 24 && key_len != 32) {
        return -1;
    }

    ccaes_expand_key(&ctx->key, key_len, key);
    ccaes_encrypt_block(&ctx->key, zero, hbytes);
    ccghash_init(ctx->h, ctx->y, hbytes);
    ctx->flags = CCGCM_KEY_SET;

    cc_clear(sizeof(hbytes), hbytes);
    return 0;
}

static int gcm_set_iv(const struct ccmode_gcm *mode, void *vctx, size_t iv_len, const void *iv)
{
    struct ccgcm_ctx *ctx = (struct ccgcm_ctx *)vctx;

    (void)mode;
    if (!(ctx->flags & CCGCM_KEY_SET)) {
        return -1;
    }
    /* SP 800-38D 5.2.1.1: the IV is required and has at least one bit. */
    if (iv == NULL || iv_len == 0) {
        return -1;
    }

    if (iv_len == CCGCM_IV_SIZE) {
        memcpy(ctx->j0, iv, CCGCM_IV_SIZE);
        ctx->j0[12] = 0;
        ctx->j0[13] = 0;
        ctx->j0[14] = 0;
        ctx->j0[15] = 1;
    }
    else {
        const unsigned char *p = (const unsigned char *)iv;
        unsigned char lenblock[CCGHASH_BLOCK_SIZE] = {0};
        uint64_t y[2];
        size_t full = iv_len / CCGHASH_BLOCK_SIZE;
        size_t rem = iv_len % CCGHASH_BLOCK_SIZE;

        ccghash_reset(y);
        ccghash_blocks(ctx->h, y, full, p);
        if (rem != 0) {
            ccghash_pad_block(ctx->h, y, rem, p + full * CCGHASH_BLOCK_SIZE);
        }
        store_be64(lenblock + 8, (uint64_t)iv_len << 3);
        ccghash_block(ctx->h, y, lenblock);
        ccghash_output(y, ctx->j0);
        cc_clear(sizeof(y), y);
        cc_clear(sizeof(lenblock), lenblock);
    }

    memcpy(ctx->counter, ctx->j0, CCAES_BLOCK_SIZE);
    ctx->counter_used = CCAES_BLOCK_SIZE; /* generate inc32(J0) first */
    ccghash_reset(ctx->y);
    ctx->aad_used = 0;
    ctx->text_used = 0;
    ctx->aad_bits = 0;
    ctx->text_bits = 0;
    ctx->flags |= CCGCM_IV_SET;
    ctx->flags &= ~CCGCM_AAD_DONE;
    return 0;
}

static int gcm_aad(const struct ccmode_gcm *mode, void *vctx, size_t aad_len, const void *aad)
{
    struct ccgcm_ctx *ctx = (struct ccgcm_ctx *)vctx;
    const unsigned char *p = (const unsigned char *)aad;

    (void)mode;
    if (!(ctx->flags & CCGCM_IV_SET) || (ctx->flags & CCGCM_AAD_DONE)) {
        return -1;
    }
    if (aad_len != 0 && aad == NULL) {
        return -1;
    }

    while (aad_len != 0) {
        size_t space = CCGHASH_BLOCK_SIZE - ctx->aad_used;
        size_t take = (aad_len < space) ? aad_len : space;

        memcpy(ctx->aad_buf + ctx->aad_used, p, take);
        ctx->aad_used += take;
        p += take;
        aad_len -= take;
        ctx->aad_bits += (uint64_t)take << 3;

        if (ctx->aad_used == CCGHASH_BLOCK_SIZE) {
            ccghash_block(ctx->h, ctx->y, ctx->aad_buf);
            ctx->aad_used = 0;
        }
    }
    return 0;
}

/* Zero-pad the last AAD block exactly once, before the first ciphertext byte. */
static void gcm_flush_aad(struct ccgcm_ctx *ctx)
{
    if (ctx->flags & CCGCM_AAD_DONE) {
        return;
    }
    if (ctx->aad_used != 0) {
        ccghash_pad_block(ctx->h, ctx->y, ctx->aad_used, ctx->aad_buf);
        ctx->aad_used = 0;
    }
    ctx->flags |= CCGCM_AAD_DONE;
}

/* Blocks kept in flight per pass. Thirty-two leaves the AES-NI pipeline full
 * while keeping the two scratch buffers at 512 bytes each, so the whole call
 * stays inside the design's 2 KB stack budget (§9 of LIBCC_KEXT.md) once the
 * two 512-byte buffers and the locals are counted. */
#define GCM_BATCH 64

/* The batch's counter blocks differ only in their low 32-bit field. The scalar
 * path writes them straight out; the x86 path below generates eight of them
 * per step from one base with a byte swap in the vector. */
static void gcm_counter_batch_scalar(unsigned char *out, size_t batch,
                                     unsigned char counter[CCAES_BLOCK_SIZE])
{
    uint32_t c = ((uint32_t)counter[12] << 24) | ((uint32_t)counter[13] << 16) |
                 ((uint32_t)counter[14] << 8) | (uint32_t)counter[15];

    for (size_t j = 0; j < batch; j++) {
        uint32_t v = c + (uint32_t)j + 1;

        memcpy(out + j * CCAES_BLOCK_SIZE, counter, 12);
        out[j * CCAES_BLOCK_SIZE + 12] = (unsigned char)(v >> 24);
        out[j * CCAES_BLOCK_SIZE + 13] = (unsigned char)(v >> 16);
        out[j * CCAES_BLOCK_SIZE + 14] = (unsigned char)(v >> 8);
        out[j * CCAES_BLOCK_SIZE + 15] = (unsigned char)v;
    }
    c += (uint32_t)batch;
    counter[12] = (unsigned char)(c >> 24);
    counter[13] = (unsigned char)(c >> 16);
    counter[14] = (unsigned char)(c >> 8);
    counter[15] = (unsigned char)c;
}

#ifdef GCM_X86
/* inc32 wraps inside the low 32-bit field, which is exactly an `_mm_add_epi32`
 * in the last lane; `_mm_shuffle_epi8` then puts the four big-endian bytes
 * back once per counter. Eight counters share one base, so the stores do not
 * wait on a carry chain. SSSE3 is checked once and the scalar path covers a
 * CPU without it. */
#define GCM_SSSE3 __attribute__((target("ssse3,sse2")))

static int gcm_have_ssse3(void)
{
    return cc_cpu_has(CC_CPU_SSSE3) ? 1 : 0;
}

GCM_SSSE3 static __m128i gcm_counter_block(__m128i prefix, __m128i base, __m128i bswap, int n)
{
    __m128i v = _mm_add_epi32(base, _mm_setr_epi32(0, 0, 0, n));

    return _mm_or_si128(prefix, _mm_shuffle_epi8(v, bswap));
}

GCM_SSSE3 static void gcm_counter_batch_vec(unsigned char *out, size_t batch,
                                            unsigned char counter[CCAES_BLOCK_SIZE])
{
    const __m128i bswap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    uint32_t c = ((uint32_t)counter[12] << 24) | ((uint32_t)counter[13] << 16) |
                 ((uint32_t)counter[14] << 8) | (uint32_t)counter[15];
    __m128i prefix = _mm_and_si128(_mm_loadu_si128((const __m128i *)(const void *)counter),
                                   _mm_setr_epi32(-1, -1, -1, 0));
    __m128i base = _mm_setr_epi32(0, 0, 0, (int)c);
    size_t j = 0;

    for (; j + 8 <= batch; j += 8) {
        _mm_storeu_si128((__m128i *)(void *)(out + j * CCAES_BLOCK_SIZE),
                         gcm_counter_block(prefix, base, bswap, (int)j + 1));
        _mm_storeu_si128((__m128i *)(void *)(out + (j + 1) * CCAES_BLOCK_SIZE),
                         gcm_counter_block(prefix, base, bswap, (int)j + 2));
        _mm_storeu_si128((__m128i *)(void *)(out + (j + 2) * CCAES_BLOCK_SIZE),
                         gcm_counter_block(prefix, base, bswap, (int)j + 3));
        _mm_storeu_si128((__m128i *)(void *)(out + (j + 3) * CCAES_BLOCK_SIZE),
                         gcm_counter_block(prefix, base, bswap, (int)j + 4));
        _mm_storeu_si128((__m128i *)(void *)(out + (j + 4) * CCAES_BLOCK_SIZE),
                         gcm_counter_block(prefix, base, bswap, (int)j + 5));
        _mm_storeu_si128((__m128i *)(void *)(out + (j + 5) * CCAES_BLOCK_SIZE),
                         gcm_counter_block(prefix, base, bswap, (int)j + 6));
        _mm_storeu_si128((__m128i *)(void *)(out + (j + 6) * CCAES_BLOCK_SIZE),
                         gcm_counter_block(prefix, base, bswap, (int)j + 7));
        _mm_storeu_si128((__m128i *)(void *)(out + (j + 7) * CCAES_BLOCK_SIZE),
                         gcm_counter_block(prefix, base, bswap, (int)j + 8));
    }
    for (; j < batch; j++) {
        _mm_storeu_si128((__m128i *)(void *)(out + j * CCAES_BLOCK_SIZE),
                         gcm_counter_block(prefix, base, bswap, (int)(j + 1)));
    }
    c += (uint32_t)batch;
    counter[12] = (unsigned char)(c >> 24);
    counter[13] = (unsigned char)(c >> 16);
    counter[14] = (unsigned char)(c >> 8);
    counter[15] = (unsigned char)c;
}

static void gcm_counter_batch(unsigned char *out, size_t batch,
                              unsigned char counter[CCAES_BLOCK_SIZE])
{
    if (gcm_have_ssse3()) {
        gcm_counter_batch_vec(out, batch, counter);
        return;
    }
    gcm_counter_batch_scalar(out, batch, counter);
}
#else
static void gcm_counter_batch(unsigned char *out, size_t batch,
                              unsigned char counter[CCAES_BLOCK_SIZE])
{
    gcm_counter_batch_scalar(out, batch, counter);
}
#endif

/* dst = src XOR keystream. nbytes is a whole number of GCM blocks, so the
 * byte tail below is never reached from gcm_crypt; the sixteen-byte loop does
 * what the eight-byte one did, four vectors per step and all loads ahead of
 * the stores so an in-place call stays correct. SSE2 is the x86_64 baseline,
 * and a 32-byte AVX2 version measured slower here than this one. */
#ifdef GCM_X86
static void gcm_xor(unsigned char *dst, const unsigned char *src, const unsigned char *ks,
                    size_t nbytes)
{
    size_t i = 0;

    for (; i + 64 <= nbytes; i += 64) {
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
    for (; i + 16 <= nbytes; i += 16) {
        __m128i a = _mm_loadu_si128((const __m128i *)(const void *)(src + i));
        __m128i k = _mm_loadu_si128((const __m128i *)(const void *)(ks + i));

        _mm_storeu_si128((__m128i *)(void *)(dst + i), _mm_xor_si128(a, k));
    }
    for (; i < nbytes; i++) {
        dst[i] = (unsigned char)(src[i] ^ ks[i]);
    }
}
#else
static void gcm_xor(unsigned char *dst, const unsigned char *src, const unsigned char *ks,
                    size_t nbytes)
{
    for (size_t i = 0; i < nbytes; i += 8) {
        uint64_t a, b, k;

        memcpy(&a, src + i, sizeof(a));
        memcpy(&k, ks + i, sizeof(k));
        b = a ^ k;
        memcpy(dst + i, &b, sizeof(b));
    }
}
#endif

static void gcm_next_block(struct ccgcm_ctx *ctx)
{
    inc32(ctx->counter);
    ccaes_encrypt_block(&ctx->key, ctx->counter, ctx->keystream);
    ctx->counter_used = 0;
}

#define GCM_MAX_TEXT_BYTES ((1ULL << 36) - 32)

static int gcm_crypt(const struct ccmode_gcm *mode, void *vctx, size_t nbytes, const void *in,
                     void *out, int decrypt)
{
    struct ccgcm_ctx *ctx = (struct ccgcm_ctx *)vctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    size_t i = 0;

    (void)mode;
    if (!(ctx->flags & CCGCM_IV_SET)) {
        return -1;
    }
    if (nbytes != 0 && (in == NULL || out == NULL)) {
        return -1;
    }
    if ((uint64_t)nbytes > GCM_MAX_TEXT_BYTES - (ctx->text_bits >> 3)) {
        return -1;
    }
    gcm_flush_aad(ctx);

    /* A part-used keystream block is consumed byte by byte. counter_used ==
     * CCAES_BLOCK_SIZE means no block is in hand; the block path below
     * generates one from inc32(J0), and the tail does the same. */
    while (i < nbytes && ctx->counter_used != 0 && ctx->counter_used != CCAES_BLOCK_SIZE) {
        unsigned char c = (unsigned char)(src[i] ^ ctx->keystream[ctx->counter_used]);

        if (decrypt) {
            c = src[i];
            dst[i] = (unsigned char)(c ^ ctx->keystream[ctx->counter_used]);
        }
        else {
            dst[i] = c;
        }
        ctx->text_buf[ctx->text_used++] = c;
        ctx->counter_used++;
        ctx->text_bits += 8;
        i++;
        if (ctx->text_used == CCGHASH_BLOCK_SIZE) {
            ccghash_block(ctx->h, ctx->y, ctx->text_buf);
            ctx->text_used = 0;
        }
    }

    /* Whole blocks: one call per GCM_BATCH blocks, so the AES backend keeps
     * eight blocks in flight and GHASH absorbs eight at a time. */
    while (nbytes - i >= CCGHASH_BLOCK_SIZE) {
        unsigned char ctr[GCM_BATCH * CCGHASH_BLOCK_SIZE];
        size_t batch = (nbytes - i) / CCGHASH_BLOCK_SIZE;
        size_t whole = batch;

        if (batch > GCM_BATCH) {
            batch = GCM_BATCH;
        }
        /* A backend with the fused kernel takes the whole remaining run in one
         * call: per-call setup (subkey powers, state reloads) would otherwise
         * cost more than the fold itself, and the fused path allocates no
         * stack of its own. It says no when the counter would leave the low
         * 32-bit field inside the run, and then the loop below carries. */
        if (ccaes_impl()->gcm_blocks != 0 &&
            ccaes_impl()->gcm_blocks(&ctx->key, ctx->h, ctx->y, ctx->counter, whole, src + i,
                                     dst + i, decrypt, ctx->keystream) == 0) {
            ctx->counter_used = CCAES_BLOCK_SIZE;
            ctx->text_bits += (uint64_t)whole * (CCGHASH_BLOCK_SIZE * 8);
            i += whole * CCGHASH_BLOCK_SIZE;
            continue;
        }
        gcm_counter_batch(ctr, batch, ctx->counter);
        /* Encrypt the counter blocks in place: each output block depends only
         * on its own input block, so one buffer serves both roles and the call
         * stays inside the 2 KB stack budget. */
        ccaes_impl()->encrypt_blocks(&ctx->key, batch, ctr, ctr);
        memcpy(ctx->keystream, ctr + (batch - 1) * CCAES_BLOCK_SIZE, CCAES_BLOCK_SIZE);
        ctx->counter_used = CCAES_BLOCK_SIZE;

        /* GHASH absorbs the ciphertext: what was read on decrypt, what was
         * just written on encrypt, and before the XOR when in and out alias. */
        if (decrypt) {
            ccghash_blocks(ctx->h, ctx->y, batch, src + i);
            gcm_xor(dst + i, src + i, ctr, batch * CCGHASH_BLOCK_SIZE);
        }
        else {
            gcm_xor(dst + i, src + i, ctr, batch * CCGHASH_BLOCK_SIZE);
            ccghash_blocks(ctx->h, ctx->y, batch, dst + i);
        }
        ctx->text_bits += (uint64_t)batch * (CCGHASH_BLOCK_SIZE * 8);
        i += batch * CCGHASH_BLOCK_SIZE;
        cc_clear(batch * CCGHASH_BLOCK_SIZE, ctr);
    }

    /* Tail, and the keystream block a later call may continue from. */
    while (i < nbytes) {
        unsigned char c;

        if (ctx->counter_used == CCAES_BLOCK_SIZE) {
            gcm_next_block(ctx);
        }
        if (decrypt) {
            c = src[i];
            dst[i] = (unsigned char)(c ^ ctx->keystream[ctx->counter_used]);
        }
        else {
            c = (unsigned char)(src[i] ^ ctx->keystream[ctx->counter_used]);
            dst[i] = c;
        }
        ctx->text_buf[ctx->text_used++] = c;
        ctx->counter_used++;
        ctx->text_bits += 8;
        i++;
        if (ctx->text_used == CCGHASH_BLOCK_SIZE) {
            ccghash_block(ctx->h, ctx->y, ctx->text_buf);
            ctx->text_used = 0;
        }
    }
    return 0;
}

static int gcm_crypt_encrypt(const struct ccmode_gcm *mode, void *ctx, size_t nbytes,
                             const void *in, void *out)
{
    return gcm_crypt(mode, ctx, nbytes, in, out, 0);
}

static int gcm_crypt_decrypt(const struct ccmode_gcm *mode, void *ctx, size_t nbytes,
                             const void *in, void *out)
{
    return gcm_crypt(mode, ctx, nbytes, in, out, 1);
}

static int gcm_reset(const struct ccmode_gcm *mode, void *vctx)
{
    struct ccgcm_ctx *ctx = (struct ccgcm_ctx *)vctx;

    (void)mode;
    if (!(ctx->flags & CCGCM_KEY_SET)) {
        return -1;
    }
    /* H and the AES key schedule belong to the key; the IV, AAD and text
       state belong to the message, and a new message starts without them. */
    memset(ctx->y, 0, sizeof(ctx->y));
    memset(ctx->j0, 0, sizeof(ctx->j0));
    memset(ctx->counter, 0, sizeof(ctx->counter));
    memset(ctx->keystream, 0, sizeof(ctx->keystream));
    memset(ctx->aad_buf, 0, sizeof(ctx->aad_buf));
    memset(ctx->text_buf, 0, sizeof(ctx->text_buf));
    ctx->aad_bits = 0;
    ctx->text_bits = 0;
    ctx->aad_used = 0;
    ctx->text_used = 0;
    ctx->counter_used = 0;
    /* next_iv belongs to the key as well: ccgcm_inc_iv counts on from it. */
    ctx->flags &= CCGCM_KEY_SET | CCGCM_NEXT_IV_SET;
    return 0;
}

/* The full tag of the message, for both directions; the message ends here. */
static int gcm_compute_tag(const struct ccmode_gcm *mode, struct ccgcm_ctx *ctx, size_t tag_size,
                           const void *tag, unsigned char full[CCGCM_TAG_SIZE])
{
    unsigned char lenblock[CCGHASH_BLOCK_SIZE] = {0};
    unsigned char mask[CCGHASH_BLOCK_SIZE];

    if (!(ctx->flags & CCGCM_IV_SET)) {
        return -1;
    }
    if (tag_size > CCGCM_TAG_SIZE || (tag_size != 0 && tag == NULL)) {
        return -1;
    }

    gcm_flush_aad(ctx);
    if (ctx->text_used != 0) {
        ccghash_pad_block(ctx->h, ctx->y, ctx->text_used, ctx->text_buf);
        ctx->text_used = 0;
    }

    store_be64(lenblock, ctx->aad_bits);
    store_be64(lenblock + 8, ctx->text_bits);
    ccghash_block(ctx->h, ctx->y, lenblock);
    ccghash_output(ctx->y, full);
    ccaes_encrypt_block(&ctx->key, ctx->j0, mask);
    for (size_t i = 0; i < CCGHASH_BLOCK_SIZE; i++) {
        full[i] ^= mask[i];
    }

    gcm_reset(mode, ctx);
    cc_clear(sizeof(mask), mask);
    cc_clear(sizeof(lenblock), lenblock);
    return 0;
}

static int gcm_finalize_encrypt(const struct ccmode_gcm *mode, void *ctx, size_t tag_size,
                                void *tag)
{
    unsigned char full[CCGCM_TAG_SIZE];

    if (gcm_compute_tag(mode, ctx, tag_size, tag, full) != 0) {
        return -1;
    }
    if (tag_size != 0) {
        memcpy(tag, full, tag_size);
    }
    cc_clear(sizeof(full), full);
    return 0;
}

/* `tag` holds the received tag, and the computed one afterwards, which
 * CommonCrypto's CCCryptorGCMFinal hands to its caller. */
static int gcm_finalize_decrypt(const struct ccmode_gcm *mode, void *ctx, size_t tag_size,
                                void *tag)
{
    unsigned char full[CCGCM_TAG_SIZE];
    int rc;

    /* An empty tag proves nothing, so it cannot be accepted. */
    if (tag_size == 0 || gcm_compute_tag(mode, ctx, tag_size, tag, full) != 0) {
        return -1;
    }
    rc = cc_cmp_safe(tag_size, full, tag) == 0 ? 0 : CCMODE_INTEGRITY_FAILURE;
    memcpy(tag, full, tag_size);
    cc_clear(sizeof(full), full);
    return rc;
}

static const struct ccmode_gcm gcm_encrypt_mode = {
    sizeof(struct ccgcm_ctx),
    CCAES_BLOCK_SIZE,
    32,
    0,
    gcm_setkey,
    gcm_reset,
    gcm_set_iv,
    gcm_aad,
    gcm_crypt_encrypt,
    gcm_finalize_encrypt,
};

static const struct ccmode_gcm gcm_decrypt_mode = {
    sizeof(struct ccgcm_ctx),
    CCAES_BLOCK_SIZE,
    32,
    0,
    gcm_setkey,
    gcm_reset,
    gcm_set_iv,
    gcm_aad,
    gcm_crypt_decrypt,
    gcm_finalize_decrypt,
};

const struct ccmode_gcm *ccaes_gcm_encrypt_mode(void)
{
    return &gcm_encrypt_mode;
}

const struct ccmode_gcm *ccaes_gcm_decrypt_mode(void)
{
    return &gcm_decrypt_mode;
}

int ccgcm_one_shot_impl(const struct ccmode_gcm *mode, const void *key, size_t key_len,
                        const void *iv, size_t iv_len, const void *aad, size_t aad_len,
                        const void *in, size_t nbytes, void *out, void *tag, size_t tag_len)
{
    struct ccgcm_ctx ctx;
    int rc = -1;

    memset(&ctx, 0, sizeof(ctx));
    if (mode->setkey(mode, &ctx, key_len, key) != 0) {
        goto out;
    }
    if (mode->set_iv(mode, &ctx, iv_len, iv) != 0) {
        goto out;
    }
    if (aad_len != 0 && mode->aad(mode, &ctx, aad_len, aad) != 0) {
        goto out;
    }
    if (nbytes != 0 && mode->crypt(mode, &ctx, nbytes, in, out) != 0) {
        goto out;
    }
    rc = mode->finalize(mode, &ctx, tag_len, tag);

out:
    cc_clear(sizeof(ctx), &ctx);
    return rc;
}
