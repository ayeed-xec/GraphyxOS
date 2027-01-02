/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A local performance baseline for Kernel/libcc_kext, through the public
 * entry points the kernel calls. Every primitive is first checked against one
 * published known-answer vector, then timed over 64 KiB with one warm-up and
 * BENCH_REPS timed samples; the table reports the best sample.
 *
 * The AES block rows are a separate 1 MiB measurement: AES-128/256 ECB call
 * ccaes_encrypt_block one block at a time, and AES-128-CBC goes through the
 * ccmode API, matching the shape a caller that hashes or encrypts a bulk
 * buffer uses. They exist as the pre-change baseline for the table-based AES
 * core; the 64 KiB rows above are unchanged.
 *
 * cycles/byte comes from the TSC, whose rate is calibrated against
 * CLOCK_MONOTONIC once per run; it is 0 where the host has no TSC.
 *
 * publickey.c has the rows for keys, in operations a second.
 *
 * Each row is also timed against OpenSSL in the same process. The ratio of the
 * two is what Tools/ci/bench-floor.sh holds to a stored floor, because it can
 * be compared across machines; Tools/ci/bench-compare.sh compares our own speed
 * between two commits on one machine. One process cannot settle either: the
 * stack position it was given at exec changes the speed of the AES block rows
 * by up to a quarter, so both gates read several processes.
 */

#include "bench.h"

#include <corecrypto/cc.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/cchacha.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccsha.h>

#include "cc_cpu.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(BENCH_OPENSSL)
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#endif

#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#include <x86intrin.h>
#define BENCH_HAVE_TSC 1
static void print_cpu(void)
{
    unsigned regs[12] = {0};
    unsigned a = 0, b = 0, c = 0, d = 0;
    char brand[49] = {0};

    if (__get_cpuid_max(0x80000000u, NULL) >= 0x80000004u) {
        for (unsigned leaf = 0; leaf < 3; leaf++) {
            __get_cpuid(0x80000002u + leaf, &regs[4 * leaf], &regs[4 * leaf + 1],
                        &regs[4 * leaf + 2], &regs[4 * leaf + 3]);
        }
        memcpy(brand, regs, 48);
    }
    __get_cpuid_count(7, 0, &a, &b, &c, &d);
    printf("CPU: %s (cpuid 7: ebx %08x ecx %08x)\n", brand, b, c);
}
static uint64_t read_cycles(void)
{
    return __rdtsc();
}
#else
#define BENCH_HAVE_TSC 0
static uint64_t read_cycles(void)
{
    return 0;
}
#endif

#define BENCH_BYTES ((size_t)64 * 1024)
#define BENCH_AES_BYTES ((size_t)1024 * 1024)
/* Every sample covers the same number of bytes, whatever the row's buffer. A
 * shared host loses speed for 100 ms and more at a time, so a row needs many
 * short samples for its best one to miss that; 4 MiB is 0.3 to 8 ms, far above
 * the timer's resolution. */
#define BENCH_SAMPLE_BYTES ((size_t)4 * 1024 * 1024)
#define BENCH_REPS 16
/* An operation on a key is repeated for this long, which is for the slowest of
   them, RSA-4096 with the private exponent, once. */
#define BENCH_KEY_SAMPLE_SECONDS 0.002

/* MiB a second and cycles a byte, or operations a second and cycles for one. */
struct bench_result {
    double speed;
    double cycles;
};

static int passed;
static int failed;

static unsigned char bench_in[BENCH_BYTES];
static unsigned char bench_out[BENCH_BYTES];
static unsigned char aes_in[BENCH_AES_BYTES];
static unsigned char aes_out[BENCH_AES_BYTES];
static volatile unsigned char bench_sink;

static const struct ccdigest_info *sha256_di;
static const struct ccdigest_info *sha512_di;
static const struct ccdigest_info *sha1_di;
static const struct ccdigest_info *md5_di;
static const struct ccmode_cbc *cbc_mode;
static const struct ccmode_gcm *gcm_mode;
static const struct ccmode_chacha20poly1305 *chacha_mode;
static struct ccaes_key aes128_schedule;
static struct ccaes_key aes256_schedule;
static unsigned char aes128_key[16];
static unsigned char aes256_key[32];
static unsigned char cbc_iv_raw[16];
static unsigned char gcm_iv_raw[12];
static unsigned char chacha_nonce[12];
static unsigned char hmac_key[32];

