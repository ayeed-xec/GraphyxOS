/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES Key Wrap (RFC 3394) and Key Wrap with Padding (RFC 5649).
 *
 * Both wrap n 64-bit semiblocks A | R1 .. Rn: six rounds per block of
 * B = AES_K(A | Ri), A = B_high xor t, Ri = B_low, with t counting up for
 * the wrap and down for the unwrap. RFC 5649 starts A at
 * 0xA65959A6 | MLI instead of 0xA6A6A6A6A6A6A6A6 and has no minimum length.
 *
 * The unwrap works in the caller's output buffer and verifies A in constant
 * time before copying anything to the caller's start of it; a failed check
 * zeroes the buffer instead of returning half-unwrapped key material.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>
#include <corecrypto/ccwrap.h>

#include <corecrypto/ccmem.h>

#include "../ccn/ccn_priv.h"
#include "../cpu/cc_cpu.h"
#include "aes_priv.h"

#define SEMI 8       /* a 64-bit semiblock */
#define AES_BLOCK 16 /* one AES call covers two of them */
#define RFC3394_IV 0xa6a6a6a6a6a6a6a6ULL
#define RFC5649_MAGIC 0xa65959a6UL

static void put_be64(unsigned char *p, uint64_t v)
{
    for (unsigned i = 0; i < 8; i++) {
        p[7 - i] = (unsigned char)(v >> (8 * i));
    }
}

static uint64_t get_be64(const unsigned char *p)
{
    uint64_t v = 0;

    for (unsigned i = 0; i < 8; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}

static int key_len_ok(size_t key_len)
{
    return key_len == 16 || key_len == 24 || key_len == 32;
}

/* One pass over n semiblocks; `wrap` counts t up, the unwrap counts down. */
static void pass(const struct ccaes_key *key, size_t n, unsigned char *a, unsigned char *r,
                 int wrap)
{
    unsigned char b[AES_BLOCK];

#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_AES)) {
        ccaes_armv8_kw(key, n, a, r, wrap);
        return;
    }
#endif
    for (unsigned j = 0; j < 6; j++) {
        for (size_t i = 0; i < n; i++) {
            uint64_t t = wrap ? (uint64_t)(n * j + i + 1) : (uint64_t)(n * (5 - j) + (n - i));

            if (wrap) {
                memcpy(b, a, SEMI);
                memcpy(b + SEMI, r + i * SEMI, SEMI);
                ccaes_encrypt_block(key, b, b);
                put_be64(a, get_be64(b) ^ t);
            }
            else {
                /* RFC 3394 §2.2.2: t descends and pairs with R[n-1] first. */
                size_t k = n - 1 - i;

                put_be64(b, get_be64(a) ^ t);
                memcpy(b + SEMI, r + k * SEMI, SEMI);
                ccaes_decrypt_block(key, b, b);
                memcpy(a, b, SEMI);
                memcpy(r + k * SEMI, b + SEMI, SEMI);
                continue;
            }
            memcpy(r + i * SEMI, b + SEMI, SEMI);
        }
    }
    cc_clear(sizeof(b), b);
}

int cckw_wrap(size_t key_len, const void *key, size_t nbytes, const void *in, void *out)
{
    struct ccaes_key sched;
    unsigned char a[SEMI];
    unsigned char *r = (unsigned char *)out + SEMI;
    size_t n;

    if (key == NULL || in == NULL || out == NULL || !key_len_ok(key_len) || nbytes < 16 ||
        nbytes % SEMI != 0) {
        return -1;
    }
    n = nbytes / SEMI;
    memcpy(r, in, nbytes);
    put_be64(a, RFC3394_IV);

    ccaes_expand_key(&sched, key_len, key);
    pass(&sched, n, a, r, 1);
    cc_clear(sizeof(sched), &sched);
    memcpy(out, a, SEMI);
    return 0;
}

