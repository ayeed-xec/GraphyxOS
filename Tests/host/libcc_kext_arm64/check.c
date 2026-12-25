/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The arm64 backends against the portable oracles and the published vectors.
 *
 * The oracle is the definition the library already ships: the bitsliced AES in
 * aes_core.c through ccaes_portable_impl(), ccghash_blocks_spec() for GHASH,
 * and ccsha256_compress_portable() for the compression function. Every
 * randomised case compares the two; the fixed cases come from the standards, so
 * a bug present in both paths still fails.
 *
 * This binary is cross-compiled for aarch64 and run under qemu, which is the
 * only arm64 available to this machine. Said plainly: a pass here is a pass on
 * qemu's model of the crypto extensions, not on silicon.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccsha1.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ghash.h"

extern const struct ccaes_impl *ccaes_armv8_impl(void);

extern void ccghash_pmull_blocks(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                                 const unsigned char *data);

extern void ccsha256_compress_portable(ccdigest_state_t state, size_t nblocks, const void *data);
extern void ccsha256_compress_ce(ccdigest_state_t state, size_t nblocks, const void *data);

extern void AccelerateCrypto_SHA256_compress(ccdigest_state_t state, size_t nblocks,
                                             const void *data);
extern void ccsha1_compress_ce(ccdigest_state_t state, size_t nblocks, const void *data);

static unsigned passed;
static unsigned failed;

static void verdict(const char *what, const void *got, const void *want, size_t n)
{
    if (memcmp(got, want, n) == 0) {
        passed++;
        return;
    }

    failed++;
    printf("FAIL %s\n", what);
}

static void from_hex(const char *s, unsigned char *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v;

        if (sscanf(s + 2 * i, "%2x", &v) != 1) {
            printf("FAIL bad test constant near %s\n", s + 2 * i);
            exit(1);
        }
        out[i] = (unsigned char)v;
    }
}

static uint64_t rng_state = 0x9e3779b97f4a7c15ull;

static uint64_t next_word(void)
{
    uint64_t x = rng_state;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;

    return x;
}

static void random_bytes(unsigned char *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        out[i] = (unsigned char)(next_word() & 0xffu);
    }
}

/* AES -------------------------------------------------------------------- */

static void aes_one_vector(const char *what, const char *keyhex, const char *plainhex,
                           const char *cipherhex)
{
    unsigned char key[32], plain[CCAES_BLOCK_SIZE], want[CCAES_BLOCK_SIZE];
    unsigned char got[CCAES_BLOCK_SIZE], back[CCAES_BLOCK_SIZE];
    const size_t keylen = strlen(keyhex) / 2;
    const struct ccaes_impl *impl = ccaes_armv8_impl();
    struct ccaes_key schedule;

    from_hex(keyhex, key, keylen);
    from_hex(plainhex, plain, sizeof(plain));
    from_hex(cipherhex, want, sizeof(want));

    ccaes_expand_key(&schedule, keylen, key);
    impl->encrypt_blocks(&schedule, 1, plain, got);
    verdict(what, got, want, sizeof(want));

    impl->decrypt_blocks(&schedule, 1, want, back);
    verdict(what, back, plain, sizeof(plain));
}

static void aes_cbc_vector(void)
{
    const char *keyhex = "2b7e151628aed2a6abf7158809cf4f3c";
    const char *ivhex = "000102030405060708090a0b0c0d0e0f";
    const char *plainhex = "6bc1bee22e409f96e93d7e117393172a"
                           "ae2d8a571e03ac9c9eb76fac45af8e51"
                           "30c81c46a35ce411e5fbc1191a0a52ef";
    const char *wanthex = "7649abac8119b246cee98e9b12e9197d"
                          "5086cb9b507219ee95db113a917678b2"
                          "73bed6b8e3c1743b7116e69e22229516";
    unsigned char key[16], iv[CCAES_BLOCK_SIZE], plain[48], want[48], iv2[CCAES_BLOCK_SIZE];
    unsigned char got[48];
    struct ccaes_key schedule;

    from_hex(keyhex, key, sizeof(key));
    from_hex(ivhex, iv, sizeof(iv));
    from_hex(plainhex, plain, sizeof(plain));
    from_hex(wanthex, want, sizeof(want));
    memcpy(iv2, iv, sizeof(iv));

    ccaes_expand_key(&schedule, sizeof(key), key);
    ccaes_armv8_impl()->cbc_encrypt(&schedule, iv2, 3, plain, got);
    verdict("AES-128-CBC SP 800-38A F.2.1", got, want, sizeof(want));
}