static void hex(const unsigned char *in, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < len; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[2 * len] = '\0';
}

static unsigned char nibble(char c)
{
    return (unsigned char)((c <= '9') ? (c - '0') : (c - 'a' + 10));
}

static size_t unhex(const char *text, unsigned char *out)
{
    size_t n = 0;

    while (text[0] != '\0' && text[1] != '\0') {
        out[n++] = (unsigned char)((nibble(text[0]) << 4) | nibble(text[1]));
        text += 2;
    }
    return n;
}

static void record(const char *what, int ok)
{
    if (ok) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: did not hold\n", what);
        failed++;
    }
}

/* One check: `ok` and the bytes must both match the vector. */
static void check_bytes(const char *what, int ok, const unsigned char *got, size_t len,
                        const char *want_hex)
{
    char text[2 * 160 + 1];

    if (len > 160) {
        fprintf(stderr, "  %s: vector too long\n", what);
        failed++;
        return;
    }
    hex(got, len, text);
    if (ok && strcmp(text, want_hex) == 0) {
        passed++;
        return;
    }
    fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want_hex, text);
    failed++;
}

static void check_digest(const char *what, const struct ccdigest_info *di, const char *want_hex)
{
    unsigned char digest[CCK_MAX_STATE];

    ccdigest(di, 3, "abc", digest);
    check_bytes(what, 1, digest, di->output_size, want_hex);
}

static void check_aes128_cbc(void)
{
    const struct ccmode_cbc *mode = ccaes_cbc_encrypt_mode();
    unsigned char key[16];
    unsigned char raw_iv[16];
    unsigned char plain[16];
    unsigned char got[16];

    unhex("2b7e151628aed2a6abf7158809cf4f3c", key);
    unhex("000102030405060708090a0b0c0d0e0f", raw_iv);
    unhex("6bc1bee22e409f96e93d7e117393172a", plain);

    ccmode_cbc_ctx_decl(mode->size, ctx);
    ccmode_cbc_iv_decl(mode->block_size, iv);
    int ok = cccbc_init(mode, ctx, sizeof(key), key) == 0;
    cccbc_set_iv(mode, iv, raw_iv);
    cccbc_update(mode, ctx, iv, 1, plain, got);
    check_bytes("AES-128-CBC (NIST SP 800-38A F.2.1, block 1)", ok, got, sizeof(got),
                "7649abac8119b246cee98e9b12e9197d");
}

static void check_aes256_gcm(void)
{
    const struct ccmode_gcm *mode = ccaes_gcm_encrypt_mode();
    unsigned char key[32] = {0};
    unsigned char raw_iv[12] = {0};
    unsigned char plain[16] = {0};
    unsigned char got[16];
    unsigned char tag[CCGCM_TAG_SIZE];

    ccgcm_ctx_decl(mode, ctx);
    int ok = ccgcm_init(mode, ctx, sizeof(key), key) == 0;
    ok = ok && ccgcm_set_iv(mode, ctx, sizeof(raw_iv), raw_iv) == 0;
    ok = ok && ccgcm_update(mode, ctx, sizeof(plain), plain, got) == 0;
    ok = ok && ccgcm_finalize(mode, ctx, sizeof(tag), tag) == 0;
    check_bytes("AES-256-GCM ciphertext (NIST GCM, zero key/IV)", ok, got, sizeof(got),
                "cea7403d4d606b6e074ec5d3baf39d18");
    check_bytes("AES-256-GCM tag (NIST GCM, zero key/IV)", ok, tag, sizeof(tag),
                "d0d1c8a799996bf0265b98b5d48ab919");
}

