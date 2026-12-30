/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Blowfish (Schneier, 1993). The initial P array and S-boxes are the
 * hexadecimal digits of the fractional part of pi; blowfish_pi.h holds them
 * as generated from 8400 hex digits, anchored on the published first values.
 */

#include <corecrypto/blowfish_pi.h>
#include <corecrypto/cc.h>
#include <corecrypto/ccblowfish.h>

static void blowfish_setkey(struct ccblowfish_key *key, size_t key_len, const uint8_t *data)
{
    uint32_t xl = 0;
    uint32_t xr = 0;
    size_t at = 0;

    cc_memcpy(key->p, blowfish_pi_p, sizeof(key->p));
    cc_memcpy(key->s, blowfish_pi_s, sizeof(key->s));

    for (size_t i = 0; i < 18; i++) {
        uint32_t word = 0;

        for (int b = 0; b < 4; b++) {
            word = (word << 8) | data[at];
            at = (at + 1) % key_len;
        }
        key->p[i] ^= word;
    }

    for (size_t i = 0; i < 18; i += 2) {
        ccblowfish_encrypt_block(key, &xl, &xr);
        key->p[i] = xl;
        key->p[i + 1] = xr;
    }
    for (int box = 0; box < 4; box++) {
        for (size_t i = 0; i < 256; i += 2) {
            ccblowfish_encrypt_block(key, &xl, &xr);
            key->s[box][i] = xl;
            key->s[box][i + 1] = xr;
        }
    }
}

void ccblowfish_init(struct ccblowfish_key *key, size_t key_len, const void *key_bytes)
{
    blowfish_setkey(key, key_len, key_bytes);
}

static uint32_t blowfish_f(const struct ccblowfish_key *key, uint32_t x)
{
    return ((key->s[0][(x >> 24) & 0xff] + key->s[1][(x >> 16) & 0xff]) ^
            key->s[2][(x >> 8) & 0xff]) +
           key->s[3][x & 0xff];
}

static uint32_t blowfish_load_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void blowfish_store_be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

void ccblowfish_encrypt_block(const struct ccblowfish_key *key, void *left, void *right)
{
    uint32_t *lp = left;
    uint32_t *rp = right;
    uint32_t l = *lp;
    uint32_t r = *rp;

    for (int i = 0; i < 16; i++) {
        l ^= key->p[i];
        r ^= blowfish_f(key, l);
        {
            uint32_t t = l;

            l = r;
            r = t;
        }
    }
    {
        uint32_t t = l;

        l = r;
        r = t;
    }
    r ^= key->p[16];
    l ^= key->p[17];
    *lp = l;
    *rp = r;
}

void ccblowfish_decrypt_block(const struct ccblowfish_key *key, void *left, void *right)
{
    uint32_t *lp = left;
    uint32_t *rp = right;
    uint32_t l = *lp;
    uint32_t r = *rp;

    for (int i = 17; i > 1; i--) {
        l ^= key->p[i];
        r ^= blowfish_f(key, l);
        {
            uint32_t t = l;

            l = r;
            r = t;
        }
    }
    {
        uint32_t t = l;

        l = r;
        r = t;
    }
    r ^= key->p[1];
    l ^= key->p[0];
    *lp = l;
    *rp = r;
}

void ccblowfish_encrypt_cbc(const struct ccblowfish_key *key, void *iv, size_t len, const void *in,
                            void *out)
{
    const uint8_t *src = in;
    uint8_t *dst = out;
    uint8_t *ivb = iv;
    uint32_t chain[2];

    chain[0] = blowfish_load_be(ivb);
    chain[1] = blowfish_load_be(ivb + 4);

    for (size_t at = 0; at + CCR_BLOWFISH_BLOCK_SIZE <= len; at += CCR_BLOWFISH_BLOCK_SIZE) {
        uint32_t l;
        uint32_t r;

        l = blowfish_load_be(src + at) ^ chain[0];
        r = blowfish_load_be(src + at + 4) ^ chain[1];
        ccblowfish_encrypt_block(key, &l, &r);
        blowfish_store_be(dst + at, l);
        blowfish_store_be(dst + at + 4, r);
        chain[0] = l;
        chain[1] = r;
    }
    blowfish_store_be(ivb, chain[0]);
    blowfish_store_be(ivb + 4, chain[1]);
}

void ccblowfish_decrypt_cbc(const struct ccblowfish_key *key, void *iv, size_t len, const void *in,
                            void *out)
{
    const uint8_t *src = in;
    uint8_t *dst = out;
    uint8_t *ivb = iv;
    uint32_t chain[2];

    chain[0] = blowfish_load_be(ivb);
    chain[1] = blowfish_load_be(ivb + 4);

    for (size_t at = 0; at + CCR_BLOWFISH_BLOCK_SIZE <= len; at += CCR_BLOWFISH_BLOCK_SIZE) {
        uint32_t l;
        uint32_t r;
        uint32_t c0;
        uint32_t c1;

        c0 = blowfish_load_be(src + at);
        c1 = blowfish_load_be(src + at + 4);
        l = c0;
        r = c1;
        ccblowfish_decrypt_block(key, &l, &r);
        l ^= chain[0];
        r ^= chain[1];
        blowfish_store_be(dst + at, l);
        blowfish_store_be(dst + at + 4, r);
        chain[0] = c0;
        chain[1] = c1;
    }
    blowfish_store_be(ivb, chain[0]);
    blowfish_store_be(ivb + 4, chain[1]);
}
