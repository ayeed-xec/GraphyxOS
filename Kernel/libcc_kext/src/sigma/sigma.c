/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Signed key exchange (see ccsigma.h for the protocol and the key schedule).
 *
 * The transcript hash is SHA-256 over the domain string, the context, the two
 * shares in initiator-then-responder order, and the derived ECDH secret, so a
 * peer cannot reorder the shares or swap roles without the tags diverging.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cchkdf.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccp256.h>
#include <corecrypto/ccsha2.h>
#include <corecrypto/ccsigma.h>

#define SIGMA_DOMAIN "GRAPHYX sigma v1"
#define SIGMA_MAX_CONTEXT 64

static int sigma_constant_time_eq(const unsigned char *a, const unsigned char *b, size_t n)
{
    unsigned char diff = 0;

    for (size_t i = 0; i < n; i++) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return diff == 0 ? 0 : -1;
}

static void sigma_nonce(unsigned long long seq, unsigned char nonce[CCSIGMA_NONCE_NBYTES])
{
    memset(nonce, 0, CCSIGMA_NONCE_NBYTES);
    for (int i = 0; i < 8; i++) {
        nonce[4 + i] = (unsigned char)(seq >> (8 * i));
    }
}

/* The shares in wire order: the initiator's first, whoever is asking. */
static void sigma_order(const struct ccsigma_ctx *ctx, const unsigned char **first,
                        const unsigned char **second)
{
    if (ctx->role == CCSIGMA_ROLE_INITIATOR) {
        *first = ctx->share;
        *second = ctx->peer_share;
    }
    else {
        *first = ctx->peer_share;
        *second = ctx->share;
    }
}

static void sigma_transcript(const struct ccsigma_ctx *ctx, const unsigned char secret[32],
                             unsigned char out[CCSIGMA_TRANSCRIPT_NBYTES])
{
    const unsigned char *first, *second;
    unsigned char
        buf[sizeof(SIGMA_DOMAIN) - 1 + 1 + SIGMA_MAX_CONTEXT + 2 * CCSIGMA_POINT_NBYTES + 32];
    size_t n = 0;

    sigma_order(ctx, &first, &second);
    memcpy(buf, SIGMA_DOMAIN, sizeof(SIGMA_DOMAIN) - 1);
    n = sizeof(SIGMA_DOMAIN) - 1;
    buf[n++] = (unsigned char)ctx->context_len;
    memcpy(buf + n, ctx->context, ctx->context_len);
    n += ctx->context_len;
    memcpy(buf + n, first, CCSIGMA_POINT_NBYTES);
    n += CCSIGMA_POINT_NBYTES;
    memcpy(buf + n, second, CCSIGMA_POINT_NBYTES);
    n += CCSIGMA_POINT_NBYTES;
    memcpy(buf + n, secret, 32);
    n += 32;

    ccdigest(ccsha256_di(), n, buf, out);
    cc_clear(sizeof(buf), buf);
}

