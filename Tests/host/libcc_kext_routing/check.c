/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every arm64 primitive whose feature bit is set must be reached through its
 * backend, not the scalar oracle. The probe once reported the wrong word and
 * the library fell back to portable C with nothing failing, so this check
 * watches the other end: it drives each primitive once through its public
 * entry point and requires the backend entry point the seam calls to have run.
 *
 * One primitive per pass, so a bit that fires for the wrong algorithm fails
 * too. With CC_NO_ACCEL in the environment the word must be empty and no
 * backend may run at all.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccpoly1305.h>
#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsha3.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cc_cpu.h"
#include "ghash.h"
#include "route.h"

static unsigned passed;
static unsigned failed;

static void require(const char *what, unsigned taken, unsigned want)
{
    if (taken == want) {
        passed++;
        return;
    }

    failed++;
    printf("FAIL %s: routed 0x%02x, want 0x%02x\n", what, taken, want);
}

static void digest(const struct ccdigest_info *di, const unsigned char *msg, size_t len)
{
    unsigned char out[64];

    ccdigest(di, len, msg, out);
}

static void drive_sha1(unsigned char *msg, size_t len)
{
    digest(ccsha1_di(), msg, len);
}

static void drive_sha256(unsigned char *msg, size_t len)
{
    digest(ccsha256_di(), msg, len);
}

static void drive_sha512(unsigned char *msg, size_t len)
{
    digest(ccsha512_di(), msg, len);
}

static void drive_sha3_256(unsigned char *msg, size_t len)
{
    digest(ccsha3_256_di(), msg, len);
}

static void drive_ghash(unsigned char *msg, size_t len)
{
    uint64_t h[2], y[2];

    ccghash_init(h, y, msg);
    ccghash_blocks(h, y, len / CCGHASH_BLOCK_SIZE, msg);
}

static void drive_chacha(unsigned char *msg, size_t len)
{
    struct ccchacha20_ctx ctx;
    unsigned char out[256];

    if (len > sizeof(out)) {
        len = sizeof(out);
    }
    ccchacha20_init(&ctx, 32, msg);
    ccchacha20_set_nonce(&ctx, msg);
    ccchacha20_crypt(&ctx, len, msg, out);
}

static void drive_poly1305(unsigned char *msg, size_t len)
{
    struct ccpoly1305_ctx ctx;
    unsigned char tag[16];

    ccpoly1305_init(&ctx, msg);
    ccpoly1305_update(&ctx, len, msg);
    ccpoly1305_finalize(&ctx, tag);
}

static void drive_aes(unsigned char *msg, size_t len)
{
    struct ccaes_key key;
    unsigned char out[16];
    const struct ccaes_impl *impl = ccaes_impl();

    (void)len;
    ccaes_expand_key(&key, 32, msg);
    impl->encrypt_blocks(&key, 1, msg, out);
}

static const struct {
    const char *name;
    unsigned bit;
    unsigned feature;
    void (*drive)(unsigned char *, size_t);
} primitives[] = {
    {"sha1", ROUTE_SHA1, CC_CPU_ARM_SHA1, drive_sha1},
    {"sha256", ROUTE_SHA256, CC_CPU_ARM_SHA2, drive_sha256},
    {"sha512", ROUTE_SHA512, CC_CPU_ARM_SHA512, drive_sha512},
    {"sha3", ROUTE_KECCAK, CC_CPU_ARM_SHA3, drive_sha3_256},
    {"ghash", ROUTE_GHASH, CC_CPU_ARM_PMULL, drive_ghash},
    {"chacha20", ROUTE_CHACHA, CC_CPU_ARM_NEON, drive_chacha},
    {"poly1305", ROUTE_POLY1305, CC_CPU_ARM_NEON, drive_poly1305},
    {"aes", ROUTE_AES, CC_CPU_ARM_AES, drive_aes},
};

int main(void)
{
    unsigned char msg[256];
    uint32_t have = cc_cpu_features()->have;
    size_t i;

    for (i = 0; i < sizeof(msg); i++) {
        msg[i] = (unsigned char)(i * 7 + 1);
    }

    for (i = 0; i < sizeof(primitives) / sizeof(primitives[0]); i++) {
        unsigned want = (have & primitives[i].feature) != 0 ? primitives[i].bit : 0;

        route_reset();
        primitives[i].drive(msg, sizeof(msg));
        require(primitives[i].name, route_taken(), want);
    }

    printf("libcc_kext_routing: %u passed, %u failed (feature word 0x%08x), %u arm64 "
           "primitives\n",
           passed, failed, have, passed + failed > 0 ? (unsigned)(passed + failed) : 0);

    return failed == 0 && passed > 0 ? 0 : 1;
}