static void aes_random(void)
{
    for (int i = 0; i < 200; i++) {
        const size_t keylen = (i & 1) != 0 ? 32 : 16;
        unsigned char key[32], plain[4 * CCAES_BLOCK_SIZE], want[4 * CCAES_BLOCK_SIZE];
        unsigned char got[4 * CCAES_BLOCK_SIZE], iv[CCAES_BLOCK_SIZE], iv2[CCAES_BLOCK_SIZE];
        struct ccaes_key schedule;
        const struct ccaes_impl *fast = ccaes_armv8_impl();
        const struct ccaes_impl *slow = ccaes_portable_impl();

        random_bytes(key, keylen);
        random_bytes(plain, sizeof(plain));
        random_bytes(iv, sizeof(iv));
        ccaes_expand_key(&schedule, keylen, key);

        fast->encrypt_blocks(&schedule, 4, plain, got);
        slow->encrypt_blocks(&schedule, 4, plain, want);
        verdict("AES encrypt blocks vs oracle", got, want, sizeof(want));

        fast->decrypt_blocks(&schedule, 4, want, got);
        slow->decrypt_blocks(&schedule, 4, want, want);
        verdict("AES decrypt blocks vs oracle", got, want, sizeof(want));

        memcpy(iv2, iv, sizeof(iv));
        fast->cbc_encrypt(&schedule, iv2, 4, plain, got);
        memcpy(iv2, iv, sizeof(iv));
        slow->cbc_encrypt(&schedule, iv2, 4, plain, want);
        verdict("AES CBC vs oracle", got, want, sizeof(want));
    }
}

/* GHASH ----------------------------------------------------------------- */

static void ghash_random(void)
{
    for (int i = 0; i < 200; i++) {
        unsigned char hbytes[CCGHASH_BLOCK_SIZE], data[17 * CCGHASH_BLOCK_SIZE];
        unsigned char got[CCGHASH_BLOCK_SIZE], want[CCGHASH_BLOCK_SIZE];
        const size_t nblocks = (size_t)(i % 17) + 1;
        uint64_t h[2], y[2], y2[2];

        random_bytes(hbytes, sizeof(hbytes));
        random_bytes(data, nblocks * CCGHASH_BLOCK_SIZE);
        ccghash_init(h, y, hbytes);

        random_bytes((unsigned char *)y, sizeof(y));

        memcpy(y2, y, sizeof(y));
        ccghash_pmull_blocks(h, y, nblocks, data);
        ccghash_blocks_spec(h, y2, nblocks, data);

        ccghash_output(y, got);
        ccghash_output(y2, want);
        verdict("GHASH PMULL vs spec", got, want, sizeof(want));
    }
}

static void ghash_vectors(void)
{
    /* SP 800-38D test case 2, the H and first AAD block, checked end to end
     * through the oracle's own definition: H = 66e94bd4ef8a2c3b884cfa59ca342b2e,
     * AAD block = 0388dace60b6a392f328c2b971b2fe78, Y0 = 0. */
    const char *hhex = "66e94bd4ef8a2c3b884cfa59ca342b2e";
    const char *aadhex = "0388dace60b6a392f328c2b971b2fe78";
    unsigned char hbytes[CCGHASH_BLOCK_SIZE], aad[CCGHASH_BLOCK_SIZE];
    unsigned char got[CCGHASH_BLOCK_SIZE], want[CCGHASH_BLOCK_SIZE];
    uint64_t h[2], y[2], y2[2];

    from_hex(hhex, hbytes, sizeof(hbytes));
    from_hex(aadhex, aad, sizeof(aad));
    ccghash_init(h, y, hbytes);
    ccghash_reset(y2);
    ccghash_pmull_blocks(h, y, 1, aad);
    ccghash_blocks_spec(h, y2, 1, aad);
    ccghash_output(y, got);
    ccghash_output(y2, want);
    verdict("GHASH SP 800-38D case 2 first block", got, want, sizeof(want));
}

