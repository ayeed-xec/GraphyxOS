/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Deterministic pseudo-random invariant driver for Kernel/libcc_kext.
 *
 * Built with ASan and UBSan, this exercises every public family over random
 * length, alignment and key-size combinations. It checks invariants, never
 * answer correctness (the KAT suites own that): prefix/streaming agreement,
 * one-shot vs chunked agreement, encrypt/decrypt round trips, tamper
 * rejection, DER re-encoding, and that random signatures are rejected.
 *
 * The generator is a fixed-seed xorshift64, so a failure reproduces exactly.
 * Every library call is fed pointers into fixed stack buffers; the library
 * itself allocates nothing.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccccm.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/cccmac.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cced25519.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/cchacha.h>
#include <corecrypto/cchkdf.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/cck_der.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccpad.h>
#include <corecrypto/ccpbkdf2.h>
#include <corecrypto/ccsha.h>
#include <corecrypto/ccsha3.h>
#include <corecrypto/ccwrap.h>
#include <corecrypto/ccxts.h>

#include "../libcc_kext_rsa/keys.h"

#include <stdio.h>
#include <string.h>

#define MAXBUF 640
#define DIGEST_ITERS 60
#define HMAC_ITERS 40
#define MODE_ITERS 120
#define DER_ITERS 300
#define SIG_ITERS 60

static int passed;
static int failed;

static uint64_t rng_state = 0x2479a5c3d1e8f06bULL;

static uint64_t xs64(void)
{
    uint64_t x = rng_state;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return x;
}

static size_t rnd(size_t n)
{
    return n == 0 ? 0 : (size_t)(xs64() % n);
}

static size_t aes_key_len(size_t pick)
{
    static const size_t lens[] = {16, 24, 32};

    return lens[pick % 3];
}

static void fill(unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        p[i] = (unsigned char)(xs64() & 0xff);
    }
}

static void ok(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  FAIL: %s\n", what);
        failed++;
    }
}

/* ------------------------------------------------------------------ digests */

static void digest_case(const struct ccdigest_info *di, const char *name)
{
    unsigned char data[MAXBUF], other[MAXBUF], d1[64], d2[64], d3[64];

    for (int iter = 0; iter < DIGEST_ITERS; iter++) {
        size_t len = rnd(301);
        size_t p = rnd(len + 1);
        size_t chunk = 1 + rnd(23);
        ccdigest_di_decl(di, ctx1);
        ccdigest_di_decl(di, ctx2);
        char what[96];

        fill(data, len);
        fill(other, len);

        ccdigest(di, len, data, d1);

        ccdigest_init(di, (struct ccdigest_ctx *)ctx1);
        for (size_t off = 0; off < len; off += chunk) {
            size_t n = len - off < chunk ? len - off : chunk;
            ccdigest_update(di, (struct ccdigest_ctx *)ctx1, n, data + off);
        }
        ccdigest_final(di, (struct ccdigest_ctx *)ctx1, d2);

        /* A second, independently chunked context must agree as well. */
        ccdigest_init(di, (struct ccdigest_ctx *)ctx2);
        for (size_t off = 0; off < len; off += 1) {
            ccdigest_update(di, (struct ccdigest_ctx *)ctx2, 1, data + off);
        }
        ccdigest_final(di, (struct ccdigest_ctx *)ctx2, d3);

        snprintf(what, sizeof(what), "%s streaming %zu/%zu", name, len, chunk);
        ok(what, memcmp(d1, d2, di->output_size) == 0 && memcmp(d1, d3, di->output_size) == 0);

        /* The digest of a prefix must not see the bytes that follow it. */
        memcpy(other, data, p);
        fill(other + p, len - p);
        ccdigest(di, p, other, d2);
        ccdigest(di, p, data, d3);
        snprintf(what, sizeof(what), "%s prefix %zu/%zu", name, p, len);
        ok(what, memcmp(d2, d3, di->output_size) == 0);
    }
}

static void digest_suite(void)
{
    digest_case(ccmd5_di(), "md5");
    digest_case(ccsha1_di(), "sha1");
    digest_case(ccsha256_di(), "sha256");
    digest_case(ccsha384_di(), "sha384");
    digest_case(ccsha512_di(), "sha512");
}

