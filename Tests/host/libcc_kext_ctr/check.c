/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-CTR against a per-block oracle. A counter mode is correct only when the
 * keystream for byte i is the encryption of ctr + i / 16, so every case here is
 * compared with one call to `ccaes_encrypt_block` per counter and a 128-bit
 * big-endian increment in this file. That oracle is independent of the batched
 * loops under test: a batch that builds every group from one base, or that
 * advances a counter once per group instead of once per block, agrees with the
 * oracle for the first group and diverges on the second.
 *
 * The cases are the ones a batching bug hides behind: lengths from one block to
 * a whole batch and past it, partial tails, every streaming split of a long
 * message, counter values that wrap in each of the three fields, the NIST
 * SP 800-38A vectors, in-place calls, and — on a hosted macOS build — every
 * byte against CommonCrypto's kCCModeCTR in big-endian counter mode.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccmode.h>

#include <stdio.h>
#include <string.h>

#if defined(__APPLE__)
#include <CommonCrypto/CommonCrypto.h>
#endif

#define MAX_BLOCKS 256
#define MAX_BYTES (16 * MAX_BLOCKS)

static int failed;
static int passed;
static int streams_checked;

/* The first byte where two buffers differ, or len when they agree. */
static size_t first_difference(const unsigned char *a, const unsigned char *b, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (a[i] != b[i]) {
            return i;
        }
    }
    return len;
}

static void expect_same(const char *what, const unsigned char *want, const unsigned char *got,
                        size_t len)
{
    size_t at = first_difference(want, got, len);

    streams_checked++;
    if (at == len) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: first difference at byte %zu of %zu\n", what, at, len);
        failed++;
    }
}

static void ref_advance(unsigned char ctr[16])
{
    for (int i = 15; i >= 0; i--) {
        if (++ctr[i] != 0) {
            return;
        }
    }
}

/* The oracle: one AES block per counter, 128-bit big-endian increment. */
static void ref_ctr(const unsigned char *raw, size_t key_len, const unsigned char ctr0[16],
                    size_t nbytes, const unsigned char *in, unsigned char *out)
{
    struct ccaes_key key;
    unsigned char ctr[16];
    unsigned char ks[16];

    ccaes_expand_key(&key, key_len, raw);
    memcpy(ctr, ctr0, sizeof(ctr));
    for (size_t i = 0; i < nbytes; i += 16) {
        size_t n = nbytes - i < 16 ? nbytes - i : 16;

        ccaes_encrypt_block(&key, ctr, ks);
        for (size_t j = 0; j < n; j++) {
            out[i + j] = (unsigned char)(in[i + j] ^ ks[j]);
        }
        ref_advance(ctr);
    }
}

static void fill(unsigned char *buf, size_t len, unsigned seed)
{
    for (size_t i = 0; i < len; i++) {
        seed = seed * 1103515245u + 12345u;
        buf[i] = (unsigned char)(seed >> 16);
    }
}

static void test_vector(const char *what, const char *key_hex, const char *ctr_hex,
                        const char *pt_hex, const char *ct_hex)
{
    unsigned char key[32];
    unsigned char ctr[16];
    unsigned char pt[64];
    unsigned char want[64];
    unsigned char got[64];
    size_t key_len = strlen(key_hex) / 2;
    size_t len = strlen(pt_hex) / 2;
    struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
    ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
    ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr_iv);

    for (size_t i = 0; i < key_len; i++) {
        unsigned v = 0;

        sscanf(key_hex + 2 * i, "%2x", &v);
        key[i] = (unsigned char)v;
    }
    for (size_t i = 0; i < 16; i++) {
        unsigned v = 0;

        sscanf(ctr_hex + 2 * i, "%2x", &v);
        ctr[i] = (unsigned char)v;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned v = 0;

        sscanf(pt_hex + 2 * i, "%2x", &v);
        pt[i] = (unsigned char)v;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned v = 0;

        sscanf(ct_hex + 2 * i, "%2x", &v);
        want[i] = (unsigned char)v;
    }

    (void)ccctr_init(&ccmode, ctx, key_len, key);
    ccctr_set_ctr(&ccmode, ctr_iv, ctr);
    (void)ccctr_update(&ccmode, ctx, ctr_iv, len, pt, got);
    expect_same(what, want, got, len);

    /* Decrypting the ciphertext with the same counter start is CTR's inverse. */
    (void)ccctr_init(&ccmode, ctx, key_len, key);
    ccctr_set_ctr(&ccmode, ctr_iv, ctr);
    (void)ccctr_update(&ccmode, ctx, ctr_iv, len, want, got);
    expect_same(what, pt, got, len);
}