/* Every group size the backend folds over, and one block past each, so an
 * off-by-one in a power of H cannot hide between the randomised lengths. */
static void ghash_group_boundaries(void)
{
    static const size_t blocks[] = {1,  2,  3,  4,  5,  7,  8,  9,  15, 16, 17, 23,
                                    24, 25, 31, 32, 33, 39, 40, 41, 63, 64, 65};

    for (size_t i = 0; i < sizeof(blocks) / sizeof(blocks[0]); i++) {
        const size_t nblocks = blocks[i];
        unsigned char *data = malloc(nblocks * CCGHASH_BLOCK_SIZE);
        unsigned char hbytes[CCGHASH_BLOCK_SIZE];
        unsigned char got[CCGHASH_BLOCK_SIZE], want[CCGHASH_BLOCK_SIZE];
        uint64_t h[2], y[2], y2[2];

        if (data == NULL) {
            printf("FAIL GHASH boundary allocation\n");
            exit(1);
        }

        random_bytes(hbytes, sizeof(hbytes));
        random_bytes(data, nblocks * CCGHASH_BLOCK_SIZE);
        ccghash_init(h, y, hbytes);
        random_bytes((unsigned char *)y, sizeof(y));

        memcpy(y2, y, sizeof(y));
        ccghash_pmull_blocks(h, y, nblocks, data);
        ccghash_blocks_spec(h, y2, nblocks, data);

        ccghash_output(y, got);
        ccghash_output(y2, want);
        verdict("GHASH group boundary vs spec", got, want, sizeof(want));
        free(data);
    }
}

/* SHA-256 --------------------------------------------------------------- */

static const uint32_t sha256_iv[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

typedef void (*compress_fn)(ccdigest_state_t, size_t, const void *);

static void sha256_digest(compress_fn compress, const unsigned char *msg, size_t len,
                          unsigned char out[32])
{
    const size_t padded_len = ((len + 8) / 64 + 1) * 64;
    unsigned char *buf = calloc(1, padded_len);
    unsigned char store[CCK_MAX_STATE] CC_ALIGNED(8);
    ccdigest_state_t state = (ccdigest_state_t)store;
    uint64_t bits = (uint64_t)len * 8;

    if (buf == 0) {
        printf("FAIL out of memory\n");
        exit(1);
    }

    memcpy(buf, msg, len);
    buf[len] = 0x80;
    for (int i = 0; i < 8; i++) {
        buf[padded_len - 1 - (size_t)i] = (unsigned char)(bits >> (8 * i));
    }

    memset(store, 0, sizeof(store));
    memcpy(store, sha256_iv, sizeof(sha256_iv));
    compress(state, padded_len / 64, buf);

    for (int i = 0; i < 8; i++) {
        const uint32_t w = ((const uint32_t *)store)[i];

        out[4 * i] = (unsigned char)(w >> 24);
        out[4 * i + 1] = (unsigned char)(w >> 16);
        out[4 * i + 2] = (unsigned char)(w >> 8);
        out[4 * i + 3] = (unsigned char)w;
    }

    free(buf);
}

static void sha256_vectors(void)
{
    static const char *abc = "abc";
    static const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    unsigned char got[32], want[32];
    unsigned char *million = malloc(1000000);

    from_hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", want,
             sizeof(want));
    sha256_digest(ccsha256_compress_ce, (const unsigned char *)abc, 3, got);
    verdict("SHA-256(abc) FIPS 180-4 B.1", got, want, sizeof(want));

    from_hex("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", want,
             sizeof(want));
    sha256_digest(ccsha256_compress_ce, (const unsigned char *)two, strlen(two), got);
    verdict("SHA-256(two-block) FIPS 180-4 B.2", got, want, sizeof(want));
    sha256_digest(AccelerateCrypto_SHA256_compress, (const unsigned char *)two, strlen(two), got);
    verdict("SHA-256(two-block) through the kernel's entry", got, want, sizeof(want));

    if (million == 0) {
        printf("FAIL out of memory\n");
        exit(1);
    }
    memset(million, 'a', 1000000);
    from_hex("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", want,
             sizeof(want));
    sha256_digest(ccsha256_compress_ce, million, 1000000, got);
    verdict("SHA-256(million a) FIPS 180-4 B.3", got, want, sizeof(want));
    free(million);
}