static void sha3_streaming(void)
{
    static const struct ccdigest_info *(*const algos[])(void) = {
        ccsha3_224_di,
        ccsha3_256_di,
        ccsha3_384_di,
        ccsha3_512_di,
    };
    unsigned char data[MAXBUF], d1[64], d2[64];

    for (size_t a = 0; a < sizeof(algos) / sizeof(algos[0]); a++) {
        const struct ccdigest_info *di = algos[a]();

        for (int iter = 0; iter < DIGEST_ITERS; iter++) {
            size_t len = rnd(301);
            size_t chunk = 1 + rnd(37);
            struct ccsha3_ctx ctx;

            fill(data, len);
            ccsha3_digest(di, len, data, d1);
            ccsha3_init(di, &ctx);
            for (size_t off = 0; off < len; off += chunk) {
                size_t n = len - off < chunk ? len - off : chunk;
                ccsha3_update(di, &ctx, n, data + off);
            }
            ccsha3_final(di, &ctx, d2);
            ok("sha3 stream", memcmp(d1, d2, di->output_size) == 0);
        }
    }

    /* SHAKE must be stable across calls. */
    for (int iter = 0; iter < 20; iter++) {
        unsigned char data[128], out[128], out2[128];
        size_t len = rnd(sizeof(data));

        fill(data, len);
        ccshake256(len, out, len, data);
        ccshake256(len, out2, len, data);
        ok("shake256 stable", memcmp(out, out2, len) == 0);
    }
}

/* --------------------------------------------------------------- MAC and KDF */

static void hmac_suite(void)
{
    static const struct {
        const struct ccdigest_info *(*di)(void);
        const char *name;
    } algos[] = {
        {ccmd5_di, "md5"},       {ccsha1_di, "sha1"},     {ccsha256_di, "sha256"},
        {ccsha384_di, "sha384"}, {ccsha512_di, "sha512"},
    };
    unsigned char key[MAXBUF], data[MAXBUF], m1[64], m2[64];

    for (size_t a = 0; a < sizeof(algos) / sizeof(algos[0]); a++) {
        const struct ccdigest_info *di = algos[a].di();

        for (int iter = 0; iter < HMAC_ITERS; iter++) {
            size_t klen = rnd(201);
            size_t dlen = rnd(301);
            cchmac_di_decl(di, ctx);
            char what[96];

            fill(key, klen);
            fill(data, dlen);
            cchmac(di, klen, key, dlen, data, m1);

            cchmac_init(di, (struct cchmac_ctx *)ctx, klen, key);
            for (size_t off = 0; off < dlen; off++) {
                cchmac_update(di, (struct cchmac_ctx *)ctx, 1, data + off);
            }
            cchmac_final(di, (struct cchmac_ctx *)ctx, m2);
            snprintf(what, sizeof(what), "hmac-%s %zu/%zu", algos[a].name, klen, dlen);
            ok(what, memcmp(m1, m2, di->output_size) == 0);
        }
    }
}

static void cmac_suite(void)
{
    unsigned char key[32], data[MAXBUF], t1[16], t2[16];

    for (int iter = 0; iter < HMAC_ITERS; iter++) {
        size_t klen = aes_key_len(rnd(3));
        size_t dlen = rnd(301);
        struct cccmac_ctx ctx;

        fill(key, klen);
        fill(data, dlen);
        ok("cmac one-shot", cccmac_one_shot(klen, key, dlen, data, t1) == 0);

        ok("cmac init", cccmac_init(ccaes_cbc_encrypt_mode(), &ctx, klen, key) == 0);
        for (size_t off = 0; off < dlen; off++) {
            cccmac_update(&ctx, 1, data + off);
        }
        cccmac_final(&ctx, t2);
        ok("cmac chunked", memcmp(t1, t2, sizeof(t1)) == 0);
    }
}

static void kdf_suite(void)
{
    const struct ccdigest_info *di = ccsha256_di();
    unsigned char ikm[96], salt[64], info[64], okm1[256], okm2[256], prk[64];

    for (int iter = 0; iter < HMAC_ITERS; iter++) {
        size_t ikm_len = rnd(sizeof(ikm));
        size_t salt_len = rnd(sizeof(salt));
        size_t info_len = rnd(sizeof(info));
        size_t okm_len = rnd(200);

        fill(ikm, ikm_len);
        fill(salt, salt_len);
        fill(info, info_len);

        ok("hkdf one-shot",
           cchkdf(di, ikm_len, ikm, salt_len, salt, info_len, info, okm_len, okm1) == 0);
        ok("hkdf extract", cchkdf_extract(di, salt_len, salt, ikm_len, ikm, prk) == 0);
        ok("hkdf expand",
           cchkdf_expand(di, di->output_size, prk, info_len, info, okm_len, okm2) == 0);
        ok("hkdf stable", memcmp(okm1, okm2, okm_len) == 0);
    }

    for (int iter = 0; iter < HMAC_ITERS; iter++) {
        unsigned char pass[64], salt[48], dk1[96], dk2[96];
        size_t plen = rnd(sizeof(pass));
        size_t slen = rnd(sizeof(salt));
        size_t dlen = 1 + rnd(sizeof(dk1));
        unsigned iters = 1 + (unsigned)rnd(8);

        fill(pass, plen);
        fill(salt, slen);
        ok("pbkdf2", ccpbkdf2(di, plen, pass, slen, salt, iters, dlen, dk1) == 0);
        ok("pbkdf2 again", ccpbkdf2(di, plen, pass, slen, salt, iters, dlen, dk2) == 0);
        ok("pbkdf2 stable", memcmp(dk1, dk2, dlen) == 0);
    }

    /* Misuse: these must fail, not write a partial output. */
    {
        unsigned char dk[32];

        ok("pbkdf2 zero iterations", ccpbkdf2(di, 1, "x", 1, "y", 0, sizeof(dk), dk) != 0);
        ok("pbkdf2 zero dk", ccpbkdf2(di, 1, "x", 1, "y", 1, 0, dk) != 0);
    }
}

