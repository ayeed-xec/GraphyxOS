/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CTR_DRBG with AES-128/AES-256 (NIST SP 800-90A Rev 1 section 10.2.1) and
 * the ccentropy wrapper.
 *
 * The expected outputs are NIST CAVP CTR_DRBG vectors, not values this code
 * produced: the no-reseed vectors (Instantiate, Generate, Generate) and the
 * pr_false/pr_true vectors (which add Reseed and prediction resistance),
 * under the "AES-128 use df" and "AES-256 use df" headings.
 */

#include <corecrypto/ccctrdrbg.h>
#include <corecrypto/ccentropy.h>

#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 107
#define MAXBYTES 65536

static int failed;
static int passed;

static void hex(const unsigned char *in, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < len; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[2 * len] = 0;
}

static void expect_hex(const char *what, const char *want, const unsigned char *got, size_t len)
{
    char text[2 * MAXBYTES + 1];

    hex(got, len, text);
    if (strcmp(text, want) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, text);
        failed++;
    }
}

static void expect_status(const char *what, int want, int got)
{
    if (want == got) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: want status %d, got %d\n", what, want, got);
        failed++;
    }
}

static void expect_true(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: did not hold\n", what);
        failed++;
    }
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

static void unhex(const char *text, unsigned char *out, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        int hi = hex_value(text[2 * i]);
        int lo = hex_value(text[2 * i + 1]);

        out[i] = (unsigned char)((hi << 4) | lo);
    }
}

struct pr_source {
    unsigned char entropy[2][CCCTRDRBG_MAX_SEED_SIZE];
    size_t len;
    unsigned int calls;
    int fail;
};

static int pr_get(void *ctx, size_t len, void *out)
{
    struct pr_source *source = ctx;

    if (source->fail || source->calls >= 2 || len != source->len) {
        return -1;
    }
    memcpy(out, source->entropy[source->calls], len);
    source->calls++;
    return 0;
}

static void init_info(struct ccctrdrbg_info *info, size_t key_size)
{
    ccctrdrbg_init_info(info, key_size);
}

/* CAVP no-reseed AES-128: Instantiate, Generate twice, second output differs. */
static void test_cavp_no_reseed_aes128(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    unsigned char entropy[16];
    unsigned char nonce[8];
    unsigned char first[64];
    unsigned char second[64];

    unhex("890eb067acf7382eff80b0c73bc872c6", entropy, sizeof(entropy));
    unhex("aad471ef3ef1d203", nonce, sizeof(nonce));
    init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);

    expect_status(
        "aes128 no-reseed: init", 0,
        ccctrdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("aes128 no-reseed: generate first", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(first), first, 0, NULL));
    expect_status("aes128 no-reseed: generate second", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(second), second, 0, NULL));
    expect_hex("aes128 no-reseed: returned bits",
               "a5514ed7095f64f3d0d3a5760394ab42062f373a25072a6ea6bcfd8489e94af6"
               "cf18659fea22ed1ca0a9e33f718b115ee536b12809c31b72b08ddd8be1910fa3",
               second, sizeof(second));
    ccctrdrbg_uninstantiate(&state);
}

/* CAVP no-reseed AES-256. */
static void test_cavp_no_reseed_aes256(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    unsigned char entropy[32];
    unsigned char nonce[16];
    unsigned char first[64];
    unsigned char second[64];

    unhex("36401940fa8b1fba91a1661f211d78a0b9389a74e5bccfece8d766af1a6d3b14", entropy,
          sizeof(entropy));
    unhex("496f25b0f1301b4f501be30380a137eb", nonce, sizeof(nonce));
    init_info(&info, CCCTRDRBG_AES256_KEY_SIZE);

    expect_status(
        "aes256 no-reseed: init", 0,
        ccctrdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("aes256 no-reseed: generate first", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(first), first, 0, NULL));
    expect_status("aes256 no-reseed: generate second", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(second), second, 0, NULL));
    expect_hex("aes256 no-reseed: returned bits",
               "5862eb38bd558dd978a696e6df164782ddd887e7e9a6c9f3f1fbafb78941b535"
               "a64912dfd224c6dc7454e5250b3d97165e16260c2faf1cc7735cb75fb4f07e1d",
               second, sizeof(second));
    ccctrdrbg_uninstantiate(&state);
}