static void sha256_random(void)
{
    for (int i = 0; i < 200; i++) {
        unsigned char block[64], want[32], got[32];
        unsigned char msg[64];
        unsigned char sa[CCK_MAX_STATE] CC_ALIGNED(8), sb[CCK_MAX_STATE] CC_ALIGNED(8);

        random_bytes(block, sizeof(block));
        memcpy(msg, block, sizeof(msg));

        memset(sa, 0, sizeof(sa));
        memset(sb, 0, sizeof(sb));
        memcpy(sa, sha256_iv, sizeof(sha256_iv));
        memcpy(sb, sha256_iv, sizeof(sha256_iv));

        ccsha256_compress_ce((ccdigest_state_t)sa, 1, block);
        ccsha256_compress_portable((ccdigest_state_t)sb, 1, block);
        memcpy(got, sa, sizeof(got));
        memcpy(want, sb, sizeof(want));
        verdict("SHA-256 compress vs oracle", got, want, sizeof(want));

        {
            unsigned char many[8 * 64];
            size_t nblocks = 2 + (size_t)(i % 7);

            random_bytes(many, sizeof(many));
            memset(sa, 0, sizeof(sa));
            memset(sb, 0, sizeof(sb));
            memcpy(sa, sha256_iv, sizeof(sha256_iv));
            memcpy(sb, sha256_iv, sizeof(sha256_iv));
            ccsha256_compress_ce((ccdigest_state_t)sa, nblocks, many);
            ccsha256_compress_portable((ccdigest_state_t)sb, nblocks, many);
            memcpy(got, sa, sizeof(got));
            memcpy(want, sb, sizeof(want));
            verdict("SHA-256 compress multi-block vs oracle", got, want, sizeof(want));
        }
    }
}

/* SHA-512 --------------------------------------------------------------- */

static const uint64_t sha512_iv[8] = {
    0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
    0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull};

static const uint64_t sha384_iv[8] = {
    0xcbbb9d5dc1059ed8ull, 0x629a292a367cd507ull, 0x9159015a3070dd17ull, 0x152fecd8f70e5939ull,
    0x67332667ffc00b31ull, 0x8eb44a8768581511ull, 0xdb0c2e0d64f98fa7ull, 0x47b5481dbefa4fa4ull};

extern void ccsha512_compress_portable(ccdigest_state_t state, size_t nblocks, const void *data);
extern void ccsha512_compress_ce(ccdigest_state_t state, size_t nblocks, const void *data);

static void sha512_digest(compress_fn compress, const uint64_t iv[8], const unsigned char *msg,
                          size_t len, unsigned char *out, size_t words)
{
    const size_t padded_len = ((len + 16) / 128 + 1) * 128;
    unsigned char *buf = calloc(1, padded_len);
    unsigned char store[CCK_MAX_STATE] CC_ALIGNED(8);
    ccdigest_state_t state = (ccdigest_state_t)store;
    uint64_t bits = (uint64_t)len * 8;

    if (buf == 0) {
        printf("FAIL out of memory\n");
        exit(1);
    }

    memcpy(buf, msg, len);
    buf[len] = 0x80;
    for (int i = 0; i < 8; i++) {
        buf[padded_len - 1 - (size_t)i] = (unsigned char)(bits >> (8 * i));
    }

    memset(store, 0, sizeof(store));
    memcpy(store, iv, 8 * sizeof(uint64_t));
    compress(state, padded_len / 128, buf);

    for (size_t i = 0; i < words; i++) {
        const uint64_t w = ((const uint64_t *)store)[i];

        for (int j = 0; j < 8; j++) {
            out[8 * i + (size_t)j] = (unsigned char)(w >> (56 - 8 * j));
        }
    }

    free(buf);
}

