/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccccm.h>
#include <corecrypto/cccmac.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccwrap.h>
#include <corecrypto/ccxts.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MAXLEN 16464
#define SLACK 40

static uint64_t rng = 0x2545f4914f6cdd1dULL;
static unsigned char key[64], iv[16], aad[40];
static unsigned char plain[MAXLEN + SLACK], cipher[MAXLEN + SLACK], back[MAXLEN + SLACK];

static uint32_t rnd32(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}

static void rnd_bytes(unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        p[i] = (unsigned char)rnd32();
    }
}

static size_t piece(size_t left, size_t unit)
{
    size_t take = (rnd32() & 3) == 0 ? rnd32() % 3 : rnd32() % 40;

    take *= unit;
    if (take > left || (rnd32() & 7) == 0) {
        take = left;
    }
    return take;
}

static void emit(const unsigned char *p, size_t n)
{
    fwrite(p, 1, n, stdout);
}

static int ecb(size_t key_len, size_t len)
{
    const struct ccmode_ecb *enc = ccaes_ecb_encrypt_mode();
    const struct ccmode_ecb *dec = ccaes_ecb_decrypt_mode();
    ccecb_ctx_decl(ccecb_context_size(enc), ectx);
    ccecb_ctx_decl(ccecb_context_size(dec), dctx);
    const size_t blocks = len / 16;
    unsigned char *in = plain + len % 7;
    unsigned char *out = cipher + len % 5;
    int bad = 0;

    bad |= ccecb_init(enc, ectx, key_len, key) != 0;
    bad |= ccecb_init(dec, dctx, key_len, key) != 0;
    bad |= enc->ecb(ectx, blocks, in, out) != 0;
    memcpy(back + 1, out, 16 * blocks);
    bad |= dec->ecb(dctx, blocks, back + 1, back + 1) != 0;
    bad |= memcmp(back + 1, in, 16 * blocks) != 0;
    emit(out, 16 * blocks);
    return bad;
}

static int cbc(size_t key_len, size_t len)
{
    const struct ccmode_cbc *enc = ccaes_cbc_encrypt_mode();
    const struct ccmode_cbc *dec = ccaes_cbc_decrypt_mode();
    cccbc_ctx_decl(cccbc_context_size(enc), ectx);
    cccbc_ctx_decl(cccbc_context_size(dec), dctx);
    cccbc_iv_decl(cccbc_iv_n(enc), chain);
    const size_t total = (len / 16) * 16;
    unsigned char *in = plain + len % 3;
    unsigned char *out = cipher + len % 11;
    size_t done;
    int bad = 0;

    bad |= cccbc_init(enc, ectx, key_len, key) != 0;
    bad |= cccbc_init(dec, dctx, key_len, key) != 0;
    cccbc_set_iv(enc, chain, iv);
    for (done = 0; done < total;) {
        const size_t take = piece(total - done, 16);

        bad |= enc->crypt(enc, ectx, chain, take / 16, in + done, out + done) != 0;
        done += take;
    }
    memcpy(back + 5, out, total);
    cccbc_set_iv(dec, chain, iv);
    for (done = 0; done < total;) {
        const size_t take = piece(total - done, 16);

        bad |= dec->crypt(dec, dctx, chain, take / 16, back + 5 + done, back + 5 + done) != 0;
        done += take;
    }
    bad |= memcmp(back + 5, in, total) != 0;
    emit(out, total);
    return bad;
}

static int ctr(size_t key_len, size_t len)
{
    const struct ccmode_ctr *mode = ccaes_ctr_crypt_mode();
    ccctr_ctx_decl(ccctr_context_size(mode), ctx);
    ccctr_iv_decl(ccctr_iv_n(mode), counter);
    unsigned char start[16];
    unsigned char *in = plain + len % 9;
    unsigned char *out = cipher + len % 13;
    size_t done;
    int bad = 0;

    memcpy(start, iv, 16);
    if (len % 4 == 0) {
        memset(start + 12, 0xff, 4);
        start[15] = (unsigned char)(0xff - len % 5);
    }
    bad |= ccctr_init(mode, ctx, key_len, key) != 0;
    ccctr_set_ctr(mode, counter, start);
    for (done = 0; done < len;) {
        const size_t take = piece(len - done, 1 + rnd32() % 16);

        bad |= mode->crypt(mode, ctx, counter, take, in + done, out + done) != 0;
        done += take;
    }
    memcpy(back + 2, out, len);
    bad |= ccctr_init(mode, ctx, key_len, key) != 0;
    ccctr_set_ctr(mode, counter, start);
    bad |= mode->crypt(mode, ctx, counter, len, back + 2, back + 2) != 0;
    bad |= memcmp(back + 2, in, len) != 0;
    emit(out, len);
    return bad;
}

