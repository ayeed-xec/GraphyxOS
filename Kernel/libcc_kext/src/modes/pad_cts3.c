/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CBC-CS3 ciphertext stealing, written from the algorithms in section 4 of
 * the NIST SP 800-38A Addendum.  Encryption runs the complete blocks through
 * CBC with P_n zero-padded to a full block, then returns C_n followed by the
 * first d bytes of C_{n-1}; decryption recovers C_{n-1} from the stolen tail
 * and D(C_n) before undoing the rest of the chain.
 *
 * The two final blocks are copied out of the input before anything is written
 * over them, so `in == out` is safe.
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

/* One whole message; `iv` moves on to C_n. The caller has checked that there is
 * at least one block and that a block fits the scratch buffers. */
static void cts3_encrypt(const struct ccmode_cbc *mode, const void *key, unsigned char *iv,
                         size_t nbytes, const unsigned char *src, unsigned char *dst)
{
    const size_t bs = mode->block_size;
    const size_t n = (nbytes + bs - 1) / bs;
    const size_t rem = nbytes - (n - 1) * bs;
    unsigned char last[CCAES_BLOCK_SIZE] = {0};
    unsigned char cn1[CCAES_BLOCK_SIZE];

    if (n == 1) {
        mode->cbc(key, iv, 1, src, dst);
        return;
    }

    /* C_1 .. C_{n-2} are ordinary CBC blocks. */
    mode->cbc(key, iv, n - 2, src, dst);
    src += (n - 2) * bs;
    dst += (n - 2) * bs;

    /* P_{n-1} is complete; P_n is rem bytes, zero-padded to a full block. */
    memcpy(last, src + bs, rem);
    mode->cbc(key, iv, 1, src, cn1);
    mode->cbc(key, iv, 1, last, last);

    /* CS3 order: C_n, then the first rem bytes of C_{n-1}. */
    memcpy(dst, last, bs);
    memcpy(dst + bs, cn1, rem);
    cc_clear(sizeof(last), last);
    cc_clear(sizeof(cn1), cn1);
}

static void cts3_decrypt(const struct ccmode_cbc *mode, const void *key, unsigned char *iv,
                         size_t nbytes, const unsigned char *src, unsigned char *dst)
{
    const size_t bs = mode->block_size;
    const size_t n = (nbytes + bs - 1) / bs;
    const size_t rem = nbytes - (n - 1) * bs;
    unsigned char zero[CCAES_BLOCK_SIZE] = {0};
    unsigned char cn[CCAES_BLOCK_SIZE];
    unsigned char cn1[CCAES_BLOCK_SIZE];
    unsigned char last[CCAES_BLOCK_SIZE];

    if (n == 1) {
        mode->cbc(key, iv, 1, src, dst);
        return;
    }

    /* P_1 .. P_{n-2} come from the leading ciphertext blocks. */
    mode->cbc(key, iv, n - 2, src, dst);
    src += (n - 2) * bs;
    dst += (n - 2) * bs;

    /* D(C_n) = P_n xor C_{n-1}, and the padding of P_n is zero, so the tail of
     * D(C_n) is the part of C_{n-1} that was not sent. */
    memcpy(cn, src, bs);
    mode->cbc(key, zero, 1, cn, last);
    memcpy(cn1, src + bs, rem);
    memcpy(cn1 + rem, last + rem, bs - rem);

    mode->cbc(key, iv, 1, cn1, dst);
    for (size_t i = 0; i < rem; i++) {
        dst[bs + i] = (unsigned char)(last[i] ^ cn1[i]);
    }
    memcpy(iv, cn, bs);
    cc_clear(sizeof(cn1), cn1);
    cc_clear(sizeof(last), last);
}

static int cts3_mode_ok(const struct ccmode_cbc *mode)
{
    return mode != NULL && mode->block_size != 0 && mode->block_size <= CCAES_BLOCK_SIZE;
}

int cckpad_cts3_encrypt(const struct ccmode_cbc *mode, void *ctx, size_t nbytes, const void *in,
                        size_t out_size, void *out)
{
    const struct ccpad_cts3_ctx *state = (const struct ccpad_cts3_ctx *)ctx;
    unsigned char iv[CCAES_BLOCK_SIZE];

    if (!cts3_mode_ok(mode) || ctx == NULL || nbytes < mode->block_size || out_size < nbytes) {
        return -1;
    }
    memcpy(iv, state->iv, sizeof(iv));
    cts3_encrypt(mode, &state->key, iv, nbytes, (const unsigned char *)in, (unsigned char *)out);
    return 0;
}

int cckpad_cts3_decrypt(const struct ccmode_cbc *mode, void *ctx, size_t nbytes, const void *in,
                        size_t out_size, void *out)
{
    const struct ccpad_cts3_ctx *state = (const struct ccpad_cts3_ctx *)ctx;
    unsigned char iv[CCAES_BLOCK_SIZE];

    if (!cts3_mode_ok(mode) || ctx == NULL || nbytes < mode->block_size || out_size < nbytes) {
        return -1;
    }
    memcpy(iv, state->iv, sizeof(iv));
    cts3_decrypt(mode, &state->key, iv, nbytes, (const unsigned char *)in, (unsigned char *)out);
    return 0;
}

size_t ccpad_cts3_encrypt_compat(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                                 size_t nbytes, const void *in, void *out)
{
    if (!cts3_mode_ok(cbc) || cbc_key == NULL || iv == NULL || in == NULL || out == NULL ||
        nbytes < cbc->block_size) {
        return 0;
    }
    cts3_encrypt(cbc, cbc_key, *iv, nbytes, (const unsigned char *)in, (unsigned char *)out);
    return nbytes;
}

size_t ccpad_cts3_decrypt_compat(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                                 size_t nbytes, const void *in, void *out)
{
    if (!cts3_mode_ok(cbc) || cbc_key == NULL || iv == NULL || in == NULL || out == NULL ||
        nbytes < cbc->block_size) {
        return 0;
    }
    cts3_decrypt(cbc, cbc_key, *iv, nbytes, (const unsigned char *)in, (unsigned char *)out);
    return nbytes;
}

#if !defined(KERNEL) && !defined(__KERNEL__)
size_t ccpad_cts3_encrypt(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                          size_t nbytes, const void *in, void *out)
{
    return ccpad_cts3_encrypt_compat(cbc, cbc_key, iv, nbytes, in, out);
}

size_t ccpad_cts3_decrypt(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                          size_t nbytes, const void *in, void *out)
{
    return ccpad_cts3_decrypt_compat(cbc, cbc_key, iv, nbytes, in, out);
}
#endif

ccpad_cts3_encrypt_fn_t ccpad_cts3_encrypt_fn(void)
{
    return cckpad_cts3_encrypt;
}

ccpad_cts3_decrypt_fn_t ccpad_cts3_decrypt_fn(void)
{
    return cckpad_cts3_decrypt;
}
