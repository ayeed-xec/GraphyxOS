/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Tests for the M8 dispatch layer in src/table/cryptodispatch.c and
 * src/table/random.c.
 *
 * Digests are checked against their FIPS/RFC one-shot vectors of "abc" through
 * both crypto_digest() and the init/update/final stream. HMAC is checked against
 * RFC 4231 test case 2 (and RFC 2202 case 2 for MD5) through the streaming and
 * one-shot paths, and verify accepts the good tag and rejects a flipped one.
 * Every unknown-algorithm path is exercised. The DRBG side seeds the singleton
 * with a fixed 32-byte entropy input and compares the first 64 bytes against an
 * independent SP 800-90A HMAC_DRBG/SHA-256 stream.
 *
 * The bindings table assigns every entry point to the register_crypto.h field
 * typedef, so a signature drift is a compile error even on a host build.
 */

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccrand.h>
#include <corecrypto/ccsha.h>
#include <corecrypto/cryptodispatch.h>

static int passed;
static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (cond) {                                                                                \
            passed++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static const struct table_bindings {
    crypto_digest_ctx_size_fn_t digest_ctx_size;
    crypto_digest_init_fn_t digest_init;
    crypto_digest_update_fn_t digest_update;
    crypto_digest_final_fn_t digest_final;
    crypto_digest_fn_t digest;
    crypto_hmac_ctx_size_fn_t hmac_ctx_size;
    crypto_hmac_di_size_fn_t hmac_di_size;
    crypto_hmac_init_fn_t hmac_init;
    crypto_hmac_update_fn_t hmac_update;
    crypto_hmac_final_generate_fn_t hmac_final;
    crypto_hmac_final_verify_fn_t hmac_final_verify;
    crypto_hmac_generate_fn_t hmac_oneshot;
    crypto_hmac_verify_fn_t hmac_verify;
    crypto_random_generate_fn_t random_generate;
    crypto_random_uniform_fn_t random_uniform;
    crypto_random_kmem_ctx_size_fn_t random_kmem_ctx_size;
    crypto_random_kmem_init_fn_t random_kmem_init;
    ccrng_fn_t ccrng;
} bindings = {
    .digest_ctx_size = crypto_digest_ctx_size,
    .digest_init = crypto_digest_init,
    .digest_update = crypto_digest_update,
    .digest_final = crypto_digest_final,
    .digest = crypto_digest,
    .hmac_ctx_size = crypto_hmac_ctx_size,
    .hmac_di_size = crypto_hmac_di_size,
    .hmac_init = crypto_hmac_init,
    .hmac_update = crypto_hmac_update,
    .hmac_final = crypto_hmac_final,
    .hmac_final_verify = crypto_hmac_final_verify,
    .hmac_oneshot = crypto_hmac_oneshot,
    .hmac_verify = crypto_hmac_verify,
    .random_generate = random_generate,
    .random_uniform = random_uniform,
    .random_kmem_ctx_size = random_kmem_ctx_size,
    .random_kmem_init = random_kmem_init,
    .ccrng = ccrng,
};

static unsigned hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return (unsigned)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return (unsigned)(c - 'a') + 10U;
    }
    if (c >= 'A' && c <= 'F') {
        return (unsigned)(c - 'A') + 10U;
    }
    return 0;
}

static int bytes_eq_hex(const void *buf, size_t len, const char *hex)
{
    const unsigned char *b = buf;
    size_t i;

    for (i = 0; i < len; i++) {
        unsigned hi = hexval(hex[2 * i]);
        unsigned lo = hexval(hex[2 * i + 1]);

        if (b[i] != (unsigned char)((hi << 4) | lo)) {
            return 0;
        }
    }
    return hex[2 * len] == '\0';
}

static int all_zero(const void *buf, size_t len)
{
    const unsigned char *b = buf;
    size_t i;

    for (i = 0; i < len; i++) {
        if (b[i] != 0) {
            return 0;
        }
    }
    return 1;
}

static unsigned char dctx[CCK_MAX_CTX] CC_ALIGNED(8);
static unsigned char hctx[CCK_MAX_HMAC_CTX] CC_ALIGNED(8);
static unsigned char rngctx[CRYPTO_RANDOM_MAX_CTX_SIZE] CC_ALIGNED(8);

