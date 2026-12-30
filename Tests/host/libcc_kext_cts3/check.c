/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CBC-CS3 against published known answers and round trips.
 *
 * The SP 800-38A Addendum specifies the algorithm but prints no numeric
 * examples, so the vectors below take the SP 800-38A F.2.1 CBC key, IV and
 * plaintext and truncate them to the lengths CS3 is exercised at; the
 * expected ciphertext was produced by an independent byte-level reference
 * written from section 4 of the addendum.  At 16 and 64 bytes the leading
 * CBC blocks agree with F.2.1's published ciphertext, and at 64 bytes the
 * final two blocks are the published pair swapped, as CS3 requires.
 *
 * The 31, 32, 47, 48 and 64 byte "chicken teriyaki" values are the published
 * Kerberos 5 AES-CTS known answers (RFC 3962 Appendix B), which is exactly the
 * CBC-CS3 variant the addendum names.  They pin the implementation to known
 * answers that were not derived from it.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccpad.h>
#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

static void ok(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

static unsigned nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return (unsigned)(c - '0');
    }
    return (unsigned)((c | 0x20) - 'a') + 10u;
}

static void from_hex(const char *hex, unsigned char *out, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        out[i] = (unsigned char)((nibble(hex[2 * i]) << 4) | nibble(hex[2 * i + 1]));
    }
}

/*
 * Encrypt a known plaintext, compare with the published ciphertext, decrypt
 * back, then repeat both directions in place.  Each call is one check.
 */
static void kat(const char *name, const char *key_hex, size_t key_len, const char *iv_hex,
                const char *pt_hex, size_t len, const char *ct_hex)
{
    unsigned char key[32];
    unsigned char iv[CCAES_BLOCK_SIZE];
    unsigned char pt[64];
    unsigned char want[64];
    unsigned char out[80];
    unsigned char buf[80];
    struct ccpad_cts3_ctx enc_ctx;
    struct ccpad_cts3_ctx dec_ctx;
    const struct ccmode_cbc *enc = ccaes_cbc_encrypt_mode();
    const struct ccmode_cbc *dec = ccaes_cbc_decrypt_mode();
    char msg[128];
    size_t i;
    int guard;

    from_hex(key_hex, key, key_len);
    from_hex(iv_hex, iv, CCAES_BLOCK_SIZE);
    from_hex(pt_hex, pt, len);
    from_hex(ct_hex, want, len);

    snprintf(msg, sizeof(msg), "%s: init", name);
    ok(ccpad_cts3_init(enc, &enc_ctx, key_len, key, iv) == 0, msg);
    ok(ccpad_cts3_init(dec, &dec_ctx, key_len, key, iv) == 0, msg);

    memset(out, 0, sizeof(out));
    snprintf(msg, sizeof(msg), "%s: encrypt", name);
    ok(cckpad_cts3_encrypt(enc, &enc_ctx, len, pt, sizeof(out), out) == 0, msg);
    snprintf(msg, sizeof(msg), "%s: ciphertext", name);
    ok(memcmp(out, want, len) == 0, msg);

    memset(out, 0, sizeof(out));
    snprintf(msg, sizeof(msg), "%s: decrypt", name);
    ok(cckpad_cts3_decrypt(dec, &dec_ctx, len, want, sizeof(out), out) == 0, msg);
    snprintf(msg, sizeof(msg), "%s: plaintext", name);
    ok(memcmp(out, pt, len) == 0, msg);

    memcpy(buf, pt, len);
    snprintf(msg, sizeof(msg), "%s: in-place encrypt", name);
    ok(cckpad_cts3_encrypt(enc, &enc_ctx, len, buf, len, buf) == 0, msg);
    snprintf(msg, sizeof(msg), "%s: in-place ciphertext", name);
    ok(memcmp(buf, want, len) == 0, msg);

    snprintf(msg, sizeof(msg), "%s: in-place decrypt", name);
    ok(cckpad_cts3_decrypt(dec, &dec_ctx, len, buf, len, buf) == 0, msg);
    snprintf(msg, sizeof(msg), "%s: in-place plaintext", name);
    ok(memcmp(buf, pt, len) == 0, msg);

    /* Exactly-sized output must not write past the end of the data. */
    memset(out, 0xA5, sizeof(out));
    cckpad_cts3_encrypt(enc, &enc_ctx, len, pt, len, out + 8);
    guard = 1;
    for (i = 0; i < 8; i++) {
        guard = guard && out[i] == 0xA5;
    }
    for (i = 8 + len; i < sizeof(out); i++) {
        guard = guard && out[i] == 0xA5;
    }
    snprintf(msg, sizeof(msg), "%s: output canaries", name);
    ok(guard, msg);
}