int cckw_unwrap(size_t key_len, const void *key, size_t nbytes, const void *in, void *out)
{
    struct ccaes_key sched;
    unsigned char a[SEMI];
    unsigned char iv[SEMI];
    unsigned char *r = (unsigned char *)out + SEMI;
    size_t n;
    int differ;

    if (key == NULL || in == NULL || out == NULL || !key_len_ok(key_len) || nbytes < 24 ||
        nbytes % SEMI != 0) {
        return -1;
    }
    n = nbytes / SEMI - 1;
    memcpy(a, in, SEMI);
    memcpy(r, (const unsigned char *)in + SEMI, nbytes - SEMI);

    ccaes_expand_key(&sched, key_len, key);
    pass(&sched, n, a, r, 0);
    cc_clear(sizeof(sched), &sched);

    put_be64(iv, RFC3394_IV);
    differ = cc_cmp_safe(SEMI, a, iv);
    cc_declassify(sizeof(differ), &differ);
    if (differ != 0) {
        cc_clear(nbytes, out);
        return -1;
    }
    memmove(out, r, nbytes - SEMI);
    return 0;
}

int cckwp_wrap(size_t key_len, const void *key, size_t nbytes, const void *in, void *out)
{
    struct ccaes_key sched;
    unsigned char a[SEMI];
    unsigned char *r = (unsigned char *)out + SEMI;
    size_t n;

    if (key == NULL || in == NULL || out == NULL || !key_len_ok(key_len) || nbytes == 0 ||
        nbytes > 0x7fffffffu) {
        return -1;
    }
    n = (nbytes + SEMI - 1) / SEMI;
    memcpy(r, in, nbytes);
    if (nbytes % SEMI != 0) {
        memset(r + nbytes, 0, SEMI - nbytes % SEMI);
    }
    put_be64(a, ((uint64_t)RFC5649_MAGIC << 32) | (uint64_t)nbytes);

    ccaes_expand_key(&sched, key_len, key);
    if (n == 1) {
        /* RFC 5649 §4.1: one block is one AES call, with no round counter. */
        unsigned char b[AES_BLOCK];

        memcpy(b, a, SEMI);
        memcpy(b + SEMI, r, SEMI);
        ccaes_encrypt_block(&sched, b, out);
        cc_clear(sizeof(b), b);
    }
    else {
        pass(&sched, n, a, r, 1);
        memcpy(out, a, SEMI);
    }
    cc_clear(sizeof(sched), &sched);
    return 0;
}

int cckwp_unwrap(size_t key_len, const void *key, size_t nbytes, const void *in, void *out)
{
    struct ccaes_key sched;
    unsigned char a[SEMI];
    unsigned char *r = (unsigned char *)out + SEMI;
    uint64_t aiv;
    size_t n, mli;

    if (key == NULL || in == NULL || out == NULL || !key_len_ok(key_len) || nbytes < 16 ||
        nbytes % SEMI != 0) {
        return -1;
    }
    n = nbytes / SEMI - 1;
    if (n == 0) {
        return -1;
    }
    memcpy(a, in, SEMI);
    memcpy(r, (const unsigned char *)in + SEMI, nbytes - SEMI);

    ccaes_expand_key(&sched, key_len, key);
    if (n == 1) {
        unsigned char b[AES_BLOCK];

        memcpy(b, in, AES_BLOCK);
        ccaes_decrypt_block(&sched, b, b);
        memcpy(a, b, SEMI);
        memcpy(r, b + SEMI, SEMI);
        cc_clear(sizeof(b), b);
    }
    else {
        pass(&sched, n, a, r, 0);
    }
    cc_clear(sizeof(sched), &sched);

    aiv = get_be64(a);
    mli = (size_t)(aiv & 0xffffffffu);
    /* RFC 5649 §3: magic, 8*(n-1) < MLI <= 8*n, and zero padding after MLI. */
    if ((aiv >> 32) != RFC5649_MAGIC || mli == 0 || mli > n * SEMI || mli <= (n - 1) * SEMI) {
        cc_clear(nbytes, out);
        return -1;
    }
    for (size_t i = mli; i < n * SEMI; i++) {
        if (r[i] != 0) {
            cc_clear(nbytes, out);
            return -1;
        }
    }
    memmove(out, r, mli);
    cc_clear(nbytes - mli, (unsigned char *)out + mli);
    return 0;
}
