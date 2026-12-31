/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HMAC_DRBG (NIST SP 800-90A Rev 1 section 10.1.2) and the ccrng interface,
 * whose singleton is CTR_DRBG/AES-256 (section 10.2.1 with the derivation
 * function) and is checked here against values from an independent
 * implementation.
 *
 * There is no published instantiate/generate vector for HMAC_DRBG, so every
 * HMAC_DRBG expected value below was produced by an independent Python
 * implementation of section 10.1.2 built only on hashlib.sha256/sha512 and
 * hmac.new -- not on this C code -- and pasted in as a constant. OpenSSL's
 * HMAC-DRBG gives the same values for the additional-input case. The inputs are:
 *   entropy   = 00 01 02 .. 1f
 *   nonce     = 01 02 .. 10
 *   personal  = "GRAPHYX M6"
 *   reseed    = 20 21 .. 3f
 * (the SHA-512 case uses 64 entropy bytes, 00 01 .. 3f), and the outputs are
 * labelled by the step that produced them in the comment above each test.
 *
 * ccrng's singleton is CTR_DRBG/AES-256, seeded with the entropy alone (no
 * nonce or personalization) and reseeded from 40 41 .. 5f; both expected values
 * come from an independent Python implementation of section 10.2.1 that uses
 * the openssl CLI as its AES oracle, so they do not repeat this C code.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccctrdrbg.h>
#include <corecrypto/ccdrbg.h>
#include <corecrypto/ccrand.h>
#include <corecrypto/ccsha.h>

#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 90
#define MAXBYTES 192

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

static void expect(const char *what, const char *want, const unsigned char *got, size_t len)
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

static void fill(unsigned char *out, size_t len, unsigned char first)
{
    for (size_t i = 0; i < len; i++) {
        out[i] = (unsigned char)(first + i);
    }
}

static const char personal[] = "GRAPHYX M6";

static void test_instantiate_generate(void)
{
    struct ccdrbg_info info;
    struct ccdrbg_state state;
    unsigned char entropy[32];
    unsigned char nonce[16];
    unsigned char out[64];
    unsigned char next[32];

    fill(entropy, sizeof(entropy), 0x00);
    fill(nonce, sizeof(nonce), 0x01);
    ccdrbg_init_info(&info, ccsha256_di());

    expect_status("instantiate", CCDRBG_STATUS_OK,
                  ccdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce,
                              sizeof(personal) - 1, personal));
    /* Instantiate(entropy, nonce, personal); Generate(64). */
    expect_status("generate 64", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    expect("first 64 bytes",
           "40d6aa443dc45ce6eeb039a4b6c3bcfcdaeb29ebc405057836ddc5bf1f53c695"
           "d4b6f8fec64a50fb61ab84af77ddbb251fbb6d9fcd75e90ac3c5822d70b3be88",
           out, sizeof(out));
    /* The same instance continues its sequence. */
    expect_status("generate 32 more", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, sizeof(next), next, 0, NULL));
    expect("next 32 bytes", "28b8640c3d97ab4ab6a1b5884f90236b0cc5491fd69afee3c124d6db374183e6",
           next, sizeof(next));
    expect_true("reseed counter counts requests", state.reseed_counter == 3);
    ccdrbg_uninstantiate(&state);
}

static void test_additional_input(void)
{
    struct ccdrbg_info info;
    struct ccdrbg_state state;
    unsigned char entropy[32];
    unsigned char nonce[16];
    unsigned char out[32];
    unsigned char next[16];

    fill(entropy, sizeof(entropy), 0x00);
    fill(nonce, sizeof(nonce), 0x01);
    ccdrbg_init_info(&info, ccsha256_di());

    expect_status("additional: instantiate", CCDRBG_STATUS_OK,
                  ccdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce,
                              sizeof(personal) - 1, personal));
    /* Generate(32, additional="additional input"). */
    expect_status("generate with additional input", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, sizeof(out), out, sizeof("additional input") - 1,
                                  "additional input"));
    expect("additional input output",
           "d6a9b022a9c6e8b0c603cf8459de34759b4123b5432d4c8e44a0bae527dc5fe4", out, sizeof(out));
    /* Generate(16, additional="second"). */
    expect_status(
        "generate with second additional input", CCDRBG_STATUS_OK,
        ccdrbg_generate(&info, &state, sizeof(next), next, sizeof("second") - 1, "second"));
    expect("second additional input output", "a5270286537507b065c783e172e24e84", next,
           sizeof(next));
    expect_true("additional: reseed counter", state.reseed_counter == 3);
    ccdrbg_uninstantiate(&state);
}

