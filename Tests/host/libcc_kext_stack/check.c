/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * How much stack each RSA operation uses, for each size of key (ADR-646). An
 * operation runs on a stack of its own that was filled with a pattern, and the
 * lowest byte that is another one afterwards tells how far it went. A bound that
 * a change goes above fails, and the numbers are printed for the bound to follow
 * when they fall.
 */

#include <corecrypto/ccrng.h>
#include <corecrypto/ccrsa_priv.h>
#include <corecrypto/ccsha.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

#include "../libcc_kext_pad_openssl/rejected.h"
#include "../libcc_kext_rsa_openssl/keys.h"

#define STACK (1u << 20)
#define PATTERN 0xa5
#define MOST 1024

static int passed;
static int failed;

static void check(bool good, const char *what)
{
    if (good) {
        passed++;
    }
    else {
        failed++;
        fprintf(stderr, "failed: %s\n", what);
    }
}

static struct ccrng_state *rng;
static ccrsa_full_ctx_t fk;
static size_t bits;
static size_t k;
static uint8_t digest[32] = "a digest";
static uint8_t p1_sig[MOST], pss_sig[MOST], p1_block[MOST], oaep_block[MOST];
static uint8_t file[6 * MOST];
static size_t file_len;
static int status;

static void nothing(void)
{
    status = 0;
}

static void sign_pkcs1(void)
{
    size_t len = MOST;

    status = ccrsa_sign_pkcs1v15(fk, CC_DIGEST_OID_SHA256, 32, digest, &len, p1_sig);
}

static void verify_pkcs1(void)
{
    status = ccrsa_verify_pkcs1v15_digest(ccrsa_ctx_public(fk), CC_DIGEST_OID_SHA256, 32, digest, k,
                                          p1_sig, NULL) != CCERR_VALID_SIGNATURE;
}

static void sign_pss(void)
{
    const struct ccdigest_info *di = ccsha256_di();
    size_t len = MOST;

    status = ccrsa_sign_pss(fk, di, di, 32, rng, 32, digest, &len, pss_sig);
}

static void verify_pss(void)
{
    const struct ccdigest_info *di = ccsha256_di();

    status = ccrsa_verify_pss_digest(ccrsa_ctx_public(fk), di, di, 32, digest, k, pss_sig, 32,
                                     NULL) != CCERR_VALID_SIGNATURE;
}

static void encrypt_pkcs1(void)
{
    size_t len = MOST;

    status = ccrsa_encrypt_eme_pkcs1v15(ccrsa_ctx_public(fk), rng, &len, p1_block, 32, digest);
}

static void decrypt_pkcs1(void)
{
    static uint8_t out[MOST];
    size_t len = MOST;

    status = ccrsa_decrypt_eme_pkcs1v15(fk, &len, out, k, p1_block) != 0 || len != 32;
}

/* A block that is no message takes the way of implicit rejection to its end. */
static void decrypt_rubbish(void)
{
    static uint8_t out[MOST];
    static cc_unit block[MOST / sizeof(cc_unit)];
    size_t len = MOST;

    status = ccrsa_eme_pkcs1v15_decode_safe(fk, &len, out, k, block);
}

static void encrypt_oaep(void)
{
    size_t len = MOST;

    status = ccrsa_encrypt_oaep(ccrsa_ctx_public(fk), ccsha256_di(), rng, &len, oaep_block, 32,
                                digest, 0, NULL);
}

static void decrypt_oaep(void)
{
    static uint8_t out[MOST];
    size_t len = MOST;

    status =
        ccrsa_decrypt_oaep(fk, ccsha256_di(), &len, out, k, oaep_block, 0, NULL) != 0 || len != 32;
}

static void export_priv(void)
{
    file_len = ccrsa_export_priv_size(fk);
    status = ccrsa_export_priv(fk, file_len, file);
}

static void import_priv(void)
{
    static cc_unit room[16 * MOST / sizeof(cc_unit)];
    ccrsa_full_ctx_t back = (ccrsa_full_ctx_t)room;

    ccrsa_ctx_n(back) = ccn_nof(bits);
    status = ccrsa_import_priv(back, file_len, file);
}

static void recover(void)
{
    static cc_unit room[16 * MOST / sizeof(cc_unit)];
    static uint8_t m[MOST], d[MOST];
    static const uint8_t f4[] = {1, 0, 1};
    ccrsa_full_ctx_t back = (ccrsa_full_ctx_t)room;
    const cc_size n = ccn_nof(bits);

    ccn_write_uint_padded(n, ccrsa_ctx_m(fk), k, m);
    ccn_write_uint_padded(n, ccrsa_ctx_d(fk), k, d);
    ccrsa_ctx_n(back) = n;
    status = ccrsa_recover_priv(back, k, m, 3, f4, k, d, rng);
}

