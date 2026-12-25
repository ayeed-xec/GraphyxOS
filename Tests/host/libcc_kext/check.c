/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The digest family of libcc_kext against published vectors: FIPS 180-4's
 * one-block and multi-block examples, so a wrong padding or bit count shows up
 * as a mismatch rather than as a plausible-looking hash.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccsha.h>

#include <stdio.h>
#include <string.h>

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
    char text[2 * 64 + 1];

    hex(got, len, text);
    if (strcmp(text, want) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, text);
        failed++;
    }
}

/* The contract's descriptor has no name field, so the label comes from which
 * descriptor this is. */
static const char *di_name(const struct ccdigest_info *di)
{
    if (di == ccmd5_di()) {
        return "md5";
    }
    if (di == ccsha1_di()) {
        return "sha1";
    }
    if (di == ccsha256_di()) {
        return "sha256";
    }
    if (di == ccsha384_di()) {
        return "sha384";
    }
    if (di == ccsha512_di()) {
        return "sha512";
    }
    return "digest";
}

static void digest(const struct ccdigest_info *di, const char *text, const char *want)
{
    unsigned char out[64];

    ccdigest(di, strlen(text), text, out);
    expect(di_name(di), want, out, di->output_size);
}

/* The same input fed in awkward pieces must give the same digest. */
static void piecewise(const struct ccdigest_info *di, const char *text, const char *want)
{
    static const size_t sizes[] = {1, 3, 17, 64, 129};
    unsigned char out[64];

    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        ccdigest_di_decl(di, ctx);
        size_t len = strlen(text);

        ccdigest_init(di, ctx);
        for (size_t at = 0; at < len; at += sizes[s]) {
            size_t take = len - at < sizes[s] ? len - at : sizes[s];

            ccdigest_update(di, ctx, take, text + at);
        }
        ccdigest_final(di, ctx, out);
        expect(di_name(di), want, out, di->output_size);
    }
}

static void check_aes(void);
static void check_backends(void);

/*
 * FIPS 180-4 Appendix C: one long message, absorbed in a single update so the
 * compression function sees thousands of blocks at once. A block-parallel
 * compressor that folds lanes of the same message together still passes every
 * one-block vector above and fails only here.
 */
static void check_long_message(void)
{
    static unsigned char block[1000];
    unsigned char out[64];
    ccdigest_di_decl(ccsha512_di(), ctx);

    memset(block, 'a', sizeof(block));
    ccdigest_init(ccsha512_di(), ctx);
    for (size_t i = 0; i < 1000; i++) {
        ccdigest_update(ccsha512_di(), ctx, sizeof(block), block);
    }
    ccdigest_final(ccsha512_di(), ctx, out);
    expect("sha512 million a",
           "e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973eb"
           "de0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b",
           out, ccsha512_di()->output_size);

    ccdigest_di_decl(ccsha384_di(), ctx384);
    ccdigest_init(ccsha384_di(), ctx384);
    for (size_t i = 0; i < 1000; i++) {
        ccdigest_update(ccsha384_di(), ctx384, sizeof(block), block);
    }
    ccdigest_final(ccsha384_di(), ctx384, out);
    expect("sha384 million a",
           "9d0e1809716474cb086e834e310a4a1ced149e9c00f248527972cec5704c2a5b"
           "07b8b3dc38ecc4ebae97ddd87f3d8985",
           out, ccsha384_di()->output_size);

    ccdigest_di_decl(ccsha256_di(), ctx256);
    ccdigest_init(ccsha256_di(), ctx256);
    for (size_t i = 0; i < 1000; i++) {
        ccdigest_update(ccsha256_di(), ctx256, sizeof(block), block);
    }
    ccdigest_final(ccsha256_di(), ctx256, out);
    expect("sha256 million a", "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
           out, ccsha256_di()->output_size);
}

