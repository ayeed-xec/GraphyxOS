/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/ccdigest.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsha2.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MAXLEN 16449

static uint64_t rng = 0x9e3779b97f4a7c15ULL;

static uint32_t rnd32(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}

static size_t piece(size_t left)
{
    size_t take = (rnd32() & 3) == 0 ? rnd32() % 9 : rnd32() % 400;

    if (take > left || (rnd32() & 7) == 0) {
        take = left;
    }
    return take;
}

static int one_digest(const struct ccdigest_info *di, const unsigned char *msg, size_t len)
{
    ccdigest_di_decl(di, ctx);
    unsigned char a[64], b[64], mac[64];
    int bad = 0;

    ccdigest(di, len, msg, a);
    ccdigest_init(di, ctx);
    for (size_t done = 0; done < len;) {
        const size_t take = piece(len - done);

        ccdigest_update(di, ctx, take, msg + done);
        done += take;
    }
    ccdigest_final(di, ctx, b);
    bad |= memcmp(a, b, di->output_size) != 0;
    cchmac(di, len % 150, msg, len, msg, mac);
    fwrite(a, 1, di->output_size, stdout);
    fwrite(mac, 1, di->output_size, stdout);
    return bad;
}

static int one_length(size_t len)
{
    static unsigned char buf[MAXLEN + 8];
    unsigned char *msg = buf + len % 8;
    int bad = 0;

    for (size_t i = 0; i < len; i++) {
        msg[i] = (unsigned char)rnd32();
    }
    bad |= one_digest(ccmd5_di(), msg, len);
    bad |= one_digest(ccsha1_di(), msg, len);
    bad |= one_digest(ccsha224_di(), msg, len);
    bad |= one_digest(ccsha256_di(), msg, len);
    bad |= one_digest(ccsha384_di(), msg, len);
    bad |= one_digest(ccsha512_di(), msg, len);
    if (bad) {
        fprintf(stderr, "libcc_kext_digest_diff: self-check failed at %zu bytes\n", len);
    }
    return bad;
}

int main(void)
{
    static const size_t extra[] = {1025, 1087, 1088, 1089, 2048, 4095, 4096, 8191, 16384, MAXLEN};
    int bad = 0;

    for (size_t len = 0; len <= 1024; len++) {
        bad |= one_length(len);
    }
    for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
        bad |= one_length(extra[i]);
    }
    return bad;
}