static void generate(void)
{
    static cc_unit room[16 * MOST / sizeof(cc_unit)];
    static const uint8_t f4[] = {1, 0, 1};
    ccrsa_full_ctx_t made = (ccrsa_full_ctx_t)room;

    ccrsa_ctx_n(made) = ccn_nof(bits);
    status = ccrsa_generate_fips186_key(bits, made, 3, f4, rng, rng);
}

/* The number of bytes of its stack that `operation` wrote to. */
static size_t stack_of(void (*operation)(void))
{
    static ucontext_t here, there;
    uint8_t *stack = malloc(STACK);
    size_t low = 0;

    if (stack == NULL || getcontext(&there) != 0) {
        abort();
    }
    memset(stack, PATTERN, STACK);
    there.uc_stack.ss_sp = stack;
    there.uc_stack.ss_size = STACK;
    there.uc_link = &here;
    makecontext(&there, operation, 0);
    if (swapcontext(&here, &there) != 0) {
        abort();
    }
    while (low < STACK && stack[low] == PATTERN) {
        low++;
    }
    free(stack);
    return STACK - low;
}

struct operation {
    const char *name;
    void (*run)(void);
};

static const struct operation publics[] = {
    {"verify PKCS #1 v1.5", verify_pkcs1},
    {"verify PSS", verify_pss},
    {"encrypt PKCS #1 v1.5", encrypt_pkcs1},
    {"encrypt OAEP", encrypt_oaep},
};
static const struct operation privates[] = {
    {"sign PKCS #1 v1.5", sign_pkcs1},
    {"sign PSS", sign_pss},
    {"decrypt PKCS #1 v1.5", decrypt_pkcs1},
    {"decrypt rubbish", decrypt_rubbish},
    {"decrypt OAEP", decrypt_oaep},
    {"export", export_priv},
    {"import", import_priv},
};

static const struct operation rares[] = {
    {"recover from n, e, d", recover},
    {"generate", generate},
};

/* The bytes of stack that a size may cost, about a tenth above what clang and gcc
   use at -O2. Neither making nor recovering a key happens on a small stack. */
static const struct bound {
    size_t bits;
    size_t publics;
    size_t privates;
    size_t rare;
} bounds[] = {
    {1024, 2048, 4608, 9728},
    {2048, 3072, 8192, 16384},
    {4097, 5376, 14336, 30720},
    {8192, 9728, 27648, 57344},
};

static void measure(const struct operation *operations, size_t count, size_t most, size_t least)
{
    for (size_t i = 0; i < count; i++) {
        const size_t used = stack_of(operations[i].run) - least;
        char what[80];

        snprintf(what, sizeof(what), "%s, %zu bits", operations[i].name, bits);
        check(status == 0, what);
        printf("%6zu  %s\n", used, what);
        if (used > most) {
            fprintf(stderr, "above %zu: ", most);
        }
        check(used <= most, what);
    }
}

int main(void)
{
    static const uint8_t seed[48] = "the seed of this test";
    static const uint8_t f4[] = {1, 0, 1};
    size_t least;

    check(ccrng_seed(sizeof(seed), seed, 0, NULL, 0, NULL) == 0, "the generator takes a seed");
    rng = ccrng_get();
    least = stack_of(nothing);
    for (size_t i = 0; i < sizeof(bounds) / sizeof(bounds[0]); i++) {
        const uint8_t *p = i == 0 ? p_1024 : i == 1 ? p_2048 : i == 2 ? p_4097 : p_8192;
        const uint8_t *q = i == 0 ? q_1024 : i == 1 ? q_2048 : i == 2 ? q_4097 : q_8192;
        const size_t p_len = i == 2 ? sizeof(p_4097) : bounds[i].bits / 16;
        const size_t q_len = i == 2 ? sizeof(q_4097) : bounds[i].bits / 16;

        bits = bounds[i].bits;
        k = (bits + 7) / 8;
        fk = malloc(ccrsa_full_ctx_size(ccn_sizeof(bits)));
        if (fk == NULL) {
            abort();
        }
        ccrsa_ctx_n(fk) = ccn_nof(bits);
        check(ccrsa_make_priv(fk, 3, f4, p_len, p, q_len, q) == 0, "the key");
        /* What is read is made first. */
        sign_pkcs1();
        sign_pss();
        encrypt_pkcs1();
        encrypt_oaep();
        export_priv();
        measure(privates, sizeof(privates) / sizeof(privates[0]), bounds[i].privates, least);
        measure(publics, sizeof(publics) / sizeof(publics[0]), bounds[i].publics, least);
        /* Making a long key takes a while, and the same buffers as a short one. */
        measure(rares, bits <= 2048 ? 2 : 1, bounds[i].rare, least);
        free(fk);
    }
    printf("libcc_kext_stack: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
