/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The SP 800-38A modes over any block cipher of 8 or 16 byte blocks, written
 * once. A cipher's own file describes the cipher with a constant `struct
 * block_cipher` and instantiates the modes it needs with the macros at the end;
 * everything between is always inlined, so the descriptor's pointers are known
 * at compile time and no block costs an indirect call.
 *
 * What keeps the two chained modes fast is that both are CBC encryption in
 * disguise, which the AES backends run as one loop with the round keys in
 * registers:
 *   OFB  O(i+1) = E(O(i)) = E(O(i) ^ 0): the CBC encryption of zero blocks;
 *   CFB  X(i+1) = E(C(i)) = E(X(i) ^ P(i)): the CBC encryption of the plaintext
 *        with X(1) = E(IV) for an IV, and C(i) = P(i) ^ X(i).
 * CFB decryption, CFB8 decryption and CTR have no chain and go through the
 * cipher a batch at a time.
 */

#ifndef LIBCC_KEXT_BLOCK_MODES_H
#define LIBCC_KEXT_BLOCK_MODES_H

#include <corecrypto/cc.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccmode_impl.h>

#define BLOCK_MAX 16
/* Keystream made per pass. Thirty-two AES blocks keep every backend's pipeline
 * full, and one such buffer keeps a call well inside the 2 KB stack budget. */
#define BLOCK_BATCH_BYTES 512

#define BLOCK_INLINE static inline __attribute__((always_inline))

struct block_cipher {
    size_t block;
    /* 0, or CCERR_PARAMETER for a length the cipher does not take. */
    int (*init)(void *key, size_t key_len, const void *raw);
    void (*encrypt)(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out);
    void (*decrypt)(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out);
    /* Both move `iv` to the last ciphertext block. */
    void (*cbc_encrypt)(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                        uint8_t *out);
    void (*cbc_decrypt)(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                        uint8_t *out);
};

/*
 * Where a stream stands between two calls. `used` counts the bytes of the open
 * block that are taken; a whole block means none is open.
 *   CFB   `reg` is the last ciphertext block. While a block is open, its first
 *         `used` bytes are ciphertext already and the rest unused keystream.
 *   CFB8  `reg` is the shift register, and no block is ever open.
 *   OFB   `reg` is the last keystream block.
 *   CTR   `reg` is the next counter block and `pad` the open keystream block.
 */
struct block_stream {
    uint8_t reg[BLOCK_MAX];
    uint8_t pad[BLOCK_MAX];
    size_t used;
};

BLOCK_INLINE size_t block_min(size_t a, size_t b)
{
    return a < b ? a : b;
}

BLOCK_INLINE void block_xor(uint8_t *dst, const uint8_t *a, const uint8_t *b, size_t n)
{
    size_t i = 0;

    for (; i + 8 <= n; i += 8) {
        uint64_t x;
        uint64_t y;

        memcpy(&x, a + i, 8);
        memcpy(&y, b + i, 8);
        x ^= y;
        memcpy(dst + i, &x, 8);
    }
    for (; i < n; i++) {
        dst[i] = (uint8_t)(a[i] ^ b[i]);
    }
}

BLOCK_INLINE void block_stream_start(const struct block_cipher *c, struct block_stream *s,
                                     const void *iv)
{
    memset(s, 0, sizeof(*s));
    if (iv != NULL) {
        memcpy(s->reg, iv, c->block);
    }
    s->used = c->block;
}

BLOCK_INLINE void block_cbc_encrypt(const struct block_cipher *c, const void *key, uint8_t *iv,
                                    size_t nblocks, const uint8_t *in, uint8_t *out)
{
    const size_t bs = c->block;

    for (; nblocks > 0; nblocks--, in += bs, out += bs) {
        block_xor(iv, iv, in, bs);
        c->encrypt(key, 1, iv, iv);
        memcpy(out, iv, bs);
    }
}

BLOCK_INLINE void block_cbc_decrypt(const struct block_cipher *c, const void *key, uint8_t *iv,
                                    size_t nblocks, const uint8_t *in, uint8_t *out)
{
    const size_t bs = c->block;
    uint8_t next[BLOCK_MAX];
    uint8_t plain[BLOCK_MAX];

    for (; nblocks > 0; nblocks--, in += bs, out += bs) {
        memcpy(next, in, bs);
        c->decrypt(key, 1, next, plain);
        block_xor(out, plain, iv, bs);
        memcpy(iv, next, bs);
    }
    cc_clear(sizeof(plain), plain);
}

BLOCK_INLINE void block_cfb_encrypt(const struct block_cipher *c, const void *key,
                                    struct block_stream *s, size_t n, const uint8_t *in,
                                    uint8_t *out)
{
    const size_t bs = c->block;
    uint8_t ks[BLOCK_BATCH_BYTES];
    uint8_t chain[BLOCK_MAX];
    size_t most = 0;

    for (; n > 0 && s->used < bs; n--) {
        s->reg[s->used] ^= *in++;
        *out++ = s->reg[s->used++];
    }
    while (n >= bs) {
        const size_t take = block_min(n / bs, sizeof(ks) / bs) * bs;

        c->encrypt(key, 1, s->reg, ks);
        if (take > bs) {
            memcpy(chain, ks, bs);
            c->cbc_encrypt(key, chain, take / bs - 1, in, ks + bs);
        }
        block_xor(out, in, ks, take);
        memcpy(s->reg, out + take - bs, bs);
        most = most > take ? most : take;
        in += take;
        out += take;
        n -= take;
    }
    if (n > 0) {
        c->encrypt(key, 1, s->reg, s->reg);
        for (s->used = 0; n > 0; n--) {
            s->reg[s->used] ^= *in++;
            *out++ = s->reg[s->used++];
        }
    }
    if (most != 0) {
        cc_clear(most, ks);
        cc_clear(sizeof(chain), chain);
    }
}

BLOCK_INLINE void block_cfb_decrypt(const struct block_cipher *c, const void *key,
                                    struct block_stream *s, size_t n, const uint8_t *in,
                                    uint8_t *out)
{
    const size_t bs = c->block;
    uint8_t ks[BLOCK_BATCH_BYTES];
    size_t most = 0;

    for (; n > 0 && s->used < bs; n--) {
        const uint8_t ct = *in++;

        *out++ = (uint8_t)(s->reg[s->used] ^ ct);
        s->reg[s->used++] = ct;
    }
    while (n >= bs) {
        const size_t take = block_min(n / bs, sizeof(ks) / bs) * bs;

        memcpy(ks, s->reg, bs);
        memcpy(ks + bs, in, take - bs);
        memcpy(s->reg, in + take - bs, bs);
        c->encrypt(key, take / bs, ks, ks);
        block_xor(out, in, ks, take);
        most = most > take ? most : take;
        in += take;
        out += take;
        n -= take;
    }
    if (n > 0) {
        c->encrypt(key, 1, s->reg, s->reg);
        for (s->used = 0; n > 0; n--) {
            const uint8_t ct = *in++;

            *out++ = (uint8_t)(s->reg[s->used] ^ ct);
            s->reg[s->used++] = ct;
        }
    }
    if (most != 0) {
        cc_clear(most, ks);
    }
}

/* One block of cipher per byte. The register slides along `win`, which ends as
 * ciphertext, instead of being shifted. */
BLOCK_INLINE void block_cfb8_encrypt(const struct block_cipher *c, const void *key,
                                     struct block_stream *s, size_t n, const uint8_t *in,
                                     uint8_t *out)
{
    const size_t bs = c->block;
    uint8_t win[BLOCK_MAX + 64];
    uint8_t ks[BLOCK_MAX] = {0};

    while (n > 0) {
        const size_t take = block_min(n, 64);

        memcpy(win, s->reg, bs);
        for (size_t i = 0; i < take; i++) {
            c->encrypt(key, 1, win + i, ks);
            win[bs + i] = (uint8_t)(in[i] ^ ks[0]);
        }
        memcpy(out, win + bs, take);
        memcpy(s->reg, win + take, bs);
        in += take;
        out += take;
        n -= take;
    }
    cc_clear(sizeof(ks), ks);
}

BLOCK_INLINE void block_cfb8_decrypt(const struct block_cipher *c, const void *key,
                                     struct block_stream *s, size_t n, const uint8_t *in,
                                     uint8_t *out)
{
    const size_t bs = c->block;
    uint8_t win[BLOCK_MAX + 64];
    uint8_t ks[BLOCK_BATCH_BYTES];
    size_t most = 0;

    while (n > 0) {
        const size_t take = block_min(n, block_min(64, sizeof(ks) / bs));

        memcpy(win, s->reg, bs);
        memcpy(win + bs, in, take);
        for (size_t i = 0; i < take; i++) {
            memcpy(ks + i * bs, win + i, bs);
        }
        c->encrypt(key, take, ks, ks);
        for (size_t i = 0; i < take; i++) {
            out[i] = (uint8_t)(win[bs + i] ^ ks[i * bs]);
        }
        memcpy(s->reg, win + take, bs);
        most = most > take * bs ? most : take * bs;
        in += take;
        out += take;
        n -= take;
    }
    if (most != 0) {
        cc_clear(most, ks);
    }
}

BLOCK_INLINE void block_ofb(const struct block_cipher *c, const void *key, struct block_stream *s,
                            size_t n, const uint8_t *in, uint8_t *out)
{
    const size_t bs = c->block;
    uint8_t ks[BLOCK_BATCH_BYTES];
    size_t most = 0;

    for (; n > 0 && s->used < bs; n--) {
        *out++ = (uint8_t)(*in++ ^ s->reg[s->used++]);
    }
    while (n >= bs) {
        const size_t take = block_min(n / bs, sizeof(ks) / bs) * bs;

        memset(ks, 0, take);
        c->cbc_encrypt(key, s->reg, take / bs, ks, ks);
        block_xor(out, in, ks, take);
        most = most > take ? most : take;
        in += take;
        out += take;
        n -= take;
    }
    if (n > 0) {
        c->encrypt(key, 1, s->reg, s->reg);
        for (s->used = 0; n > 0; n--) {
            *out++ = (uint8_t)(*in++ ^ s->reg[s->used++]);
        }
    }
    if (most != 0) {
        cc_clear(most, ks);
    }
}

/* `n` counter blocks to `out`, and `counter` moved past them. The counter is
 * the last eight bytes of the block. */
BLOCK_INLINE void block_counters(size_t bs, uint8_t *counter, size_t n, uint8_t *out)
{
    uint64_t v = 0;

    for (size_t i = bs - 8; i < bs; i++) {
        v = (v << 8) | counter[i];
    }
    for (; n > 0; n--, v++, out += bs) {
        memcpy(out, counter, bs - 8);
        for (size_t i = 0; i < 8; i++) {
            out[bs - 1 - i] = (uint8_t)(v >> (8 * i));
        }
    }
    for (size_t i = 0; i < 8; i++) {
        counter[bs - 1 - i] = (uint8_t)(v >> (8 * i));
    }
}

BLOCK_INLINE void block_ctr(const struct block_cipher *c, const void *key, struct block_stream *s,
                            size_t n, const uint8_t *in, uint8_t *out)
{
    const size_t bs = c->block;
    uint8_t ks[BLOCK_BATCH_BYTES];
    size_t most = 0;

    for (; n > 0 && s->used < bs; n--) {
        *out++ = (uint8_t)(*in++ ^ s->pad[s->used++]);
    }
    while (n >= bs) {
        const size_t take = block_min(n / bs, sizeof(ks) / bs) * bs;

        block_counters(bs, s->reg, take / bs, ks);
        c->encrypt(key, take / bs, ks, ks);
        block_xor(out, in, ks, take);
        most = most > take ? most : take;
        in += take;
        out += take;
        n -= take;
    }
    if (n > 0) {
        block_counters(bs, s->reg, 1, s->pad);
        c->encrypt(key, 1, s->pad, s->pad);
        for (s->used = 0; n > 0; n--) {
            *out++ = (uint8_t)(*in++ ^ s->pad[s->used++]);
        }
    }
    if (most != 0) {
        cc_clear(most, ks);
    }
}

/*
 * The instantiations. `cipher` is the prefix of the accessors, `desc` a `static
 * const struct block_cipher`, `key_type` its key schedule, `block_bytes` its
 * block and `max_key` its longest key. `crypt_fn` gets (descriptor, key, stream,
 * n, in, out), and what follows it goes into the mode structure as it is.
 */
#define BLOCK_STREAM_MODE(kind, cipher, dir, desc, max_key, crypt_fn, ...)                         \
    static int cipher##_##kind##_##dir##_init(const struct ccmode_##kind *mode,                    \
                                              cc##kind##_ctx *ctx, size_t key_len,                 \
                                              const void *key, const void *iv)                     \
    {                                                                                              \
        struct cipher##_stream *state = (struct cipher##_stream *)(void *)ctx;                     \
        const int rc = (desc).init(&state->key, key_len, key);                                     \
                                                                                                   \
        (void)mode;                                                                                \
        if (rc == 0) {                                                                             \
            block_stream_start(&(desc), &state->stream, iv);                                       \
        }                                                                                          \
        return rc;                                                                                 \
    }                                                                                              \
    static int cipher##_##kind##_##dir(cc##kind##_ctx *ctx, size_t nbytes, const void *in,         \
                                       void *out)                                                  \
    {                                                                                              \
        struct cipher##_stream *state = (struct cipher##_stream *)(void *)ctx;                     \
                                                                                                   \
        crypt_fn(&(desc), &state->key, &state->stream, nbytes, (const uint8_t *)in,                \
                 (uint8_t *)out);                                                                  \
        return 0;                                                                                  \
    }                                                                                              \
    const struct ccmode_##kind *cipher##_##kind##_##dir##_mode(void)                               \
    {                                                                                              \
        static const struct ccmode_##kind mode = {.size = sizeof(struct cipher##_stream),          \
                                                  .block_size = 1,                                 \
                                                  .key_size = (max_key),                           \
                                                  .init = cipher##_##kind##_##dir##_init,          \
                                                  .kind = cipher##_##kind##_##dir,                 \
                                                  __VA_ARGS__};                                    \
                                                                                                   \
        return &mode;                                                                              \
    }

/* CFB, CFB8 and OFB. */
#define BLOCK_FEEDBACK_MODES(cipher, desc, key_type, max_key)                                      \
    struct cipher##_stream {                                                                       \
        struct block_stream stream;                                                                \
        key_type key;                                                                              \
    };                                                                                             \
    BLOCK_STREAM_MODE(cfb, cipher, encrypt, desc, max_key, block_cfb_encrypt, )                    \
    BLOCK_STREAM_MODE(cfb, cipher, decrypt, desc, max_key, block_cfb_decrypt, )                    \
    BLOCK_STREAM_MODE(cfb8, cipher, encrypt, desc, max_key, block_cfb8_encrypt, )                  \
    BLOCK_STREAM_MODE(cfb8, cipher, decrypt, desc, max_key, block_cfb8_decrypt, )                  \
    BLOCK_STREAM_MODE(ofb, cipher, crypt, desc, max_key, block_ofb, )

/* CTR, after BLOCK_FEEDBACK_MODES. */
#define BLOCK_CTR_MODE(cipher, desc, block_bytes, max_key)                                         \
    static int cipher##_ctr_set(const struct ccmode_ctr *mode, ccctr_ctx *ctx, const void *ctr)    \
    {                                                                                              \
        (void)mode;                                                                                \
        block_stream_start(&(desc), &((struct cipher##_stream *)(void *)ctx)->stream, ctr);        \
        return 0;                                                                                  \
    }                                                                                              \
    BLOCK_STREAM_MODE(ctr, cipher, crypt, desc, max_key, block_ctr, .setctr = cipher##_ctr_set,    \
                      .ecb_block_size = (block_bytes))

/* ECB and CBC, whose whole context is the key schedule. */
#define BLOCK_WHOLE_MODE(kind, cipher, dir, desc, key_type, block_bytes, max_key)                  \
    static int cipher##_##kind##_##dir##_init(const struct ccmode_##kind *mode, void *ctx,         \
                                              size_t key_len, const void *key)                     \
    {                                                                                              \
        (void)mode;                                                                                \
        return (desc).init(ctx, key_len, key);                                                     \
    }                                                                                              \
    const struct ccmode_##kind *cipher##_##kind##_##dir##_mode(void)                               \
    {                                                                                              \
        static const struct ccmode_##kind mode = {                                                 \
            .size = sizeof(key_type),                                                              \
            .block_size = (block_bytes),                                                           \
            .key_size = (max_key),                                                                 \
            .init = cipher##_##kind##_##dir##_init,                                                \
            .kind = cipher##_##kind##_##dir,                                                       \
        };                                                                                         \
                                                                                                   \
        return &mode;                                                                              \
    }

#define BLOCK_ECB_MODE(cipher, dir, desc, key_type, block_bytes, max_key)                          \
    static int cipher##_ecb_##dir(const void *ctx, size_t nblocks, const void *in, void *out)      \
    {                                                                                              \
        (desc).dir(ctx, nblocks, (const uint8_t *)in, (uint8_t *)out);                             \
        return 0;                                                                                  \
    }                                                                                              \
    BLOCK_WHOLE_MODE(ecb, cipher, dir, desc, key_type, block_bytes, max_key)

#define BLOCK_CBC_MODE(cipher, dir, desc, key_type, block_bytes, max_key)                          \
    static int cipher##_cbc_##dir(const void *ctx, void *iv, size_t nblocks, const void *in,       \
                                  void *out)                                                       \
    {                                                                                              \
        (desc).cbc_##dir(ctx, (uint8_t *)iv, nblocks, (const uint8_t *)in, (uint8_t *)out);        \
        return 0;                                                                                  \
    }                                                                                              \
    BLOCK_WHOLE_MODE(cbc, cipher, dir, desc, key_type, block_bytes, max_key)

#define BLOCK_ECB_CBC_MODES(cipher, desc, key_type, block_bytes, max_key)                          \
    BLOCK_ECB_MODE(cipher, encrypt, desc, key_type, block_bytes, max_key)                          \
    BLOCK_ECB_MODE(cipher, decrypt, desc, key_type, block_bytes, max_key)                          \
    BLOCK_CBC_MODE(cipher, encrypt, desc, key_type, block_bytes, max_key)                          \
    BLOCK_CBC_MODE(cipher, decrypt, desc, key_type, block_bytes, max_key)

#endif /* LIBCC_KEXT_BLOCK_MODES_H */