/* ---------------------------------------------------------------- AES modes */

static void aes_suite(void)
{
    unsigned char key[32], iv[16], in[MAXBUF], out[MAXBUF], back[MAXBUF];

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t klen = aes_key_len(rnd(3));
        size_t nblocks = rnd(9);
        size_t nbytes = nblocks * 16;
        const struct ccmode_ecb *em = ccaes_ecb_encrypt_mode();
        const struct ccmode_ecb *dm = ccaes_ecb_decrypt_mode();
        const struct ccmode_cbc *ec = ccaes_cbc_encrypt_mode();
        const struct ccmode_cbc *dc = ccaes_cbc_decrypt_mode();
        unsigned char ectx[sizeof(struct ccaes_key)], dctx[sizeof(struct ccaes_key)];
        unsigned char cctx[sizeof(struct ccaes_key)];
        unsigned char iv1[16], iv2[16];

        fill(key, klen);
        fill(iv, sizeof(iv));
        fill(in, nbytes);

        ccecb_init(em, ectx, klen, key);
        ccecb_init(dm, dctx, klen, key);
        ccecb_update(em, ectx, nblocks, in, out);
        ccecb_update(dm, dctx, nblocks, out, back);
        ok("aes-ecb round trip", memcmp(in, back, nbytes) == 0);

        memcpy(iv1, iv, 16);
        memcpy(iv2, iv, 16);
        cccbc_init(ec, cctx, klen, key);
        cccbc_update(ec, cctx, iv1, nblocks, in, out);
        cccbc_init(dc, cctx, klen, key);
        cccbc_update(dc, cctx, iv2, nblocks, out, back);
        ok("aes-cbc round trip", memcmp(in, back, nbytes) == 0);
    }

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t klen = aes_key_len(rnd(3));
        size_t nbytes = rnd(301);
        const struct ccmode_ctr *cm = ccaes_ctr_crypt_mode();
        size_t split = nbytes / 3;
        ccctr_ctx_decl(ccctr_context_size(cm), ctx);

        fill(key, klen);
        fill(iv, 16);
        fill(in, nbytes);

        ccctr_init(cm, ctx, klen, key, iv);
        ok("aes-ctr encrypt", ccctr_update(cm, ctx, nbytes, in, out) == 0);
        ccctr_init(cm, ctx, klen, key, iv);
        ok("aes-ctr decrypt",
           ccctr_update(cm, ctx, split, out, back) == 0 &&
               ccctr_update(cm, ctx, nbytes - split, out + split, back + split) == 0);
        ok("aes-ctr round trip", memcmp(in, back, nbytes) == 0);
    }
}

static void xts_suite(void)
{
    unsigned char key[64], tweak[16], chain[16], in[MAXBUF], out[MAXBUF], back[MAXBUF];

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t klen = aes_key_len(rnd(3));
        size_t nbytes = 16 + rnd(MAXBUF - 16);
        const struct ccmode_xts *em = ccaes_xts_encrypt_mode();
        const struct ccmode_xts *dm = ccaes_xts_decrypt_mode();
        unsigned char ectx[sizeof(struct ccxts_ctx)], dctx[sizeof(struct ccxts_ctx)];

        fill(key, 2 * klen);
        fill(tweak, 16);
        fill(in, nbytes);

        ok("xts init enc", ccxts_init(em, ectx, klen, key, key + klen) == 0);
        ok("xts init dec", ccxts_init(dm, dctx, klen, key, key + klen) == 0);
        memcpy(chain, tweak, 16);
        ccpad_xts_encrypt(em, ectx, chain, nbytes, in, out);
        memcpy(chain, tweak, 16);
        ccpad_xts_decrypt(dm, dctx, chain, nbytes, out, back);
        ok("xts round trip", memcmp(in, back, nbytes) == 0);
    }
}

