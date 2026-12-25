/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * One report of the digest interface's layout, printed by whichever
 * <corecrypto/ccdigest.h> is first on the include path. The suite compiles
 * this file twice and compares the two reports.
 */

#include <corecrypto/ccdigest.h>

#include <stddef.h>
#include <stdio.h>

int main(void)
{
    printf("ccdigest_info\t%zu\n", sizeof(struct ccdigest_info));
    printf("ctx_size\t%zu\n", sizeof(struct ccdigest_ctx));
    printf("initial_state\t%zu\n", offsetof(struct ccdigest_info, initial_state));
    printf("compress\t%zu\n", offsetof(struct ccdigest_info, compress));
    printf("final\t%zu\n", offsetof(struct ccdigest_info, final));
    printf("ctx_32_64\t%zu\n", ccdigest_ctx_size(32, 64));
    printf("ctx_64_128\t%zu\n", ccdigest_ctx_size(64, 128));
    return 0;
}
