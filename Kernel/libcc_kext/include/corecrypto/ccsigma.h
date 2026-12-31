/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Signed key exchange (ccsigma).
 *
 * A session between two peers that already hold an authentication key: each
 * side sends an ephemeral P-256 share, derives the shared secret from ECDH,
 * binds the transcript to the context string, the two shares and the ordering
 * of the peers, and authenticates that transcript with HMAC-SHA256 under the
 * authentication key. Everything after the handshake is sealed with
 * ChaCha20-Poly1305 under a key neither side transmits.
 *
 *     ss      = X coordinate of [own ephemeral] * (peer share)
 *     keys    = HKDF-SHA256(nil, ss, "GRAPHYX sigma v1" || context || shareA || shareB, 96)
 *               -> k_enc_a (32) || k_enc_b (32) || k_auth (32)
 *     tag     = HMAC-SHA256(auth_key, transcript)
 *     nonce   = 4 zero bytes || 8-byte little-endian sequence number
 *
 * k_enc_a seals initiator-to-responder traffic and k_enc_b the reverse, so the
 * two directions never share a nonce space. The auth key the module takes is a
 * pre-shared secret; asymmetric signing is the caller's, over the same
 * transcript hash that ccsigma_transcript() exposes.
 *
 * Only the transcript hash is fed to the MAC, not the raw transcript, so both
 * sides can cover long contexts and long messages with a fixed-size buffer.
 */

#ifndef _CORECRYPTO_CCSIGMA_H_
#define _CORECRYPTO_CCSIGMA_H_

#include <corecrypto/ccp256.h>

#define CCSIGMA_POINT_NBYTES CCEC_P256_POINT_NBYTES
#define CCSIGMA_KEY_NBYTES 32
#define CCSIGMA_TAG_NBYTES 32
#define CCSIGMA_TRANSCRIPT_NBYTES 32
#define CCSIGMA_NONCE_NBYTES 12
#define CCSIGMA_AEAD_TAG_NBYTES 16

typedef enum {
    CCSIGMA_ROLE_INITIATOR = 0,
    CCSIGMA_ROLE_RESPONDER = 1,
} ccsigma_role;

struct ccsigma_ctx {
    ccsigma_role role;
    int have_share;
    int have_peer_share;
    int have_keys;
    unsigned char ephemeral[CCSIGMA_KEY_NBYTES];
    unsigned char share[CCSIGMA_POINT_NBYTES];
    unsigned char peer_share[CCSIGMA_POINT_NBYTES];
    unsigned char auth_key[CCSIGMA_KEY_NBYTES];
    unsigned char k_send[CCSIGMA_KEY_NBYTES];
    unsigned char k_recv[CCSIGMA_KEY_NBYTES];
    unsigned char transcript[CCSIGMA_TRANSCRIPT_NBYTES];
    unsigned long long send_seq;
    unsigned long long recv_seq;
    size_t context_len;
    unsigned char context[64];
};

/*
 * Starts a session. `ephemeral` is the caller's 32-byte random scalar; the
 * context is bound into the derived keys and may be up to 64 bytes.
 */
int ccsigma_init(struct ccsigma_ctx *ctx, ccsigma_role role,
                 const unsigned char ephemeral[CCSIGMA_KEY_NBYTES], size_t context_len,
                 const void *context);

/* The peer's authentication key: 32 bytes of pre-shared secret. */
int ccsigma_import_auth_key(struct ccsigma_ctx *ctx,
                            const unsigned char auth_key[CCSIGMA_KEY_NBYTES]);

/* Writes this side's ephemeral share (SEC1 uncompressed) into share. */
int ccsigma_export_key_share(struct ccsigma_ctx *ctx, unsigned char share[CCSIGMA_POINT_NBYTES]);

/* Takes the peer's share; -1 when it is not a point on the curve. */
int ccsigma_import_peer_key_share(struct ccsigma_ctx *ctx,
                                  const unsigned char share[CCSIGMA_POINT_NBYTES]);

/*
 * Derives k_send and k_recv from the ECDH secret and the transcript. The
 * direction depends on the role, so the initiator seals with k_enc_a.
 */
int ccsigma_derive_session_keys(struct ccsigma_ctx *ctx);

/* The 32-byte transcript hash both sides authenticate. */
int ccsigma_transcript(const struct ccsigma_ctx *ctx, unsigned char out[CCSIGMA_TRANSCRIPT_NBYTES]);

/* tag = HMAC-SHA256(auth_key, transcript hash). */
int ccsigma_sign(struct ccsigma_ctx *ctx, unsigned char tag[CCSIGMA_TAG_NBYTES]);

/* Constant-time check of a peer's tag; -1 when it does not match. */
int ccsigma_verify(struct ccsigma_ctx *ctx, const unsigned char tag[CCSIGMA_TAG_NBYTES]);

/*
 * ChaCha20-Poly1305 under k_send (seal) or k_recv (open). `in` and `out` may
 * be the same buffer. On open the tag is checked before the plaintext is
 * trusted; -1 means the ciphertext or the tag was altered.
 */
int ccsigma_seal(struct ccsigma_ctx *ctx, const void *aad, size_t aad_len, size_t nbytes,
                 const void *in, void *out, unsigned char tag[CCSIGMA_AEAD_TAG_NBYTES]);
int ccsigma_open(struct ccsigma_ctx *ctx, const void *aad, size_t aad_len, size_t nbytes,
                 const void *in, const unsigned char tag[CCSIGMA_AEAD_TAG_NBYTES], void *out);

/* Drops the keys but keeps the transcript; a session cannot be reused after. */
int ccsigma_clear_key(struct ccsigma_ctx *ctx);

/* Wipes the whole context. */
void ccsigma_clear(struct ccsigma_ctx *ctx);

#endif /* _CORECRYPTO_CCSIGMA_H_ */
