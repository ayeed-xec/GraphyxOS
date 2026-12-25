/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CBC-CS3 ciphertext stealing, written from the algorithms in section 4 of
 * the NIST SP 800-38A Addendum.  Encryption runs the complete blocks through
 * CBC with P_n zero-padded to a full block, then returns C_n followed by the
 * first d bytes of C_{n-1}; decryption recovers C_{n-1} from the stolen tail
 * and D(C_n) before undoing the rest of the chain.
 *
 * Every block is handed to the caller's CBC mode one at a time with a local
 * chain, and the two final blocks are copied out of the input before anything
 * is written over them, so `in == out` is safe.
 */

#include <corecrypto/ccmem.h>
#include <corecrypto/ccpad.h>

int ccpad_cts3_init(const struct ccmode_cbc *mode, struct ccpad_cts3_ctx *ctx, size_t key_len,
                    const void *key, const void *iv)
{
    int err;

    if (mode == NULL || mode->block_size != CCAES_BLOCK_SIZE) {
        return -1;
    }
    err = mode->init(mode, &ctx->key, key_len, key);
    if (err != 0) {
        return err;
    }
    memcpy(ctx->iv, iv, CCAES_BLOCK_SIZE);
    return 0;
}

int cckpad_cts3_encrypt(const struct ccmode_cbc *mode, void *ctx, size_t nbytes, const void *in,
                        size_t out_size, void *out)
{
    struct ccpad_cts3_ctx *state = (struct ccpad_cts3_ctx *)ctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char chain[CCAES_BLOCK_SIZE];
    unsigned char blk[CCAES_BLOCK_SIZE];
    unsigned char cn1[CCAES_BLOCK_SIZE];
    unsigned char cn[CCAES_BLOCK_SIZE];
    size_t n;
    size_t rem;
    size_t i;

    if (mode == NULL || ctx == NULL || mode->block_size != CCAES_BLOCK_SIZE) {
        return -1;
    }
    if (nbytes < CCAES_BLOCK_SIZE || out_size < nbytes) {
        return -1;
    }

    n = (nbytes + CCAES_BLOCK_SIZE - 1) / CCAES_BLOCK_SIZE;
    rem = nbytes - (n - 1) * CCAES_BLOCK_SIZE;
    memcpy(chain, state->iv, sizeof(chain));

    if (n == 1) {
        mode->crypt(mode, &state->key, chain, 1, src, dst);
        cc_clear(sizeof(chain), chain);
        return 0;
    }

    /* C_1 .. C_{n-2} are ordinary CBC blocks. */
    for (i = 0; i < n - 2; i++) {
        mode->crypt(mode, &state->key, chain, 1, src + i * CCAES_BLOCK_SIZE,
                    dst + i * CCAES_BLOCK_SIZE);
    }

    /* P_{n-1} is complete; P_n is rem bytes, zero-padded to a full block. */
    memcpy(blk, src + (n - 2) * CCAES_BLOCK_SIZE, sizeof(blk));
    mode->crypt(mode, &state->key, chain, 1, blk, cn1);

    memset(blk, 0, sizeof(blk));
    memcpy(blk, src + (n - 1) * CCAES_BLOCK_SIZE, rem);
    mode->crypt(mode, &state->key, chain, 1, blk, cn);

    /* CS3 order: C_n, then the first rem bytes of C_{n-1}. */
    memcpy(dst + (n - 2) * CCAES_BLOCK_SIZE, cn, sizeof(cn));
    memcpy(dst + (n - 1) * CCAES_BLOCK_SIZE, cn1, rem);

    cc_clear(sizeof(blk), blk);
    cc_clear(sizeof(cn1), cn1);
    cc_clear(sizeof(cn), cn);
    cc_clear(sizeof(chain), chain);
    return 0;
}