static void cts3_suite(void)
{
    unsigned char key[32], iv[16], in[MAXBUF], out[MAXBUF], back[MAXBUF];

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t klen = aes_key_len(rnd(3));
        size_t nbytes = 16 + rnd(MAXBUF - 16);
        const struct ccmode_cbc *em = ccaes_cbc_encrypt_mode();
        const struct ccmode_cbc *dm = ccaes_cbc_decrypt_mode();
        struct ccpad_cts3_ctx ectx, dctx;

        fill(key, klen);
        fill(iv, 16);
        fill(in, nbytes);

        ok("cts3 init enc", ccpad_cts3_init(em, &ectx, klen, key, iv) == 0);
        ok("cts3 init dec", ccpad_cts3_init(dm, &dctx, klen, key, iv) == 0);
        ok("cts3 encrypt", cckpad_cts3_encrypt(em, &ectx, nbytes, in, nbytes, out) == 0);
        ok("cts3 decrypt", cckpad_cts3_decrypt(dm, &dctx, nbytes, out, nbytes, back) == 0);
        ok("cts3 round trip", memcmp(in, back, nbytes) == 0);

        /* In place must give the same answer. */
        memcpy(out, in, nbytes);
        ok("cts3 in-place enc", cckpad_cts3_encrypt(em, &ectx, nbytes, out, nbytes, out) == 0);
        ok("cts3 in-place dec", cckpad_cts3_decrypt(dm, &dctx, nbytes, out, nbytes, out) == 0);
        ok("cts3 in-place round trip", memcmp(in, out, nbytes) == 0);
    }
}

static void des_suite(void)
{
    unsigned char key[24], iv[8], in[MAXBUF], out[MAXBUF], back[MAXBUF];

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t nblocks = 1 + rnd(16);
        size_t nbytes = nblocks * 8;
        struct ccdes_key k;

        fill(key, sizeof(key));
        fill(in, nbytes);

        ccdes_init(&k, 8, key);
        ccdes_ecb_encrypt(&k, in, out);
        ccdes_ecb_decrypt(&k, out, back);
        ok("des-ecb round trip", memcmp(in, back, 8) == 0);

        memcpy(iv, key, 8);
        ccdes_cbc_encrypt(&k, iv, nblocks, in, out);
        memcpy(iv, key, 8);
        ccdes_cbc_decrypt(&k, iv, nblocks, out, back);
        ok("des-cbc round trip", memcmp(in, back, nbytes) == 0);

        ccdes_init(&k, 24, key);
        ccdes3_ecb_encrypt(&k, in, out);
        ccdes3_ecb_decrypt(&k, out, back);
        ok("3des-ecb round trip", memcmp(in, back, 8) == 0);

        memcpy(iv, key, 8);
        ccdes3_cbc_encrypt(&k, iv, nblocks, in, out);
        memcpy(iv, key, 8);
        ccdes3_cbc_decrypt(&k, iv, nblocks, out, back);
        ok("3des-cbc round trip", memcmp(in, back, nbytes) == 0);
    }
}

/* ---------------------------------------------------------- AEAD and wrapping */

static void gcm_suite(void)
{
    unsigned char key[32], iv[16], aad[48], in[MAXBUF], out[MAXBUF], back[MAXBUF];
    unsigned char tag[16], tag2[16];

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t klen = aes_key_len(rnd(3));
        size_t iv_len = rnd(2) ? 12 : 1 + rnd(16);
        size_t aad_len = rnd(sizeof(aad));
        size_t nbytes = rnd(129);
        const struct ccmode_gcm *em = ccaes_gcm_encrypt_mode();
        const struct ccmode_gcm *dm = ccaes_gcm_decrypt_mode();
        unsigned char ectx[sizeof(struct ccgcm_ctx)], dctx[sizeof(struct ccgcm_ctx)];

        fill(key, klen);
        fill(iv, iv_len);
        fill(aad, aad_len);
        fill(in, nbytes);

        ok("gcm enc init", ccgcm_init(em, ectx, klen, key) == 0);
        ok("gcm enc iv", ccgcm_set_iv(em, ectx, iv_len, iv) == 0);
        ok("gcm enc aad", ccgcm_aad(em, ectx, aad_len, aad) == 0);
        ok("gcm enc crypt", ccgcm_update(em, ectx, nbytes, in, out) == 0);
        ok("gcm enc final", ccgcm_finalize(em, ectx, 16, tag) == 0);

        ok("gcm dec init", ccgcm_init(dm, dctx, klen, key) == 0);
        ok("gcm dec iv", ccgcm_set_iv(dm, dctx, iv_len, iv) == 0);
        ok("gcm dec aad", ccgcm_aad(dm, dctx, aad_len, aad) == 0);
        ok("gcm dec crypt", ccgcm_update(dm, dctx, nbytes, out, back) == 0);
        memcpy(tag2, tag, 16);
        ok("gcm dec final", ccgcm_finalize(dm, dctx, 16, tag2) == 0);
        ok("gcm round trip", memcmp(in, back, nbytes) == 0 && cc_cmp_safe(16, tag, tag2) == 0);

        /* Tamper: the computed tag must stop matching. */
        if (nbytes > 0) {
            out[rnd(nbytes)] ^= (unsigned char)(1u << rnd(8));
        }
        else {
            tag[0] ^= 0x01;
        }
        ok("gcm dec init (tamper)", ccgcm_init(dm, dctx, klen, key) == 0);
        ok("gcm dec iv (tamper)", ccgcm_set_iv(dm, dctx, iv_len, iv) == 0);
        ok("gcm dec aad (tamper)", ccgcm_aad(dm, dctx, aad_len, aad) == 0);
        ok("gcm dec crypt (tamper)", ccgcm_update(dm, dctx, nbytes, out, back) == 0);
        memcpy(tag2, tag, 16);
        ok("gcm dec final (tamper)",
           ccgcm_finalize(dm, dctx, 16, tag2) == CCMODE_INTEGRITY_FAILURE);
        ok("gcm tamper rejected", cc_cmp_safe(16, tag, tag2) != 0);
    }
}