/* F.5.1, F.5.2, F.5.3 of NIST SP 800-38A (the encrypt vectors; CTR's inverse is
 * the same operation). */
static void test_sp800_38a(void)
{
    test_vector("SP 800-38A F.5.1 CTR-AES128", "2b7e151628aed2a6abf7158809cf4f3c",
                "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
                "6bc1bee22e409f96e93d7e117393172a"
                "ae2d8a571e03ac9c9eb76fac45af8e51",
                "874d6191b620e3261bef6864990db6ce"
                "9806f66b7970fdff8617187bb9fffdff");
    test_vector("SP 800-38A F.5.2 CTR-AES192", "8e73b0f7da0e6452c810f32b809079e562f8ead2522c6b7b",
                "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
                "6bc1bee22e409f96e93d7e117393172a"
                "ae2d8a571e03ac9c9eb76fac45af8e51",
                "1abc932417521ca24f2b0459fe7e6e0b"
                "090339ec0aa6faefd5ccc2c6f4ce8e94");
    test_vector("SP 800-38A F.5.3 CTR-AES256",
                "603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4",
                "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
                "6bc1bee22e409f96e93d7e117393172a"
                "ae2d8a571e03ac9c9eb76fac45af8e51",
                "601ec313775789a5b7a7f504bbf3d228"
                "f443e3ca4d62b59aca84e990cacaf5c5");
}

/* One call over 1..MAX_BLOCKS blocks, against the oracle. */
static void test_lengths(void)
{
    static const size_t key_lens[] = {16, 24, 32};
    unsigned char key[32];
    unsigned char ctr0[16];
    unsigned char in[MAX_BYTES];
    unsigned char got[MAX_BYTES];
    unsigned char want[MAX_BYTES];
    char what[96];

    fill(key, sizeof(key), 1);
    fill(ctr0, sizeof(ctr0), 2);
    fill(in, sizeof(in), 3);
    for (size_t k = 0; k < sizeof(key_lens) / sizeof(key_lens[0]); k++) {
        for (size_t blocks = 1; blocks <= MAX_BLOCKS; blocks++) {
            size_t len = 16 * blocks;
            struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
            ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
            ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);

            ref_ctr(key, key_lens[k], ctr0, len, in, want);
            (void)ccctr_init(&ccmode, ctx, key_lens[k], key);
            ccctr_set_ctr(&ccmode, ctr, ctr0);
            (void)ccctr_update(&ccmode, ctx, ctr, len, in, got);
            snprintf(what, sizeof(what), "%zu-byte key, %zu blocks", key_lens[k], blocks);
            expect_same(what, want, got, len);
        }
    }
}

/* Whole blocks plus a partial tail: the tail must continue the same keystream
 * the last full block left off. */
static void test_tails(void)
{
    static const size_t key_lens[] = {16, 24, 32};
    static const size_t block_set[] = {1, 2, 3, 8, 16, 17, 32, 33, 63, 64};
    unsigned char key[32];
    unsigned char ctr0[16];
    unsigned char in[MAX_BYTES];
    unsigned char got[MAX_BYTES];
    unsigned char want[MAX_BYTES];
    char what[96];

    fill(key, sizeof(key), 4);
    fill(ctr0, sizeof(ctr0), 5);
    fill(in, sizeof(in), 6);
    for (size_t k = 0; k < sizeof(key_lens) / sizeof(key_lens[0]); k++) {
        for (size_t b = 0; b < sizeof(block_set) / sizeof(block_set[0]); b++) {
            for (size_t tail = 1; tail < 16; tail++) {
                size_t len = 16 * block_set[b] + tail;
                struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
                ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
                ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);

                ref_ctr(key, key_lens[k], ctr0, len, in, want);
                (void)ccctr_init(&ccmode, ctx, key_lens[k], key);
                ccctr_set_ctr(&ccmode, ctr, ctr0);
                (void)ccctr_update(&ccmode, ctx, ctr, len, in, got);
                snprintf(what, sizeof(what), "%zu-byte key, %zu blocks + %zu bytes", key_lens[k],
                         block_set[b], tail);
                expect_same(what, want, got, len);
            }
        }
    }
}

/* Counter values that wrap inside the low 32-bit field (the vector batch),
 * inside the low 64-bit field and inside the whole 128-bit block. */
