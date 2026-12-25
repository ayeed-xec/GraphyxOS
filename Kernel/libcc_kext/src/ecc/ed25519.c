/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Ed25519 (RFC 8032 section 5.1): the PureEdDSA key derivation, signing and
 * verification around the field and group arithmetic in ed25519_field.c.
 *
 * Signing is constant time: the nonce r, the secret scalar a and the scalar
 * only ever enter fixed-size additions and the branch-free ladder. Hash
 * state that held secret material is wiped with cc_clear before returning.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cced25519.h>
#include <corecrypto/ccsha.h>

#include <corecrypto/ccmem.h>

#include "ed25519_priv.h"

#define HALF_HASH 32
#define HASH_SIZE 64

static void hash512(unsigned char out[HASH_SIZE], const void *a, size_t alen, const void *b,
                    size_t blen, const void *c, size_t clen)
{
    const struct ccdigest_info *di = ccsha512_di();
    ccdigest_di_decl(di, ctx);

    ccdigest_init(di, (ccdigest_ctx_t)ctx);
    if (alen != 0) {
        ccdigest_update(di, (ccdigest_ctx_t)ctx, alen, a);
    }
    if (blen != 0) {
        ccdigest_update(di, (ccdigest_ctx_t)ctx, blen, b);
    }
    if (clen != 0) {
        ccdigest_update(di, (ccdigest_ctx_t)ctx, clen, c);
    }
    ccdigest_final(di, (ccdigest_ctx_t)ctx, out);
    cc_clear(sizeof(ctx), ctx);
}

static void clamp_scalar(unsigned char a[HALF_HASH])
{
    a[0] &= 248;
    a[31] &= 127;
    a[31] |= 64;
}

void cced25519_public_key(unsigned char pub[CCED25519_PUBLIC_KEY_SIZE],
                          const unsigned char seed[CCED25519_SEED_SIZE])
{
    unsigned char h[HASH_SIZE], a[HALF_HASH];
    struct cced25519_ge A;

    hash512(h, seed, CCED25519_SEED_SIZE, NULL, 0, NULL, 0);
    memcpy(a, h, HALF_HASH);
    clamp_scalar(a);

    cced25519_ge_scalarmult_base(&A, a);
    cced25519_ge_encode(pub, &A);
    cc_clear(sizeof(h), h);
    cc_clear(sizeof(a), a);
}

void cced25519_sign(unsigned char sig[CCED25519_SIGNATURE_SIZE], const void *msg, size_t len,
                    const unsigned char seed[CCED25519_SEED_SIZE])
{
    unsigned char h[HASH_SIZE], a[HALF_HASH], prefix[HALF_HASH];
    unsigned char pub[CCED25519_PUBLIC_KEY_SIZE];
    unsigned char wide[HASH_SIZE], r[HALF_HASH], k[HALF_HASH], s[HALF_HASH];
    struct cced25519_ge A, R;

    hash512(h, seed, CCED25519_SEED_SIZE, NULL, 0, NULL, 0);
    memcpy(a, h, HALF_HASH);
    clamp_scalar(a);
    memcpy(prefix, h + HALF_HASH, HALF_HASH);

    /* A = [a]B, the public key half of the signature. */
    cced25519_ge_scalarmult_base(&A, a);

    /* r = SHA-512(prefix || M) mod L, R = [r]B. */
    hash512(wide, prefix, HALF_HASH, msg, len, NULL, 0);
    cced25519_sc_reduce(r, wide, HASH_SIZE);
    cced25519_ge_scalarmult_base(&R, r);
    cced25519_ge_encode2(pub, &A, sig, &R);

    /* k = SHA-512(R || A || M) mod L, S = r + k a mod L. */
    hash512(wide, sig, HALF_HASH, pub, HALF_HASH, msg, len);
    cced25519_sc_reduce(k, wide, HASH_SIZE);
    cced25519_sc_muladd(s, k, a, r);
    memcpy(sig + HALF_HASH, s, HALF_HASH);

    cc_clear(sizeof(h), h);
    cc_clear(sizeof(a), a);
    cc_clear(sizeof(prefix), prefix);
    cc_clear(sizeof(wide), wide);
    cc_clear(sizeof(r), r);
    cc_clear(sizeof(k), k);
    cc_clear(sizeof(s), s);
}

static int verify_core(const unsigned char pub[CCED25519_PUBLIC_KEY_SIZE],
                       const unsigned char sig[CCED25519_SIGNATURE_SIZE], const void *msg,
                       size_t len, int strict)
{
    struct cced25519_ge A, R, sB, kA, sum;
    unsigned char k[HALF_HASH], wide[HASH_SIZE];
    unsigned char lhs[32], rhs[32];

    if (cced25519_ge_decode(&A, pub) != 0) {
        return -1;
    }
    if (cced25519_ge_decode(&R, sig) != 0) {
        return -1;
    }
    /* RFC 8032 section 5.1.7: S must be the canonical representative. */
    if (cced25519_sc_is_canonical(sig + HALF_HASH) == 0) {
        return -1;
    }
    if (strict != 0 &&
        (cced25519_ge_is_small_order(&A) != 0 || cced25519_ge_is_small_order(&R) != 0)) {
        return -1;
    }
    hash512(wide, sig, HALF_HASH, pub, HALF_HASH, msg, len);
    cced25519_sc_reduce(k, wide, HASH_SIZE);

    cced25519_ge_scalarmult_base(&sB, sig + HALF_HASH);
    cced25519_ge_scalarmult(&kA, &A, k);
    cced25519_ge_add(&sum, &R, &kA);

    cced25519_ge_encode(lhs, &sB);
    cced25519_ge_encode(rhs, &sum);
    cc_clear(sizeof(wide), wide);
    cc_clear(sizeof(k), k);
    return cc_cmp_safe(sizeof(lhs), lhs, rhs) == 0 ? 0 : -1;
}

int cced25519_verify(const unsigned char pub[CCED25519_PUBLIC_KEY_SIZE],
                     const unsigned char sig[CCED25519_SIGNATURE_SIZE], const void *msg, size_t len)
{
    return verify_core(pub, sig, msg, len, 0);
}

int cced25519_verify_strict(const unsigned char pub[CCED25519_PUBLIC_KEY_SIZE],
                            const unsigned char sig[CCED25519_SIGNATURE_SIZE], const void *msg,
                            size_t len)
{
    return verify_core(pub, sig, msg, len, 1);
}