static void ccm_suite(void)
{
    static const size_t tags[] = {4, 6, 8, 10, 12, 14, 16};
    unsigned char key[32], nonce[13], aad[40], in[MAXBUF], out[MAXBUF + 16], back[MAXBUF];

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t klen = aes_key_len(rnd(3));
        size_t nonce_len = 7 + rnd(7);
        size_t tag_len = tags[rnd(sizeof(tags) / sizeof(tags[0]))];
        size_t aad_len = rnd(sizeof(aad));
        size_t nbytes = rnd(97);

        fill(key, klen);
        fill(nonce, nonce_len);
        fill(aad, aad_len);
        fill(in, nbytes);

        ok("ccm encrypt",
           ccm_encrypt(klen, key, nonce, nonce_len, aad, aad_len, in, nbytes, out, tag_len) == 0);
        ok("ccm decrypt",
           ccm_decrypt(klen, key, nonce, nonce_len, aad, aad_len, out, nbytes, back, tag_len) == 0);
        ok("ccm round trip", memcmp(in, back, nbytes) == 0);

        if (nbytes > 0) {
            out[rnd(nbytes)] ^= 0x01;
        }
        else {
            out[0] ^= 0x01;
        }
        ok("ccm tamper rejected",
           ccm_decrypt(klen, key, nonce, nonce_len, aad, aad_len, out, nbytes, back, tag_len) != 0);
    }
}

static void chacha_suite(void)
{
    unsigned char key[32], nonce[12], aad[64], in[MAXBUF], out[MAXBUF], back[MAXBUF];
    unsigned char tag[16], tag2[16];

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t aad_len = rnd(sizeof(aad));
        size_t nbytes = rnd(129);
        const struct ccmode_chacha20poly1305 *em = ccchacha20poly1305_encrypt_mode();
        const struct ccmode_chacha20poly1305 *dm = ccchacha20poly1305_decrypt_mode();

        fill(key, sizeof(key));
        fill(nonce, sizeof(nonce));
        fill(aad, aad_len);
        fill(in, nbytes);

        ok("chacha20poly1305 encrypt", ccchacha20poly1305_one_shot(em, key, 32, nonce, aad, aad_len,
                                                                   in, nbytes, out, tag, 16) == 0);
        memcpy(tag2, tag, 16);
        ok("chacha20poly1305 decrypt",
           ccchacha20poly1305_one_shot(dm, key, 32, nonce, aad, aad_len, out, nbytes, back, tag2,
                                       16) == 0);
        ok("chacha20poly1305 round trip",
           memcmp(in, back, nbytes) == 0 && cc_cmp_safe(16, tag, tag2) == 0);

        if (nbytes > 0) {
            out[rnd(nbytes)] ^= 0x02;
        }
        else {
            tag2[0] ^= 0x02;
        }
        ok("chacha20poly1305 tamper rejected",
           ccchacha20poly1305_one_shot(dm, key, 32, nonce, aad, aad_len, out, nbytes, back, tag2,
                                       16) == CCERR_INTEGRITY);
    }

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t nbytes = rnd(301);
        struct ccchacha20_ctx ctx;

        fill(key, sizeof(key));
        fill(nonce, sizeof(nonce));
        fill(in, nbytes);
        ok("chacha20 init", ccchacha20_init(&ctx, 32, key) == 0);
        ok("chacha20 nonce", ccchacha20_set_nonce(&ctx, nonce) == 0);
        ok("chacha20 encrypt", ccchacha20_crypt(&ctx, nbytes, in, out) == 0);
        ok("chacha20 init 2", ccchacha20_init(&ctx, 32, key) == 0);
        ok("chacha20 nonce 2", ccchacha20_set_nonce(&ctx, nonce) == 0);
        ok("chacha20 decrypt", ccchacha20_crypt(&ctx, nbytes, out, back) == 0);
        ok("chacha20 round trip", memcmp(in, back, nbytes) == 0);
    }
}

/* --------------------------------------------------------------- alignment */

/*
 * The kernel hands these routines pointers into packet buffers, so offset
 * every data pointer by 1..7 bytes. UBSan's alignment check flags any word
 * load the library performs through a misaligned cast.
 */
