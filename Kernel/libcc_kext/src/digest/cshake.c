/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * cSHAKE and KMAC (SP 800-185 sections 3 and 4) over the sponge that keccak.c
 * already provides. Both are the same three moves — left_encode and
 * encode_string to build a length-prefixed prefix, zeros to the rate boundary,
 * then the message and right_encode(L) — so the encoders are written once and
 * the two functions differ only in what they put in the prefix.
 *
 * Padding to a rate boundary is done by absorbing zeros, not by building the
 * padded string: `S` (and a KMAC key) may be longer than a rate block, and a
 * stack buffer sized for the common case is how that case becomes a bug.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cccshake.h>
#include <corecrypto/cckmac.h>
#include <corecrypto/ccsha3.h>

#define CSHAKE128_RATE 168
#define CSHAKE256_RATE 136
#define CSHAKE_DOMAIN 0x04

/* Smallest n such that x fits in n bytes, at least one. */
static size_t byte_count(size_t x)
{
    size_t n = 1;

    while ((x >>= 8) != 0) {
        n++;
    }
    return n;
}

/* left_encode(x): the length byte, then that many big-endian bytes. */
static size_t left_encode(size_t x, unsigned char *out)
{
    size_t n = byte_count(x);

    out[0] = (unsigned char)n;
    for (size_t i = 0; i < n; i++) {
        out[1 + i] = (unsigned char)(x >> (8 * (n - 1 - i)));
    }
    return n + 1;
}

/* right_encode(x): the bytes big-endian, then the length byte. */
static size_t right_encode(size_t x, unsigned char *out)
{
    size_t n = byte_count(x);

    for (size_t i = 0; i < n; i++) {
        out[i] = (unsigned char)(x >> (8 * (n - 1 - i)));
    }
    out[n] = (unsigned char)n;
    return n + 1;
}

static void absorb_length(struct ccsha3_ctx *ctx, size_t value)
{
    unsigned char tmp[sizeof(size_t) + 1];
    size_t n = left_encode(value, tmp);

    cckeccak_absorb(ctx, n, tmp);
}

static void absorb_string(struct ccsha3_ctx *ctx, size_t nbytes, const void *bytes)
{
    absorb_length(ctx, nbytes * 8);
    if (nbytes != 0) {
        cckeccak_absorb(ctx, nbytes, bytes);
    }
}

/* bytepad's trailing zeros: absorb until the next block starts. */
static void pad_to_rate(struct ccsha3_ctx *ctx)
{
    static const unsigned char zeros[CSHAKE128_RATE];

    while (ctx->index != 0) {
        size_t take = ctx->rate - ctx->index;

        cckeccak_absorb(ctx, take, zeros);
    }
}

static void cshake(size_t rate, size_t out_nbytes, void *out, size_t in_nbytes, const void *in,
                   size_t name_nbytes, const void *name, size_t custom_nbytes, const void *custom)
{
    struct ccsha3_ctx ctx;
    unsigned char tmp[sizeof(size_t) + 1];
    size_t n;

    /* Section 3.3: with both strings empty cSHAKE is SHAKE exactly — no
     * prefix, no length suffix, SHAKE's domain byte. */
    if (name_nbytes == 0 && custom_nbytes == 0) {
        if (rate == CSHAKE128_RATE) {
            ccshake128(out_nbytes, out, in_nbytes, in);
        }
        else {
            ccshake256(out_nbytes, out, in_nbytes, in);
        }
        return;
    }

    cckeccak_init(&ctx, rate, CSHAKE_DOMAIN);
    absorb_length(&ctx, rate);
    absorb_string(&ctx, name_nbytes, name);
    absorb_string(&ctx, custom_nbytes, custom);
    pad_to_rate(&ctx);
    if (in_nbytes != 0) {
        cckeccak_absorb(&ctx, in_nbytes, in);
    }
    n = right_encode(out_nbytes * 8, tmp);
    cckeccak_absorb(&ctx, n, tmp);
    cckeccak_pad(&ctx);
    cckeccak_squeeze(&ctx, out_nbytes, out);
}

void cccshake128(size_t out_nbytes, void *out, size_t in_nbytes, const void *in, size_t name_nbytes,
                 const void *name, size_t custom_nbytes, const void *custom)
{
    cshake(CSHAKE128_RATE, out_nbytes, out, in_nbytes, in, name_nbytes, name, custom_nbytes,
           custom);
}

void cccshake256(size_t out_nbytes, void *out, size_t in_nbytes, const void *in, size_t name_nbytes,
                 const void *name, size_t custom_nbytes, const void *custom)
{
    cshake(CSHAKE256_RATE, out_nbytes, out, in_nbytes, in, name_nbytes, name, custom_nbytes,
           custom);
}

static void kmac(size_t rate, size_t key_nbytes, const void *key, size_t in_nbytes, const void *in,
                 size_t tag_nbytes, void *tag, size_t custom_nbytes, const void *custom)
{
    static const char kmac_name[] = "KMAC";
    struct ccsha3_ctx ctx;
    unsigned char tmp[sizeof(size_t) + 1];
    size_t n;

    cckeccak_init(&ctx, rate, CSHAKE_DOMAIN);

    /* cSHAKE's prefix with N = "KMAC". */
    absorb_length(&ctx, rate);
    absorb_string(&ctx, sizeof(kmac_name) - 1, kmac_name);
    absorb_string(&ctx, custom_nbytes, custom);
    pad_to_rate(&ctx);

    /* bytepad(encode_string(K), rate) */
    absorb_length(&ctx, rate);
    absorb_string(&ctx, key_nbytes, key);
    pad_to_rate(&ctx);

    if (in_nbytes != 0) {
        cckeccak_absorb(&ctx, in_nbytes, in);
    }
    n = right_encode(tag_nbytes * 8, tmp);
    cckeccak_absorb(&ctx, n, tmp);
    cckeccak_pad(&ctx);
    cckeccak_squeeze(&ctx, tag_nbytes, tag);
}

void cckmac128(size_t key_nbytes, const void *key, size_t in_nbytes, const void *in,
               size_t tag_nbytes, void *tag, size_t custom_nbytes, const void *custom)
{
    kmac(CSHAKE128_RATE, key_nbytes, key, in_nbytes, in, tag_nbytes, tag, custom_nbytes, custom);
}

void cckmac256(size_t key_nbytes, const void *key, size_t in_nbytes, const void *in,
               size_t tag_nbytes, void *tag, size_t custom_nbytes, const void *custom)
{
    kmac(CSHAKE256_RATE, key_nbytes, key, in_nbytes, in, tag_nbytes, tag, custom_nbytes, custom);
}
