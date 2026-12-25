/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * PBKDF2, written from RFC 8018 §5.2:
 *
 *   DK = T_1 || T_2 || ... || T_l
 *   T_i = U_1 xor U_2 xor ... xor U_c
 *   U_1 = PRF(P, S || INT(i))
 *   U_j = PRF(P, U_{j-1})
 *
 * with INT(i) the 32-bit big-endian block index. The HMAC key is the password
 * for every PRF call, so `cchmac_init` runs once and each U_j starts from a
 * copy of that context. The derived-key length is rounded up to whole blocks;
 * the last block is copied only up to the requested length.
 *
 * Published vectors: RFC 6070 (PBKDF2-HMAC-SHA1) and RFC 7914 §11
 * (PBKDF2-HMAC-SHA256); Tests/host/libcc_kext_pbkdf2/check.c holds them.
 */

#include <corecrypto/cchmac.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccpbkdf2.h>

/* Largest value of INT(i): the block index is four bytes on the wire. */
#define PBKDF2_MAX_BLOCK 0xffffffffu

/* This file's bound on a chaining value and on an HMAC context: 64 bytes of
 * state and a 128-byte block give a 204-byte digest context, 208 aligned,
 * plus the outer state, so 272. Enough for SHA-512; no VLA, no macro from
 * libcc_kext's own headers, so this compiles against the contract too. */
#define PBKDF2_MAX_STATE 64
#define PBKDF2_MAX_BLOCK_SIZE 128
#define PBKDF2_MAX_HMAC_CTX 272

int ccpbkdf2(const struct ccdigest_info *di, size_t password_len, const void *password,
             size_t salt_len, const void *salt, unsigned iterations, size_t dk_len, void *dk)
{
    unsigned char base_storage[PBKDF2_MAX_HMAC_CTX] CC_ALIGNED(8);
    unsigned char ctx_storage[PBKDF2_MAX_HMAC_CTX] CC_ALIGNED(8);
    cchmac_ctx_t base = (cchmac_ctx_t)base_storage;
    cchmac_ctx_t ctx = (cchmac_ctx_t)ctx_storage;
    unsigned char u[PBKDF2_MAX_STATE];
    unsigned char t[PBKDF2_MAX_STATE];
    size_t hlen;
    size_t blocks;
    size_t done;

    if (di == NULL || iterations == 0 || dk_len == 0) {
        return -1;
    }
    if (password == NULL && password_len != 0) {
        return -1;
    }
    if (salt == NULL && salt_len != 0) {
        return -1;
    }
    if (dk == NULL) {
        return -1;
    }

    hlen = di->output_size;
    if (hlen == 0 || hlen > sizeof(u) || di->block_size > PBKDF2_MAX_BLOCK_SIZE) {
        return -1;
    }

    /*
     * l = ceil(dk_len / hlen); reject a length that would need more blocks
     * than INT(i) can name, before any byte of dk is written. The division
     * cannot overflow, and the remainder is at most hlen - 1.
     */
    blocks = dk_len / hlen;
    if (dk_len % hlen != 0) {
        blocks++;
    }
    if (blocks == 0 || blocks > (size_t)PBKDF2_MAX_BLOCK) {
        return -1;
    }

    cchmac_init(di, base, password_len, password);

    for (size_t b = 0; b < blocks; b++) {
        uint32_t index = (uint32_t)(b + 1);
        unsigned char ibuf[4];

        ibuf[0] = (unsigned char)(index >> 24);
        ibuf[1] = (unsigned char)(index >> 16);
        ibuf[2] = (unsigned char)(index >> 8);
        ibuf[3] = (unsigned char)index;

        /* U_1 = PRF(P, S || INT(i)); T = U_1. */
        memcpy(ctx_storage, base_storage, cchmac_di_size(di));
        if (salt_len != 0) {
            cchmac_update(di, ctx, salt_len, salt);
        }
        cchmac_update(di, ctx, sizeof(ibuf), ibuf);
        cchmac_final(di, ctx, u);
        memcpy(t, u, hlen);

        /* U_j = PRF(P, U_{j-1}); T ^= U_j. */
        for (unsigned j = 1; j < iterations; j++) {
            memcpy(ctx_storage, base_storage, cchmac_di_size(di));
            cchmac_update(di, ctx, hlen, u);
            cchmac_final(di, ctx, u);
            for (size_t k = 0; k < hlen; k++) {
                t[k] ^= u[k];
            }
        }

        done = b * hlen;
        memcpy((unsigned char *)dk + done, t, (dk_len - done < hlen) ? dk_len - done : hlen);
    }

    cc_clear(sizeof(base), base);
    cc_clear(sizeof(ctx), ctx);
    cc_clear(sizeof(u), u);
    cc_clear(sizeof(t), t);
    return 0;
}