static void check_chacha20poly1305(void)
{
    const struct ccmode_chacha20poly1305 *mode = ccchacha20poly1305_encrypt_mode();
    unsigned char key[32];
    unsigned char nonce[12];
    unsigned char aad[12];
    static const char plain[] =
        "Ladies and Gentlemen of the class of '99: If I could offer you only "
        "one tip for the future, sunscreen would be it.";
    unsigned char got[160];
    unsigned char tag[CCCHACHA20POLY1305_TAG_SIZE];

    unhex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f", key);
    unhex("070000004041424344454647", nonce);
    unhex("50515253c0c1c2c3c4c5c6c7", aad);

    ccchacha20poly1305_ctx_decl(mode, ctx);
    int ok = ccchacha20poly1305_init(mode, ctx, sizeof(key), key) == 0;
    ok = ok && ccchacha20poly1305_set_iv(mode, ctx, nonce) == 0;
    ok = ok && ccchacha20poly1305_aad(mode, ctx, sizeof(aad), aad) == 0;
    ok = ok && ccchacha20poly1305_update(mode, ctx, sizeof(plain) - 1, plain, got) == 0;
    ok = ok && ccchacha20poly1305_finalize(mode, ctx, sizeof(tag), tag) == 0;

    memcpy(got + sizeof(plain) - 1, tag, sizeof(tag));
    check_bytes("ChaCha20-Poly1305 (RFC 8439 2.8.2)", ok, got, (sizeof(plain) - 1) + sizeof(tag),
                "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
                "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
                "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
                "3ff4def08e4b7a9de576d26586cec64b6116"
                "1ae10b594f09e26a7e902ecbd0600691");
}

static void check_chacha20(void)
{
    struct ccchacha20_ctx ctx;
    unsigned char key[32];
    unsigned char nonce[12];
    unsigned char zero[64] = {0};
    unsigned char got[64];

    unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
    unhex("000000090000004a00000000", nonce);
    int ok = ccchacha20_init(&ctx, sizeof(key), key) == 0;
    ok = ok && ccchacha20_set_nonce(&ctx, nonce) == 0;
    ok = ok && ccchacha20_set_counter(&ctx, 1) == 0;
    ok = ok && ccchacha20_crypt(&ctx, sizeof(zero), zero, got) == 0;
    check_bytes("ChaCha20 (RFC 8439 2.3.2)", ok, got, sizeof(got),
                "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
                "d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e");
}

static void check_poly1305(void)
{
    struct ccpoly1305_ctx ctx;
    unsigned char key[32];
    static const char text[] = "Cryptographic Forum Research Group";
    unsigned char tag[16];

    unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b", key);
    ccpoly1305_init(&ctx, key);
    ccpoly1305_update(&ctx, sizeof(text) - 1, text);
    ccpoly1305_finalize(&ctx, tag);
    check_bytes("Poly1305 (RFC 8439 2.5.2)", 1, tag, sizeof(tag),
                "a8061dc1305136c6c22b8baf0c0127a9");
}

static void check_hmac_sha256(void)
{
    unsigned char key[4];
    unsigned char mac[64];

    unhex("4a656665", key); /* "Jefe" */
    cchmac(sha256_di, sizeof(key), key, 28, "what do ya want for nothing?", mac);
    check_bytes("HMAC-SHA256 (RFC 4231 case 2)", 1, mac, sha256_di->output_size,
                "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

/*
 * The OpenSSL reference. Each row is timed here and in libcc_kext in the same
 * process, so the ratio of the two carries across machines, which raw MiB/s
 * does not. Tools/ci/bench-floor.sh compares that ratio with a stored floor.
 */
#if defined(BENCH_OPENSSL)
static unsigned char ref_out[BENCH_AES_BYTES];
static unsigned char ref_tag[16];

static void ref_digest(const EVP_MD *md, const unsigned char *in, size_t len)
{
    unsigned int out_len = 0;

    (void)EVP_Digest(in, len, ref_out, &out_len, md, NULL);
    bench_sink ^= ref_out[0];
}

static void ref_sha256(void)
{
    ref_digest(EVP_sha256(), bench_in, BENCH_BYTES);
}

static void ref_sha512(void)
{
    ref_digest(EVP_sha512(), bench_in, BENCH_BYTES);
}

static void ref_sha1(void)
{
    ref_digest(EVP_sha1(), bench_in, BENCH_BYTES);
}

static void ref_md5(void)
{
    ref_digest(EVP_md5(), bench_in, BENCH_BYTES);
}

/* One EVP call over the whole buffer, unpadded, the shape a bulk caller uses. */
static void ref_cipher(const EVP_CIPHER *cipher, const unsigned char *key, const unsigned char *iv,
                       const unsigned char *in, size_t len)
{
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int out_len = 0;
    int total = 0;

    if (ctx != NULL && EVP_EncryptInit_ex(ctx, cipher, NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 &&
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, iv) == 1 &&
        EVP_EncryptUpdate(ctx, ref_out, &out_len, in, (int)len) == 1) {
        total = out_len;
    }
    EVP_CIPHER_CTX_free(ctx);
    if (total > 0) {
        bench_sink ^= ref_out[total / 2];
    }
}

static void ref_aes128_cbc(void)
{
    ref_cipher(EVP_aes_128_cbc(), aes128_key, cbc_iv_raw, bench_in, BENCH_BYTES);
}

static void ref_aes128_cbc_1mib(void)
{
    ref_cipher(EVP_aes_128_cbc(), aes128_key, cbc_iv_raw, aes_in, BENCH_AES_BYTES);
}

static void ref_aead(const EVP_CIPHER *cipher, const unsigned char *key, const unsigned char *iv)
{
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int out_len = 0;
    int total = 0;

    if (ctx != NULL && EVP_EncryptInit_ex(ctx, cipher, NULL, NULL, NULL) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, 12, NULL) == 1 &&
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, iv) == 1 &&
        EVP_EncryptUpdate(ctx, ref_out, &out_len, bench_in, (int)BENCH_BYTES) == 1) {
        total = out_len;
        out_len = 0;
        (void)EVP_EncryptFinal_ex(ctx, ref_out + total, &out_len);
        (void)EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, (int)sizeof(ref_tag), ref_tag);
    }
    EVP_CIPHER_CTX_free(ctx);
    bench_sink ^= ref_tag[0];
}