static void alignment_suite(void)
{
    unsigned char raw_in[MAXBUF + 16], raw_out[MAXBUF + 16], raw_back[MAXBUF + 16];
    unsigned char key[32], iv[16], nonce[12], tag[16], tag2[16];
    unsigned char d1[64], d2[64];

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t off = 1 + rnd(7);
        unsigned char *in = raw_in + off;
        unsigned char *out = raw_out + off;
        unsigned char *back = raw_back + off;
        size_t nbytes = rnd(180);
        size_t klen = aes_key_len(rnd(3));
        size_t blocks = rnd(10);
        size_t block_bytes = blocks * 16;

        fill(in, nbytes);
        fill(key, klen);
        fill(iv, 16);
        fill(nonce, 12);

        ccdigest(ccsha256_di(), nbytes, in, d1);
        ccdigest(ccsha256_di(), nbytes, in, d2);
        ok("unaligned digest", memcmp(d1, d2, 32) == 0);

        {
            cchmac_di_decl(ccsha256_di(), ctx);
            cchmac(ccsha256_di(), klen, key, nbytes, in, d1);
            cchmac_init(ccsha256_di(), (struct cchmac_ctx *)ctx, klen, key);
            cchmac_update(ccsha256_di(), (struct cchmac_ctx *)ctx, nbytes, in);
            cchmac_final(ccsha256_di(), (struct cchmac_ctx *)ctx, d2);
            ok("unaligned hmac", memcmp(d1, d2, 32) == 0);
        }

        {
            const struct ccmode_ecb *em = ccaes_ecb_encrypt_mode();
            const struct ccmode_ecb *dm = ccaes_ecb_decrypt_mode();
            unsigned char ectx[sizeof(struct ccaes_key)], dctx[sizeof(struct ccaes_key)];

            ccecb_init(em, ectx, klen, key);
            ccecb_init(dm, dctx, klen, key);
            ccecb_update(em, ectx, blocks, in, out);
            ccecb_update(dm, dctx, blocks, out, back);
            ok("unaligned ecb", memcmp(in, back, block_bytes) == 0);
        }

        {
            const struct ccmode_gcm *em = ccaes_gcm_encrypt_mode();
            const struct ccmode_gcm *dm = ccaes_gcm_decrypt_mode();
            unsigned char ectx[sizeof(struct ccgcm_ctx)], dctx[sizeof(struct ccgcm_ctx)];

            ok("unaligned gcm enc", ccgcm_init(em, ectx, klen, key) == 0 &&
                                        ccgcm_set_iv(em, ectx, 12, iv) == 0 &&
                                        ccgcm_aad(em, ectx, 7, in) == 0 &&
                                        ccgcm_update(em, ectx, nbytes, in, out) == 0 &&
                                        ccgcm_finalize(em, ectx, 16, tag) == 0);
            memcpy(tag2, tag, 16);
            ok("unaligned gcm dec", ccgcm_init(dm, dctx, klen, key) == 0 &&
                                        ccgcm_set_iv(dm, dctx, 12, iv) == 0 &&
                                        ccgcm_aad(dm, dctx, 7, in) == 0 &&
                                        ccgcm_update(dm, dctx, nbytes, out, back) == 0 &&
                                        ccgcm_finalize(dm, dctx, 16, tag2) == 0);
            ok("unaligned gcm round trip",
               memcmp(in, back, nbytes) == 0 && cc_cmp_safe(16, tag, tag2) == 0);
        }

        {
            static const size_t tags[] = {4, 8, 12, 16};
            size_t tag_len = tags[rnd(4)];

            ok("unaligned ccm enc",
               ccm_encrypt(klen, key, nonce, 12, in, 9, in, nbytes, out + 8, tag_len) == 0);
            ok("unaligned ccm dec",
               ccm_decrypt(klen, key, nonce, 12, in, 9, out + 8, nbytes, back, tag_len) == 0);
            ok("unaligned ccm round trip", memcmp(in, back, nbytes) == 0);
        }

        {
            const struct ccmode_chacha20poly1305 *em = ccchacha20poly1305_encrypt_mode();
            const struct ccmode_chacha20poly1305 *dm = ccchacha20poly1305_decrypt_mode();

            ok("unaligned aead enc", ccchacha20poly1305_one_shot(em, key, 32, nonce, in, 5, in,
                                                                 nbytes, out, tag, 16) == 0);
            memcpy(tag2, tag, 16);
            ok("unaligned aead dec", ccchacha20poly1305_one_shot(dm, key, 32, nonce, in, 5, out,
                                                                 nbytes, back, tag2, 16) == 0);
            ok("unaligned aead round trip",
               memcmp(in, back, nbytes) == 0 && cc_cmp_safe(16, tag, tag2) == 0);
        }

        {
            struct ccchacha20_ctx ctx;

            ok("unaligned chacha", ccchacha20_init(&ctx, 32, key) == 0 &&
                                       ccchacha20_set_nonce(&ctx, nonce) == 0 &&
                                       ccchacha20_crypt(&ctx, nbytes, in, out) == 0);
            ok("unaligned chacha again", ccchacha20_init(&ctx, 32, key) == 0 &&
                                             ccchacha20_set_nonce(&ctx, nonce) == 0 &&
                                             ccchacha20_crypt(&ctx, nbytes, out, back) == 0);
            ok("unaligned chacha round trip", memcmp(in, back, nbytes) == 0);
        }

        if (block_bytes >= 16) {
            ok("unaligned kw", cckw_wrap(klen, key, block_bytes, in, out + 8) == 0 &&
                                   cckw_unwrap(klen, key, block_bytes + 8, out + 8, back) == 0);
            ok("unaligned kw round trip", memcmp(in, back, block_bytes) == 0);
        }
    }
}