int ccsigma_init(struct ccsigma_ctx *ctx, ccsigma_role role,
                 const unsigned char ephemeral[CCSIGMA_KEY_NBYTES], size_t context_len,
                 const void *context)
{
    if (context_len > SIGMA_MAX_CONTEXT || (context_len != 0 && context == NULL)) {
        return -1;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->role = role;
    memcpy(ctx->ephemeral, ephemeral, CCSIGMA_KEY_NBYTES);
    ctx->context_len = context_len;
    if (context_len != 0) {
        memcpy(ctx->context, context, context_len);
    }
    if (ccp256_point_mul_base(ctx->share, ctx->ephemeral) != 0) {
        cc_clear(sizeof(*ctx), ctx);
        return -1;
    }
    ctx->have_share = 1;
    return 0;
}

int ccsigma_import_auth_key(struct ccsigma_ctx *ctx,
                            const unsigned char auth_key[CCSIGMA_KEY_NBYTES])
{
    memcpy(ctx->auth_key, auth_key, CCSIGMA_KEY_NBYTES);
    return 0;
}

int ccsigma_export_key_share(struct ccsigma_ctx *ctx, unsigned char share[CCSIGMA_POINT_NBYTES])
{
    if (ctx->have_share == 0) {
        return -1;
    }
    memcpy(share, ctx->share, CCSIGMA_POINT_NBYTES);
    return 0;
}

int ccsigma_import_peer_key_share(struct ccsigma_ctx *ctx,
                                  const unsigned char share[CCSIGMA_POINT_NBYTES])
{
    if (ccp256_point_valid(share) != 0) {
        return -1;
    }
    /* A peer echoing our own share is a reflection attack (RFC 7664 3.3). */
    if (ctx->have_share != 0 &&
        sigma_constant_time_eq(share, ctx->share, CCSIGMA_POINT_NBYTES) == 0) {
        return -1;
    }
    memcpy(ctx->peer_share, share, CCSIGMA_POINT_NBYTES);
    ctx->have_peer_share = 1;
    return 0;
}

int ccsigma_derive_session_keys(struct ccsigma_ctx *ctx)
{
    unsigned char secret[CCSIGMA_KEY_NBYTES];
    unsigned char okm[3 * CCSIGMA_KEY_NBYTES];
    unsigned char info[sizeof(SIGMA_DOMAIN) - 1 + 1 + SIGMA_MAX_CONTEXT + 2 * CCSIGMA_POINT_NBYTES];
    size_t n = 0;
    const unsigned char *first, *second;
    const unsigned char *enc, *dec;

    if (ctx->have_share == 0 || ctx->have_peer_share == 0) {
        return -1;
    }
    if (ccp256_ecdh(secret, ctx->peer_share + 1, ctx->ephemeral) != 0) {
        return -1;
    }

    sigma_order(ctx, &first, &second);
    memcpy(info, SIGMA_DOMAIN, sizeof(SIGMA_DOMAIN) - 1);
    n = sizeof(SIGMA_DOMAIN) - 1;
    info[n++] = (unsigned char)ctx->context_len;
    memcpy(info + n, ctx->context, ctx->context_len);
    n += ctx->context_len;
    memcpy(info + n, first, CCSIGMA_POINT_NBYTES);
    n += CCSIGMA_POINT_NBYTES;
    memcpy(info + n, second, CCSIGMA_POINT_NBYTES);
    n += CCSIGMA_POINT_NBYTES;

    if (cchkdf(ccsha256_di(), 32, secret, 0, NULL, n, info, sizeof(okm), okm) != 0) {
        cc_clear(sizeof(secret), secret);
        return -1;
    }
    /* k_enc_a is the initiator's send key, k_enc_b the responder's. */
    enc = ctx->role == CCSIGMA_ROLE_INITIATOR ? okm : okm + CCSIGMA_KEY_NBYTES;
    dec = ctx->role == CCSIGMA_ROLE_INITIATOR ? okm + CCSIGMA_KEY_NBYTES : okm;
    memcpy(ctx->k_send, enc, CCSIGMA_KEY_NBYTES);
    memcpy(ctx->k_recv, dec, CCSIGMA_KEY_NBYTES);

    sigma_transcript(ctx, secret, ctx->transcript);
    ctx->have_keys = 1;
    ctx->send_seq = 0;
    ctx->recv_seq = 0;

    cc_clear(sizeof(secret), secret);
    cc_clear(sizeof(okm), okm);
    cc_clear(sizeof(info), info);
    return 0;
}

int ccsigma_transcript(const struct ccsigma_ctx *ctx, unsigned char out[CCSIGMA_TRANSCRIPT_NBYTES])
{
    if (ctx->have_keys == 0) {
        return -1;
    }
    memcpy(out, ctx->transcript, CCSIGMA_TRANSCRIPT_NBYTES);
    return 0;
}

int ccsigma_sign(struct ccsigma_ctx *ctx, unsigned char tag[CCSIGMA_TAG_NBYTES])
{
    if (ctx->have_keys == 0) {
        return -1;
    }
    cchmac(ccsha256_di(), CCSIGMA_KEY_NBYTES, ctx->auth_key, CCSIGMA_TRANSCRIPT_NBYTES,
           ctx->transcript, tag);
    return 0;
}

int ccsigma_verify(struct ccsigma_ctx *ctx, const unsigned char tag[CCSIGMA_TAG_NBYTES])
{
    unsigned char expected[CCSIGMA_TAG_NBYTES];

    if (ccsigma_sign(ctx, expected) != 0) {
        return -1;
    }
    if (sigma_constant_time_eq(expected, tag, CCSIGMA_TAG_NBYTES) != 0) {
        cc_clear(sizeof(expected), expected);
        return -1;
    }
    cc_clear(sizeof(expected), expected);
    return 0;
}

int ccsigma_seal(struct ccsigma_ctx *ctx, const void *aad, size_t aad_len, size_t nbytes,
                 const void *in, void *out, unsigned char tag[CCSIGMA_AEAD_TAG_NBYTES])
{
    unsigned char nonce[CCSIGMA_NONCE_NBYTES];

    if (ctx->have_keys == 0) {
        return -1;
    }
    sigma_nonce(ctx->send_seq, nonce);
    if (ccchacha20poly1305_one_shot(ccchacha20poly1305_encrypt_mode(), ctx->k_send,
                                    CCSIGMA_KEY_NBYTES, nonce, aad, aad_len, in, nbytes, out, tag,
                                    CCSIGMA_AEAD_TAG_NBYTES) != 0) {
        return -1;
    }
    ctx->send_seq++;
    return 0;
}

int ccsigma_open(struct ccsigma_ctx *ctx, const void *aad, size_t aad_len, size_t nbytes,
                 const void *in, const unsigned char tag[CCSIGMA_AEAD_TAG_NBYTES], void *out)
{
    unsigned char nonce[CCSIGMA_NONCE_NBYTES];
    unsigned char received[CCSIGMA_AEAD_TAG_NBYTES];
    int rc;

    if (ctx->have_keys == 0) {
        return -1;
    }
    sigma_nonce(ctx->recv_seq, nonce);
    /* The mode compares the tag and gives out no plaintext for a wrong one. */
    memcpy(received, tag, sizeof(received));
    rc = ccchacha20poly1305_one_shot(ccchacha20poly1305_decrypt_mode(), ctx->k_recv,
                                     CCSIGMA_KEY_NBYTES, nonce, aad, aad_len, in, nbytes, out,
                                     received, CCSIGMA_AEAD_TAG_NBYTES);
    cc_clear(sizeof(received), received);
    if (rc != 0) {
        return -1;
    }
    ctx->recv_seq++;
    return 0;
}

int ccsigma_clear_key(struct ccsigma_ctx *ctx)
{
    cc_clear(sizeof(ctx->k_send), ctx->k_send);
    cc_clear(sizeof(ctx->k_recv), ctx->k_recv);
    cc_clear(sizeof(ctx->auth_key), ctx->auth_key);
    cc_clear(sizeof(ctx->ephemeral), ctx->ephemeral);
    ctx->have_keys = 0;
    return 0;
}

void ccsigma_clear(struct ccsigma_ctx *ctx)
{
    cc_clear(sizeof(*ctx), ctx);
}