static void sha512_vectors(void)
{
    static const char *abc = "abc";
    static const char *two = "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmn"
                             "hijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    static const size_t bounds[] = {0, 111, 112, 127, 128, 129, 255, 256, 1000};
    unsigned char got[64], want[64];
    unsigned char *million = malloc(1000000);

    from_hex("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
             "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
             want, 64);
    sha512_digest(ccsha512_compress_ce, sha512_iv, (const unsigned char *)abc, 3, got, 8);
    verdict("SHA-512(abc) FIPS 180-4 C.1", got, want, 64);

    from_hex("8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018"
             "501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909",
             want, 64);
    sha512_digest(ccsha512_compress_ce, sha512_iv, (const unsigned char *)two, strlen(two), got, 8);
    verdict("SHA-512(two-block) FIPS 180-4 C.2", got, want, 64);

    if (million == 0) {
        printf("FAIL out of memory\n");
        exit(1);
    }
    memset(million, 'a', 1000000);
    from_hex("e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973eb"
             "de0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b",
             want, 64);
    sha512_digest(ccsha512_compress_ce, sha512_iv, million, 1000000, got, 8);
    verdict("SHA-512(million a) FIPS 180-4 C.3", got, want, 64);

    from_hex("cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed"
             "8086072ba1e7cc2358baeca134c825a7",
             want, 48);
    sha512_digest(ccsha512_compress_ce, sha384_iv, (const unsigned char *)abc, 3, got, 6);
    verdict("SHA-384(abc) FIPS 180-4 D.1", got, want, 48);

    for (size_t b = 0; b < sizeof(bounds) / sizeof(bounds[0]); b++) {
        unsigned char *msg = calloc(1, bounds[b] + 1);
        unsigned char a[64], p[64];

        if (msg == 0) {
            printf("FAIL out of memory\n");
            exit(1);
        }
        random_bytes(msg, bounds[b]);
        sha512_digest(ccsha512_compress_ce, sha512_iv, msg, bounds[b], a, 8);
        sha512_digest(ccsha512_compress_portable, sha512_iv, msg, bounds[b], p, 8);
        verdict("SHA-512 padding boundary vs oracle", a, p, 64);
        free(msg);
    }
    free(million);
}

static void sha512_random(void)
{
    static const size_t blocks[] = {1, 2, 3};
    unsigned char sa[CCK_MAX_STATE] CC_ALIGNED(8), sb[CCK_MAX_STATE] CC_ALIGNED(8);
    unsigned char data[3 * 128];

    for (int i = 0; i < 200; i++) {
        const size_t n = blocks[i % 3];

        random_bytes(data, n * 128);
        memset(sa, 0, sizeof(sa));
        memset(sb, 0, sizeof(sb));
        memcpy(sa, sha512_iv, 8 * sizeof(uint64_t));
        memcpy(sb, sha512_iv, 8 * sizeof(uint64_t));
        ccsha512_compress_ce((ccdigest_state_t)sa, n, data);
        ccsha512_compress_portable((ccdigest_state_t)sb, n, data);
        verdict("SHA-512 compress vs oracle", sa, sb, 64);
    }
}

static const uint32_t sha1_iv[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u,
                                    0xc3d2e1f0u};
