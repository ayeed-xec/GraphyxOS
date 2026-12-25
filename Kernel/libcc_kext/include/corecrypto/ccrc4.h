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

struct ccrc4_info {
    size_t size; /* sizeof(struct ccrc4_ctx) */
    int (*init)(const struct ccrc4_info *info, struct ccrc4_ctx *ctx, size_t key_len,
                const void *key);
    void (*crypt)(const struct ccrc4_info *info, struct ccrc4_ctx *ctx, size_t nbytes,
                  const void *in, void *out);
};

const struct ccrc4_info *ccrc4(void);

#endif /* _CORECRYPTO_CCRC4_H_ */
