/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-CCM (NIST SP 800-38C).
 *
 * The streaming form is the one CommonCrypto drives. CCM authenticates the
 * lengths before the data, so they are given first:
 *
 *   ccccm_init(mode, ctx, key_len, key)
 *   ccccm_set_iv(mode, ctx, nonce_ctx, nonce_len, nonce, mac_size, aad_len,
 *                data_len)
 *   ccccm_cbcmac(mode, ctx, nonce_ctx, n, aad)       any number of calls
 *   ccccm_update(mode, ctx, nonce_ctx, n, in, out)   any number of calls
 *   ccccm_finalize(mode, ctx, nonce_ctx, mac)
 *
 * The key context is only read after `init`; everything about one message is
 * in the nonce context. `finalize` writes the computed tag in both directions
 * and a decrypting caller compares it, because CommonCrypto returns it through
 * `CCCryptorGetParameter(kCCParameterAuthTag)`.
 *
 * A nonce is 7 to 13 bytes and leaves 15 - nonce_len bytes for the payload
 * length. A tag is 4, 6, 8, 10, 12, 14 or 16 bytes. More data than declared, or
 * less by the time the next step starts, is CCMODE_INVALID_CALL_SEQUENCE; the
 * message is then dead until the next `set_iv`, and its `finalize` gives no tag:
 * `mac` is not written and `mac_size` is 0.
 */

#ifndef _CORECRYPTO_CCCCM_H_
#define _CORECRYPTO_CCCCM_H_

#include <corecrypto/ccaes.h>

struct ccccm_ctx {
    struct ccaes_key key;
};
typedef struct ccccm_ctx ccccm_ctx;

/* One message. `mac_size` is the member CommonCrypto reads. */
struct _ccmode_ccm_nonce {
    size_t mac_size;
    size_t nonce_size;
    uint64_t aad_left;  /* declared and not seen yet */
    uint64_t data_left; /* declared and not seen yet */
    unsigned char counter[CCAES_BLOCK_SIZE];
    unsigned char keystream[CCAES_BLOCK_SIZE];
    unsigned char mac[CCAES_BLOCK_SIZE]; /* the CBC-MAC chain */
    unsigned mac_used;                   /* bytes of the open block already in the chain */
    unsigned keystream_used;
    unsigned state;
};
typedef struct _ccmode_ccm_nonce ccccm_nonce;

const struct ccmode_ccm *ccaes_ccm_encrypt_mode(void);
const struct ccmode_ccm *ccaes_ccm_decrypt_mode(void);

#define ccccm_context_size(_mode_) ((_mode_)->size)
#define ccccm_block_size(_mode_) ((_mode_)->block_size)

#define ccccm_init(_mode_, _ctx_, _key_len_, _key_)                                                \
    ((_mode_)->init((_mode_), (_ctx_), (_key_len_), (_key_)))
#define ccccm_set_iv(_mode_, _ctx_, _nonce_ctx_, _nonce_len_, _nonce_, _mac_size_, _aad_len_,      \
                     _data_len_)                                                                   \
    ((_mode_)->set_iv((_mode_), (_ctx_), (_nonce_ctx_), (_nonce_len_), (_nonce_), (_mac_size_),    \
                      (_aad_len_), (_data_len_)))
#define ccccm_cbcmac(_mode_, _ctx_, _nonce_ctx_, _nbytes_, _in_)                                   \
    ((_mode_)->cbcmac((_mode_), (_ctx_), (_nonce_ctx_), (_nbytes_), (_in_)))
#define ccccm_update(_mode_, _ctx_, _nonce_ctx_, _nbytes_, _in_, _out_)                            \
    ((_mode_)->ccm((_ctx_), (_nonce_ctx_), (_nbytes_), (_in_), (_out_)))
#define ccccm_finalize(_mode_, _ctx_, _nonce_ctx_, _mac_)                                          \
    ((_mode_)->finalize((_ctx_), (_nonce_ctx_), (_mac_)))

/*
 * One message in one call. `ccm_encrypt` writes CCM's ciphertext followed by
 * the tag, in one buffer of `nbytes + tag_len` bytes; `ccm_decrypt` takes that
 * same layout, decrypts into `out`, compares the tag in constant time and
 * zeroes `out` when it does not match. `in == out` is allowed.
 *
 * 0 on success, -1 on a rejected length or argument or a wrong tag.
 */
int ccm_encrypt(size_t key_len, const void *key, const void *nonce, size_t nonce_len,
                const void *aad, size_t aad_len, const void *in, size_t nbytes, void *out,
                size_t tag_len);
int ccm_decrypt(size_t key_len, const void *key, const void *nonce, size_t nonce_len,
                const void *aad, size_t aad_len, const void *in, size_t nbytes, void *out,
                size_t tag_len);

#endif /* _CORECRYPTO_CCCCM_H_ */
