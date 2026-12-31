/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the files of this directory share. */

#ifndef LIBCC_KEXT_RSA_PRIV_H
#define LIBCC_KEXT_RSA_PRIV_H

#include "../ccn/ccn_priv.h"

#include <corecrypto/ccrsa_priv.h>

/* A block of bytes as long as the key it is for. */
#define rsa_block_decl(_size_, _name_) cc_ctx_decl_vla(uint8_t, _size_, _name_)

/* Fills in a key whose ccrsa_ctx_n() is the room it has. */
int ccrsa_set_pub(ccrsa_pub_ctx_t pubk, cc_size nm, const cc_unit *m, cc_size ne, const cc_unit *e);

/*
 * The same for a private key: p and q in h limbs each, in either order. d, when
 * it is given, has to undo e, and m to be their product; without d it is
 * e^-1 mod lcm(p - 1, q - 1). A key that is refused leaves the context empty.
 */
int ccrsa_set_priv(ccrsa_full_ctx_t fk, cc_size h, const cc_unit *p, const cc_unit *q, cc_size ne,
                   const cc_unit *e, cc_size nd, const cc_unit *d, cc_size nm, const cc_unit *m);

/* ---- the encodings of rsa_pad.c, on k bytes ----------------------------- */

/* The bytes of an EMSA-PSS block without the zero in front of it, or 0 when
   digest and salt do not fit into em_bits. */
size_t rsa_pss_size(const struct ccdigest_info *di, const struct ccdigest_info *mgfdi,
                    size_t salt_len, size_t em_bits);

/* What a good block with em's salt looks like, at `want`, after taking the mask
   off em. -1 when bits above em_bits are set. */
int rsa_pss_expect(const struct ccdigest_info *di, const struct ccdigest_info *mgfdi,
                   size_t salt_len, size_t digest_len, const uint8_t *digest, size_t em_bits,
                   uint8_t *em, uint8_t *want);

int rsa_encode_eme_pkcs1v15(struct ccrng_state *rng, size_t k, uint8_t *em, size_t in_len,
                            const uint8_t *in);
int rsa_encode_oaep(const struct ccdigest_info *di, struct ccrng_state *rng, size_t k, uint8_t *em,
                    size_t in_len, const uint8_t *in, size_t label_len, const uint8_t *label);

/*
 * The message in a decrypted block, which is used up. *out_len is the room at
 * out. CCERR_RSA_PADDING, and out and *out_len as they were, for every fault, a
 * message longer than the room included.
 */
int rsa_decode_eme_pkcs1v15(size_t k, uint8_t *em, size_t *out_len, uint8_t *out);
int rsa_decode_oaep(const struct ccdigest_info *di, size_t k, uint8_t *em, size_t *out_len,
                    uint8_t *out, size_t label_len, const uint8_t *label);

#endif /* LIBCC_KEXT_RSA_PRIV_H */