static void ref_aes256_gcm(void)
{
    ref_aead(EVP_aes_256_gcm(), aes256_key, gcm_iv_raw);
}

static void ref_chacha20poly1305(void)
{
    ref_aead(EVP_chacha20_poly1305(), aes256_key, chacha_nonce);
}

static void ref_chacha20(void)
{
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    unsigned char iv[16] = {0};
    int out_len = 0;

    memcpy(iv + 4, chacha_nonce, sizeof(chacha_nonce));
    if (ctx != NULL && EVP_EncryptInit_ex(ctx, EVP_chacha20(), NULL, aes256_key, iv) == 1) {
        (void)EVP_EncryptUpdate(ctx, ref_out, &out_len, bench_in, (int)BENCH_BYTES);
    }
    EVP_CIPHER_CTX_free(ctx);
    bench_sink ^= ref_out[BENCH_BYTES / 2];
}

static void ref_poly1305(void)
{
    static EVP_MAC *mac;
    EVP_MAC_CTX *ctx;
    size_t len = 0;

    if (mac == NULL) {
        mac = EVP_MAC_fetch(NULL, "POLY1305", NULL);
    }
    ctx = mac != NULL ? EVP_MAC_CTX_new(mac) : NULL;
    if (ctx != NULL && EVP_MAC_init(ctx, aes256_key, sizeof(aes256_key), NULL) == 1 &&
        EVP_MAC_update(ctx, bench_in, BENCH_BYTES) == 1) {
        (void)EVP_MAC_final(ctx, ref_tag, &len, sizeof(ref_tag));
    }
    EVP_MAC_CTX_free(ctx);
    bench_sink ^= ref_tag[0];
}

static void ref_hmac_sha256(void)
{
    unsigned char mac[EVP_MAX_MD_SIZE];
    unsigned int len = 0;

    (void)HMAC(EVP_sha256(), hmac_key, (int)sizeof(hmac_key), bench_in, BENCH_BYTES, mac, &len);
    bench_sink ^= mac[0];
}

/* One EVP call per 16-byte block, the shape the blockwise rows time. */
static void ref_ecb_blockwise(const EVP_CIPHER *cipher, const unsigned char *key)
{
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int out_len = 0;

    if (ctx != NULL && EVP_EncryptInit_ex(ctx, cipher, NULL, key, NULL) == 1 &&
        EVP_CIPHER_CTX_set_padding(ctx, 0) == 1) {
        for (size_t off = 0; off < BENCH_AES_BYTES; off += CCAES_BLOCK_SIZE) {
            (void)EVP_EncryptUpdate(ctx, ref_out + off, &out_len, aes_in + off, CCAES_BLOCK_SIZE);
        }
        bench_sink ^= ref_out[BENCH_AES_BYTES / 2];
    }
    EVP_CIPHER_CTX_free(ctx);
}

static void ref_aes128_ecb_blockwise(void)
{
    ref_ecb_blockwise(EVP_aes_128_ecb(), aes128_key);
}

static void ref_aes256_ecb_blockwise(void)
{
    ref_ecb_blockwise(EVP_aes_256_ecb(), aes256_key);
}

