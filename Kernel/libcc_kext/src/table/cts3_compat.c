/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Bridge from the g_crypto_funcs CBC-CS3 slots to the library's ccpad_cts3
 * implementation.  The caller hands over an expanded AES-CBC key and a
 * separate IV; both are copied into a local ccpad context, the operation runs
 * against it, and the resulting C_n is written back through `iv`.
 */

#include <corecrypto/ccpad_compat.h>

#include <corecrypto/ccmem.h>

static size_t cts3_run(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                       size_t nbytes, const void *in, void *out, int encrypt)
{
    struct ccpad_cts3_ctx ctx;
    const unsigned char *chain_src;
    size_t n;
    size_t blocks;

    if (cbc == NULL || cbc_key == NULL || iv == NULL || in == NULL || out == NULL ||
        nbytes < CCAES_BLOCK_SIZE) {
        return 0;
    }

    memset(&ctx, 0, sizeof(ctx));
    memcpy(&ctx.key, cbc_key, sizeof(ctx.key));
    memcpy(ctx.iv, *iv, CCAES_BLOCK_SIZE);

    if (encrypt) {
        if (cckpad_cts3_encrypt(cbc, &ctx, nbytes, in, nbytes, out) != 0) {
            cc_clear(sizeof(ctx), &ctx);
            return 0;
        }
    }
    else if (cckpad_cts3_decrypt(cbc, &ctx, nbytes, in, nbytes, out) != 0) {
        cc_clear(sizeof(ctx), &ctx);
        return 0;
    }

    /* The IV to carry forward is the last complete ciphertext block: block
     * n-1 when the message is a whole number of blocks (CTS3 is then plain
     * CBC), otherwise C_{n-1}, which CS3 writes just before the truncated
     * C_n at offset (n-2) * 16. */
    n = (nbytes + CCAES_BLOCK_SIZE - 1) / CCAES_BLOCK_SIZE;
    if (nbytes % CCAES_BLOCK_SIZE == 0) {
        blocks = n - 1;
    }
    else {
        blocks = (n > 1) ? n - 2 : 0;
    }
    chain_src = encrypt ? (const unsigned char *)out : (const unsigned char *)in;
    memcpy(*iv, chain_src + blocks * CCAES_BLOCK_SIZE, CCAES_BLOCK_SIZE);

    cc_clear(sizeof(ctx), &ctx);
    return nbytes;
}

size_t ccpad_cts3_encrypt_compat(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                                 size_t nbytes, const void *in, void *out)
{
    return cts3_run(cbc, cbc_key, iv, nbytes, in, out, 1);
}

size_t ccpad_cts3_decrypt_compat(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                                 size_t nbytes, const void *in, void *out)
{
    return cts3_run(cbc, cbc_key, iv, nbytes, in, out, 0);
}