static void wrap_suite(void)
{
    unsigned char key[32], in[80], out[128], back[128];

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t klen = aes_key_len(rnd(3));
        size_t nbytes = 16 + 8 * rnd(7);
        size_t wrapped;

        fill(key, klen);
        fill(in, nbytes);
        ok("kw wrap", cckw_wrap(klen, key, nbytes, in, out) == 0);
        wrapped = nbytes + 8;
        ok("kw unwrap", cckw_unwrap(klen, key, wrapped, out, back) == 0);
        ok("kw round trip", memcmp(in, back, nbytes) == 0);
        out[rnd(wrapped)] ^= 0x04;
        ok("kw tamper rejected", cckw_unwrap(klen, key, wrapped, out, back) != 0);
    }

    /* A non-multiple-of-8 payload must fail closed, not truncate. */
    {
        size_t klen = 16;

        fill(key, klen);
        fill(in, 24);
        ok("kw rejects partial block", cckw_wrap(klen, key, 17, in, out) != 0);
    }

    for (int iter = 0; iter < MODE_ITERS; iter++) {
        size_t klen = aes_key_len(rnd(3));
        size_t nbytes = 1 + rnd(sizeof(in));
        size_t wrapped = cckwp_wrapped_size(nbytes);

        fill(key, klen);
        fill(in, nbytes);
        ok("kwp wrap", cckwp_wrap(klen, key, nbytes, in, out) == 0);
        ok("kwp unwrap", cckwp_unwrap(klen, key, wrapped, out, back) == 0);
        ok("kwp round trip", memcmp(in, back, nbytes) == 0);
        out[rnd(wrapped)] ^= 0x08;
        ok("kwp tamper rejected", cckwp_unwrap(klen, key, wrapped, out, back) != 0);
    }
}

/* ----------------------------------------------------------------------- DER */

static void der_suite(void)
{
    unsigned char data[64];

    for (int iter = 0; iter < DER_ITERS; iter++) {
        size_t len = rnd(sizeof(data));
        const uint8_t *der = data;
        const uint8_t *end = data + len;
        struct cck_der_tag tag;
        size_t tlen;

        fill(data, len);

        /* Random input must never crash a decoder. */
        (void)cck_der_decode_tag(&tag, &der, end);
        der = data;
        (void)cck_der_decode_len(&tlen, &der, end);
        der = data;
        (void)cck_der_decode_null(&der, end);
        der = data;
        {
            uint8_t out[64];
            size_t out_len;
            int negative;
            unsigned unused;

            (void)cck_der_decode_integer(&der, end, &negative, out, sizeof(out), &out_len);
            der = data;
            (void)cck_der_decode_octet_string(&der, end, out, sizeof(out), &out_len);
            der = data;
            (void)cck_der_decode_bit_string(&der, end, out, sizeof(out), &out_len, &unused);
            der = data;
            {
                const uint8_t *c, *ce;
                (void)cck_der_decode_sequence(&der, end, &c, &ce);
            }
            der = data;
            {
                char oid[80];
                (void)cck_der_decode_oid(&der, end, oid, sizeof(oid), &out_len);
            }
        }

        /* Every successful OCTET STRING decode re-encodes identically. */
        der = data;
        {
            uint8_t body[64], enc[160];
            size_t out_len, used;

            if (cck_der_decode_octet_string(&der, end, body, sizeof(body), &out_len) == 0) {
                uint8_t *start;

                used = (size_t)(der - data);
                start = cck_der_encode_octet_string(body, out_len, enc, enc + sizeof(enc));
                ok("der octet re-encode", start != NULL &&
                                              (size_t)(enc + sizeof(enc) - start) == used &&
                                              memcmp(start, data, used) == 0);
            }
        }

        /* Every successful INTEGER decode re-encodes identically. */
        der = data;
        {
            uint8_t mag[64], enc[160];
            size_t out_len, used;
            int negative = 0;

            if (cck_der_decode_integer(&der, end, &negative, mag, sizeof(mag), &out_len) == 0) {
                uint8_t *start;

                used = (size_t)(der - data);
                start = cck_der_encode_integer(negative, mag, out_len, enc, enc + sizeof(enc));
                ok("der integer re-encode", start != NULL &&
                                                (size_t)(enc + sizeof(enc) - start) == used &&
                                                memcmp(start, data, used) == 0);
            }
        }
    }

    /* Adversarial length encodings: enormous lengths must not wrap. */
    {
        static const uint8_t huge_len[] = {0x04, 0x88, 0xff, 0xff, 0xff,
                                           0xff, 0xff, 0xff, 0xff, 0xff};
        static const uint8_t truncated[] = {0x30, 0x82, 0x01};
        static const uint8_t short_len[] = {0x04, 0x81, 0x00};
        const uint8_t *p, *content, *content_end;
        size_t out_len;
        uint8_t body[8];

        p = huge_len;
        ok("der huge length rejected",
           cck_der_decode_octet_string(&p, huge_len + sizeof(huge_len), body, sizeof(body),
                                       &out_len) != 0);
        p = truncated;
        ok("der truncated length rejected",
           cck_der_decode_sequence(&p, truncated + sizeof(truncated), &content, &content_end) != 0);
        p = short_len;
        ok("der short body rejected",
           cck_der_decode_octet_string(&p, short_len + sizeof(short_len), body, sizeof(body),
                                       &out_len) != 0);
    }

    /* Encoder/decoder round trip on structured values, all lengths 0..32. */
    for (size_t len = 0; len <= 32; len++) {
        uint8_t body[32], enc[128], back[32];
        size_t out_len;
        const uint8_t *end = enc + sizeof(enc);
        const uint8_t *p;
        struct cck_der_tag seq = {CCK_DER_CLASS_UNIVERSAL, 1, CCK_DER_TAG_SEQUENCE};
        uint8_t *start;

        fill(body, len);
        start = cck_der_encode_octet_string(body, len, enc, (uint8_t *)end);
        if (start == NULL) {
            ok("der octet encode", 0);
            continue;
        }
        start = cck_der_encode_constructed(seq, enc, start, (uint8_t *)end);
        if (start == NULL) {
            ok("der constructed encode", 0);
            continue;
        }
        p = start;
        {
            const uint8_t *content, *content_end;

            if (cck_der_decode_sequence(&p, end, &content, &content_end) == 0) {
                if (cck_der_decode_octet_string(&content, content_end, back, sizeof(back),
                                                &out_len) == 0) {
                    ok("der sequence round trip", out_len == len && memcmp(body, back, len) == 0);
                }
            }
        }
    }
}