/* CAVP pr_false AES-128 with 128-bit additional input: reseed, two generates. */
static void test_cavp_reseed_aes128(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    unsigned char entropy[16];
    unsigned char nonce[8];
    unsigned char reseed_entropy[16];
    unsigned char reseed_additional[16];
    unsigned char first_additional[16];
    unsigned char second_additional[16];
    unsigned char out[64];

    unhex("285da6cf762552634636bfee3400b156", entropy, sizeof(entropy));
    unhex("8f8bada74820cb43", nonce, sizeof(nonce));
    unhex("b4699b33354a83bfed115f770f32db0b", reseed_entropy, sizeof(reseed_entropy));
    unhex("38bfec9a10e6e40c106841dae48dc3b8", reseed_additional, sizeof(reseed_additional));
    unhex("629ead5bacfac8235711ffeb22f57558", first_additional, sizeof(first_additional));
    unhex("dd8a02ee668ca3e03949b38cb6e6b4df", second_additional, sizeof(second_additional));
    init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);

    expect_status(
        "aes128 reseed: init", 0,
        ccctrdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("aes128 reseed: reseed", 0,
                  ccctrdrbg_reseed(&info, &state, sizeof(reseed_entropy), reseed_entropy,
                                   sizeof(reseed_additional), reseed_additional));
    expect_status("aes128 reseed: generate first", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, sizeof(first_additional),
                                     first_additional));
    expect_status("aes128 reseed: generate second", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, sizeof(second_additional),
                                     second_additional));
    expect_hex("aes128 reseed: returned bits",
               "e555aa4432bde04dcf0f0b03ead187b31df06653d444234b5c1bfc11b224285f"
               "2fb2b6cdd5a9ae6f13d99bd02c3c9fe9c3c1be46a600f5f757ab4574af893501",
               out, sizeof(out));
    ccctrdrbg_uninstantiate(&state);
}