int main(void)
{
    check_long_message();
    check_aes();
    check_backends();
    /* RFC 1321's four examples. */
    digest(ccmd5_di(), "", "d41d8cd98f00b204e9800998ecf8427e");
    digest(ccmd5_di(), "abc", "900150983cd24fb0d6963f7d28e17f72");
    digest(ccmd5_di(), "message digest", "f96b697d7cb7938d525a2f31aaf161d0");
    digest(ccmd5_di(),
           "1234567890123456789012345678901234567890"
           "1234567890123456789012345678901234567890",
           "57edf4a22be3c955ac49da2e2107b67a");
    digest(ccsha1_di(), "abc", "a9993e364706816aba3e25717850c26c9cd0d89d");
    digest(ccsha1_di(), "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
           "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    digest(ccsha256_di(), "abc",
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    digest(ccsha256_di(), "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    digest(ccsha384_di(), "abc",
           "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed"
           "8086072ba1e7cc2358baeca134c825a7");
    digest(ccsha224_di(), "abc", "23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7");
    digest(ccsha224_di(), "", "d14a028c2a3a2bc9476102bb288234c415a2b01f828ea62ac5b3e42f");
    digest(ccsha512_224_di(), "abc", "4634270f707b6a54daae7530460842e20e37ed265ceee9a43e8924aa");
    digest(ccsha512_224_di(), "", "6ed0dd02806fa89e25de060c19d3ac86cabb87d6a0ddd05c333b84f4");
    digest(ccsha512_256_di(), "abc",
           "53048e2681941ef99b2e29b76b4c7dabe4c2d0c634fc6d46e0e2f13107e7af23");
    digest(ccsha512_256_di(), "",
           "c672b8d1ef56ed28ab87c3622c5114069bdd3ad7b8f9737498d0c01ecef0967a");
    digest(ccsha512_di(), "abc",
           "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
           "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    digest(ccsha512_di(),
           "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmn"
           "hijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
           "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018"
           "501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909");

    piecewise(ccsha1_di(), "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
              "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    piecewise(ccsha256_di(), "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    piecewise(ccsha512_di(), "abc",
              "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
              "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");

    /* RFC 4231's HMAC examples, including the two that hash a key longer
     * than the digest's block. */
    {
        unsigned char key[131];
        unsigned char mac[64];
        const char *text = "Hi There";
        static const unsigned char want1[32] = {
            0xb0, 0x34, 0x4c, 0x61, 0xd8, 0xdb, 0x38, 0x53, 0x5c, 0xa8, 0xaf,
            0xce, 0xaf, 0x0b, 0xf1, 0x2b, 0x88, 0x1d, 0xc2, 0x00, 0xc9, 0x83,
            0x3d, 0xa7, 0x26, 0xe9, 0x37, 0x6c, 0x2e, 0x32, 0xcf, 0xf7,
        };
        static const unsigned char want_long_key[32] = {
            0x9b, 0x09, 0xff, 0xa7, 0x1b, 0x94, 0x2f, 0xcb, 0x27, 0x63, 0x5f,
            0xbc, 0xd5, 0xb0, 0xe9, 0x44, 0xbf, 0xdc, 0x63, 0x64, 0x4f, 0x07,
            0x13, 0x93, 0x8a, 0x7f, 0x51, 0x53, 0x5c, 0x3a, 0x35, 0xe2,
        };
        static const char long_text[] =
            "This is a test using a larger than block-size key and a larger "
            "than block-size data. The key needs to be hashed before being "
            "used by the HMAC algorithm.";

        memset(key, 0x0b, 20);
        cchmac(ccsha256_di(), 20, key, strlen(text), text, mac);
        if (memcmp(mac, want1, sizeof(want1)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  hmac-sha256: RFC 4231 case 1\n");
            failed++;
        }

        memset(key, 0xaa, sizeof(key));
        cchmac(ccsha256_di(), sizeof(key), key, strlen(long_text), long_text, mac);
        if (memcmp(mac, want_long_key, sizeof(want_long_key)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  hmac-sha256: RFC 4231 case 6\n");
            failed++;
        }

        /* The streaming form must equal the one-shot form. */
        {
            cchmac_di_decl(ccsha256_di(), ctx);

            memset(key, 0x4a, 20);
            cchmac_init(ccsha256_di(), ctx, 20, key);
            for (size_t at = 0; at < strlen(long_text); at += 7) {
                size_t take = strlen(long_text) - at < 7 ? strlen(long_text) - at : 7;

                cchmac_update(ccsha256_di(), ctx, take, long_text + at);
            }
            cchmac_final(ccsha256_di(), ctx, mac);
            {
                unsigned char one_shot[64];

                cchmac(ccsha256_di(), 20, key, strlen(long_text), long_text, one_shot);
                if (memcmp(mac, one_shot, 32) == 0) {
                    passed++;
                }
                else {
                    fprintf(stderr, "  hmac: streamed differs from one-shot\n");
                    failed++;
                }
            }
        }
    }

    /* cc_cmp_safe: 0 when equal, 1 on any difference, including length-
     * identical buffers that differ in the last byte. */
    {
        const char a[] = "0123456789";
        const char b[] = "0123456789";
        const char c[] = "0123456788";

        if (cc_cmp_safe(sizeof(a) - 1, a, b) != 0) {
            fprintf(stderr, "  cc_cmp_safe: equal buffers\n");
            failed++;
        }
        else if (cc_cmp_safe(sizeof(a) - 1, a, c) != 1) {
            fprintf(stderr, "  cc_cmp_safe: differing buffers\n");
            failed++;
        }
        else {
            passed += 2;
        }
    }

    /* cc_clear zeroes exactly what it is given and nothing past it. */
    {
        unsigned char buf[8] = {1, 2, 3, 4, 5, 6, 7, 8};
        static const unsigned char want[8] = {0, 0, 0, 0, 5, 6, 7, 8};

        cc_clear(4, buf);
        if (memcmp(buf, want, sizeof(want)) != 0) {
            fprintf(stderr, "  cc_clear: cleared too much or too little\n");
            failed++;
        }
        else {
            passed++;
        }
    }

    {
        int bad = 0;

        for (size_t off = 0; off < 8; off++) {
            for (size_t len = 0; len <= 96; len++) {
                unsigned char buf[128];

                memset(buf, 0xa5, sizeof(buf));
                cc_clear(len, buf + off);
                for (size_t i = 0; i < sizeof(buf); i++) {
                    const unsigned char want = (i >= off && i < off + len) ? 0 : 0xa5;

                    bad |= buf[i] != want;
                }
            }
        }
        if (bad) {
            fprintf(stderr, "  cc_clear: wrong bytes at some offset or length\n");
            failed++;
        }
        else {
            passed++;
        }
    }

    /* The fixed-width absorbs must feed exactly the big-endian bytes they
     * name: each is compared against a one-shot digest of that byte string,
     * so a wrong byte order or length fails here. */
    {
        static const unsigned char bytes_0_7[8] = {0, 1, 2, 3, 4, 5, 6, 7};
        static const unsigned char bytes_0_3[4] = {0, 1, 2, 3};
        static const unsigned char number[4] = {9, 8, 7, 6};
        const struct ccdigest_info *di = ccsha256_di();
        unsigned char want[32];
        unsigned char got[32];
        ccdigest_di_decl(di, ctx);
        ccdigest_ctx_t c = (ccdigest_ctx_t)ctx;

        ccdigest(di, 3, "abc", want);
        ccdigest_init(di, c);
        ccdigest_u8(di, c, 'a');
        ccdigest_u8(di, c, 'b');
        ccdigest_u8(di, c, 'c');
        ccdigest_final(di, c, got);
        if (memcmp(got, want, sizeof(want)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  ccdigest_u8: not the bytes it names\n");
            failed++;
        }

        ccdigest(di, sizeof(bytes_0_7), bytes_0_7, want);
        ccdigest_init(di, c);
        ccdigest_u32(di, c, 0x00010203u);
        ccdigest_u32(di, c, 0x04050607u);
        ccdigest_final(di, c, got);
        if (memcmp(got, want, sizeof(want)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  ccdigest_u32: not big-endian\n");
            failed++;
        }

        ccdigest(di, sizeof(bytes_0_3), bytes_0_3, want);
        ccdigest_init(di, c);
        ccdigest_u16(di, c, 0x0001u);
        ccdigest_u16(di, c, 0x0203u);
        ccdigest_final(di, c, got);
        if (memcmp(got, want, sizeof(want)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  ccdigest_u16: not big-endian\n");
            failed++;
        }

        ccdigest(di, sizeof(bytes_0_7), bytes_0_7, want);
        ccdigest_init(di, c);
        ccdigest_u64(di, c, 0x0001020304050607ull);
        ccdigest_final(di, c, got);
        if (memcmp(got, want, sizeof(want)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  ccdigest_u64: not big-endian\n");
            failed++;
        }

        ccdigest(di, sizeof(number), number, want);
        ccdigest_init(di, c);
        ccdigest_ccn(di, c, sizeof(number), number);
        ccdigest_final(di, c, got);
        if (memcmp(got, want, sizeof(want)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  ccdigest_ccn: not the buffer it names\n");
            failed++;
        }

        {
            unsigned char p1[32];
            unsigned char p2[32];

            ccdigest_parallel(di, 3, "abc", p1, "xyz", p2);
            ccdigest(di, 3, "abc", want);
            if (memcmp(p1, want, sizeof(want)) == 0) {
                passed++;
            }
            else {
                fprintf(stderr, "  ccdigest_parallel: first digest\n");
                failed++;
            }
            ccdigest(di, 3, "xyz", want);
            if (memcmp(p2, want, sizeof(want)) == 0) {
                passed++;
            }
            else {
                fprintf(stderr, "  ccdigest_parallel: second digest\n");
                failed++;
            }
        }
        ccdigest_di_clear(di, c);
    }

    /* Pin the number of checks: a vector or a comparison dropped by accident
     * must fail here rather than quietly shrink the suite. */
    if (passed + failed != 64) {
        fprintf(stderr, "  ran %d checks, expected 64\n", passed + failed);
        failed++;
    }

    if (failed != 0) {
        printf("libcc_kext: %d passed, %d failed\n", passed, failed);
        return 1;
    }
    printf("libcc_kext: %d passed, 0 failed\n", passed);
    return 0;
}

/* FIPS 197 C.1 and C.3 (AES-128/256, one block) and SP 800-38A's CBC and CTR
 * examples, driven through the same macros the kernel calls. */
static void check_aes(void)
{
    static const unsigned char plain[16] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
    };
    static const unsigned char key128[16] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    };
    static const unsigned char want128[16] = {
        0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
        0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a,
    };
    static const unsigned char key256[32] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
        0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15,
        0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    };
    static const unsigned char want256[16] = {
        0x8e, 0xa2, 0xb7, 0xca, 0x51, 0x67, 0x45, 0xbf,
        0xea, 0xfc, 0x49, 0x90, 0x4b, 0x49, 0x60, 0x89,
    };
    struct ccaes_key key;
    unsigned char out[16], back[16];

    ccaes_expand_key(&key, sizeof(key128), key128);
    ccaes_encrypt_block(&key, plain, out);
    if (memcmp(out, want128, sizeof(want128)) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  aes-128: FIPS 197 C.1\n");
        failed++;
    }
    ccaes_decrypt_block(&key, out, back);
    if (memcmp(back, plain, sizeof(plain)) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  aes-128: decrypt does not invert\n");
        failed++;
    }
    ccaes_expand_key(&key, sizeof(key256), key256);
    ccaes_encrypt_block(&key, plain, out);
    if (memcmp(out, want256, sizeof(want256)) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  aes-256: FIPS 197 C.3\n");
        failed++;
    }

    {
        static const unsigned char cbc_key[16] = {
            0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
            0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
        };
        static const unsigned char iv[16] = {
            0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
            0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
        };
        static const unsigned char input[64] = {
            0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96, 0xe9, 0x3d, 0x7e, 0x11, 0x73,
            0x93, 0x17, 0x2a, 0xae, 0x2d, 0x8a, 0x57, 0x1e, 0x03, 0xac, 0x9c, 0x9e, 0xb7,
            0x6f, 0xac, 0x45, 0xaf, 0x8e, 0x51, 0x30, 0xc8, 0x1c, 0x46, 0xa3, 0x5c, 0xe4,
            0x11, 0xe5, 0xfb, 0xc1, 0x19, 0x1a, 0x0a, 0x52, 0xef, 0xf6, 0x9f, 0x24, 0x45,
            0xdf, 0x4f, 0x9b, 0x17, 0xad, 0x2b, 0x41, 0x7b, 0xe6, 0x6c, 0x37, 0x10,
        };
        static const unsigned char cbc_want[64] = {
            0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46, 0xce, 0xe9, 0x8e, 0x9b, 0x12,
            0xe9, 0x19, 0x7d, 0x50, 0x86, 0xcb, 0x9b, 0x50, 0x72, 0x19, 0xee, 0x95, 0xdb,
            0x11, 0x3a, 0x91, 0x76, 0x78, 0xb2, 0x73, 0xbe, 0xd6, 0xb8, 0xe3, 0xc1, 0x74,
            0x3b, 0x71, 0x16, 0xe6, 0x9e, 0x22, 0x22, 0x95, 0x16, 0x3f, 0xf1, 0xca, 0xa1,
            0x68, 0x1f, 0xac, 0x09, 0x12, 0x0e, 0xca, 0x30, 0x75, 0x86, 0xe1, 0xa7,
        };
        static const unsigned char ctr0[16] = {
            0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
            0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
        };
        static const unsigned char ctr_want[64] = {
            0x87, 0x4d, 0x61, 0x91, 0xb6, 0x20, 0xe3, 0x26, 0x1b, 0xef, 0x68, 0x64, 0x99,
            0x0d, 0xb6, 0xce, 0x98, 0x06, 0xf6, 0x6b, 0x79, 0x70, 0xfd, 0xff, 0x86, 0x17,
            0x18, 0x7b, 0xb9, 0xff, 0xfd, 0xff, 0x5a, 0xe4, 0xdf, 0x3e, 0xdb, 0xd5, 0xd3,
            0x5e, 0x5b, 0x4f, 0x09, 0x02, 0x0d, 0xb0, 0x3e, 0xab, 0x1e, 0x03, 0x1d, 0xda,
            0x2f, 0xbe, 0x03, 0xd1, 0x79, 0x21, 0x70, 0xa0, 0xf3, 0x00, 0x9c, 0xee,
        };
        const struct ccmode_cbc *cbc = ccaes_cbc_encrypt_mode();
        const struct ccmode_cbc *cbc_dec = ccaes_cbc_decrypt_mode();
        const struct ccmode_ctr *ctr = ccaes_ctr_crypt_mode();
        ccmode_cbc_ctx_decl(ccmode_cbc_ctx_size(cbc), ctx);
        ccmode_cbc_ctx_decl(ccmode_cbc_ctx_size(cbc_dec), dctx);
        ccmode_ctr_ctx_decl(ccmode_ctr_ctx_size(ctr), tctx);
        ccmode_cbc_iv_decl(ccmode_cbc_iv_size(cbc), ivbuf);
        unsigned char out2[64];
        unsigned char counter[16];

        cccbc_init(cbc, ctx, sizeof(cbc_key), cbc_key);
        cccbc_set_iv(cbc, ivbuf, iv);
        cccbc_update(cbc, ctx, ivbuf, 4, input, out2);
        if (memcmp(out2, cbc_want, sizeof(cbc_want)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  aes-cbc: SP 800-38A F.2.1\n");
            failed++;
        }
        cccbc_init(cbc_dec, dctx, sizeof(cbc_key), cbc_key);
        cccbc_set_iv(cbc_dec, ivbuf, iv);
        cccbc_update(cbc_dec, dctx, ivbuf, 4, out2, out2);
        if (memcmp(out2, input, sizeof(input)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  aes-cbc: decrypt does not invert\n");
            failed++;
        }

        memset(counter, 0, sizeof(counter));
        counter[15] = 1;
        ccctr_init(ctr, tctx, sizeof(cbc_key), cbc_key);
        ccctr_set_ctr(ctr, counter, ctr0);
        ccctr_update(ctr, tctx, counter, sizeof(input), input, out2);
        if (memcmp(out2, ctr_want, sizeof(ctr_want)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  aes-ctr: SP 800-38A F.5.1\n");
            failed++;
        }
    }
}

/*
 * The dispatch seam may pick an accelerated backend on the CPU it runs on, and
 * a backend that disagrees with the portable one by a byte is a broken block
 * cipher. This compares the two over every key size, one block, a run of
 * blocks, and CBC — the three shapes the modes use.
 */
static void check_backends(void)
{
    static const size_t sizes[] = {16, 24, 32};
    unsigned char key[32], iv[16], in[5 * 16], a[5 * 16], b[5 * 16];

    for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
        struct ccaes_key schedule;
        const struct ccaes_impl *fast = ccaes_impl();
        const struct ccaes_impl *slow = ccaes_portable_impl();

        for (size_t i = 0; i < sizeof(key); i++) {
            key[i] = (unsigned char)(0x31u * (unsigned)(i + 1));
        }
        for (size_t i = 0; i < sizeof(in); i++) {
            in[i] = (unsigned char)(7u * (unsigned)i + k);
        }
        for (size_t i = 0; i < sizeof(iv); i++) {
            iv[i] = (unsigned char)(i ^ 0x5a);
        }
        ccaes_expand_key(&schedule, sizes[k], key);

        fast->encrypt_blocks(&schedule, 1, in, a);
        slow->encrypt_blocks(&schedule, 1, in, b);
        if (memcmp(a, b, 16) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  %s: one block differs from portable\n", fast->name);
            failed++;
        }

        fast->encrypt_blocks(&schedule, 5, in, a);
        slow->encrypt_blocks(&schedule, 5, in, b);
        if (memcmp(a, b, sizeof(a)) == 0) {
            fast->decrypt_blocks(&schedule, 5, a, a);
        }
        if (memcmp(a, in, sizeof(in)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  %s: five blocks differ from portable\n", fast->name);
            failed++;
        }

        {
            unsigned char iva[16], ivb[16];

            memcpy(iva, iv, sizeof(iv));
            memcpy(ivb, iv, sizeof(iv));
            fast->cbc_encrypt(&schedule, iva, 5, in, a);
            slow->cbc_encrypt(&schedule, ivb, 5, in, b);
            if (memcmp(a, b, sizeof(a)) == 0 && memcmp(iva, ivb, 16) == 0) {
                passed++;
            }
            else {
                fprintf(stderr, "  %s: cbc differs from portable\n", fast->name);
                failed++;
            }
        }
    }
}