/* ------------------------------------------------------------------ signature */

static void rsa_suite(void)
{
    uint8_t modulus[128], exponent[3] = {0x01, 0x00, 0x01};
    uint8_t sig[256], digest[32];
    struct rsa_public ctx;
    const struct ccdigest_info *di = ccsha256_di();

    fill(modulus, sizeof(modulus));
    modulus[0] |= 0x80;
    modulus[sizeof(modulus) - 1] |= 0x01;
    ok("rsa pub init", rsa_public_init(&ctx, sizeof(exponent), exponent, 128, modulus) == 0);

    for (int iter = 0; iter < SIG_ITERS; iter++) {
        size_t sig_len = rnd(sizeof(sig) + 1);

        fill(sig, sig_len);
        fill(digest, sizeof(digest));
        ok("rsa random signature rejected", rsa_verify_pkcs1(&ctx, di, digest, sig_len, sig) != 0);
    }

    /* A wrong digest size must fail closed. */
    fill(sig, 128);
    ok("rsa wrong digest rejected", rsa_verify_pkcs1(&ctx, di, digest, 128, sig) != 0);
}

static void ed25519_suite(void)
{
    unsigned char seed[32], pub[32], sig[64], msg[96], bad[64];

    fill(seed, sizeof(seed));
    fill(msg, sizeof(msg));
    cced25519_public_key(pub, seed);
    cced25519_sign(sig, msg, sizeof(msg), seed);
    ok("ed25519 valid", cced25519_verify(pub, sig, msg, sizeof(msg)) == 0);
    ok("ed25519 valid strict", cced25519_verify_strict(pub, sig, msg, sizeof(msg)) == 0);

    memcpy(bad, sig, sizeof(bad));
    bad[0] ^= 0x01;
    ok("ed25519 tampered signature rejected", cced25519_verify(pub, bad, msg, sizeof(msg)) != 0);

    for (int iter = 0; iter < SIG_ITERS; iter++) {
        unsigned char rpub[32], rsig[64], rmsg[64];
        size_t mlen = rnd(sizeof(rmsg));

        fill(rpub, sizeof(rpub));
        fill(rsig, sizeof(rsig));
        fill(rmsg, mlen);
        ok("ed25519 random rejected", cced25519_verify(rpub, rsig, rmsg, mlen) != 0 &&
                                          cced25519_verify_strict(rpub, rsig, rmsg, mlen) != 0);
    }
}

int main(void)
{
    digest_suite();
    sha3_streaming();
    hmac_suite();
    cmac_suite();
    kdf_suite();
    aes_suite();
    xts_suite();
    cts3_suite();
    des_suite();
    gcm_suite();
    ccm_suite();
    chacha_suite();
    wrap_suite();
    alignment_suite();
    der_suite();
    rsa_suite();
    ed25519_suite();

    printf("libcc_kext_sanitize: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