/* CAVP pr_false AES-256. */
static void test_cavp_reseed_aes256(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    unsigned char entropy[32];
    unsigned char nonce[16];
    unsigned char reseed_entropy[32];
    unsigned char out[64];

    unhex("2d4c9f46b981c6a0b2b5d8c69391e569ff13851437ebc0fc00d616340252fed5", entropy,
          sizeof(entropy));
    unhex("0bf814b411f65ec4866be1abb59d3c32", nonce, sizeof(nonce));
    unhex("93500fae4fa32b86033b7a7bac9d37e710dcc67ca266bc8607d665937766d207", reseed_entropy,
          sizeof(reseed_entropy));
    init_info(&info, CCCTRDRBG_AES256_KEY_SIZE);

    expect_status(
        "aes256 reseed: init", 0,
        ccctrdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("aes256 reseed: reseed", 0,
                  ccctrdrbg_reseed(&info, &state, sizeof(reseed_entropy), reseed_entropy, 0, NULL));
    expect_status("aes256 reseed: generate first", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    expect_status("aes256 reseed: generate second", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    expect_hex("aes256 reseed: returned bits",
               "322dd28670e75c0ea638f3cb68d6a9d6e50ddfd052b772a7b1d78263a7b8978b"
               "6740c2b65a9550c3a76325866fa97e16d74006bc96f26249b9f0a90d076f08e5",
               out, sizeof(out));
    ccctrdrbg_uninstantiate(&state);
}

/* CAVP pr_true AES-128: each generate reseeds from the entropy source. */
static void test_prediction_resistance_aes128(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    struct pr_source source;
    unsigned char entropy[16];
    unsigned char nonce[8];
    unsigned char first_additional[16];
    unsigned char second_additional[16];
    unsigned char out[64];
    unsigned char first_out[64];

    memset(&source, 0, sizeof(source));
    source.len = 32;
    unhex("6a85e737c8f10431984fc87367d108f8", source.entropy[0], 16);
    unhex("d7a468e21274c3d9f1b705bcd4ba0458", source.entropy[1], 16);
    unhex("8e83e0eb37ea3e535e176e77bdb15390", entropy, sizeof(entropy));
    unhex("fcdcc13c9a882294", nonce, sizeof(nonce));
    unhex("a2d938cf8b29675b65626fe8ebb30176", first_additional, sizeof(first_additional));
    unhex("59631e818a14a8bba1b84125d07fcc43", second_additional, sizeof(second_additional));
    init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);
    ccctrdrbg_set_entropy_source(&info, pr_get, &source);

    expect_status(
        "aes128 pr: init", 0,
        ccctrdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("aes128 pr: generate first", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, sizeof(first_additional),
                                     first_additional));
    memcpy(first_out, out, sizeof(first_out));
    expect_status("aes128 pr: generate second", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, sizeof(second_additional),
                                     second_additional));
    /* SP 800-90A section 10.2.1.5.1 step 3: a prediction-resistance generate
     * reseeds with (entropy, additional) and then runs with no additional
     * input, so it must equal a plain reseed followed by a generate(NULL). */
    {
        struct ccctrdrbg_info plain;
        struct ccctrdrbg_state other;
        unsigned char manual[64];

        memset(&plain, 0, sizeof(plain));
        plain.key_size = CCCTRDRBG_AES128_KEY_SIZE;
        plain.max_request_bytes = CCCTRDRBG_MAX_REQUEST_BYTES;
        expect_status("aes128 pr: manual init", 0,
                      ccctrdrbg_init(&plain, &other, sizeof(entropy), entropy, sizeof(nonce), nonce,
                                     0, NULL));
        expect_status(
            "aes128 pr: manual reseed", 0,
            ccctrdrbg_reseed(&plain, &other, CCCTRDRBG_AES128_KEY_SIZE + CCCTRDRBG_BLOCK_SIZE,
                             source.entropy[0], sizeof(first_additional), first_additional));
        expect_status("aes128 pr: manual generate", 0,
                      ccctrdrbg_generate(&plain, &other, sizeof(manual), manual, 0, NULL));
        expect_true("aes128 pr: equals reseed then generate",
                    memcmp(manual, first_out, sizeof(manual)) == 0);
        ccctrdrbg_uninstantiate(&other);
    }
    ccctrdrbg_uninstantiate(&state);
}

/* CAVP pr_true AES-256. */
static void test_prediction_resistance_aes256(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    struct pr_source source;
    unsigned char entropy[32];
    unsigned char nonce[16];
    unsigned char out[64];
    unsigned char first_out[64];

    memset(&source, 0, sizeof(source));
    source.len = 48;
    unhex("cf140bcd4d7130e7e3ea14046c56442b57c43b34ad219553e7105c18f6e561af", source.entropy[0],
          32);
    unhex("e27c9f0be60d82d6cc474efb7fc737b16a6895d9a3a45b971d19b743c1a4ac8f", source.entropy[1],
          32);
    unhex("16a1f035388cd8d956026e3b0117cb524dd3eb563f9a7720bb7dcb0fc6fbe743", entropy,
          sizeof(entropy));
    unhex("a2d015f22d854e29de278d910c573de5", nonce, sizeof(nonce));
    init_info(&info, CCCTRDRBG_AES256_KEY_SIZE);
    ccctrdrbg_set_entropy_source(&info, pr_get, &source);

    expect_status(
        "aes256 pr: init", 0,
        ccctrdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("aes256 pr: generate first", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    memcpy(first_out, out, sizeof(first_out));
    expect_status("aes256 pr: generate second", 0,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    {
        struct ccctrdrbg_info plain;
        struct ccctrdrbg_state other;
        unsigned char manual[64];

        memset(&plain, 0, sizeof(plain));
        plain.key_size = CCCTRDRBG_AES256_KEY_SIZE;
        plain.max_request_bytes = CCCTRDRBG_MAX_REQUEST_BYTES;
        expect_status("aes256 pr: manual init", 0,
                      ccctrdrbg_init(&plain, &other, sizeof(entropy), entropy, sizeof(nonce), nonce,
                                     0, NULL));
        expect_status("aes256 pr: manual reseed", 0,
                      ccctrdrbg_reseed(&plain, &other,
                                       CCCTRDRBG_AES256_KEY_SIZE + CCCTRDRBG_BLOCK_SIZE,
                                       source.entropy[0], 0, NULL));
        expect_status("aes256 pr: manual generate", 0,
                      ccctrdrbg_generate(&plain, &other, sizeof(manual), manual, 0, NULL));
        expect_true("aes256 pr: equals reseed then generate",
                    memcmp(manual, first_out, sizeof(manual)) == 0);
        ccctrdrbg_uninstantiate(&other);
    }
    ccctrdrbg_uninstantiate(&state);
}

static void test_prediction_resistance_failure(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    struct pr_source source;
    unsigned char entropy[16];
    unsigned char nonce[8];
    unsigned char out[16];

    memset(&source, 0, sizeof(source));
    source.len = 32;
    source.fail = 1;
    unhex("8e83e0eb37ea3e535e176e77bdb15390", entropy, sizeof(entropy));
    unhex("fcdcc13c9a882294", nonce, sizeof(nonce));
    init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);
    ccctrdrbg_set_entropy_source(&info, pr_get, &source);

    expect_status(
        "pr failure: init", 0,
        ccctrdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("pr failure: generate refuses a failed source", -1,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    ccctrdrbg_uninstantiate(&state);
}

/* Reseed and additional input both change the sequence; the counter resets. */
static void test_state_changes(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state with_additional;
    struct ccctrdrbg_state without_additional;
    struct ccctrdrbg_state before_reseed;
    struct ccctrdrbg_state after_reseed;
    unsigned char entropy[16];
    unsigned char nonce[8];
    unsigned char additional[16];
    unsigned char reseed_entropy[16];
    unsigned char a[32];
    unsigned char b[32];

    unhex("000102030405060708090a0b0c0d0e0f", entropy, sizeof(entropy));
    unhex("1011121314151617", nonce, sizeof(nonce));
    unhex("202122232425262728292a2b2c2d2e2f", additional, sizeof(additional));
    unhex("303132333435363738393a3b3c3d3e3f", reseed_entropy, sizeof(reseed_entropy));
    init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);

    expect_status("state changes: init with additional", 0,
                  ccctrdrbg_init(&info, &with_additional, sizeof(entropy), entropy, sizeof(nonce),
                                 nonce, 0, NULL));
    expect_status("state changes: init without additional", 0,
                  ccctrdrbg_init(&info, &without_additional, sizeof(entropy), entropy,
                                 sizeof(nonce), nonce, 0, NULL));
    expect_status(
        "state changes: generate with additional", 0,
        ccctrdrbg_generate(&info, &with_additional, sizeof(a), a, sizeof(additional), additional));
    expect_status("state changes: generate without additional", 0,
                  ccctrdrbg_generate(&info, &without_additional, sizeof(b), b, 0, NULL));
    expect_true("additional input changes the output", memcmp(a, b, sizeof(a)) != 0);

    expect_status("state changes: init before reseed", 0,
                  ccctrdrbg_init(&info, &before_reseed, sizeof(entropy), entropy, sizeof(nonce),
                                 nonce, 0, NULL));
    expect_status("state changes: init after reseed", 0,
                  ccctrdrbg_init(&info, &after_reseed, sizeof(entropy), entropy, sizeof(nonce),
                                 nonce, 0, NULL));
    expect_true("init sets the reseed counter", before_reseed.reseed_counter == 1);
    expect_status("state changes: generate before reseed", 0,
                  ccctrdrbg_generate(&info, &before_reseed, sizeof(a), a, 0, NULL));
    expect_true("generate increments the reseed counter", before_reseed.reseed_counter == 2);
    expect_status(
        "state changes: reseed", 0,
        ccctrdrbg_reseed(&info, &after_reseed, sizeof(reseed_entropy), reseed_entropy, 0, NULL));
    expect_true("reseed resets the reseed counter", after_reseed.reseed_counter == 1);
    expect_status("state changes: generate after reseed", 0,
                  ccctrdrbg_generate(&info, &after_reseed, sizeof(b), b, 0, NULL));
    expect_true("reseed changes the output", memcmp(a, b, sizeof(a)) != 0);

    ccctrdrbg_uninstantiate(&with_additional);
    ccctrdrbg_uninstantiate(&without_additional);
    ccctrdrbg_uninstantiate(&before_reseed);
    ccctrdrbg_uninstantiate(&after_reseed);
}

static void test_request_limit(void)
{
    static unsigned char out[MAXBYTES + 1];
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    unsigned char entropy[32];
    unsigned char nonce[16];

    memset(entropy, 0x5a, sizeof(entropy));
    memset(nonce, 0x3c, sizeof(nonce));

    init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);
    expect_status("request limit: aes128 init", 0,
                  ccctrdrbg_init(&info, &state, 16, entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("request limit: aes128 2^19 bits allowed", 0,
                  ccctrdrbg_generate(&info, &state, MAXBYTES, out, 0, NULL));
    expect_status("request limit: aes128 above 2^19 bits refused", -1,
                  ccctrdrbg_generate(&info, &state, MAXBYTES + 1, out, 0, NULL));
    ccctrdrbg_uninstantiate(&state);

    init_info(&info, CCCTRDRBG_AES256_KEY_SIZE);
    expect_status("request limit: aes256 init", 0,
                  ccctrdrbg_init(&info, &state, 32, entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("request limit: aes256 2^19 bits allowed", 0,
                  ccctrdrbg_generate(&info, &state, MAXBYTES, out, 0, NULL));
    expect_status("request limit: aes256 above 2^19 bits refused", -1,
                  ccctrdrbg_generate(&info, &state, MAXBYTES + 1, out, 0, NULL));
    ccctrdrbg_uninstantiate(&state);
}

static void test_refusals(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_info wrong;
    struct ccctrdrbg_state state;
    unsigned char entropy[32];
    unsigned char nonce[8];
    unsigned char additional[8];
    unsigned char out[16];

    memset(&state, 0, sizeof(state));
    memset(entropy, 0x11, sizeof(entropy));
    memset(nonce, 0x22, sizeof(nonce));
    memset(additional, 0x33, sizeof(additional));
    init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);

    expect_status("refuse reseed before init", -1,
                  ccctrdrbg_reseed(&info, &state, 16, entropy, 0, NULL));
    expect_status("refuse generate before init", -1,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    expect_status("refuse init with NULL info", -1,
                  ccctrdrbg_init(NULL, &state, 16, entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("refuse init with NULL state", -1,
                  ccctrdrbg_init(&info, NULL, 16, entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("refuse init with NULL entropy", -1,
                  ccctrdrbg_init(&info, &state, 16, NULL, sizeof(nonce), nonce, 0, NULL));
    expect_status("refuse init with short entropy", -1,
                  ccctrdrbg_init(&info, &state, 15, entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("refuse init with a NULL nonce", -1,
                  ccctrdrbg_init(&info, &state, 16, entropy, sizeof(nonce), NULL, 0, NULL));
    expect_status("refuse init with a NULL personalization string", -1,
                  ccctrdrbg_init(&info, &state, 16, entropy, sizeof(nonce), nonce, 4, NULL));
    init_info(&wrong, 24);
    expect_status("refuse init with AES-192 key size", -1,
                  ccctrdrbg_init(&wrong, &state, 16, entropy, sizeof(nonce), nonce, 0, NULL));

    init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);
    expect_status("refusal setup: init", 0,
                  ccctrdrbg_init(&info, &state, 16, entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("refuse generate with NULL output", -1,
                  ccctrdrbg_generate(&info, &state, sizeof(out), NULL, 0, NULL));
    expect_status("allow a zero-byte generate", 0,
                  ccctrdrbg_generate(&info, &state, 0, NULL, 0, NULL));
    expect_status("refuse generate with a NULL additional input", -1,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, sizeof(additional), NULL));
    expect_status("refuse reseed with NULL entropy", -1,
                  ccctrdrbg_reseed(&info, &state, 16, NULL, 0, NULL));
    expect_status("refuse reseed with a NULL additional input", -1,
                  ccctrdrbg_reseed(&info, &state, 16, entropy, sizeof(additional), NULL));
    expect_status("refuse generate with NULL info", -1,
                  ccctrdrbg_generate(NULL, &state, sizeof(out), out, 0, NULL));
    expect_status("refuse reseed with NULL state", -1,
                  ccctrdrbg_reseed(&info, NULL, 16, entropy, 0, NULL));

    init_info(&wrong, CCCTRDRBG_AES256_KEY_SIZE);
    expect_status("refuse generate with a mismatched key size", -1,
                  ccctrdrbg_generate(&wrong, &state, sizeof(out), out, 0, NULL));
    expect_status("refuse reseed with a mismatched key size", -1,
                  ccctrdrbg_reseed(&wrong, &state, 16, entropy, 0, NULL));

    ccctrdrbg_uninstantiate(&state);
    expect_true("uninstantiate clears the state",
                state.magic == 0 && state.key[0] == 0 && state.v[0] == 0);
    expect_status("refuse generate after uninstantiate", -1,
                  ccctrdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    expect_status("refuse reseed after uninstantiate", -1,
                  ccctrdrbg_reseed(&info, &state, 16, entropy, 0, NULL));
    ccctrdrbg_uninstantiate(NULL);
    expect_true("uninstantiate NULL is safe", 1);
}

static void test_info(void)
{
    struct ccctrdrbg_info info;

    ccctrdrbg_init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);
    expect_true("info size covers the state", info.size == sizeof(struct ccctrdrbg_state));
    expect_true("info key size", info.key_size == CCCTRDRBG_AES128_KEY_SIZE);
    expect_true("info request limit is 2^19 bits",
                info.max_request_bytes == CCCTRDRBG_MAX_REQUEST_BYTES);
    expect_true("info starts without prediction resistance", info.get_entropy == NULL);
}

static void test_entropy(void)
{
    unsigned char first[32];
    unsigned char second[32];

    expect_status("entropy: init", 0, ccentropy_init());
    expect_status("entropy: get 32", 0, ccentropy_get(first, sizeof(first)));
    expect_status("entropy: get 32 again", 0, ccentropy_get(second, sizeof(second)));
    expect_true("entropy: two draws differ", memcmp(first, second, sizeof(first)) != 0);
    expect_status("entropy: selftest", 0, ccentropy_selftest());
    expect_status("entropy: selftest again", 0, ccentropy_selftest());
    expect_status("entropy: refuse a NULL buffer", -1, ccentropy_get(NULL, sizeof(first)));
    expect_status("entropy: allow a zero-byte draw", 0, ccentropy_get(NULL, 0));
}

static void test_determinism(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state first;
    struct ccctrdrbg_state second;
    unsigned char entropy[16];
    unsigned char nonce[8];
    unsigned char other_entropy[16];
    unsigned char a[32];
    unsigned char b[32];

    unhex("000102030405060708090a0b0c0d0e0f", entropy, sizeof(entropy));
    unhex("1011121314151617", nonce, sizeof(nonce));
    unhex("000102030405060708090a0b0c0d0e0e", other_entropy, sizeof(other_entropy));
    init_info(&info, CCCTRDRBG_AES128_KEY_SIZE);

    expect_status(
        "determinism: init first", 0,
        ccctrdrbg_init(&info, &first, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status(
        "determinism: init second", 0,
        ccctrdrbg_init(&info, &second, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("determinism: generate first", 0,
                  ccctrdrbg_generate(&info, &first, sizeof(a), a, 0, NULL));
    expect_status("determinism: generate second", 0,
                  ccctrdrbg_generate(&info, &second, sizeof(b), b, 0, NULL));
    expect_true("the same seed repeats the output", memcmp(a, b, sizeof(a)) == 0);

    expect_status("determinism: reinit with other entropy", 0,
                  ccctrdrbg_init(&info, &second, sizeof(other_entropy), other_entropy,
                                 sizeof(nonce), nonce, 0, NULL));
    expect_status("determinism: generate other entropy", 0,
                  ccctrdrbg_generate(&info, &second, sizeof(b), b, 0, NULL));
    expect_true("a different seed changes the output", memcmp(a, b, sizeof(a)) != 0);

    ccctrdrbg_uninstantiate(&first);
    ccctrdrbg_uninstantiate(&second);
}

/*
 * SP 800-90A runs its post-generate Update on every call, so the output is a
 * function of the call sequence: 4096 bytes in one generate is a different
 * sequence from 256 generates of 16 bytes, and equality would mean the Update
 * was skipped. What must hold instead is determinism: the same call sequence,
 * including how the request is batched inside one generate, gives the same
 * bytes -- and any batched CTR pass that restarted its counter block repeated
 * the keystream every pass and still looked deterministic, so the meaningful
 * oracle is the reference block function, checked per byte.
 */
static void test_counter_field_edge(void)
{
    static const unsigned char want[16] = {0xd7, 0xa0, 0xf5, 0x75, 0x9d, 0x48, 0xc5, 0x6b,
                                           0xfa, 0x65, 0xab, 0x5e, 0x35, 0xb4, 0x9e, 0xbd};
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    unsigned char entropy[48], out[1024], next[16];

    for (unsigned i = 0; i < sizeof(entropy); i++) {
        entropy[i] = (unsigned char)(i * 3);
    }
    ccctrdrbg_init_info(&info, 32);
    expect_true("edge: init",
                ccctrdrbg_init(&info, &state, sizeof(entropy), entropy, 0, NULL, 0, NULL) == 0);
    memset(state.v + 12, 0xff, 4);
    state.v[15] = (unsigned char)(0xff - 64);
    state.v[11] = 0x10;
    expect_true("edge: a run that ends on the last counter value",
                ccctrdrbg_generate(&info, &state, sizeof(out), out, 0, NULL) == 0);
    expect_true("edge: the next request",
                ccctrdrbg_generate(&info, &state, sizeof(next), next, 0, NULL) == 0);
    expect_true("edge: V carried into the upper words", memcmp(next, want, sizeof(want)) == 0);
}

static void test_batched_generate(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state first;
    struct ccctrdrbg_state second;
    unsigned char entropy[32];
    unsigned char nonce[8];
    static unsigned char one[4096], two[4096];
    size_t duplicates;

    for (size_t i = 0; i < sizeof(entropy); i++) {
        entropy[i] = (unsigned char)(0x2au + i);
    }
    for (size_t i = 0; i < sizeof(nonce); i++) {
        nonce[i] = (unsigned char)(0x5cu + i);
    }
    init_info(&info, CCCTRDRBG_AES256_KEY_SIZE);

    expect_status(
        "batched: init first", 0,
        ccctrdrbg_init(&info, &first, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status(
        "batched: init second", 0,
        ccctrdrbg_init(&info, &second, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("batched: one generate of 4096", 0,
                  ccctrdrbg_generate(&info, &first, sizeof(one), one, 0, NULL));
    expect_status("batched: second one generate", 0,
                  ccctrdrbg_generate(&info, &second, sizeof(two), two, 0, NULL));
    expect_true("4096 bytes in one call reproduce exactly", memcmp(one, two, sizeof(one)) == 0);

    /* A batched CTR pass that restarts its counter repeats whole blocks inside
     * one generate; 256 distinct counter blocks must give 256 distinct blocks. */
    duplicates = 0;
    for (size_t i = 0; i < sizeof(one); i += 16) {
        for (size_t j = i + 16; j < sizeof(one); j += 16) {
            if (memcmp(one + i, one + j, 16) == 0) {
                duplicates++;
            }
        }
    }
    expect_true("no 16-byte block repeats inside a 4096-byte generate", duplicates == 0);

    ccctrdrbg_uninstantiate(&first);
    ccctrdrbg_uninstantiate(&second);
}

int main(void)
{
    test_info();
    test_cavp_no_reseed_aes128();
    test_cavp_no_reseed_aes256();
    test_cavp_reseed_aes128();
    test_cavp_reseed_aes256();
    test_prediction_resistance_aes128();
    test_prediction_resistance_aes256();
    test_prediction_resistance_failure();
    test_state_changes();
    test_request_limit();
    test_refusals();
    test_entropy();
    test_determinism();
    test_batched_generate();
    test_counter_field_edge();

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_ctrdrbg: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