static void test_counter_wrap(void)
{
    static const char *starts[] = {
        "00000000000000000000000000000001", "000000000000000000000000000000f0",
        "00000000000000000000000100000000", "000000000000000000000000fffffff0",
        "000000000000000000000000ffffffc0", "000000000000000000000000ffffffff",
        "0000000000000000fffffffffffffff0", "0000000000000000fffffffffffffffe",
        "fffffffffffffffffffffffffffffff0", "ffffffffffffffffffffffffffffffff",
    };
    static const size_t block_set[] = {1, 8, 16, 17, 32, 64};
    unsigned char key[32];
    unsigned char in[MAX_BYTES];
    unsigned char got[MAX_BYTES];
    unsigned char want[MAX_BYTES];
    unsigned char ctr0[16];
    char what[96];

    fill(key, sizeof(key), 7);
    fill(in, sizeof(in), 8);
    for (size_t s = 0; s < sizeof(starts) / sizeof(starts[0]); s++) {
        for (size_t i = 0; i < 16; i++) {
            unsigned v = 0;

            sscanf(starts[s] + 2 * i, "%2x", &v);
            ctr0[i] = (unsigned char)v;
        }
        for (size_t b = 0; b < sizeof(block_set) / sizeof(block_set[0]); b++) {
            size_t len = 16 * block_set[b];
            struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
            ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
            ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);

            ref_ctr(key, sizeof(key), ctr0, len, in, want);
            (void)ccctr_init(&ccmode, ctx, sizeof(key), key);
            ccctr_set_ctr(&ccmode, ctr, ctr0);
            (void)ccctr_update(&ccmode, ctx, ctr, len, in, got);
            snprintf(what, sizeof(what), "counter %s, %zu blocks", starts[s], block_set[b]);
            expect_same(what, want, got, len);
        }
    }
}

/* The caller's counter block must end up at ctr + blocks after a call that ends
 * on a block boundary. */
static void test_counter_advance(void)
{
    static const char *starts[] = {"000000000000000000000000fffffff8",
                                   "0000000000000000fffffffffffffff8",
                                   "fffffffffffffffffffffffffffffffe"};
    unsigned char key[32];
    unsigned char in[MAX_BYTES];
    unsigned char got[MAX_BYTES];
    unsigned char ctr0[16];
    unsigned char want[16];
    char what[96];

    fill(key, sizeof(key), 9);
    fill(in, sizeof(in), 10);
    for (size_t s = 0; s < sizeof(starts) / sizeof(starts[0]); s++) {
        for (size_t i = 0; i < 16; i++) {
            unsigned v = 0;

            sscanf(starts[s] + 2 * i, "%2x", &v);
            ctr0[i] = (unsigned char)v;
        }
        for (size_t blocks = 1; blocks <= MAX_BLOCKS; blocks++) {
            struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
            ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
            ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);

            memcpy(want, ctr0, sizeof(want));
            for (size_t i = 0; i < blocks; i++) {
                ref_advance(want);
            }
            (void)ccctr_init(&ccmode, ctx, sizeof(key), key);
            ccctr_set_ctr(&ccmode, ctr, ctr0);
            (void)ccctr_update(&ccmode, ctx, ctr, 16 * blocks, in, got);
            snprintf(what, sizeof(what), "counter %s advanced over %zu blocks", starts[s], blocks);
            expect_same(what, want, ctr, 16);
        }
    }
}

