/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccsha3.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MAXLEN 4099
#define MAXOUT 700

static uint64_t rng = 0xd1b54a32d192ed03ULL;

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

static int fixed(const struct ccdigest_info *di, const unsigned char *msg, size_t len)
{
    ccdigest_di_decl(di, engine);
    struct ccsha3_ctx ctx;
    unsigned char a[64], b[64], c[64], d[64];
    size_t done;
    int bad = 0;

    ccdigest(di, len, msg, a);
    ccsha3_digest(di, len, msg, b);

    ccdigest_init(di, engine);
    for (done = 0; done < len;) {
        const size_t take = piece(len - done);

        ccdigest_update(di, engine, take, msg + done);
        done += take;
    }
    ccdigest_final(di, engine, c);

    ccsha3_init(di, &ctx);
    for (done = 0; done < len;) {
        const size_t take = piece(len - done);

        ccsha3_update(di, &ctx, take, msg + done);
        done += take;
    }
    ccsha3_final(di, &ctx, d);

    bad |= memcmp(a, b, di->output_size) != 0;
    bad |= memcmp(a, c, di->output_size) != 0;
    bad |= memcmp(a, d, di->output_size) != 0;
    fwrite(a, 1, di->output_size, stdout);
    return bad;
}

static int shake(int wide, const unsigned char *msg, size_t len)
{
    struct ccsha3_ctx ctx;
    unsigned char a[MAXOUT], b[MAXOUT];
    const size_t outlen = 1 + (len * 7) % MAXOUT;
    size_t done;
    int bad = 0;

    if (wide) {
        ccshake256(outlen, a, len, msg);
        ccshake256_init(&ctx);
    }
    else {
        ccshake128(outlen, a, len, msg);
        ccshake128_init(&ctx);
    }
    for (done = 0; done < len;) {
        const size_t take = piece(len - done);

        ccshake_update(&ctx, take, msg + done);
        done += take;
    }
    ccshake_final(&ctx);
    for (done = 0; done < outlen;) {
        const size_t take = piece(outlen - done);

        ccshake_squeeze(&ctx, take, b + done);
        done += take;
    }
    bad |= memcmp(a, b, outlen) != 0;
    fwrite(a, 1, outlen, stdout);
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
    bad |= fixed(ccsha3_224_di(), msg, len);
    bad |= fixed(ccsha3_256_di(), msg, len);
    bad |= fixed(ccsha3_384_di(), msg, len);
    bad |= fixed(ccsha3_512_di(), msg, len);
    bad |= shake(0, msg, len);
    bad |= shake(1, msg, len);
    if (bad) {
        fprintf(stderr, "libcc_kext_sha3_diff: self-check failed at %zu bytes\n", len);
    }
    return bad;
}

int main(void)
{
    static const size_t extra[] = {1025, 1087, 1088, 1089, 1343, 1344, 1345, 2048, 4095, MAXLEN};
    int bad = 0;

    for (size_t len = 0; len <= 1024; len++) {
        bad |= one_length(len);
    }
    for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
        bad |= one_length(extra[i]);
    }
    return bad;
}