static int xts(size_t key_len, size_t len)
{
    const struct ccmode_xts *enc = ccaes_xts_encrypt_mode();
    const struct ccmode_xts *dec = ccaes_xts_decrypt_mode();
    ccxts_ctx_decl(ccxts_ctx_size(enc), ectx);
    ccxts_ctx_decl(ccxts_ctx_size(dec), dctx);
    ccxts_tweak_decl(ccxts_tweak_size(enc), tweak);
    const size_t total = (len / 16) * 16;
    unsigned char *in = plain + len % 6;
    unsigned char *out = cipher + len % 10;
    int bad = 0;

    if (total == 0 || key_len == 24) {
        return 0;
    }
    bad |= ccxts_init(enc, ectx, key_len, key, key + key_len) != 0;
    bad |= ccxts_init(dec, dctx, key_len, key, key + key_len) != 0;
    ccxts_set_tweak(enc, tweak, iv);
    ccxts_update(enc, ectx, tweak, total, in, out);
    memcpy(back + 7, out, total);
    ccxts_set_tweak(dec, tweak, iv);
    ccxts_update(dec, dctx, tweak, total, back + 7, back + 7);
    bad |= memcmp(back + 7, in, total) != 0;
    emit(out, total);
    return bad;
}

static int gcm(size_t key_len, size_t len)
{
    unsigned char tag[16], tag2[16];
    unsigned char *in = plain + len % 4;
    unsigned char *out = cipher + len % 15;
    const size_t aad_len = len % 37;
    int bad = 0;

    bad |= ccgcm_one_shot(ccaes_gcm_encrypt_mode(), key, key_len, iv, 12, aad, aad_len, in, len,
                          out, tag, sizeof(tag)) != 0;
    memcpy(back + 9, out, len);
    memcpy(tag2, tag, sizeof(tag2));
    bad |= ccgcm_one_shot(ccaes_gcm_decrypt_mode(), key, key_len, iv, 12, aad, aad_len, back + 9,
                          len, back + 9, tag2, sizeof(tag2)) != 0;
    bad |= memcmp(back + 9, in, len) != 0;
    bad |= memcmp(tag, tag2, sizeof(tag)) != 0;
    emit(out, len);
    emit(tag, sizeof(tag));
    return bad;
}

static int ccm(size_t key_len, size_t len)
{
    unsigned char *in = plain + len % 8;
    unsigned char *out = cipher + len % 3;
    const size_t aad_len = len % 33;
    int bad = 0;

    bad |= ccm_encrypt(key_len, key, iv, 12, aad, aad_len, in, len, out, 16) != 0;
    memcpy(back + 4, out, len + 16);
    bad |= ccm_decrypt(key_len, key, iv, 12, aad, aad_len, back + 4, len, back + 4, 16) != 0;
    bad |= memcmp(back + 4, in, len) != 0;
    emit(out, len + 16);
    return bad;
}

static int cmac(size_t key_len, size_t len)
{
    struct cccmac_ctx ctx;
    unsigned char tag[16], pieces[16];
    const unsigned char *in = plain + len % 5;
    int bad = 0;

    bad |= cccmac_one_shot(key_len, key, len, in, tag) != 0;
    bad |= cccmac_init(&ctx, key_len, key) != 0;
    for (size_t done = 0; done < len;) {
        const size_t take = piece(len - done, 1 + rnd32() % 16);

        cccmac_update(&ctx, take, in + done);
        done += take;
    }
    cccmac_final(&ctx, pieces);
    bad |= memcmp(tag, pieces, sizeof(tag)) != 0;
    emit(tag, sizeof(tag));
    return bad;
}

static int kw(size_t key_len, size_t len)
{
    const size_t total = (len / 8) * 8;
    unsigned char *in = plain + len % 4;
    unsigned char *out = cipher + len % 6;
    int bad = 0;

    if (total < 16 || total > 520) {
        return 0;
    }
    bad |= cckw_wrap(key_len, key, total, in, out) != 0;
    bad |= cckw_unwrap(key_len, key, total + 8, out, back + 3) != 0;
    bad |= memcmp(back + 3, in, total) != 0;
    emit(out, total + 8);
    return bad;
}

static int one_length(size_t key_len, size_t len)
{
    int bad = 0;

    rnd_bytes(key, sizeof(key));
    rnd_bytes(iv, sizeof(iv));
    rnd_bytes(aad, sizeof(aad));
    rnd_bytes(plain, len + SLACK);
    bad |= ecb(key_len, len);
    bad |= cbc(key_len, len) << 1;
    bad |= ctr(key_len, len) << 2;
    bad |= xts(key_len, len) << 3;
    bad |= gcm(key_len, len) << 4;
    bad |= ccm(key_len, len) << 5;
    bad |= cmac(key_len, len) << 6;
    bad |= kw(key_len, len) << 7;
    if (bad) {
        fprintf(stderr, "libcc_kext_aes_diff: self-check %#x failed, %zu-byte key, %zu bytes\n",
                (unsigned)bad, key_len, len);
    }
    return bad;
}

int main(void)
{
    static const size_t key_lens[] = {16, 24, 32};
    static const size_t extra[] = {1025, 1040, 1279, 1280, 2048, 3077, 4096, 4111, 8200, MAXLEN};
    int bad = 0;

    for (size_t k = 0; k < sizeof(key_lens) / sizeof(key_lens[0]); k++) {
        for (size_t len = 0; len <= 1024; len++) {
            bad |= one_length(key_lens[k], len);
        }
        for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
            bad |= one_length(key_lens[k], extra[i]);
        }
    }
    return bad != 0;
}