int cckpad_cts3_decrypt(const struct ccmode_cbc *mode, void *ctx, size_t nbytes, const void *in,
                        size_t out_size, void *out)
{
    struct ccpad_cts3_ctx *state = (struct ccpad_cts3_ctx *)ctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char chain[CCAES_BLOCK_SIZE];
    unsigned char blk[CCAES_BLOCK_SIZE];
    unsigned char cn1[CCAES_BLOCK_SIZE];
    unsigned char cn[CCAES_BLOCK_SIZE];
    unsigned char tmp[CCAES_BLOCK_SIZE];
    size_t n;
    size_t rem;
    size_t i;

    if (mode == NULL || ctx == NULL || mode->block_size != CCAES_BLOCK_SIZE) {
        return -1;
    }
    if (nbytes < CCAES_BLOCK_SIZE || out_size < nbytes) {
        return -1;
    }

    n = (nbytes + CCAES_BLOCK_SIZE - 1) / CCAES_BLOCK_SIZE;
    rem = nbytes - (n - 1) * CCAES_BLOCK_SIZE;
    memcpy(chain, state->iv, sizeof(chain));

    if (n == 1) {
        mode->crypt(mode, &state->key, chain, 1, src, dst);
        cc_clear(sizeof(chain), chain);
        return 0;
    }

    /* P_1 .. P_{n-2} come from the leading ciphertext blocks. */
    for (i = 0; i < n - 2; i++) {
        mode->crypt(mode, &state->key, chain, 1, src + i * CCAES_BLOCK_SIZE,
                    dst + i * CCAES_BLOCK_SIZE);
    }

    if (rem == CCAES_BLOCK_SIZE) {
        /*
         * Two complete blocks were swapped: the stream ends C_n, C_{n-1}.
         * Decrypt C_{n-1} first with the running chain, then C_n with C_{n-1}.
         */
        memcpy(cn, src + (n - 2) * CCAES_BLOCK_SIZE, sizeof(cn));
        memcpy(cn1, src + (n - 1) * CCAES_BLOCK_SIZE, sizeof(cn1));

        mode->crypt(mode, &state->key, chain, 1, cn1, blk);
        memcpy(dst + (n - 2) * CCAES_BLOCK_SIZE, blk, sizeof(blk));

        mode->crypt(mode, &state->key, chain, 1, cn, blk);
        memcpy(dst + (n - 1) * CCAES_BLOCK_SIZE, blk, sizeof(blk));
    }
    else {
        unsigned char zero[CCAES_BLOCK_SIZE];

        memset(zero, 0, sizeof(zero));
        memcpy(cn, src + (n - 2) * CCAES_BLOCK_SIZE, sizeof(cn));

        /* D(C_n) = P_n xor C_{n-1}, and P_n's padding is zero, so its tail
         * is the missing tail of C_{n-1}; the stolen bytes are its head. */
        mode->crypt(mode, &state->key, zero, 1, cn, tmp);
        memcpy(cn1, src + (n - 1) * CCAES_BLOCK_SIZE, rem);
        memcpy(cn1 + rem, tmp + rem, CCAES_BLOCK_SIZE - rem);

        mode->crypt(mode, &state->key, chain, 1, cn1, blk);
        memcpy(dst + (n - 2) * CCAES_BLOCK_SIZE, blk, sizeof(blk));

        /* P_n = D(C_n) xor C_{n-1}; its padding bytes are zero, so only the
         * first rem bytes are part of the plaintext. */
        for (i = 0; i < rem; i++) {
            dst[(n - 1) * CCAES_BLOCK_SIZE + i] = (unsigned char)(tmp[i] ^ cn1[i]);
        }

        cc_clear(sizeof(zero), zero);
        cc_clear(sizeof(tmp), tmp);
    }

    cc_clear(sizeof(blk), blk);
    cc_clear(sizeof(cn1), cn1);
    cc_clear(sizeof(cn), cn);
    cc_clear(sizeof(chain), chain);
    return 0;
}

ccpad_cts3_encrypt_fn_t ccpad_cts3_encrypt_fn(void)
{
    return cckpad_cts3_encrypt;
}

ccpad_cts3_decrypt_fn_t ccpad_cts3_decrypt_fn(void)
{
    return cckpad_cts3_decrypt;
}