static void test_reseed(void)
{
    struct ccdrbg_info info;
    struct ccdrbg_state state;
    unsigned char entropy[32];
    unsigned char nonce[16];
    unsigned char fresh[32];
    unsigned char out[48];

    fill(entropy, sizeof(entropy), 0x00);
    fill(nonce, sizeof(nonce), 0x01);
    fill(fresh, sizeof(fresh), 0x20);
    ccdrbg_init_info(&info, ccsha256_di());

    expect_status("reseed: instantiate", CCDRBG_STATUS_OK,
                  ccdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce,
                              sizeof(personal) - 1, personal));
    expect_status("reseed: generate 16", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, 16, out, 0, NULL));
    expect_status("reseed call", CCDRBG_STATUS_OK,
                  ccdrbg_reseed(&info, &state, sizeof(fresh), fresh, sizeof("reseed input") - 1,
                                "reseed input"));
    /* Generate(48) after the reseed above. */
    expect_status("reseed: generate 48", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    expect("output after reseed",
           "2a171bb2d236feeb9d905b407cec59f5a2a27a4fb077ab99a86854bc0800488c"
           "f5c4a31799b1e6e9c9ae75ba91e11d98",
           out, sizeof(out));
    expect_true("reseed resets the counter", state.reseed_counter == 2);
    ccdrbg_uninstantiate(&state);
}

static void test_uninstantiate(void)
{
    struct ccdrbg_info info;
    struct ccdrbg_state state;
    struct ccdrbg_state zero;
    unsigned char entropy[32];
    unsigned char nonce[16];
    unsigned char out[16];

    fill(entropy, sizeof(entropy), 0x00);
    fill(nonce, sizeof(nonce), 0x01);
    ccdrbg_init_info(&info, ccsha256_di());

    expect_status("uninstantiate: instantiate", CCDRBG_STATUS_OK,
                  ccdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce,
                              sizeof(personal) - 1, personal));
    ccdrbg_uninstantiate(&state);
    memset(&zero, 0, sizeof(zero));
    expect_true("uninstantiate wipes Key, V and counter",
                memcmp(&state, &zero, sizeof(state)) == 0);
    expect_status("generate after uninstantiate", CCDRBG_STATUS_ERR_PARAM,
                  ccdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    expect_status("short entropy refused", CCDRBG_STATUS_ERR_PARAM,
                  ccdrbg_init(&info, &state, sizeof(entropy) - 1, entropy, 0, NULL, 0, NULL));
    expect_status("NULL entropy refused", CCDRBG_STATUS_ERR_PARAM,
                  ccdrbg_init(&info, &state, sizeof(entropy), NULL, 0, NULL, 0, NULL));
}

static void test_request_limit(void)
{
    struct ccdrbg_info info;
    struct ccdrbg_state state;
    unsigned char entropy[32];
    unsigned char nonce[16];
    static unsigned char big[CCDRBG_MAX_REQUEST_BYTES];
    unsigned char first[16];
    unsigned char next[16];

    fill(entropy, sizeof(entropy), 0x00);
    fill(nonce, sizeof(nonce), 0x01);
    ccdrbg_init_info(&info, ccsha256_di());

    expect_status("limit: instantiate", CCDRBG_STATUS_OK,
                  ccdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce,
                              sizeof(personal) - 1, personal));
    expect_status("limit: generate 16", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, sizeof(first), first, 0, NULL));
    expect("limit: baseline 16", "40d6aa443dc45ce6eeb039a4b6c3bcfc", first, sizeof(first));
    /* One byte over 2^19 bits must be refused without advancing the state. */
    expect_status(
        "limit: 65537 bytes refused", CCDRBG_STATUS_ERR_REQUEST,
        ccdrbg_generate(&info, &state, (size_t)CCDRBG_MAX_REQUEST_BYTES + 1, big, 0, NULL));
    expect_status("limit: 16 after refusal", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, sizeof(next), next, 0, NULL));
    expect("limit: state unchanged by refusal", "8644d957289458db549c1319fb338b62", next,
           sizeof(next));
    expect_status("limit: exactly 65536 bytes allowed", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, CCDRBG_MAX_REQUEST_BYTES, big, 0, NULL));
    ccdrbg_uninstantiate(&state);
}

