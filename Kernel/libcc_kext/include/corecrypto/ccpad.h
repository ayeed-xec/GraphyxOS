/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CBC-CS3 ciphertext stealing (NIST SP 800-38A Addendum, section 4), the
 * variant that publication identifies as the Kerberos 5 one.
 *
 * CS3 encrypts `nbytes` bytes to the same `nbytes` bytes: the leading complete
 * blocks go through CBC, and the final pair — a complete block followed by a
 * partial one — is swapped and the partial block's ciphertext is stolen from
 * the penultimate complete block.  The swap is unconditional, so a length that
 * is an exact multiple of the block size also exchanges the last two complete
 * ciphertext blocks.  A single complete block has nothing to swap and is plain
 * CBC.  The minimum input is one block (16 bytes).
 *
 * The call signature is the one the kernel's padding family uses and has no
 * separate IV argument, so the IV travels beside the expanded key in a
 * `struct ccpad_cts3_ctx`: `ccpad_cts3_init()` sets both.  `mode` is the
 * matching AES-CBC mode, `ccaes_cbc_encrypt_mode()` to encrypt and
 * `ccaes_cbc_decrypt_mode()` to decrypt, and its block size must be 16.
 * `ctx` points at a `struct ccpad_cts3_ctx`; the generic `void *` keeps the
 * function-pointer type shared with the rest of the family.
 *
 * `in` may equal `out` (the kernel changes buffers in place).  `out_size` is
 * the capacity of `out`, and the output is always `nbytes` bytes.  Both
 * functions return 0 on success and -1 when `nbytes` is below the minimum,
 * `out_size` is too small, or `mode` is not a 16-byte block mode.
 */

#ifndef _CORECRYPTO_CCPAD_H_
#define _CORECRYPTO_CCPAD_H_

#include <corecrypto/ccaes.h>
#include <corecrypto/ccpad_compat.h> /* cccbc_ctx, cccbc_iv, the name XNU calls */
#include <corecrypto/ccxts.h>

#define CCPAD_CTS3_MIN_SIZE CCAES_BLOCK_SIZE

/* CS3 does not expand its input. */
#define ccpad_cts3_ciphertext_size(_nbytes_) (_nbytes_)

struct ccpad_cts3_ctx {
    struct ccaes_key key;
    unsigned char iv[CCAES_BLOCK_SIZE];
};

#define ccpad_cts3_ctx_size(_mode_) ((size_t)sizeof(struct ccpad_cts3_ctx))
#define ccpad_cts3_ctx_decl(_mode_, _name_) struct ccpad_cts3_ctx _name_

int ccpad_cts3_init(const struct ccmode_cbc *mode, struct ccpad_cts3_ctx *ctx, size_t key_len,
                    const void *key, const void *iv);

typedef int (*ccpad_cts3_encrypt_fn_t)(const struct ccmode_cbc *mode, void *ctx, size_t nbytes,
                                       const void *in, size_t out_size, void *out);
typedef int (*ccpad_cts3_decrypt_fn_t)(const struct ccmode_cbc *mode, void *ctx, size_t nbytes,
                                       const void *in, size_t out_size, void *out);

/* Encrypts `nbytes` bytes to `out`; -1 when `nbytes` is below one block or
   `out_size` is short. `in` and `out` must not overlap. */
int cckpad_cts3_encrypt(const struct ccmode_cbc *mode, void *ctx, size_t nbytes, const void *in,
                        size_t out_size, void *out);
/* See ccpad_cts3_encrypt. */
int cckpad_cts3_decrypt(const struct ccmode_cbc *mode, void *ctx, size_t nbytes, const void *in,
                        size_t out_size, void *out);

/* The function-pointer forms of the two above, for ccpad_*_fns tables. */
ccpad_cts3_encrypt_fn_t ccpad_cts3_encrypt_fn(void);
/* See ccpad_cts3_encrypt_fn. */
ccpad_cts3_decrypt_fn_t ccpad_cts3_decrypt_fn(void);

/*
 * PKCS #7 padding (RFC 5652 section 6.3). The encrypt entry points take the
 * unpadded message, 0 to block_size - 1 bytes for the ccpkcs7_*_pad callers,
 * and write it padded out to the next multiple of the block size (always at
 * least one full block); the decrypt entry points take whole ciphertext blocks
 * and return the unpadded length of the whole input (0 when the padding is
 * malformed). `ctx` is the CBC/ECB key schedule and `iv` the current CBC IV of
 * the mode's block size.
 */
void ccpad_pkcs7_encrypt(const struct ccmode_cbc *mode, void *ctx, const void *iv, size_t nbytes,
                         const void *in, void *out);
size_t ccpad_pkcs7_decrypt(const struct ccmode_cbc *mode, void *ctx, const void *iv, size_t nbytes,
                           const void *in, void *out);
void ccpad_pkcs7_ecb_encrypt(const struct ccmode_ecb *mode, void *ctx, size_t nbytes,
                             const void *in, void *out);
size_t ccpad_pkcs7_ecb_decrypt(const struct ccmode_ecb *mode, void *ctx, size_t nbytes,
                               const void *in, void *out);

/*
 * One whole XTS data unit of any length from 16 bytes up, with ciphertext
 * stealing over a partial last block (IEEE 1619-2007 section 5.3.2). `tweak` is
 * what `ccxts_set_tweak()` prepared, and is used up. The standard has no data
 * unit below 16 bytes, and the return type no way to say so: `out` is then left
 * as it was.
 */
void ccpad_xts_encrypt(const struct ccmode_xts *mode, const void *ctx, void *tweak, size_t nbytes,
                       const void *in, void *out);
void ccpad_xts_decrypt(const struct ccmode_xts *mode, const void *ctx, void *tweak, size_t nbytes,
                       const void *in, void *out);

#endif /* _CORECRYPTO_CCPAD_H_ */