static void roundtrip(const char *name, const char *key_hex, size_t key_len, const char *iv_hex,
                      const unsigned char *pt, size_t len)
{
    unsigned char key[32];
    unsigned char iv[CCAES_BLOCK_SIZE];
    unsigned char buf[80];
    unsigned char out[80];
    struct ccpad_cts3_ctx enc_ctx;
    struct ccpad_cts3_ctx dec_ctx;
    const struct ccmode_cbc *enc = ccaes_cbc_encrypt_mode();
    const struct ccmode_cbc *dec = ccaes_cbc_decrypt_mode();
    char msg[128];

    from_hex(key_hex, key, key_len);
    from_hex(iv_hex, iv, CCAES_BLOCK_SIZE);
    ccpad_cts3_init(enc, &enc_ctx, key_len, key, iv);
    ccpad_cts3_init(dec, &dec_ctx, key_len, key, iv);

    snprintf(msg, sizeof(msg), "%s: round trip %zu bytes", name, len);
    ok(cckpad_cts3_encrypt(enc, &enc_ctx, len, pt, sizeof(out), out) == 0 &&
           cckpad_cts3_decrypt(dec, &dec_ctx, len, out, sizeof(buf), buf) == 0 &&
           memcmp(buf, pt, len) == 0,
       msg);

    memcpy(buf, pt, len);
    snprintf(msg, sizeof(msg), "%s: in-place round trip %zu bytes", name, len);
    ok(cckpad_cts3_encrypt(enc, &enc_ctx, len, buf, len, buf) == 0 &&
           cckpad_cts3_decrypt(dec, &dec_ctx, len, buf, len, buf) == 0 && memcmp(buf, pt, len) == 0,
       msg);
}

static int failing_init(const struct ccmode_cbc *mode, void *ctx, size_t key_len, const void *key)
{
    (void)mode;
    (void)ctx;
    (void)key_len;
    (void)key;
    return 7;
}

static void rejects(void)
{
    unsigned char key[16];
    unsigned char iv[CCAES_BLOCK_SIZE];
    unsigned char buf[32];
    struct ccpad_cts3_ctx ctx;
    const struct ccmode_cbc *enc = ccaes_cbc_encrypt_mode();
    const struct ccmode_cbc *dec = ccaes_cbc_decrypt_mode();

    memset(key, 0, sizeof(key));
    memset(iv, 0, sizeof(iv));

    ok(ccpad_cts3_init(enc, &ctx, sizeof(key), key, iv) == 0, "rejects: init");
    ok(cckpad_cts3_encrypt(enc, &ctx, 15, buf, sizeof(buf), buf) == -1,
       "rejects: encrypt 15 bytes");
    ok(cckpad_cts3_decrypt(dec, &ctx, 15, buf, sizeof(buf), buf) == -1,
       "rejects: decrypt 15 bytes");
    ok(cckpad_cts3_encrypt(enc, &ctx, 0, buf, sizeof(buf), buf) == -1, "rejects: encrypt 0 bytes");
    ok(cckpad_cts3_encrypt(enc, &ctx, 16, buf, 15, buf) == -1, "rejects: short output");
    ok(cckpad_cts3_decrypt(dec, &ctx, 32, buf, 31, buf) == -1, "rejects: short output decrypt");
    ok(cckpad_cts3_encrypt(NULL, &ctx, 16, buf, sizeof(buf), buf) == -1, "rejects: null mode");
    ok(cckpad_cts3_decrypt(NULL, &ctx, 16, buf, sizeof(buf), buf) == -1,
       "rejects: null mode decrypt");
    ok(ccpad_cts3_init(NULL, &ctx, sizeof(key), key, iv) == -1, "rejects: init null mode");

    {
        struct ccmode_cbc broken = *enc;

        broken.init = failing_init;
        ok(ccpad_cts3_init(&broken, &ctx, sizeof(key), key, iv) == 7,
           "rejects: init error is returned");
        broken.block_size = 8;
        ok(ccpad_cts3_init(&broken, &ctx, sizeof(key), key, iv) == -1, "rejects: wrong block size");
    }
}