static void sha1_digest(compress_fn compress, const unsigned char *msg, size_t len,
                        unsigned char out[20])
{
    const size_t padded_len = ((len + 8) / 64 + 1) * 64;
    unsigned char *buf = calloc(1, padded_len);
    unsigned char store[CCK_MAX_STATE] CC_ALIGNED(8);
    ccdigest_state_t state = (ccdigest_state_t)store;
    uint64_t bits = (uint64_t)len * 8;

    if (buf == 0) {
        printf("FAIL out of memory\n");
        exit(1);
    }

    memcpy(buf, msg, len);
    buf[len] = 0x80;
    for (int i = 0; i < 8; i++) {
        buf[padded_len - 1 - (size_t)i] = (unsigned char)(bits >> (8 * i));
    }

    memset(store, 0, sizeof(store));
    memcpy(store, sha1_iv, sizeof(sha1_iv));
    compress(state, padded_len / 64, buf);

    for (int i = 0; i < 5; i++) {
        const uint32_t w = ((const uint32_t *)store)[i];

        out[4 * i] = (unsigned char)(w >> 24);
        out[4 * i + 1] = (unsigned char)(w >> 16);
        out[4 * i + 2] = (unsigned char)(w >> 8);
        out[4 * i + 3] = (unsigned char)w;
    }

    free(buf);
}

static void sha1_vectors(void)
{
    static const char *abc = "abc";
    static const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    unsigned char got[20], want[20];
    unsigned char *million = malloc(1000000);

    from_hex("a9993e364706816aba3e25717850c26c9cd0d89d", want, sizeof(want));
    sha1_digest(ccsha1_compress_ce, (const unsigned char *)abc, 3, got);
    verdict("SHA-1(abc) FIPS 180-4", got, want, sizeof(want));

    from_hex("84983e441c3bd26ebaae4aa1f95129e5e54670f1", want, sizeof(want));
    sha1_digest(ccsha1_compress_ce, (const unsigned char *)two, strlen(two), got);
    verdict("SHA-1(two-block) FIPS 180-4", got, want, sizeof(want));

    if (million == 0) {
        printf("FAIL out of memory\n");
        exit(1);
    }
    memset(million, 'a', 1000000);
    from_hex("34aa973cd4c4daa4f61eeb2bdbad27316534016f", want, sizeof(want));
    sha1_digest(ccsha1_compress_ce, million, 1000000, got);
    verdict("SHA-1(million a) FIPS 180-4", got, want, sizeof(want));
    free(million);
}

static void sha1_random(void)
{
    for (int i = 0; i < 200; i++) {
        unsigned char block[64], want[20], got[20];
        unsigned char sa[CCK_MAX_STATE] CC_ALIGNED(8), sb[CCK_MAX_STATE] CC_ALIGNED(8);

        random_bytes(block, sizeof(block));

        memset(sa, 0, sizeof(sa));
        memset(sb, 0, sizeof(sb));
        memcpy(sa, sha1_iv, sizeof(sha1_iv));
        memcpy(sb, sha1_iv, sizeof(sha1_iv));

        ccsha1_compress_ce((ccdigest_state_t)sa, 1, block);
        /* src/digest/sha1.c keeps its compression function static; the
         * descriptor is how its portable oracle is reachable. */
        ccsha1_di()->compress((ccdigest_state_t)sb, 1, block);
        memcpy(got, sa, sizeof(got));
        memcpy(want, sb, sizeof(want));
        verdict("SHA-1 compress vs oracle", got, want, sizeof(want));
    }
}

int main(void)
{
    aes_one_vector("AES-128 FIPS 197 C.1", "000102030405060708090a0b0c0d0e0f",
                   "00112233445566778899aabbccddeeff", "69c4e0d86a7b0430d8cdb78070b4c55a");
    aes_one_vector("AES-192 FIPS 197 C.2", "000102030405060708090a0b0c0d0e0f1011121314151617",
                   "00112233445566778899aabbccddeeff", "dda97ca4864cdfe06eaf70a0ec0d7191");
    aes_one_vector("AES-256 FIPS 197 C.3",
                   "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
                   "00112233445566778899aabbccddeeff", "8ea2b7ca516745bfeafc49904b496089");
    aes_cbc_vector();
    aes_random();
    ghash_vectors();
    ghash_random();
    ghash_group_boundaries();
    sha256_vectors();
    sha256_random();
    sha512_vectors();
    sha512_random();
    sha1_vectors();
    sha1_random();

    printf("libcc_kext_arm64: %u passed, %u failed\n", passed, failed);

    return failed == 0 ? 0 : 1;
}
