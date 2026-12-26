/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Prints what OpenSSL's CTR-DRBG draws from the seed check.c fixes: entropy
 * 00..2f, nonce 30..3f and the library's personalization string. */

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/params.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    unsigned char seed[64];
    unsigned char out[512];
    unsigned int strength = 256;
    int derive = 1;
    size_t longest = 1 << 16;
    char cipher[] = "AES-256-CTR";
    static const unsigned char personalization[] = "GRAPHYX user rng";
    EVP_RAND *test = EVP_RAND_fetch(NULL, "TEST-RAND", NULL);
    EVP_RAND_CTX *source = EVP_RAND_CTX_new(test, NULL);
    EVP_RAND *ctr = EVP_RAND_fetch(NULL, "CTR-DRBG", NULL);
    EVP_RAND_CTX *drbg = EVP_RAND_CTX_new(ctr, source);

    for (size_t i = 0; i < sizeof(seed); i++) {
        seed[i] = (unsigned char)i;
    }
    OSSL_PARAM source_params[] = {
        OSSL_PARAM_construct_octet_string(OSSL_RAND_PARAM_TEST_ENTROPY, seed, 48),
        OSSL_PARAM_construct_octet_string(OSSL_RAND_PARAM_TEST_NONCE, seed + 48, 16),
        OSSL_PARAM_construct_uint(OSSL_RAND_PARAM_STRENGTH, &strength),
        OSSL_PARAM_construct_size_t(OSSL_RAND_PARAM_MAX_REQUEST, &longest),
        OSSL_PARAM_construct_end(),
    };
    OSSL_PARAM drbg_params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_DRBG_PARAM_CIPHER, cipher, 0),
        OSSL_PARAM_construct_int(OSSL_DRBG_PARAM_USE_DF, &derive),
        OSSL_PARAM_construct_end(),
    };
    if (!EVP_RAND_CTX_set_params(source, source_params) ||
        !EVP_RAND_instantiate(source, 256, 0, NULL, 0, NULL) ||
        !EVP_RAND_CTX_set_params(drbg, drbg_params) ||
        !EVP_RAND_instantiate(drbg, 256, 0, personalization, sizeof(personalization) - 1, NULL) ||
        !EVP_RAND_generate(drbg, out, sizeof(out), 256, 0, NULL, 0)) {
        return 1;
    }
    for (int i = 0; i < 64; i++) {
        printf("%02x", out[i]);
    }
    printf("\n");
    return 0;
}