#endif

static void bench_sha256(void)
{
    unsigned char digest[CCK_MAX_STATE];

    ccdigest(sha256_di, BENCH_BYTES, bench_in, digest);
    bench_sink ^= digest[0];
}

static void bench_sha512(void)
{
    unsigned char digest[CCK_MAX_STATE];

    ccdigest(sha512_di, BENCH_BYTES, bench_in, digest);
    bench_sink ^= digest[0];
}

static void bench_sha1(void)
{
    unsigned char digest[CCK_MAX_STATE];

    ccdigest(sha1_di, BENCH_BYTES, bench_in, digest);
    bench_sink ^= digest[0];
}

static void bench_md5(void)
{
    unsigned char digest[CCK_MAX_STATE];

    ccdigest(md5_di, BENCH_BYTES, bench_in, digest);
    bench_sink ^= digest[0];
}

static void bench_aes128_cbc(void)
{
    ccmode_cbc_ctx_decl(cbc_mode->size, ctx);
    ccmode_cbc_iv_decl(cbc_mode->block_size, iv);

    (void)cccbc_init(cbc_mode, ctx, sizeof(aes128_key), aes128_key);
    cccbc_set_iv(cbc_mode, iv, cbc_iv_raw);
    cccbc_update(cbc_mode, ctx, iv, BENCH_BYTES / CCAES_BLOCK_SIZE, bench_in, bench_out);
    bench_sink ^= bench_out[BENCH_BYTES / 2];
}

/* One block at a time, as a caller doing bulk AES-ECB without a mode would. */
static void bench_aes128_ecb_blockwise(void)
{
    for (size_t off = 0; off < BENCH_AES_BYTES; off += CCAES_BLOCK_SIZE) {
        ccaes_encrypt_block(&aes128_schedule, aes_in + off, aes_out + off);
    }
    bench_sink ^= aes_out[BENCH_AES_BYTES / 2];
}

static void bench_aes256_ecb_blockwise(void)
{
    for (size_t off = 0; off < BENCH_AES_BYTES; off += CCAES_BLOCK_SIZE) {
        ccaes_encrypt_block(&aes256_schedule, aes_in + off, aes_out + off);
    }
    bench_sink ^= aes_out[BENCH_AES_BYTES / 2];
}

static void bench_aes128_cbc_1mib(void)
{
    ccmode_cbc_ctx_decl(cbc_mode->size, ctx);
    ccmode_cbc_iv_decl(cbc_mode->block_size, iv);

    (void)cccbc_init(cbc_mode, ctx, sizeof(aes128_key), aes128_key);
    cccbc_set_iv(cbc_mode, iv, cbc_iv_raw);
    cccbc_update(cbc_mode, ctx, iv, BENCH_AES_BYTES / CCAES_BLOCK_SIZE, aes_in, aes_out);
    bench_sink ^= aes_out[BENCH_AES_BYTES / 2];
}

static void bench_aes256_gcm(void)
{
    unsigned char tag[CCGCM_TAG_SIZE];

    ccgcm_ctx_decl(gcm_mode, ctx);
    (void)ccgcm_init(gcm_mode, ctx, sizeof(aes256_key), aes256_key);
    (void)ccgcm_set_iv(gcm_mode, ctx, sizeof(gcm_iv_raw), gcm_iv_raw);
    (void)ccgcm_update(gcm_mode, ctx, BENCH_BYTES, bench_in, bench_out);
    (void)ccgcm_finalize(gcm_mode, ctx, sizeof(tag), tag);
    bench_sink ^= tag[0];
}

static void bench_chacha20poly1305(void)
{
    unsigned char tag[CCCHACHA20POLY1305_TAG_SIZE];

    ccchacha20poly1305_ctx_decl(chacha_mode, ctx);
    (void)ccchacha20poly1305_init(chacha_mode, ctx, sizeof(aes256_key), aes256_key);
    (void)ccchacha20poly1305_set_iv(chacha_mode, ctx, chacha_nonce);
    (void)ccchacha20poly1305_update(chacha_mode, ctx, BENCH_BYTES, bench_in, bench_out);
    (void)ccchacha20poly1305_finalize(chacha_mode, ctx, sizeof(tag), tag);
    bench_sink ^= tag[0];
}

