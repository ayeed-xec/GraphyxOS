/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The riscv64 SHA-256 backend (Zknh) against the portable oracle and the
 * published FIPS 180-4 vectors. Cross-compiled for riscv64 and run under
 * qemu, which is the only riscv64 available to this machine: a pass here is a
 * pass on qemu's model of Zknh, not on silicon.
 */

#include <corecrypto/ccdigest.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void ccsha256_compress_portable(ccdigest_state_t state, size_t nblocks, const void *data);
extern void ccsha256_compress_zknh(ccdigest_state_t state, size_t nblocks, const void *data);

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
            printf("FAIL bad test constant\n");
            exit(1);
        }
        out[i] = (unsigned char)v;
    }
}

static uint64_t rng_state = 0x2545f4914f6cdd1dull;

static void random_block(unsigned char *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        rng_state ^= rng_state << 13;
        rng_state ^= rng_state >> 7;
        rng_state ^= rng_state << 17;
        out[i] = (unsigned char)rng_state;
    }
}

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
    unsigned char got[32], want[32];
    unsigned char *million = malloc(1000000);
    static const char *abc = "abc";
    static const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";

    from_hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", want,
             sizeof(want));
    sha256_digest(ccsha256_compress_zknh, (const unsigned char *)abc, 3, got);
    verdict("SHA-256(abc) FIPS 180-4 B.1", got, want, sizeof(want));

    from_hex("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", want,
             sizeof(want));
    sha256_digest(ccsha256_compress_zknh, (const unsigned char *)two, strlen(two), got);
    verdict("SHA-256(two-block) FIPS 180-4 B.2", got, want, sizeof(want));

    if (million == 0) {
        printf("FAIL out of memory\n");
        exit(1);
    }
    memset(million, 'a', 1000000);
    from_hex("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", want,
             sizeof(want));
    sha256_digest(ccsha256_compress_zknh, million, 1000000, got);
    verdict("SHA-256(million a) FIPS 180-4 B.3", got, want, sizeof(want));
    free(million);
}

static void sha256_random(void)
{
    for (int i = 0; i < 200; i++) {
        unsigned char block[64], got[CCK_MAX_STATE], want[CCK_MAX_STATE];
        unsigned char sa[CCK_MAX_STATE] CC_ALIGNED(8), sb[CCK_MAX_STATE] CC_ALIGNED(8);

        random_block(block, sizeof(block));
        memset(sa, 0, sizeof(sa));
        memset(sb, 0, sizeof(sb));
        memcpy(sa, sha256_iv, sizeof(sha256_iv));
        memcpy(sb, sha256_iv, sizeof(sha256_iv));

        ccsha256_compress_zknh((ccdigest_state_t)sa, 1, block);
        ccsha256_compress_portable((ccdigest_state_t)sb, 1, block);
        memcpy(got, sa, 32);
        memcpy(want, sb, 32);
        verdict("SHA-256 compress vs oracle", got, want, 32);
    }
}

int main(void)
{
    sha256_vectors();
    sha256_random();

    printf("libcc_kext_riscv64: %u passed, %u failed\n", passed, failed);

    return failed == 0 ? 0 : 1;
}