/* Every split of a long message into two calls, at every byte offset. */
static void test_streaming_splits(void)
{
    enum { BLOCKS = 40 };
    const size_t len = 16 * BLOCKS;
    unsigned char key[32];
    unsigned char ctr0[16];
    unsigned char in[MAX_BYTES];
    unsigned char got[MAX_BYTES];
    unsigned char want[MAX_BYTES];
    char what[96];

    fill(key, sizeof(key), 11);
    fill(ctr0, sizeof(ctr0), 12);
    fill(in, sizeof(in), 13);
    ref_ctr(key, sizeof(key), ctr0, len, in, want);
    for (size_t split = 0; split <= len; split++) {
        struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
        ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
        ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);

        (void)ccctr_init(&ccmode, ctx, sizeof(key), key);
        ccctr_set_ctr(&ccmode, ctr, ctr0);
        (void)ccctr_update(&ccmode, ctx, ctr, split, in, got);
        (void)ccctr_update(&ccmode, ctx, ctr, len - split, in + split, got + split);
        snprintf(what, sizeof(what), "two calls split at byte %zu", split);
        expect_same(what, want, got, len);
    }
    /* Three calls, and calls that each cross the batch boundary. */
    {
        static const size_t cuts[][3] = {
            {1, 1, 1},   {15, 17, 608},   {16, 16, 608}, {639, 1, 0},
            {0, 640, 0}, {320, 160, 160}, {17, 17, 606}, {33, 607, 0},
        };
        for (size_t c = 0; c < sizeof(cuts) / sizeof(cuts[0]); c++) {
            struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
            ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
            ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);
            size_t at = 0;

            (void)ccctr_init(&ccmode, ctx, sizeof(key), key);
            ccctr_set_ctr(&ccmode, ctr, ctr0);
            for (size_t part = 0; part < 3; part++) {
                (void)ccctr_update(&ccmode, ctx, ctr, cuts[c][part], in + at, got + at);
                at += cuts[c][part];
            }
            snprintf(what, sizeof(what), "three calls %zu/%zu/%zu", cuts[c][0], cuts[c][1],
                     cuts[c][2]);
            expect_same(what, want, got, len);
        }
    }
}

/* More than one batch in one call, at the batch boundary and either side. */
static void test_multi_batch(void)
{
    static const size_t block_set[] = {64, 65, 96, 127, 128, 129, 200};
    unsigned char key[32];
    unsigned char ctr0[16];
    unsigned char in[MAX_BYTES];
    unsigned char got[MAX_BYTES];
    unsigned char want[MAX_BYTES];
    char what[96];

    fill(key, sizeof(key), 14);
    fill(ctr0, sizeof(ctr0), 15);
    fill(in, sizeof(in), 16);
    for (size_t b = 0; b < sizeof(block_set) / sizeof(block_set[0]); b++) {
        size_t len = 16 * block_set[b];
        struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
        ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
        ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);

        if (len > sizeof(in)) {
            fprintf(stderr, "  buffer too small for %zu blocks\n", block_set[b]);
            failed++;
            continue;
        }
        ref_ctr(key, sizeof(key), ctr0, len, in, want);
        (void)ccctr_init(&ccmode, ctx, sizeof(key), key);
        ccctr_set_ctr(&ccmode, ctr, ctr0);
        (void)ccctr_update(&ccmode, ctx, ctr, len, in, got);
        snprintf(what, sizeof(what), "one call, %zu blocks", block_set[b]);
        expect_same(what, want, got, len);
    }
}

/* dst == src: every load of a step must happen before its stores. */
static void test_in_place(void)
{
    static const size_t block_set[] = {1, 8, 16, 17, 64, 65, 128};
    unsigned char key[32];
    unsigned char ctr0[16];
    unsigned char in[MAX_BYTES];
    unsigned char got[MAX_BYTES];
    unsigned char want[MAX_BYTES];
    char what[96];

    fill(key, sizeof(key), 17);
    fill(ctr0, sizeof(ctr0), 18);
    fill(in, sizeof(in), 19);
    for (size_t b = 0; b < sizeof(block_set) / sizeof(block_set[0]); b++) {
        size_t len = 16 * block_set[b];
        struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
        ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
        ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);

        memcpy(got, in, len);
        ref_ctr(key, sizeof(key), ctr0, len, in, want);
        (void)ccctr_init(&ccmode, ctx, sizeof(key), key);
        ccctr_set_ctr(&ccmode, ctr, ctr0);
        (void)ccctr_update(&ccmode, ctx, ctr, len, got, got);
        snprintf(what, sizeof(what), "in place, %zu blocks", block_set[b]);
        expect_same(what, want, got, len);
    }
}

#if defined(__APPLE__)
/* CommonCrypto's CTR with kCCModeOptionCTR_BE takes the IV as the whole 128-bit
 * big-endian counter block, which is the same convention as this library. */
static void cc_ctr(const unsigned char *key, size_t key_len, const unsigned char ctr0[16],
                   size_t nbytes, const unsigned char *in, unsigned char *out, size_t split,
                   int *ok)
{
    CCCryptorRef ref = NULL;
    size_t moved = 0;
    CCCryptorStatus status;

    *ok = 0;
    status = CCCryptorCreateWithMode(kCCEncrypt, kCCModeCTR, kCCAlgorithmAES, ccNoPadding, ctr0,
                                     key, key_len, NULL, 0, 0, kCCModeOptionCTR_BE, &ref);
    if (status != kCCSuccess) {
        return;
    }
    status = CCCryptorUpdate(ref, in, split, out, nbytes, &moved);
    if (status == kCCSuccess) {
        size_t second = 0;

        status =
            CCCryptorUpdate(ref, in + split, nbytes - split, out + split, nbytes - split, &second);
        moved += second;
    }
    CCCryptorRelease(ref);
    *ok = status == kCCSuccess && moved == nbytes;
}

