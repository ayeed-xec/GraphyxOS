/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * scrypt (RFC 7914): PBKDF2-HMAC-SHA256, then ROMix's memory-hard mix, then
 * PBKDF2 again. Everything the algorithm needs beyond arithmetic comes from
 * the caller's workspace, laid out as
 *
 *   [ 128*r*N  V ][ 128*r  X ][ 128*r  Y ][ p*128*r  B ]
 *
 * because a kext has no allocator. The mix itself is section 4 of the RFC:
 * V[j] = X; X = BlockMix(X) for j < N, then N steps of
 * j = Integerify(X) mod N; X = BlockMix(X xor V[j]).
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccpbkdf2.h>
#include <corecrypto/ccscrypt.h>
#include <corecrypto/ccsha2.h>

/* RFC 7914 section 3: no parameter set may take this many bytes of 128*r*p. */
#define SCRYPT_MAX_RP ((uint64_t)1 << 30)

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static uint32_t rotl(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32 - n));
}

/* Salsa20/8 (RFC 7914 section 3): four double rounds over sixteen words. */
static void salsa20_8(uint32_t b[16])
{
    uint32_t x[16];
    unsigned i;

    for (i = 0; i < 16; i++) {
        x[i] = b[i];
    }
    for (i = 0; i < 8; i += 2) {
        x[4] ^= rotl(x[0] + x[12], 7);
        x[8] ^= rotl(x[4] + x[0], 9);
        x[12] ^= rotl(x[8] + x[4], 13);
        x[0] ^= rotl(x[12] + x[8], 18);
        x[9] ^= rotl(x[5] + x[1], 7);
        x[13] ^= rotl(x[9] + x[5], 9);
        x[1] ^= rotl(x[13] + x[9], 13);
        x[5] ^= rotl(x[1] + x[13], 18);
        x[14] ^= rotl(x[10] + x[6], 7);
        x[2] ^= rotl(x[14] + x[10], 9);
        x[6] ^= rotl(x[2] + x[14], 13);
        x[10] ^= rotl(x[6] + x[2], 18);
        x[3] ^= rotl(x[15] + x[11], 7);
        x[7] ^= rotl(x[3] + x[15], 9);
        x[11] ^= rotl(x[7] + x[3], 13);
        x[15] ^= rotl(x[11] + x[7], 18);

        x[1] ^= rotl(x[0] + x[3], 7);
        x[2] ^= rotl(x[1] + x[0], 9);
        x[3] ^= rotl(x[2] + x[1], 13);
        x[0] ^= rotl(x[3] + x[2], 18);
        x[6] ^= rotl(x[5] + x[4], 7);
        x[7] ^= rotl(x[6] + x[5], 9);
        x[4] ^= rotl(x[7] + x[6], 13);
        x[5] ^= rotl(x[4] + x[7], 18);
        x[11] ^= rotl(x[10] + x[9], 7);
        x[8] ^= rotl(x[11] + x[10], 9);
        x[9] ^= rotl(x[8] + x[11], 13);
        x[10] ^= rotl(x[9] + x[8], 18);
        x[12] ^= rotl(x[15] + x[14], 7);
        x[13] ^= rotl(x[12] + x[15], 9);
        x[14] ^= rotl(x[13] + x[12], 13);
        x[15] ^= rotl(x[14] + x[13], 18);
    }
    for (i = 0; i < 16; i++) {
        b[i] += x[i];
    }
}

/* BlockMix: shuffle 2r 64-byte blocks through Salsa20/8, evens first. */
static void blockmix(unsigned char *b, unsigned char *y, unsigned r)
{
    uint32_t x[16];
    uint32_t t[16];

    for (unsigned j = 0; j < 16; j++) {
        x[j] = le32(b + 64 * (2 * r - 1) + 4 * j);
    }
    for (unsigned i = 0; i < 2 * r; i++) {
        for (unsigned j = 0; j < 16; j++) {
            t[j] = x[j] ^ le32(b + 64 * i + 4 * j);
        }
        salsa20_8(t);
        for (unsigned j = 0; j < 16; j++) {
            x[j] = t[j];
        }
        {
            unsigned dst = (i % 2) * (r * 64) + (i / 2) * 64;

            for (unsigned j = 0; j < 16; j++) {
                put32(y + dst + 4 * j, t[j]);
            }
        }
    }
    memcpy(b, y, (size_t)128 * r);
}

size_t ccscrypt_workspace_nbytes(uint64_t n, unsigned r, unsigned p)
{
    uint64_t blocks;

    if (r == 0 || p == 0 || n < 2 || (n & (n - 1)) != 0) {
        return 0;
    }
    blocks = n + (uint64_t)p + 2;
    if (r > SCRYPT_MAX_RP / 128 / blocks) {
        return 0;
    }
    return (size_t)((uint64_t)128 * r * blocks);
}

int ccscrypt(struct ccscrypt_ctx *ctx, size_t password_nbytes, const void *password,
             size_t salt_nbytes, const void *salt, uint64_t n, unsigned r, unsigned p,
             size_t key_nbytes, void *key)
{
    unsigned char *v;
    unsigned char *x;
    unsigned char *y;
    unsigned char *b;
    size_t blockbytes;
    size_t blocks;

    if (key == NULL || ctx == NULL || ctx->buf == NULL) {
        return -1;
    }
    if (key_nbytes == 0 || r == 0 || p == 0 || n < 2 || (n & (n - 1)) != 0) {
        goto bad;
    }
    if ((uint64_t)r * p >= SCRYPT_MAX_RP) {
        goto bad;
    }
    if (((uintptr_t)ctx->buf & 3) != 0) {
        goto bad;
    }
    blockbytes = (size_t)128 * r;
    if (p > SIZE_MAX / blockbytes) {
        goto bad;
    }
    blocks = (size_t)n;
    if (blocks > (SIZE_MAX - 2 - p) / blockbytes) {
        goto bad;
    }

    v = (unsigned char *)ctx->buf;
    x = v + blocks * blockbytes;
    y = x + blockbytes;
    b = y + blockbytes;

    /* B = PBKDF2(password, salt, 1, p * 128 * r) */
    if (ccpbkdf2(ccsha256_di(), password_nbytes, password, salt_nbytes, salt, 1,
                 (size_t)p * blockbytes, b) != 0) {
        goto bad;
    }

    for (unsigned i = 0; i < p; i++) {
        unsigned char *bi = b + (size_t)i * blockbytes;

        memcpy(x, bi, blockbytes);
        for (size_t j = 0; j < blocks; j++) {
            memcpy(v + j * blockbytes, x, blockbytes);
            blockmix(x, y, r);
        }
        for (size_t j = 0; j < blocks; j++) {
            const unsigned char *last = x + (2 * (size_t)r - 1) * 64;
            size_t k = le32(last) & (blocks - 1);

            for (size_t q = 0; q < blockbytes; q++) {
                x[q] ^= v[k * blockbytes + q];
            }
            blockmix(x, y, r);
        }
        memcpy(bi, x, blockbytes);
    }

    /* key = PBKDF2(password, B, 1, key_nbytes) */
    if (ccpbkdf2(ccsha256_di(), password_nbytes, password, (size_t)p * blockbytes, b, 1, key_nbytes,
                 key) != 0) {
        goto bad;
    }
    cc_clear(blockbytes, x);
    cc_clear(blockbytes, y);
    return 0;

bad:
    if (key != NULL) {
        cc_clear(key_nbytes, key);
    }
    return -1;
}
