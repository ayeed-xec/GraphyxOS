/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* RC4, kept only where a legacy caller in XNU still names it. */

#ifndef _CORECRYPTO_CCRC4_H_
#define _CORECRYPTO_CCRC4_H_

#include <stddef.h>
#include <stdint.h>

struct ccrc4_ctx {
    uint8_t s[256];
    uint8_t i;
    uint8_t j;
};
typedef struct ccrc4_ctx ccrc4_ctx;

struct ccrc4_info {
    size_t size; /* sizeof(struct ccrc4_ctx) */
    int (*init)(const struct ccrc4_info *info, struct ccrc4_ctx *ctx, size_t key_len,
                const void *key);
    void (*crypt)(const struct ccrc4_info *info, struct ccrc4_ctx *ctx, size_t nbytes,
                  const void *in, void *out);
};

const struct ccrc4_info *ccrc4(void);

/*
 * The descriptor CommonCrypto's corecryptoSymmetricBridge.c calls: its
 * `init`/`crypt` omit the info pointer because the choice of RC4 is fixed.
 */
struct ccrc4_eay_info {
    size_t size;
    int (*init)(ccrc4_ctx *ctx, size_t key_len, const void *key);
    void (*crypt)(ccrc4_ctx *ctx, size_t nbytes, const void *in, void *out);
};

extern const struct ccrc4_eay_info ccrc4_eay;

#endif /* _CORECRYPTO_CCRC4_H_ */