static void bench_chacha20(void)
{
    struct ccchacha20_ctx ctx;

    (void)ccchacha20_init(&ctx, sizeof(aes256_key), aes256_key);
    (void)ccchacha20_set_nonce(&ctx, chacha_nonce);
    (void)ccchacha20_set_counter(&ctx, 0);
    (void)ccchacha20_crypt(&ctx, BENCH_BYTES, bench_in, bench_out);
    bench_sink ^= bench_out[BENCH_BYTES / 2];
}

static void bench_poly1305(void)
{
    struct ccpoly1305_ctx ctx;
    unsigned char tag[16];

    ccpoly1305_init(&ctx, aes256_key);
    ccpoly1305_update(&ctx, BENCH_BYTES, bench_in);
    ccpoly1305_finalize(&ctx, tag);
    bench_sink ^= tag[0];
}

static void bench_hmac_sha256(void)
{
    unsigned char mac[CCK_MAX_STATE];

    cchmac(sha256_di, sizeof(hmac_key), hmac_key, BENCH_BYTES, bench_in, mac);
    bench_sink ^= mac[0];
}

static double monotonic_seconds(void)
{
    struct timespec ts;

    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

#if BENCH_HAVE_TSC
/* Median of five 50 ms samples, so a scheduling hiccup cannot set the rate. */
static double calibrate_cycles_per_second(void)
{
    enum { samples = 5 };
    double rates[samples];

    for (int i = 0; i < samples; i++) {
        uint64_t cycle0 = read_cycles();
        double start = monotonic_seconds();
        double now;

        do {
            now = monotonic_seconds();
        } while (now - start < 0.05);
        uint64_t cycle1 = read_cycles();
        rates[i] = (double)(cycle1 - cycle0) / (now - start);
    }

    for (int i = 1; i < samples; i++) {
        double value = rates[i];
        int j = i - 1;

        while (j >= 0 && rates[j] > value) {
            rates[j + 1] = rates[j];
            j--;
        }
        rates[j + 1] = value;
    }
    return rates[samples / 2];
}
#endif

/* A reported number is sane when it is finite, positive and not absurd. */
static int ok(double value, double maximum)
{
    return value > 0.0 && value == value && value < maximum;
}

/* One warm-up, then BENCH_REPS timed samples of BENCH_SAMPLE_BYTES each; the
 * fastest sample is reported. */
struct bench_best {
    double seconds;
    uint64_t cycles;
};

static void timed_run(bench_body body, int iters, struct bench_best *best)
{
    uint64_t cycle0 = read_cycles();
    double start = monotonic_seconds();

    for (int i = 0; i < iters; i++) {
        body();
    }
    double elapsed = (monotonic_seconds() - start) / (double)iters;
    uint64_t cycles = (uint64_t)((double)(read_cycles() - cycle0) / (double)iters);

    if (best->seconds < 0.0 || elapsed < best->seconds) {
        best->seconds = elapsed;
        best->cycles = cycles;
    }
}

static struct bench_result best_result(const struct bench_best *best, size_t bytes)
{
    struct bench_result result = {1.0 / best->seconds, (double)best->cycles};

    if (bytes != 0) {
        result.speed *= (double)bytes / (1024.0 * 1024.0);
        result.cycles /= (double)bytes;
    }
    return result;
}

/* How often `body` runs in one sample. */
static int repeats(bench_body body, size_t bytes)
{
    double start, elapsed;

    body();
    if (bytes != 0) {
        return (int)(BENCH_SAMPLE_BYTES / bytes);
    }
    start = monotonic_seconds();
    body();
    elapsed = monotonic_seconds() - start;
    return elapsed < BENCH_KEY_SAMPLE_SECONDS ? 1 + (int)(BENCH_KEY_SAMPLE_SECONDS / elapsed) : 1;
}

static void measure(const struct bench_row *row, struct bench_result *result,
                    struct bench_result *reference)
{
    struct bench_best ours = {-1.0, 0};
    struct bench_best theirs = {-1.0, 0};
    const int iters = repeats(row->body, row->bytes);
    const int ref_iters = row->ref != NULL ? repeats(row->ref, row->bytes) : 0;

    for (int rep = 0; rep < BENCH_REPS; rep++) {
        timed_run(row->body, iters, &ours);
        if (row->ref != NULL) {
            timed_run(row->ref, ref_iters, &theirs);
        }
    }
    *result = best_result(&ours, row->bytes);
    if (row->ref != NULL) {
        *reference = best_result(&theirs, row->bytes);
    }
}

/*
 * The JSON form exists so CI can compare one commit against its parent on the
 * same machine (Tools/ci/bench-compare.sh). Nothing is written unless
 * LIBCC_KEXT_BENCH_JSON names a path.
 */
#define BENCH_JSON_MAX 64
struct bench_json_row {
    const char *name;
    size_t bytes;
    struct bench_result ours;
    double openssl_speed;
    double ratio;
};
static struct bench_json_row json_rows[BENCH_JSON_MAX];
static size_t json_count;

static void write_json(const char *path)
{
    FILE *f = fopen(path, "w");
    size_t i;

    if (f == NULL) {
        fprintf(stderr, "libcc_kext_bench: cannot write %s\n", path);
        return;
    }
    fprintf(f, "{\n  \"schema\": 2,\n  \"results\": [\n");
    for (i = 0; i < json_count; i++) {
        const struct bench_json_row *row = &json_rows[i];
        const char *unit = row->bytes != 0 ? "mib" : "operations";

        fprintf(f,
                "    {\"name\": \"%s\", \"bytes\": %zu, \"%s_per_second\": %.3f, "
                "\"cycles_per_%s\": %.6f, \"openssl_%s_per_second\": %.3f, "
                "\"ratio\": %.6f}%s\n",
                row->name, row->bytes, unit, row->ours.speed,
                row->bytes != 0 ? "byte" : "operation", row->ours.cycles, unit, row->openssl_speed,
                row->ratio, i + 1 < json_count ? "," : "");
    }
    fprintf(f, "  ]\n}\n");
    fclose(f);
}

static void run_row(const struct bench_row *row)
{
    struct bench_result result;
    struct bench_result reference = {0.0, 0.0};
    double ratio = 0.0;
    char ratio_text[16];
    int sane;

    measure(row, &result, &reference);
    sane = ok(result.speed, 1e12);
    if (row->ref != NULL) {
        if (ok(reference.speed, 1e12)) {
            ratio = result.speed / reference.speed;
        }
        sane = sane && ok(ratio, 1e6);
    }
    snprintf(ratio_text, sizeof(ratio_text), "%.2f", ratio);

    if (json_count < BENCH_JSON_MAX) {
        json_rows[json_count++] =
            (struct bench_json_row){row->name, row->bytes, result, reference.speed, ratio};
    }
    else {
        sane = 0;
    }

    printf("%-24s ", row->name);
    if (row->bytes != 0) {
        printf("%6zu ", row->bytes / 1024);
    }
#if BENCH_HAVE_TSC
    printf("%10.2f %12.3f %10s\n", result.speed, result.cycles, ratio_text);
    sane = sane && ok(result.cycles, 1e9);
#else
    printf("%10.2f %12s %10s\n", result.speed, "n/a", ratio_text);
#endif
    record(row->name, sane);
}

int main(void)
{
    static const struct bench_row rows[] = {
        {"SHA-256", bench_sha256, BENCH_REF(ref_sha256), BENCH_BYTES},
        {"SHA-512", bench_sha512, BENCH_REF(ref_sha512), BENCH_BYTES},
        {"SHA-1 (reference)", bench_sha1, BENCH_REF(ref_sha1), BENCH_BYTES},
        {"MD5 (reference)", bench_md5, BENCH_REF(ref_md5), BENCH_BYTES},
        {"AES-128-CBC encrypt", bench_aes128_cbc, BENCH_REF(ref_aes128_cbc), BENCH_BYTES},
        {"AES-256-GCM encrypt", bench_aes256_gcm, BENCH_REF(ref_aes256_gcm), BENCH_BYTES},
        {"ChaCha20-Poly1305", bench_chacha20poly1305, BENCH_REF(ref_chacha20poly1305), BENCH_BYTES},
        {"HMAC-SHA256", bench_hmac_sha256, BENCH_REF(ref_hmac_sha256), BENCH_BYTES},
        {"AES-128-ECB blockwise", bench_aes128_ecb_blockwise, BENCH_REF(ref_aes128_ecb_blockwise),
         BENCH_AES_BYTES},
        {"AES-256-ECB blockwise", bench_aes256_ecb_blockwise, BENCH_REF(ref_aes256_ecb_blockwise),
         BENCH_AES_BYTES},
        {"AES-128-CBC 1 MiB", bench_aes128_cbc_1mib, BENCH_REF(ref_aes128_cbc_1mib),
         BENCH_AES_BYTES},
        {"ChaCha20", bench_chacha20, BENCH_REF(ref_chacha20), BENCH_BYTES},
        {"Poly1305", bench_poly1305, BENCH_REF(ref_poly1305), BENCH_BYTES},
    };

#if defined(BENCH_NO_ACCEL)
    /* The kernel lane (run.sh): the kernel runs the scalar code (ADR-680), so that
     * is what is timed. The library reads this once, at its first call. */
    setenv("CC_NO_ACCEL", "1", 1);
#endif
    sha256_di = ccsha256_di();
    sha512_di = ccsha512_di();
    sha1_di = ccsha1_di();
    md5_di = ccmd5_di();
    cbc_mode = ccaes_cbc_encrypt_mode();
    gcm_mode = ccaes_gcm_encrypt_mode();
    chacha_mode = ccchacha20poly1305_encrypt_mode();

    unhex("000102030405060708090a0b0c0d0e0f", aes128_key);
    unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", aes256_key);
    unhex("000102030405060708090a0b0c0d0e0f", cbc_iv_raw);
    unhex("000102030405060708090a0b", gcm_iv_raw);
    unhex("000102030405060708090a0b", chacha_nonce);
    unhex("0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20", hmac_key);
    for (size_t i = 0; i < BENCH_BYTES; i++) {
        bench_in[i] = (unsigned char)(i * 31u + 7u);
    }
    for (size_t i = 0; i < BENCH_AES_BYTES; i++) {
        aes_in[i] = (unsigned char)(i * 31u + 7u);
    }
    ccaes_expand_key(&aes128_schedule, sizeof(aes128_key), aes128_key);
    ccaes_expand_key(&aes256_schedule, sizeof(aes256_key), aes256_key);

    check_digest("SHA-256 (FIPS 180-4 \"abc\")", sha256_di,
                 "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    check_digest("SHA-512 (FIPS 180-4 \"abc\")", sha512_di,
                 "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                 "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    check_digest("SHA-1 (FIPS 180-4 \"abc\")", sha1_di, "a9993e364706816aba3e25717850c26c9cd0d89d");
    check_digest("MD5 (RFC 1321 \"abc\")", md5_di, "900150983cd24fb0d6963f7d28e17f72");
    check_aes128_cbc();
    check_aes256_gcm();
    check_chacha20poly1305();
    check_chacha20();
    check_poly1305();
    check_hmac_sha256();

#if BENCH_HAVE_TSC
    double cycles_per_second = calibrate_cycles_per_second();
    double gigahertz = cycles_per_second / 1e9;

    printf("libcc_kext bench: 64 KiB per operation (AES block rows: 1 MiB), best of %d samples "
           "after one warm-up\n",
           BENCH_REPS);
    printf("TSC: %.3f GHz (calibrated against CLOCK_MONOTONIC)\n", gigahertz);
    print_cpu();
    printf("library features: %08x\n", (unsigned)cc_cpu_features()->have);
#if defined(BENCH_OPENSSL)
    printf("reference: %s\n", OpenSSL_version(OPENSSL_VERSION));
#endif
    printf("\n");
#else
    printf("libcc_kext bench: 64 KiB per operation (AES block rows: 1 MiB), best of %d samples "
           "after one warm-up\n",
           BENCH_REPS);
    printf("TSC: unavailable on this architecture; cycles/byte not reported\n\n");
#endif
    printf("%-24s %6s %10s %12s %10s\n", "primitive", "KiB", "MiB/s", "cycles/byte", "x OpenSSL");
    printf("%-24s %6s %10s %12s %10s\n", "------------------------", "------", "----------",
           "------------", "---------");

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        run_row(&rows[i]);
    }
    {
        size_t count;
        const struct bench_row *keys = public_key_rows(&count);

        printf("\n%-24s %10s %12s %10s\n", "operation", "a second", "cycles", "x OpenSSL");
        for (size_t i = 0; i < count; i++) {
            run_row(&keys[i]);
        }
        record("public-key operations", public_key_rows_worked());
    }

    {
        const char *json_path = getenv("LIBCC_KEXT_BENCH_JSON");

        if (json_path != NULL) {
            write_json(json_path);
        }
    }

    printf("\nlibcc_kext_bench: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
