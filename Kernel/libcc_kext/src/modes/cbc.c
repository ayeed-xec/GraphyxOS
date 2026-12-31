/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* CBC in one call, for any mode of ccmode.h. */

#include <corecrypto/ccmem.h>
#include <corecrypto/ccmode.h>

int cccbc_one_shot(const struct ccmode_cbc *mode, size_t key_len, const void *key, const void *iv,
                   size_t nblocks, const void *in, void *out)
{
    cccbc_ctx_decl(mode->size, ctx);
    cccbc_iv_decl(mode->block_size, chain);
    int status = mode->init(mode, ctx, key_len, key);

    if (status == 0) {
        if (iv != NULL) {
            memcpy(chain, iv, mode->block_size);
        }
        else {
            memset(chain, 0, mode->block_size);
        }
        status = mode->cbc(ctx, chain, nblocks, in, out);
        cccbc_iv_clear(mode->block_size, chain);
    }
    cccbc_ctx_clear(mode->size, ctx);
    return status;
}
