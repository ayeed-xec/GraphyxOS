/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA3-224/256/384/512 and SHAKE128/256 against FIPS 202.
 *
 * Every expected value here was produced by python3's hashlib, which
 * implements FIPS 202: the empty message, "abc", the million-'a' case (from
 * the SHA-3 standard's own example) and the 300-byte "abc" repeat used for
 * the streaming calls. SHAKE128("abc") is checked at 32 bytes and again as a
 * 200-byte stream squeezed in 7-byte pieces, which crosses the 168-byte rate
 * twice; SHAKE256("abc") is checked at 64 bytes, one-shot and with the
 * absorb and the squeeze each split.
 */

#include <corecrypto/ccdigest.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccsha3.h>

#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 43
#define MAXBYTES 200
#define MILLION 1000000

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

/* One digest: empty, "abc", a million 'a's, and a 300-byte streaming call. */
/* The contract's descriptor has no name field, so the label comes from which
 * descriptor this is. */
static const char *sha3_name(const struct ccdigest_info *di)
{
    if (di == ccsha3_224_di()) {
        return "sha3-224";
    }
    if (di == ccsha3_256_di()) {
        return "sha3-256";
    }
    if (di == ccsha3_384_di()) {
        return "sha3-384";
    }
    if (di == ccsha3_512_di()) {
        return "sha3-512";
    }
    return "sha3";
}

static void test_digest(const struct ccdigest_info *di, const char *empty_hex, const char *abc_hex,
                        const char *million_hex, const char *repeat_hex,
                        const unsigned char *million)
{
    static const size_t chunks[] = {1, 3, 7, 4, 11, 2, 5, 17};
    const size_t repeat_len = 300;
    unsigned char repeat[300];
    unsigned char out[64];
    struct ccsha3_ctx ctx;
    size_t off = 0;
    size_t chunk = 0;
    char what[64];

    for (size_t i = 0; i < repeat_len; i++) {
        repeat[i] = (unsigned char)"abc"[i % 3];
    }

    snprintf(what, sizeof(what), "%s: empty", sha3_name(di));
    ccsha3_digest(di, 0, NULL, out);
    expect(what, empty_hex, out, di->output_size);

    snprintf(what, sizeof(what), "%s: abc", sha3_name(di));
    ccsha3_digest(di, 3, "abc", out);
    expect(what, abc_hex, out, di->output_size);

    snprintf(what, sizeof(what), "%s: million a", sha3_name(di));
    ccsha3_digest(di, MILLION, million, out);
    expect(what, million_hex, out, di->output_size);

    snprintf(what, sizeof(what), "%s: abc x100 streaming", sha3_name(di));
    ccsha3_init(di, &ctx);
    while (off < repeat_len) {
        size_t n = chunks[chunk++ % (sizeof(chunks) / sizeof(chunks[0]))];

        if (n > repeat_len - off) {
            n = repeat_len - off;
        }
        ccsha3_update(di, &ctx, n, repeat + off);
        off += n;
    }
    ccsha3_final(di, &ctx, out);
    expect(what, repeat_hex, out, di->output_size);
}

/* The description must report the FIPS 202 sizes and rate for each width. */
static void test_description(const struct ccdigest_info *di, size_t bytes, size_t rate)
{
    char what[64];

    snprintf(what, sizeof(what), "%s: output_size", sha3_name(di));
    expect_true(what, di->output_size == bytes);
    snprintf(what, sizeof(what), "%s: block_size is the rate", sha3_name(di));
    expect_true(what, di->block_size == rate);
    snprintf(what, sizeof(what), "%s: 200-byte state", sha3_name(di));
    expect_true(what, di->state_size == CCSHA3_STATE_BYTES);
}

int main(void)
{
    static unsigned char million[MILLION];
    unsigned char out[MAXBYTES];
    struct ccsha3_ctx ctx;
    size_t off;

    memset(million, 'a', sizeof(million));

    test_description(ccsha3_224_di(), 28, 144);
    test_description(ccsha3_256_di(), 32, 136);
    test_description(ccsha3_384_di(), 48, 104);
    test_description(ccsha3_512_di(), 64, 72);

    test_digest(ccsha3_224_di(), "6b4e03423667dbb73b6e15454f0eb1abd4597f9a1b078e3f5b5a6bc7",
                "e642824c3f8cf24ad09234ee7d3c766fc9a3a5168d0c94ad73b46fdf",
                "d69335b93325192e516a912e6d19a15cb51c6ed5c15243e7a7fd653c",
                "16dd8c9291ec431611307f94c2d957a28ff8b3c331a1eeb2826695a5", million);
    test_digest(ccsha3_256_di(), "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a",
                "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532",
                "5c8875ae474a3634ba4fd55ec85bffd661f32aca75c6d699d0cdcb6c115891c1",
                "26fb4fd7881f77c4c67694021204c5fcb0eb222e62aa6fe6e21e096ad58b6dc4", million);
    test_digest(ccsha3_384_di(),
                "0c63a75b845e4f7d01107d852e4c2485c51a50aaaa94fc61995e71bbee983a2a"
                "c3713831264adb47fb6bd1e058d5f004",
                "ec01498288516fc926459f58e2c6ad8df9b473cb0fc08c2596da7cf0e49be4b2"
                "98d88cea927ac7f539f1edf228376d25",
                "eee9e24d78c1855337983451df97c8ad9eedf256c6334f8e948d252d5e0e7684"
                "7aa0774ddb90a842190d2c558b4b8340",
                "76bbbd712a052ac12302f49ec01a199b26952c5f2bea09831972d357bd55c548"
                "0c1b4f7c105f47be38aae4be3b8819d8",
                million);
    test_digest(ccsha3_512_di(),
                "a69f73cca23a9ac5c8b567dc185a756e97c982164fe25859e0d1dcc1475c80a6"
                "15b2123af1f5f94c11e3e9402c3ac558f500199d95b6d3e301758586281dcd26",
                "b751850b1a57168a5693cd924b6b096e08f621827444f70d884f5d0240d2712e"
                "10e116e9192af3c91a7ec57647e3934057340b4cf408d5a56592f8274eec53f0",
                "3c3a876da14034ab60627c077bb98f7e120a2a5370212dffb3385a18d4f38859"
                "ed311d0a9d5141ce9cc5c66ee689b266a8aa18ace8282a0e0db596c90b0a7b87",
                "c309069188c72d4d6a5af743b846de8af598da5cffb2442651d8dca4c35f2fae"
                "c3ed8f7ed0fd5678506fd6d7648b19f8add2fa26ff5bb39f82ae33e9ef152b4f",
                million);

    /* SHAKE128("abc") at 32 bytes, FIPS 202 example. */
    ccshake128(32, out, 3, "abc");
    expect("shake128: abc 32", "5881092dd818bf5cf8a3ddb793fbcba74097d5c526a6d35f97b83351940f2cc8",
           out, 32);

    /* The same message squeezed 200 bytes in 7-byte pieces across the rate. */
    ccshake128_init(&ctx);
    ccshake_update(&ctx, 3, "abc");
    ccshake_final(&ctx);
    for (off = 0; off < MAXBYTES; off += 7) {
        size_t n = MAXBYTES - off < 7 ? MAXBYTES - off : 7;

        ccshake_squeeze(&ctx, n, out + off);
    }
    expect("shake128: abc 200 streamed",
           "5881092dd818bf5cf8a3ddb793fbcba74097d5c526a6d35f97b83351940f2cc8"
           "44c50af32acd3f2cdd066568706f509bc1bdde58295dae3f891a9a0fca578378"
           "9a41f8611214ce612394df286a62d1a2252aa94db9c538956c717dc2bed4f232"
           "a0294c857c730aa16067ac1062f1201fb0d377cfb9cde4c63599b27f3462bba4"
           "a0ed296c801f9ff7f57302bb3076ee145f97a32ae68e76ab66c48d51675bd49a"
           "cc29082f5647584e6aa01b3f5af057805f973ff8ecb8b226ac32ada6f01c1fcd"
           "4818cb006aa5b4cd",
           out, MAXBYTES);

    ccshake256(64, out, 3, "abc");
    expect("shake256: abc 64",
           "483366601360a8771c6863080cc4114d8db44530f8f1e1ee4f94ea37e78b5739"
           "d5a15bef186a5386c75744c0527e1faa9f8726e462a12a4feb06bd8801e751e4",
           out, 64);

    ccshake128(32, out, 0, NULL);
    expect("shake128: empty 32", "7f9c2ba4e88f827d616045507605853ed73b8093f6efbc88eb1a6eacfa66ef26",
           out, 32);

    /* Absorbed in two pieces and squeezed in two pieces. */
    ccshake256_init(&ctx);
    ccshake_update(&ctx, 1, "a");
    ccshake_update(&ctx, 2, "bc");
    ccshake_final(&ctx);
    ccshake_squeeze(&ctx, 30, out);
    ccshake_squeeze(&ctx, 34, out + 30);
    expect("shake256: abc 64 streamed",
           "483366601360a8771c6863080cc4114d8db44530f8f1e1ee4f94ea37e78b5739"
           "d5a15bef186a5386c75744c0527e1faa9f8726e462a12a4feb06bd8801e751e4",
           out, 64);

    ccshake256(64, out, 0, NULL);
    expect("shake256: empty 64",
           "46b9dd2b0ba88d13233b3feb743eeb243fcd52ea62b81b82b50c27646ed5762f"
           "d75dc4ddd8c0f200cb05019d67b592f6fc821c49479ab48640292eacb3b7c4be",
           out, 64);

    /*
     * The generic engine and HMAC must agree with the direct route: the
     * descriptors carry a sponge compress() at their own rate and a FIPS 202
     * final(), so ccdigest()/ccdigest_init/update/final and cchmac() accept a
     * SHA-3 di. Before that, the engine memcpy'd a NULL initial_state and
     * called a NULL final.
     */
    {
        static const struct {
            const struct ccdigest_info *(*di)(void);
            const char *what;
        } all[] = {
            {ccsha3_224_di, "sha3-224"},
            {ccsha3_256_di, "sha3-256"},
            {ccsha3_384_di, "sha3-384"},
            {ccsha3_512_di, "sha3-512"},
        };
        static const char *abc[] = {
            "e642824c3f8cf24ad09234ee7d3c766fc9a3a5168d0c94ad73b46fdf",
            "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532",
            "ec01498288516fc926459f58e2c6ad8df9b473cb0fc08c2596da7cf0e49be4b2"
            "98d88cea927ac7f539f1edf228376d25",
            "b751850b1a57168a5693cd924b6b096e08f621827444f70d884f5d0240d2712e"
            "10e116e9192af3c91a7ec57647e3934057340b4cf408d5a56592f8274eec53f0",
        };

        for (size_t k = 0; k < 4; k++) {
            const struct ccdigest_info *di = all[k].di();
            /* A cc_ctx_decl of the documented size must hold the context. */
            if (ccdigest_di_size(di) > CCK_MAX_CTX) {
                fprintf(stderr, "  %s: context needs %zu bytes, decl gives %zu\n", all[k].what,
                        ccdigest_di_size(di), (size_t)CCK_MAX_CTX);
                failed++;
                continue;
            }
            ccdigest(di, 3, "abc", out);
            expect(all[k].what, abc[k], out, di->output_size);

            ccdigest_di_decl(di, dctx);
            ccdigest_init(di, dctx);
            ccdigest_update(di, dctx, 1, "a");
            ccdigest_update(di, dctx, 2, "bc");
            ccdigest_final(di, dctx, out);
            expect(all[k].what, abc[k], out, di->output_size);
        }
        cchmac(ccsha3_256_di(), 3, "key", 3, "abc", out);
        expect("hmac-sha3-256", "09b6dbab8d11795ca7c8d82f1cf91682013c7cb980abbb25473be4ae7f7b5683",
               out, 32);
    }

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_sha3: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
