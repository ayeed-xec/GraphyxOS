/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * libcorecrypto, the user-space side: the same sources the kernel links, built
 * with nothing but libc and the corecrypto headers. The KATs here are the ones
 * a caller of the dylib can reproduce: FIPS 180-4 for SHA-256, FIPS-197 for the
 * AES block, RFC 4231 case 2 for HMAC.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccsha.h>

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
        failed++;
        printf("FAIL: %s\n", what);
    }
}

static void hex(const char *s, unsigned char *out, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        unsigned v;

        sscanf(s + 2 * i, "%2x", &v);
        out[i] = (unsigned char)v;
    }
}

int main(void)
{
    const struct ccdigest_info *sha256 = ccsha256_di();
    unsigned char out[64];
    unsigned char want[64];
    unsigned char key[32];
    cchmac_di_decl(sha256, hmac);
    struct ccaes_key aes;
    unsigned char block[16];

    ok(sha256 != NULL && sha256->output_size == 32, "sha256 descriptor");

    /* FIPS 180-4: SHA-256("abc") */
    hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", want, 32);
    ccdigest(sha256, 3, "abc", out);
    ok(memcmp(out, want, 32) == 0, "SHA-256(abc)");

    /* FIPS 197 C.1: AES-128 of 0011..eeff under 000102..0f */
    hex("000102030405060708090a0b0c0d0e0f", key, 16);
    hex("00112233445566778899aabbccddeeff", block, 16);
    hex("69c4e0d86a7b0430d8cdb78070b4c55a", want, 16);
    ccaes_expand_key(&aes, 16, key);
    ccaes_encrypt_block(&aes, block, out);
    ok(memcmp(out, want, 16) == 0, "AES-128 FIPS-197 block");

    /* RFC 4231 case 2: HMAC-SHA-256 over "Jefe" with key "Jefe" */
    memset(hmac, 0, cchmac_di_size(sha256));
    cchmac_init(sha256, hmac, 4, "Jefe");
    cchmac_update(sha256, hmac, 16, "what do ya want ");
    cchmac_update(sha256, hmac, 12, "for nothing?");
    cchmac_final(sha256, hmac, out);
    hex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", want, 32);
    ok(memcmp(out, want, 32) == 0, "HMAC-SHA-256 RFC 4231 case 2");

    printf("libcorecrypto_smoke: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