static void test_determinism(void)
{
    struct ccdrbg_info info;
    struct ccdrbg_state one;
    struct ccdrbg_state two;
    struct ccdrbg_state other;
    unsigned char entropy[32];
    unsigned char nonce[16];
    unsigned char alt_nonce[16];
    unsigned char a[32];
    unsigned char b[32];
    unsigned char c[32];

    fill(entropy, sizeof(entropy), 0x00);
    fill(nonce, sizeof(nonce), 0x01);
    fill(alt_nonce, sizeof(alt_nonce), 0xaa);
    ccdrbg_init_info(&info, ccsha256_di());

    expect_status(
        "determinism: first instance", CCDRBG_STATUS_OK,
        ccdrbg_init(&info, &one, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status(
        "determinism: second instance", CCDRBG_STATUS_OK,
        ccdrbg_init(&info, &two, sizeof(entropy), entropy, sizeof(nonce), nonce, 0, NULL));
    expect_status("determinism: generate one", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &one, sizeof(a), a, 0, NULL));
    expect_status("determinism: generate two", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &two, sizeof(b), b, 0, NULL));
    expect_true("same seed gives the same stream", memcmp(a, b, sizeof(a)) == 0);

    expect_status("determinism: other nonce", CCDRBG_STATUS_OK,
                  ccdrbg_init(&info, &other, sizeof(entropy), entropy, sizeof(alt_nonce), alt_nonce,
                              0, NULL));
    expect_status("determinism: generate other", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &other, sizeof(c), c, 0, NULL));
    expect_true("a different nonce gives a different stream", memcmp(a, c, sizeof(a)) != 0);

    ccdrbg_uninstantiate(&one);
    ccdrbg_uninstantiate(&two);
    ccdrbg_uninstantiate(&other);
}