/*
 * The ECB, CBC and CTR neighbours: no-op calls, in-place decryption, a CTR
 * batch that carries out of the low 32-bit counter field (which forces the
 * scalar batch), a batch clamped at CTR_BATCH, and a call that resumes inside
 * a keystream block.
 */
static void test_block_modes(void)
{
    const struct ccmode_ecb *ecb = ccaes_ecb_encrypt_mode();
    const struct ccmode_ecb *unecb = ccaes_ecb_decrypt_mode();
    const struct ccmode_cbc *cbc = ccaes_cbc_encrypt_mode();
    const struct ccmode_cbc *uncbc = ccaes_cbc_decrypt_mode();
    const struct ccmode_ctr *ctr = ccaes_ctr_crypt_mode();
    unsigned char key[16], iv[16];
    unsigned char plain[32], cipher[32], back[32];
    unsigned char zeros[1040], stream[1040];
    unsigned char ctrbuf[16], cb[16], ks[16];
    struct ccaes_key expanded;

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (unsigned char)(3 * i + 1);
    }
    for (size_t i = 0; i < sizeof(iv); i++) {
        iv[i] = (unsigned char)(16 * i + 0x2b);
    }
    for (size_t i = 0; i < sizeof(plain); i++) {
        plain[i] = (unsigned char)(7 * i + 9);
    }
    memset(zeros, 0, sizeof(zeros));
    ccaes_expand_key(&expanded, sizeof(key), key);

    ccmode_ecb_ctx_decl(ecb, ectx);
    ok(ccecb_init(ecb, ectx, sizeof(key), key) == 0, "ecb: init");
    ok(ecb->ecb(ectx, 0, NULL, NULL) == 0, "ecb: zero blocks is a no-op");
    ok(ecb->ecb(ectx, 2, plain, cipher) == 0, "ecb: encrypt");
    ok(unecb->init(unecb, ectx, sizeof(key), key) == 0, "ecb: init decrypt");
    ok(unecb->ecb(ectx, 2, cipher, cipher) == 0 && memcmp(cipher, plain, sizeof(plain)) == 0,
       "ecb: decrypt in place");

    ccmode_cbc_ctx_decl(cbc, cctx);
    memcpy(cb, iv, sizeof(cb));
    ok(cccbc_init(cbc, cctx, sizeof(key), key) == 0, "cbc: init");
    ok(cccbc_set_iv(cbc, cb, iv) == 0, "cbc: set iv");
    /* xnu's aes_encrypt() passes the caller's NULL here and means zero. */
    ok(cccbc_set_iv(cbc, cb, NULL) == 0 && memcmp(cb, zeros, 16) == 0, "cbc: NULL iv is zero");
    memcpy(cb, iv, sizeof(cb));
    ok(cbc->cbc(cctx, cb, 0, NULL, NULL) == 0, "cbc: zero blocks is a no-op");
    ok(cccbc_update(cbc, cctx, cb, 2, plain, cipher) == 0, "cbc: encrypt");
    memcpy(cb, iv, sizeof(cb));
    ok(cccbc_init(uncbc, cctx, sizeof(key), key) == 0, "cbc: init decrypt");
    ok(cccbc_update(uncbc, cctx, cb, 2, cipher, back) == 0 &&
           memcmp(back, plain, sizeof(plain)) == 0,
       "cbc: decrypt");
    memcpy(cb, iv, sizeof(cb));
    ok(cccbc_update(uncbc, cctx, cb, 2, cipher, cipher) == 0 &&
           memcmp(cipher, plain, sizeof(plain)) == 0,
       "cbc: decrypt in place");

    ccctr_ctx_decl(ccctr_context_size(ctr), tctx);
    /* Batch of two from 2^32-2: the low field would carry, so the scalar batch
     * has to run. The two counter blocks are AES(iv with low32 fffffffe/ffffffff). */
    memcpy(ctrbuf, iv, sizeof(ctrbuf));
    ctrbuf[12] = ctrbuf[13] = ctrbuf[14] = 0xff;
    ctrbuf[15] = 0xfe;
    memcpy(cb, ctrbuf, sizeof(cb));
    ok(ccctr_init(ctr, tctx, sizeof(key), key, ctrbuf) == 0, "ctr: init");
    ok(ccctr_update(ctr, tctx, 32, zeros, stream) == 0, "ctr: batch across the carry");
    ccaes_encrypt_block(&expanded, cb, ks);
    ok(memcmp(stream, ks, 16) == 0, "ctr: block at 2^32-2");
    cb[15] = 0xff;
    ccaes_encrypt_block(&expanded, cb, ks);
    ok(memcmp(stream + 16, ks, 16) == 0, "ctr: block at 2^32-1");

    /* 65 blocks: the batch is clamped at CTR_BATCH and resumes at block 64. */
    memcpy(ctrbuf, iv, sizeof(ctrbuf));
    memset(ctrbuf + 12, 0, 4);
    ok(ccctr_setctr(ctr, tctx, ctrbuf) == 0, "ctr: set counter");
    ok(ccctr_update(ctr, tctx, sizeof(stream), zeros, stream) == 0, "ctr: sixty-five blocks");
    memcpy(cb, iv, sizeof(cb));
    memset(cb + 12, 0, 4);
    ccaes_encrypt_block(&expanded, cb, ks);
    ok(memcmp(stream, ks, 16) == 0, "ctr: first block");
    cb[15] = 64;
    ccaes_encrypt_block(&expanded, cb, ks);
    ok(memcmp(stream + 1024, ks, 16) == 0, "ctr: block 64");

    /* A call that stops after 7 bytes leaves keystream for the next one. */
    ok(ccctr_init(ctr, tctx, sizeof(key), key, iv) == 0, "ctr: init for resume");
    ok(ccctr_update(ctr, tctx, 7, plain, back) == 0, "ctr: first piece");
    ok(ccctr_update(ctr, tctx, 9, plain + 7, back + 7) == 0, "ctr: resumed piece");
    ok(ccctr_init(ctr, tctx, sizeof(key), key, iv) == 0, "ctr: init for one-shot");
    ok(ccctr_update(ctr, tctx, 16, plain, cipher) == 0, "ctr: one-shot");
    ok(memcmp(back, cipher, 16) == 0, "ctr: resume matches one-shot");
}