static void test_commoncrypto(void)
{
    static const size_t key_lens[] = {16, 24, 32};
    static const size_t sizes[] = {16, 17, 64, 1024, 1032, 4096};
    unsigned char key[32];
    unsigned char ctr0[16];
    unsigned char in[MAX_BYTES];
    unsigned char got[MAX_BYTES];
    unsigned char want[MAX_BYTES];
    unsigned char big[4096];
    char what[96];

    fill(key, sizeof(key), 20);
    fill(ctr0, sizeof(ctr0), 21);
    fill(in, sizeof(in), 22);
    fill(big, sizeof(big), 23);
    for (size_t k = 0; k < sizeof(key_lens) / sizeof(key_lens[0]); k++) {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
            size_t len = sizes[s];
            int ok = 0;

            if (len > sizeof(big)) {
                continue;
            }
            cc_ctr(key, key_lens[k], ctr0, len, big, want, len / 2, &ok);
            if (!ok) {
                fprintf(stderr, "  CommonCrypto refused a %zu-byte CTR call\n", len);
                failed++;
                continue;
            }
            {
                struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
                ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
                ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);

                (void)ccctr_init(&ccmode, ctx, key_lens[k], key);
                ccctr_set_ctr(&ccmode, ctr, ctr0);
                /* Two calls split mid-message, the way CommonCrypto was fed. */
                (void)ccctr_update(&ccmode, ctx, ctr, len / 2, big, got);
                (void)ccctr_update(&ccmode, ctx, ctr, len - len / 2, big + len / 2, got + len / 2);
            }
            snprintf(what, sizeof(what), "CommonCrypto, %zu-byte key, %zu bytes", key_lens[k], len);
            expect_same(what, want, got, len);
        }
    }
    /* A counter that carries out of the low 32-bit field partway through, and
     * one that walks to the end of the low 64-bit field and stops there.
     * CommonCrypto advances the low 64-bit field only: on a message that would
     * carry into the upper half it wraps to zero instead, which AES of the
     * carried counter shows up as a different block. The 128-bit carry is
     * therefore checked against the oracle in test_counter_wrap, not here. */
    {
        static const char *starts[] = {"000000000000000000000000fffffff8",
                                       "0000000000000000fffffffffffffff8"};
        static const size_t blocks[] = {32, 8};
        for (size_t s = 0; s < sizeof(starts) / sizeof(starts[0]); s++) {
            int ok = 0;
            size_t len = 16 * blocks[s];

            for (size_t i = 0; i < 16; i++) {
                unsigned v = 0;

                sscanf(starts[s] + 2 * i, "%2x", &v);
                ctr0[i] = (unsigned char)v;
            }
            cc_ctr(key, sizeof(key), ctr0, len, in, want, 7, &ok);
            if (!ok) {
                fprintf(stderr, "  CommonCrypto refused the wrap case %s\n", starts[s]);
                failed++;
                continue;
            }
            {
                struct ccmode_ctr ccmode = *ccaes_ctr_crypt_mode();
                ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(&ccmode), ctx);
                ccmode_ctr_iv_decl(ccmode_ctr_iv_size(&ccmode), ctr);

                (void)ccctr_init(&ccmode, ctx, sizeof(key), key);
                ccctr_set_ctr(&ccmode, ctr, ctr0);
                (void)ccctr_update(&ccmode, ctx, ctr, len, in, got);
            }
            snprintf(what, sizeof(what), "CommonCrypto, counter %s", starts[s]);
            expect_same(what, want, got, len);
        }
    }
}
#endif

int main(void)
{
    test_sp800_38a();
    test_lengths();
    test_tails();
    test_counter_wrap();
    test_counter_advance();
    test_streaming_splits();
    test_multi_batch();
    test_in_place();
#if defined(__APPLE__)
    test_commoncrypto();
#endif

    if (streams_checked == 0) {
        fprintf(stderr, "  no stream was checked\n");
        failed++;
    }
    printf("libcc_kext_ctr: %d passed, %d failed (%d streams)\n", passed, failed, streams_checked);
    return failed != 0;
}