static void test_reseed_interval(void)
{
    struct ccdrbg_info info;
    struct ccdrbg_state state;
    unsigned char entropy[32];
    unsigned char fresh[32];
    unsigned char out[16];

    fill(entropy, sizeof(entropy), 0x00);
    fill(fresh, sizeof(fresh), 0x20);
    ccdrbg_init_info(&info, ccsha256_di());

    expect_status("interval: instantiate", CCDRBG_STATUS_OK,
                  ccdrbg_init(&info, &state, sizeof(entropy), entropy, 0, NULL, 0, NULL));
    /* The counter is state; drive it to the boundary without 2^48 requests. */
    state.reseed_counter = CCDRBG_MAX_RESEED_INTERVAL + 1;
    expect_status("interval: past the limit needs a reseed", CCDRBG_STATUS_NEED_RESEED,
                  ccdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    expect_status("interval: reseed allowed", CCDRBG_STATUS_OK,
                  ccdrbg_reseed(&info, &state, sizeof(fresh), fresh, 0, NULL));
    expect_status("interval: generate after reseed", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    ccdrbg_uninstantiate(&state);
}

static void test_sha512(void)
{
    struct ccdrbg_info info;
    struct ccdrbg_state state;
    unsigned char entropy[64];
    unsigned char nonce[16];
    unsigned char out[96];

    fill(entropy, sizeof(entropy), 0x00);
    fill(nonce, sizeof(nonce), 0x01);
    ccdrbg_init_info(&info, ccsha512_di());

    expect_status("sha512: instantiate", CCDRBG_STATUS_OK,
                  ccdrbg_init(&info, &state, sizeof(entropy), entropy, sizeof(nonce), nonce,
                              sizeof(personal) - 1, personal));
    /* Generate(96) with SHA-512. */
    expect_status("sha512: generate 96", CCDRBG_STATUS_OK,
                  ccdrbg_generate(&info, &state, sizeof(out), out, 0, NULL));
    expect("sha512 output",
           "71fbc4989ebeacd20f883da0cd42f6b0f2acea45dd32cce84a0b901c9f788073"
           "daf6742d2e2b2cbf01eca43527cb1002d80e4c090a6e5f8e0e87ab17911d08ac"
           "c80377f974506819e57b18539a12b6e97a196f90a11ebd96f4e490309a2294b6",
           out, sizeof(out));
    expect_status("sha512: entropy shorter than the digest refused", CCDRBG_STATUS_ERR_PARAM,
                  ccdrbg_init(&info, &state, 32, entropy, 0, NULL, 0, NULL));
    ccdrbg_uninstantiate(&state);
}

/* A vtable source that replays a fixed byte script and counts draws. */
struct fake_rng {
    struct ccrng_state base;
    const unsigned char *bytes;
    size_t len;
    size_t pos;
    int calls;
    int fail;
};

static int fake_generate(struct ccrng_state *rng, size_t out_len, void *out)
{
    struct fake_rng *fake = (struct fake_rng *)rng;

    fake->calls++;
    if (fake->fail || fake->pos + out_len > fake->len) {
        return -1;
    }
    memcpy(out, fake->bytes + fake->pos, out_len);
    fake->pos += out_len;
    return 0;
}

static void fake_init(struct fake_rng *fake, const unsigned char *bytes, size_t len)
{
    memset(fake, 0, sizeof(*fake));
    fake->base.generate = fake_generate;
    fake->bytes = bytes;
    fake->len = len;
}

static uint64_t uniform(struct ccrng_state *rng, uint64_t bound)
{
    uint64_t value;

    return ccrng_uniform(rng, bound, &value) == 0 ? value : UINT64_MAX;
}

static void test_uniform(void)
{
    /* Each attempt draws 8 little-endian bytes (Lemire's method):
       result = floor(x * bound / 2^64), with the low `2^64 mod bound`
       fractions rejected. */
    static const unsigned char accept_5[] = {0x01, 0, 0, 0, 0, 0, 0, 0x80};
    static const unsigned char reject_then_accept[] = {
        0x00, 0, 0, 0, 0, 0, 0, 0x80, /* x = 2^63: low 0 < 6, rejected */
        0x01, 0, 0, 0, 0, 0, 0, 0x80, /* x = 2^63+1: low 10, accepted */
    };
    static const unsigned char wide_reject[] = {
        0x00, 0, 0, 0, 0, 0, 0, 0x40, /* x = 2^62: low 0 < 616, rejected */
        0x01, 0, 0, 0, 0, 0, 0, 0x80, /* x = 2^63+1: low 1000, 500 */
    };
    static const unsigned char all_ones[] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    /* Two draws once were all that was tried, and the second was taken as it was. */
    static const unsigned char reject_thrice[] = {
        0x00, 0, 0, 0, 0, 0, 0, 0x80, 0x00, 0, 0, 0, 0, 0, 0, 0x80,
        0x00, 0, 0, 0, 0, 0, 0, 0x80, 0x01, 0, 0, 0, 0, 0, 0, 0x80,
    };
    struct fake_rng fake;
    uint64_t value;

    fake_init(&fake, accept_5, sizeof(accept_5));
    expect_true("uniform 10 maps one draw to 5", uniform(&fake.base, 10) == 5);
    expect_true("uniform 10 took one draw", fake.calls == 1);

    fake_init(&fake, reject_then_accept, sizeof(reject_then_accept));
    expect_true("uniform 10 rejects the biased draw", uniform(&fake.base, 10) == 5);
    expect_true("uniform 10 drew twice", fake.calls == 2);

    fake_init(&fake, wide_reject, sizeof(wide_reject));
    expect_true("uniform 1000 rejects the biased draw", uniform(&fake.base, 1000) == 500);
    expect_true("uniform 1000 drew twice", fake.calls == 2);

    fake_init(&fake, all_ones, sizeof(all_ones));
    expect_true("uniform max bound reaches the top of the range",
                uniform(&fake.base, UINT64_MAX) == UINT64_MAX - 1);

    fake_init(&fake, all_ones, sizeof(all_ones));
    expect_true("uniform 1 returns 0", uniform(&fake.base, 1) == 0);
    expect_true("uniform 1 draws nothing", fake.calls == 0);

    fake_init(&fake, all_ones, sizeof(all_ones));
    expect_true("uniform 0 is refused", ccrng_uniform(&fake.base, 0, &value) != 0 && value == 0);

    fake_init(&fake, all_ones, sizeof(all_ones));
    fake.fail = 1;
    value = 1;
    expect_true("uniform reports a source failure",
                ccrng_uniform(&fake.base, 7, &value) != 0 && value == 0);
    expect_true("uniform failure drew once", fake.calls == 1);

    fake_init(&fake, reject_thrice, sizeof(reject_thrice));
    expect_true("uniform 10 rejects three biased draws", uniform(&fake.base, 10) == 5);
    expect_true("uniform 10 drew four times", fake.calls == 4);

    expect_true("uniform needs a generator", ccrng_uniform(NULL, 7, &value) != 0);
    expect_true("uniform needs room for the number", ccrng_uniform(&fake.base, 7, NULL) != 0);
}

/* An LCG source: enough bytes for a coarse bias check on the rejection path. */
struct lcg_rng {
    struct ccrng_state base;
    uint32_t x;
};

static int lcg_generate(struct ccrng_state *rng, size_t out_len, void *out)
{
    struct lcg_rng *lcg = (struct lcg_rng *)rng;
    unsigned char *p = out;

    for (size_t i = 0; i < out_len; i++) {
        lcg->x = lcg->x * 1664525u + 1013904223u;
        p[i] = (unsigned char)(lcg->x >> 24);
    }
    return 0;
}

static void test_uniform_distribution(void)
{
    struct lcg_rng lcg;
    unsigned counts[3] = {0, 0, 0};
    int sane = 1;

    memset(&lcg, 0, sizeof(lcg));
    lcg.base.generate = lcg_generate;
    lcg.x = 0x12345678u;
    for (int i = 0; i < 3000; i++) {
        uint64_t v = uniform(&lcg.base, 3);

        if (v > 2) {
            sane = 0;
            break;
        }
        counts[v]++;
    }
    /* 1000 +- 200 per bucket: a modulo-biased reduction would be far off. */
    expect_true("uniform 3 stays in range and is roughly even",
                sane && counts[0] > 800 && counts[0] < 1200 && counts[1] > 800 &&
                    counts[1] < 1200 && counts[2] > 800 && counts[2] < 1200);
}

static void test_ccrng_singleton(void)
{
    unsigned char entropy[32];
    unsigned char fresh[32];
    unsigned char out[32];
    struct ccrng_state *rng;
    uint64_t small;

    fill(entropy, sizeof(entropy), 0x00);
    fill(fresh, sizeof(fresh), 0x40);

    expect_true("ccrng_get is NULL before seeding", ccrng_get() == NULL);
    expect_status("ccrng_seed", 0, ccrng_seed(sizeof(entropy), entropy, 0, NULL, 0, NULL));
    rng = ccrng_get();
    expect_true("ccrng_get is non-NULL after seeding", rng != NULL);
    expect_status("ccrng generate", 0, ccrng_generate(rng, sizeof(out), out));
    expect("ccrng first 32 bytes",
           "5feb6d50cb2c15cd47d45dfef62657f24518b1daa2df3e9db1c8efe2e6bf280f", out, sizeof(out));
    expect_status("ccrng_reseed", 0, ccrng_reseed(sizeof(fresh), fresh, 0, NULL));
    expect_status("ccrng generate after reseed", 0, ccrng_generate(rng, sizeof(out), out));
    expect("ccrng output after reseed",
           "f1bf53dbbf7607350f3f5604fec53bef48d00fdb39c16f8a58d0d669b729db99", out, sizeof(out));
    expect_status("ccrng_reseed refuses short entropy", CCDRBG_STATUS_ERR_PARAM,
                  ccrng_reseed(16, fresh, 0, NULL));
    expect_true("ccrng_generate(NULL) fails", ccrng_generate(NULL, sizeof(out), out) == -1);

    {
        int all = 1;

        for (int i = 0; i < 4096; i++) {
            all &= ccrng_generate(rng, 1, out) == 0;
        }
        expect_true("one-byte draws never trip the repetition test", all);
    }
    small = uniform(rng, 100);
    expect_true("ccrng_uniform on the live instance stays in range", small < 100);

    {
        static unsigned char whole[2 * CCCTRDRBG_MAX_REQUEST_BYTES];
        static unsigned char split[2 * CCCTRDRBG_MAX_REQUEST_BYTES];

        expect_status("ccrng_seed for the chunk test", 0,
                      ccrng_seed(sizeof(entropy), entropy, 0, NULL, 0, NULL));
        expect_status("ccrng 128 KiB in one request", 0,
                      ccrng_generate(ccrng_get(), sizeof(whole), whole));
        expect_status("ccrng_seed for the chunk test again", 0,
                      ccrng_seed(sizeof(entropy), entropy, 0, NULL, 0, NULL));
        expect_status("ccrng 64 KiB", 0,
                      ccrng_generate(ccrng_get(), CCCTRDRBG_MAX_REQUEST_BYTES, split));
        expect_status("ccrng second 64 KiB", 0,
                      ccrng_generate(ccrng_get(), CCCTRDRBG_MAX_REQUEST_BYTES,
                                     split + CCCTRDRBG_MAX_REQUEST_BYTES));
        expect_true("a request over the per-request limit is chunked identically",
                    memcmp(whole, split, sizeof(whole)) == 0);
    }
}

static void test_factory_nisthmac(void)
{
    struct ccdrbg_nisthmac_custom custom = {
        .di = ccsha256_di(),
        .strictFIPS = 0,
    };
    struct ccdrbg_info info;
    struct ccdrbg_info wrong;
    struct ccdrbg_state state;
    unsigned char entropy[32];
    unsigned char out[16];

    fill(entropy, sizeof(entropy), 0x00);

    /* The factory is what `osfmk/prng/prng_random.c` calls: it reports the
     * state size the caller must allocate (asserted <= 264 there) and names
     * the digest both later calls are checked against. */
    ccdrbg_factory_nisthmac(&info, &custom);
    expect_true("factory sizes the caller's state", info.size == sizeof(struct ccdrbg_state));
    expect_true("factory names the custom digest", info.di == ccsha256_di());
    expect_true("factory keeps the custom block", info.custom == &custom);

    /* A NULL info is ignored rather than dereferenced: a caller that forgot
     * the factory gets no state, not a fault in the kernel. */
    ccdrbg_factory_nisthmac(NULL, &custom);
    expect_true("factory tolerates a NULL info", 1);

    ccdrbg_factory_nisthmac(&wrong, NULL);
    expect_true("factory tolerates a NULL custom", wrong.di == NULL);

    expect_status("instantiate through the factory", CCDRBG_STATUS_OK,
                  ccdrbg_init(&info, &state, sizeof(entropy), entropy, 0, NULL, 0, NULL));

    /* Calls that disagree with the instantiated digest are refused instead of
     * reading a state laid out for another one. */
    ccdrbg_factory_nisthmac(&wrong,
                            &(struct ccdrbg_nisthmac_custom){.di = ccsha512_di(), .strictFIPS = 0});
    expect_status("generate refuses a NULL info", CCDRBG_STATUS_ERR_PARAM,
                  ccdrbg_generate(NULL, &state, sizeof(out), out, 0, NULL));
    expect_status("generate refuses another digest", CCDRBG_STATUS_ERR_PARAM,
                  ccdrbg_generate(&wrong, &state, sizeof(out), out, 0, NULL));
    expect_status("reseed refuses a NULL info", CCDRBG_STATUS_ERR_PARAM,
                  ccdrbg_reseed(NULL, &state, sizeof(entropy), entropy, 0, NULL));
    ccdrbg_uninstantiate(&state);
}

int main(void)
{
    test_instantiate_generate();
    test_additional_input();
    test_reseed();
    test_uninstantiate();
    test_request_limit();
    test_determinism();
    test_reseed_interval();
    test_sha512();
    test_uniform();
    test_uniform_distribution();
    test_ccrng_singleton();
    test_factory_nisthmac();

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_drbg: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