int main(void)
{
    /* SP 800-38A F.2.1 key, IV and the first 64 bytes of its plaintext. */
    static const char nist_key[] = "2b7e151628aed2a6abf7158809cf4f3c";
    static const char nist_iv[] = "000102030405060708090a0b0c0d0e0f";
    static const char nist_pt[] = "6bc1bee22e409f96e93d7e117393172a"
                                  "ae2d8a571e03ac9c9eb76fac45af8e51"
                                  "30c81c46a35ce411e5fbc1191a0a52ef"
                                  "f69f2445df4f9b17ad2b417be66c3710";
    unsigned char pt[64];

    /* Kerberos 5 AES-CTS (RFC 3962 Appendix B), which is CBC-CS3. */
    static const char krb_key[] = "636869636b656e207465726979616b69";
    static const char krb_iv[] = "00000000000000000000000000000000";

    ok(ccpad_cts3_encrypt_fn() != NULL, "accessor: encrypt");
    ok(ccpad_cts3_decrypt_fn() != NULL, "accessor: decrypt");
    ok(ccpad_cts3_encrypt_fn() == &cckpad_cts3_encrypt, "accessor: encrypt identity");
    ok(ccpad_cts3_decrypt_fn() == &cckpad_cts3_decrypt, "accessor: decrypt identity");

    /* NIST F.2.1 inputs, CS3 expectations from the independent reference. */
    kat("nist 16", nist_key, 16, nist_iv, nist_pt, 16, "7649abac8119b246cee98e9b12e9197d");
    kat("nist 17", nist_key, 16, nist_iv, nist_pt, 17, "b8d266c62a614f00d7c901dc791ecea976");
    kat("nist 31", nist_key, 16, nist_iv, nist_pt, 31,
        "47937b55f8652154c6e9a6f35bafbb567649abac8119b246cee98e9b12e919");
    kat("nist 32", nist_key, 16, nist_iv, nist_pt, 32,
        "5086cb9b507219ee95db113a917678b27649abac8119b246cee98e9b12e9197d");
    kat("nist 33", nist_key, 16, nist_iv, nist_pt, 33,
        "7649abac8119b246cee98e9b12e9197d3bdcc95ab108da144e7f2e5d2eee132550");
    kat("nist 47", nist_key, 16, nist_iv, nist_pt, 47,
        "7649abac8119b246cee98e9b12e9197d9dc43313f849e395374eac6507d949b7"
        "5086cb9b507219ee95db113a917678");
    kat("nist 48", nist_key, 16, nist_iv, nist_pt, 48,
        "7649abac8119b246cee98e9b12e9197d73bed6b8e3c1743b7116e69e22229516"
        "5086cb9b507219ee95db113a917678b2");
    kat("nist 64", nist_key, 16, nist_iv, nist_pt, 64,
        "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"
        "3ff1caa1681fac09120eca307586e1a773bed6b8e3c1743b7116e69e22229516");

    /* Published third-party CS3 known answers. */
    kat("krb 31", krb_key, 16, krb_iv,
        "4920776f756c64206c696b65207468652047656e6572616c20476175277320", 31,
        "fc00783e0efdb2c1d445d4c8eff7ed2297687268d6ecccc0c07b25e25ecfe5");
    kat("krb 32", krb_key, 16, krb_iv,
        "4920776f756c64206c696b65207468652047656e6572616c2047617527732043", 32,
        "39312523a78662d5be7fcbcc98ebf5a897687268d6ecccc0c07b25e25ecfe584");
    kat("krb 47", krb_key, 16, krb_iv,
        "4920776f756c64206c696b65207468652047656e6572616c20476175277320436869636b656e2c20706c"
        "656173652c",
        47,
        "97687268d6ecccc0c07b25e25ecfe584b3fffd940c16a18c1b5549d2f838029e"
        "39312523a78662d5be7fcbcc98ebf5");
    kat("krb 48", krb_key, 16, krb_iv,
        "4920776f756c64206c696b65207468652047656e6572616c20476175277320436869636b656e2c20706c"
        "656173652c20",
        48,
        "97687268d6ecccc0c07b25e25ecfe5849dad8bbb96c4cdc03bc103e1a194bbd8"
        "39312523a78662d5be7fcbcc98ebf5a8");
    kat("krb 64", krb_key, 16, krb_iv,
        "4920776f756c64206c696b65207468652047656e6572616c20476175277320436869636b656e2c20706c"
        "656173652c20616e6420776f6e746f6e20736f75702e",
        64,
        "97687268d6ecccc0c07b25e25ecfe58439312523a78662d5be7fcbcc98ebf5a8"
        "4807efe836ee89a526730dbc2f7bc8409dad8bbb96c4cdc03bc103e1a194bbd8");

    from_hex(nist_pt, pt, sizeof(pt));
    roundtrip("nist", nist_key, 16, nist_iv, pt, 16);
    roundtrip("nist", nist_key, 16, nist_iv, pt, 17);
    roundtrip("nist", nist_key, 16, nist_iv, pt, 31);
    roundtrip("nist", nist_key, 16, nist_iv, pt, 32);
    roundtrip("nist", nist_key, 16, nist_iv, pt, 33);
    roundtrip("nist", nist_key, 16, nist_iv, pt, 64);

    rejects();
    test_block_modes();

    printf("libcc_kext_cts3: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