/* True when `fn` ends its process through cc_abort(). */
static int stops(void (*fn)(void))
{
    const pid_t pid = fork();
    int status = 0;

    if (pid < 0) {
        abort();
    }
    if (pid == 0) {
        fclose(stderr);
        fn();
        _exit(0);
    }
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

static void init_unseeded(void)
{
    random_kmem_init(rngctx);
}

static const struct kat {
    crypto_digest_alg_t alg;
    const char *name;
    const char *digest_abc;
    const char *hmac_case2;
} kats[] = {
    {CRYPTO_DIGEST_ALG_MD5, "md5", "900150983cd24fb0d6963f7d28e17f72",
     "750c783e6ab0b503eaa86e310a5db738"},
    {CRYPTO_DIGEST_ALG_SHA1, "sha1", "a9993e364706816aba3e25717850c26c9cd0d89d",
     "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"},
    {CRYPTO_DIGEST_ALG_SHA256, "sha256",
     "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
     "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"},
    {CRYPTO_DIGEST_ALG_SHA384, "sha384",
     "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed"
     "8086072ba1e7cc2358baeca134c825a7",
     "af45d2e376484031617f78d2b58a6b1b9c7ef464f5a01b47e42ec3736322445e"
     "8e2240ca5e69e2c78b3239ecfab21649"},
    {CRYPTO_DIGEST_ALG_SHA512, "sha512",
     "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
     "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
     "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea250554"
     "9758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737"},
};

static void test_digests(void)
{
    static const char *const abc = "abc";
    size_t i;

    for (i = 0; i < sizeof(kats) / sizeof(kats[0]); i++) {
        const struct kat *k = &kats[i];
        const struct ccdigest_info *di;
        size_t ctx_size = crypto_digest_ctx_size(k->alg);
        unsigned char out[CCK_MAX_STATE];

        switch (k->alg) {
        case CRYPTO_DIGEST_ALG_MD5:
            di = ccmd5_di();
            break;
        case CRYPTO_DIGEST_ALG_SHA1:
            di = ccsha1_di();
            break;
        case CRYPTO_DIGEST_ALG_SHA256:
            di = ccsha256_di();
            break;
        case CRYPTO_DIGEST_ALG_SHA384:
            di = ccsha384_di();
            break;
        default:
            di = ccsha512_di();
            break;
        }

        CHECK(ctx_size == ccdigest_di_size(di));
        CHECK(ctx_size <= sizeof(dctx));

        /* One-shot. */
        memset(out, 0, sizeof(out));
        crypto_digest(k->alg, abc, 3, out, sizeof(out));
        CHECK(bytes_eq_hex(out, di->output_size, k->digest_abc));

        /* Stream, split across two updates. */
        memset(out, 0, sizeof(out));
        crypto_digest_init(k->alg, dctx, ctx_size);
        crypto_digest_update(k->alg, dctx, ctx_size, abc, 1);
        crypto_digest_update(k->alg, dctx, ctx_size, abc + 1, 2);
        crypto_digest_final(k->alg, dctx, ctx_size, out, sizeof(out));
        CHECK(bytes_eq_hex(out, di->output_size, k->digest_abc));
    }
}

static void test_hmacs(void)
{
    static const char *const key = "Jefe";
    static const char *const data = "what do ya want for nothing?";
    size_t i;

    for (i = 0; i < sizeof(kats) / sizeof(kats[0]); i++) {
        const struct kat *k = &kats[i];
        const struct ccdigest_info *di;
        size_t ctx_size = crypto_hmac_ctx_size(k->alg);
        unsigned char tag[CCK_MAX_STATE];
        unsigned char bad[CCK_MAX_STATE];
        unsigned char out[CCK_MAX_STATE];

        switch (k->alg) {
        case CRYPTO_DIGEST_ALG_MD5:
            di = ccmd5_di();
            break;
        case CRYPTO_DIGEST_ALG_SHA1:
            di = ccsha1_di();
            break;
        case CRYPTO_DIGEST_ALG_SHA256:
            di = ccsha256_di();
            break;
        case CRYPTO_DIGEST_ALG_SHA384:
            di = ccsha384_di();
            break;
        default:
            di = ccsha512_di();
            break;
        }

        CHECK(ctx_size == cchmac_di_size(di));
        CHECK(crypto_hmac_di_size(k->alg) == ctx_size);
        CHECK(ctx_size <= sizeof(hctx));

        /* One-shot RFC 4231 case 2 (RFC 2202 for MD5). */
        memset(tag, 0, sizeof(tag));
        crypto_hmac_oneshot(k->alg, key, 4, data, strlen(data), tag, sizeof(tag));
        CHECK(bytes_eq_hex(tag, di->output_size, k->hmac_case2));
        CHECK(crypto_hmac_verify(k->alg, key, 4, data, strlen(data), tag, di->output_size));

        /* Streaming path agrees. */
        memset(out, 0, sizeof(out));
        crypto_hmac_init(k->alg, hctx, ctx_size, key, 4);
        crypto_hmac_update(k->alg, hctx, ctx_size, data, 10);
        crypto_hmac_update(k->alg, hctx, ctx_size, data + 10, strlen(data) - 10);
        crypto_hmac_final(k->alg, hctx, ctx_size, out, sizeof(out));
        CHECK(bytes_eq_hex(out, di->output_size, k->hmac_case2));

        /* final_verify accepts the good tag. */
        crypto_hmac_init(k->alg, hctx, ctx_size, key, 4);
        crypto_hmac_update(k->alg, hctx, ctx_size, data, strlen(data));
        CHECK(crypto_hmac_final_verify(k->alg, hctx, ctx_size, tag, di->output_size));

        /* ... and rejects a flipped tag, or one of the wrong length. */
        memcpy(bad, tag, di->output_size);
        bad[0] = (unsigned char)(bad[0] ^ 0x01);
        CHECK(!crypto_hmac_verify(k->alg, key, 4, data, strlen(data), bad, di->output_size));
        crypto_hmac_init(k->alg, hctx, ctx_size, key, 4);
        crypto_hmac_update(k->alg, hctx, ctx_size, data, strlen(data));
        CHECK(!crypto_hmac_final_verify(k->alg, hctx, ctx_size, bad, di->output_size));
        CHECK(!crypto_hmac_verify(k->alg, key, 4, data, strlen(data), tag, di->output_size - 1));
    }
}

/*
 * The dispatch wrappers must refuse NULL data, or a NULL key of non-zero size,
 * instead of handing them to HMAC or the digest. Each refusal is checked by
 * what the surrounding stream produces: a refused update leaves the digest as
 * if the call had not happened, and a refused one-shot leaves the output alone.
 */
static void test_null_arguments(void)
{
    const crypto_digest_alg_t alg = CRYPTO_DIGEST_ALG_SHA256;
    const struct ccdigest_info *di = ccsha256_di();
    static const char key[] = "Jefe";
    static const char data[] = "what do ya want for nothing?";
    unsigned char want[CCK_MAX_STATE];
    unsigned char got[CCK_MAX_STATE];
    unsigned char tag[CCK_MAX_STATE];
    size_t ctx_size = crypto_hmac_ctx_size(alg);
    size_t digest_ctx_size = crypto_digest_ctx_size(alg);

    /* Reference: SHA-256("abc"), with a refused update before the real one. */
    crypto_digest(alg, "abc", 3, want, sizeof(want));
    crypto_digest_init(alg, dctx, digest_ctx_size);
    crypto_digest_update(alg, dctx, digest_ctx_size, NULL, 1);
    crypto_digest_update(alg, dctx, digest_ctx_size, "abc", 3);
    crypto_digest_final(alg, dctx, digest_ctx_size, got, sizeof(got));
    CHECK(memcmp(got, want, di->output_size) == 0);

    /* A refused one-shot leaves the output untouched. */
    memset(got, 0xAA, sizeof(got));
    crypto_digest(alg, NULL, 1, got, sizeof(got));
    CHECK(got[0] == 0xAA);

    /* HMAC("Jefe", data) is the reference; a NULL key or data is refused. */
    crypto_hmac_oneshot(alg, key, 4, data, strlen(data), want, sizeof(want));
    memset(tag, 0xAA, sizeof(tag));
    crypto_hmac_oneshot(alg, NULL, 4, data, strlen(data), tag, sizeof(tag));
    CHECK(tag[0] == 0xAA);
    memset(tag, 0xAA, sizeof(tag));
    crypto_hmac_oneshot(alg, key, 4, NULL, 1, tag, sizeof(tag));
    CHECK(tag[0] == 0xAA);

    /* A refused init or update leaves the stream as if it had not happened. */
    crypto_hmac_init(alg, hctx, ctx_size, NULL, 4);
    crypto_hmac_init(alg, hctx, ctx_size, key, 4);
    crypto_hmac_update(alg, hctx, ctx_size, NULL, 1);
    crypto_hmac_update(alg, hctx, ctx_size, data, strlen(data));
    crypto_hmac_final(alg, hctx, ctx_size, got, sizeof(got));
    CHECK(memcmp(got, want, di->output_size) == 0);

    /* Verify refuses a NULL key, NULL data, a NULL tag, and still accepts it. */
    crypto_hmac_init(alg, hctx, ctx_size, key, 4);
    crypto_hmac_update(alg, hctx, ctx_size, data, strlen(data));
    crypto_hmac_final(alg, hctx, ctx_size, want, sizeof(want));
    CHECK(!crypto_hmac_verify(alg, NULL, 4, data, strlen(data), want, di->output_size));
    CHECK(!crypto_hmac_verify(alg, key, 4, NULL, 1, want, di->output_size));
    CHECK(!crypto_hmac_verify(alg, key, 4, data, strlen(data), NULL, di->output_size));
    CHECK(crypto_hmac_verify(alg, key, 4, data, strlen(data), want, di->output_size));
    crypto_hmac_init(alg, hctx, ctx_size, key, 4);
    crypto_hmac_update(alg, hctx, ctx_size, data, strlen(data));
    CHECK(!crypto_hmac_final_verify(alg, hctx, ctx_size, NULL, di->output_size));
}

static void test_unknown_alg(void)
{
    crypto_digest_alg_t unknown = (crypto_digest_alg_t)99;
    unsigned char out[CCK_MAX_STATE];
    unsigned char tag[CCK_MAX_STATE];
    static const char key[] = "Jefe";

    CHECK(crypto_digest_ctx_size(CRYPTO_DIGEST_ALG_NONE) == (size_t)-1);
    CHECK(crypto_digest_ctx_size(unknown) == (size_t)-1);
    CHECK(crypto_hmac_ctx_size(CRYPTO_DIGEST_ALG_NONE) == (size_t)-1);
    CHECK(crypto_hmac_ctx_size(unknown) == (size_t)-1);
    CHECK(crypto_hmac_di_size(unknown) == (size_t)-1);

    memset(out, 0xAA, sizeof(out));
    crypto_digest(unknown, "abc", 3, out, sizeof(out));
    CHECK(out[0] == 0xAA && out[sizeof(out) - 1] == 0xAA);

    memset(tag, 0xAA, sizeof(tag));
    crypto_hmac_oneshot(unknown, key, 4, "abc", 3, tag, sizeof(tag));
    CHECK(tag[0] == 0xAA);
    CHECK(!crypto_hmac_verify(unknown, key, 4, "abc", 3, tag, sizeof(tag)));

    /* These must be safe no-ops, not asserts. */
    crypto_digest_init(unknown, dctx, sizeof(dctx));
    crypto_digest_update(unknown, dctx, sizeof(dctx), "abc", 3);
    crypto_digest_final(unknown, dctx, sizeof(dctx), out, sizeof(out));
    crypto_hmac_init(unknown, hctx, sizeof(hctx), key, 4);
    crypto_hmac_update(unknown, hctx, sizeof(hctx), "abc", 3);
    crypto_hmac_final(unknown, hctx, sizeof(hctx), tag, sizeof(tag));
    CHECK(!crypto_hmac_final_verify(unknown, hctx, sizeof(hctx), tag, sizeof(tag)));
}

static void test_mode_sizes(void)
{
    /* `size` is the context bytes a caller must declare, not the vtable's
     * size: every `*_ctx_decl` allocates exactly this many bytes. Getting it
     * from the vtable type under-allocated every mode context. */
    CHECK(ccaes_ecb_encrypt_mode()->size >= sizeof(struct ccaes_key));
    CHECK(ccaes_ecb_decrypt_mode()->size >= sizeof(struct ccaes_key));
    CHECK(ccaes_cbc_encrypt_mode()->size >= sizeof(struct ccaes_key));
    CHECK(ccaes_cbc_decrypt_mode()->size >= sizeof(struct ccaes_key));
    CHECK(ccaes_ctr_crypt_mode()->size >= sizeof(struct ccaes_ctr_ctx));
    CHECK(ccaes_gcm_encrypt_mode()->size >= sizeof(struct ccgcm_ctx));
    CHECK(ccaes_gcm_decrypt_mode()->size >= sizeof(struct ccgcm_ctx));
    CHECK(ccchacha20poly1305_encrypt_mode()->size >= sizeof(struct ccchacha20poly1305_ctx));
}

static void test_drbg(void)
{
    static const char expected[] =
        "5feb6d50cb2c15cd47d45dfef62657f24518b1daa2df3e9db1c8efe2e6bf280f"
        "868d959b0061bd39c5b7be3feebda3dd9e50f8a9adb20c1e13f99212f038518c";
    unsigned char entropy[32];
    unsigned char out[64];
    unsigned char first[32];
    unsigned char second[32];
    struct ccrng_state *rng;
    uint64_t u1;
    uint64_t u2;
    int error = 123;
    size_t i;

    /* Nothing is seeded yet: the failure path must report, not assert. */
    rng = ccrng(&error);
    CHECK(rng == NULL);
    CHECK(error == -1);

    /* Without a seed no KMEM context is made: zeros would pass for random. */
    CHECK(stops(init_unseeded));

    CHECK(random_kmem_ctx_size() > 0);
    CHECK(random_kmem_ctx_size() <= CRYPTO_RANDOM_MAX_CTX_SIZE);

    for (i = 0; i < sizeof(entropy); i++) {
        entropy[i] = (unsigned char)i;
    }

    /* Fixed seed -> the SP 800-90A CTR_DRBG/AES-256 (with df) stream computed
     * independently (Python, over the openssl AES oracle) from entropy 00..1f. */
    CHECK(ccrng_seed(sizeof(entropy), entropy, 0, NULL, 0, NULL) == 0);
    error = 123;
    rng = ccrng(&error);
    CHECK(rng != NULL);
    CHECK(error == 0);
    memset(out, 0, sizeof(out));
    CHECK(ccrng_generate(rng, sizeof(out), out) == 0);
    CHECK(bytes_eq_hex(out, sizeof(out), expected));

    /* Re-seeding with the same input reproduces the stream. */
    CHECK(ccrng_seed(sizeof(entropy), entropy, 0, NULL, 0, NULL) == 0);
    rng = ccrng(&error);
    CHECK(rng != NULL);
    memset(out, 0, sizeof(out));
    CHECK(ccrng_generate(rng, sizeof(out), out) == 0);
    CHECK(bytes_eq_hex(out, sizeof(out), expected));

    /* A KMEM context seeded from a fixed system state is deterministic. */
    CHECK(ccrng_seed(sizeof(entropy), entropy, 0, NULL, 0, NULL) == 0);
    random_kmem_init(rngctx);
    memset(first, 0, sizeof(first));
    random_generate(rngctx, first, sizeof(first));
    CHECK(!all_zero(first, sizeof(first)));
    random_uniform(rngctx, 1000, &u1);
    CHECK(u1 < 1000);

    CHECK(ccrng_seed(sizeof(entropy), entropy, 0, NULL, 0, NULL) == 0);
    random_kmem_init(rngctx);
    memset(second, 0, sizeof(second));
    random_generate(rngctx, second, sizeof(second));
    random_uniform(rngctx, 1000, &u2);
    CHECK(u1 == u2);
    CHECK(memcmp(first, second, sizeof(first)) == 0);

    /* Bound 0 and 1 are the documented zero case. */
    random_uniform(rngctx, 0, &u1);
    CHECK(u1 == 0);
    random_uniform(rngctx, 1, &u1);
    CHECK(u1 == 0);
}

int main(void)
{
    CHECK(bindings.digest_ctx_size == crypto_digest_ctx_size);
    CHECK(bindings.digest_init == crypto_digest_init);
    CHECK(bindings.digest_update == crypto_digest_update);
    CHECK(bindings.digest_final == crypto_digest_final);
    CHECK(bindings.digest == crypto_digest);
    CHECK(bindings.hmac_ctx_size == crypto_hmac_ctx_size);
    CHECK(bindings.hmac_di_size == crypto_hmac_di_size);
    CHECK(bindings.hmac_init == crypto_hmac_init);
    CHECK(bindings.hmac_update == crypto_hmac_update);
    CHECK(bindings.hmac_final == crypto_hmac_final);
    CHECK(bindings.hmac_final_verify == crypto_hmac_final_verify);
    CHECK(bindings.hmac_oneshot == crypto_hmac_oneshot);
    CHECK(bindings.hmac_verify == crypto_hmac_verify);
    CHECK(bindings.random_generate == random_generate);
    CHECK(bindings.random_uniform == random_uniform);
    CHECK(bindings.random_kmem_ctx_size == random_kmem_ctx_size);
    CHECK(bindings.random_kmem_init == random_kmem_init);
    CHECK(bindings.ccrng == ccrng);

    test_mode_sizes();
    test_digests();
    test_hmacs();
    test_null_arguments();
    test_unknown_alg();
    test_drbg();

    printf("libcc_kext_dispatch: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
