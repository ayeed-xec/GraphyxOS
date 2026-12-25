/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The mode size accessors: each must report the number its mode structure
 * carries, and the IV clear must zero exactly the IV it is handed. A wrong
 * value here would size a caller's context short.
 */

#include <corecrypto/ccmode.h>

#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

static void ok(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        printf("FAIL %s\n", what);
        failed++;
    }
}

int main(void)
{
    const struct ccmode_cbc *cbc = ccaes_cbc_encrypt_mode();
    const struct ccmode_ecb *ecb = ccaes_ecb_encrypt_mode();
    static const size_t want_block = 16;
    unsigned char iv[32];

    ok(cccbc_block_size(cbc) == want_block, "cbc block size is one AES block");
    ok(ccecb_block_size(ecb) == want_block, "ecb block size is one AES block");
    ok(cccbc_block_size(cbc) == cbc->block_size, "cbc block size reads the mode");
    ok(cccbc_context_size(cbc) == cbc->size, "cbc context size is the mode's own");
    ok(ccecb_context_size(ecb) == ecb->size, "ecb context size is the mode's own");
    ok(ccmode_cbc_iv_size(cbc) == want_block, "cbc iv size is one AES block");

    memset(iv, 0x5a, sizeof(iv));
    cccbc_iv_clear(want_block, iv);
    ok(iv[0] == 0 && iv[15] == 0 && iv[16] == 0x5a, "iv clear zeroes exactly the iv");

    printf("libcc_kext_modes: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
