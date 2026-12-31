/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Table-facing entry points added in milestone M8: CBC-CS3, ChaCha20-Poly1305
 * and RSA public-key import.
 *
 * The table-shape check uses an excerpt of `struct crypto_functions_t` from
 * Kernel/xnu/libkern/libkern/crypto/register_crypto.h.  The complete struct
 * cannot be compiled on the Linux host: register_crypto.h includes Apple's
 * <corecrypto/ccmode.h>, whose `cc_aligned_struct`/`ccmode_impl.h` need
 * Mach/Apple headers.  The five field declarations below are copied verbatim;
 * initialising `struct table_fields` with our functions is what makes the
 * compiler prove every function pointer has the table's type.
 *
 * CBC-CS3 vectors are the NIST SP 800-38A Addendum values already used by
 * Tests/host/libcc_kext_cts3 (also RFC 3962 Appendix B for Kerberos AES-CTS).
 * ChaCha20-Poly1305 is RFC 8439 section 2.8.2 example 1.  RSA uses the
 * 2048-bit key and PKCS#1 v1.5 signature from Tests/host/libcc_kext_rsa.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccchacha_compat.h>
#include <corecrypto/cck_der.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccpad.h>
#include <corecrypto/ccpad_compat.h>
#include <corecrypto/ccsha.h>

#include "../libcc_kext_rsa/keys.h"

#include <stdio.h>
#include <string.h>

#include <stddef.h>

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

static size_t parse_hex(const char *hex, unsigned char *out, size_t cap)
{
    size_t n = 0;

    while (hex[0] != '\0' && hex[1] != '\0') {
        if (n == cap) {
            break;
        }
        out[n++] = (unsigned char)((nibble(hex[0]) << 4) | nibble(hex[1]));
        hex += 2;
    }
    return n;
}

/* ---- table shape ------------------------------------------------------ */

/* Verbatim from register_crypto.h:105. */
typedef int (*ccrsa_make_pub_fn_t)(ccrsa_pub_ctx_t pubk, size_t exp_nbytes, const uint8_t *exp,
                                   size_t mod_nbytes, const uint8_t *mod);

/* The five owned fields, with the declarations copied from
 * register_crypto.h (lines 235, 240, 241, 258). */
struct table_fields {
    ccchacha20poly1305_fns_t ccchacha20poly1305_fns;
    ccpad_cts3_crypt_fn_t ccpad_cts3_encrypt_fn;
    ccpad_cts3_crypt_fn_t ccpad_cts3_decrypt_fn;
    ccrsa_make_pub_fn_t ccrsa_make_pub_fn;
};

static const struct table_fields table = {
    &ccchacha20poly1305_fns,
    ccpad_cts3_encrypt_compat,
    ccpad_cts3_decrypt_compat,
    ccrsa_make_pub,
};

static void test_table(void)
{
    const struct ccchacha20poly1305_fns *f = table.ccchacha20poly1305_fns;

    ok(table.ccpad_cts3_encrypt_fn != NULL, "table: cts3 encrypt present");
    ok(table.ccpad_cts3_decrypt_fn != NULL, "table: cts3 decrypt present");
    ok(table.ccrsa_make_pub_fn != NULL, "table: rsa make pub present");
    ok(f != NULL, "table: chacha vtable present");
    if (f == NULL) {
        return;
    }
    ok(f->info != NULL, "table: chacha info");
    ok(f->init != NULL, "table: chacha init");
    ok(f->reset != NULL, "table: chacha reset");
    ok(f->setnonce != NULL, "table: chacha setnonce");
    ok(f->incnonce != NULL, "table: chacha incnonce");
    ok(f->aad != NULL, "table: chacha aad");
    ok(f->encrypt != NULL, "table: chacha encrypt");
    ok(f->finalize != NULL, "table: chacha finalize");
    ok(f->decrypt != NULL, "table: chacha decrypt");
    ok(f->verify != NULL, "table: chacha verify");
}

/* ---- CBC-CS3 ---------------------------------------------------------- */

static const char cts3_key[] = "2b7e151628aed2a6abf7158809cf4f3c";
static const char cts3_iv[] = "000102030405060708090a0b0c0d0e0f";
static const char cts3_pt[] = "6bc1bee22e409f96e93d7e117393172a"
                              "ae2d8a571e03ac9c9eb76fac45af8e51"
                              "30c81c46a35ce411e5fbc1191a0a52ef"
                              "f69f2445df4f9b17ad2b417be66c3710";
static const char cts3_ct31[] = "47937b55f8652154c6e9a6f35bafbb56"
                                "7649abac8119b246cee98e9b12e919";

static void test_cts3(void)
{
    static const size_t lens[] = {16, 17, 31, 32, 47, 48, 64};
    const struct ccmode_cbc *enc = ccaes_cbc_encrypt_mode();
    const struct ccmode_cbc *dec = ccaes_cbc_decrypt_mode();
    cccbc_ctx enc_key;
    cccbc_ctx dec_key;
    unsigned char key[16];
    unsigned char iv0[CCAES_BLOCK_SIZE];
    unsigned char pt[64];
    unsigned char want[64];
    unsigned char out[64];
    unsigned char direct[64];
    size_t k;
    char msg[96];

    ok(parse_hex(cts3_key, key, sizeof(key)) == 16, "cts3: key parses");
    ok(parse_hex(cts3_iv, iv0, sizeof(iv0)) == CCAES_BLOCK_SIZE, "cts3: iv parses");
    ok(parse_hex(cts3_pt, pt, sizeof(pt)) == 64, "cts3: plaintext parses");
    ok(parse_hex(cts3_ct31, want, sizeof(want)) == 31, "cts3: KAT ciphertext parses");

    ok(enc->init(enc, &enc_key, 16, key) == 0, "cts3: encrypt key schedule");
    ok(dec->init(dec, &dec_key, 16, key) == 0, "cts3: decrypt key schedule");

    /* Published NIST Addendum answer, through the six-argument table
     * signature. */
    {
        unsigned char iv[CCAES_BLOCK_SIZE];

        memcpy(iv, iv0, sizeof(iv));
        snprintf(msg, sizeof(msg), "cts3: KAT size");
        ok(table.ccpad_cts3_encrypt_fn(enc, &enc_key, &iv, 31, pt, out) == 31, msg);
        ok(memcmp(out, want, 31) == 0, "cts3: published 31-byte answer");
        snprintf(msg, sizeof(msg), "cts3: updated iv is C_{n-1}");
        ok(memcmp(iv, out, CCAES_BLOCK_SIZE) == 0, msg);
    }

    for (k = 0; k < sizeof(lens) / sizeof(lens[0]); k++) {
        size_t len = lens[k];
        unsigned char iv[CCAES_BLOCK_SIZE];
        unsigned char dec_iv[CCAES_BLOCK_SIZE];
        struct ccpad_cts3_ctx ctx;

        memcpy(iv, iv0, sizeof(iv));
        memset(out, 0, sizeof(out));
        snprintf(msg, sizeof(msg), "cts3: compat encrypt %zu", len);
        ok(table.ccpad_cts3_encrypt_fn(enc, &enc_key, &iv, len, pt, out) == len, msg);

        ok(ccpad_cts3_init(enc, &ctx, 16, key, iv0) == 0, "cts3: direct init");
        memset(direct, 0, sizeof(direct));
        ok(cckpad_cts3_encrypt(enc, &ctx, len, pt, len, direct) == 0, "cts3: direct encrypt");
        snprintf(msg, sizeof(msg), "cts3: encrypt %zu matches library", len);
        ok(memcmp(out, direct, len) == 0, msg);

        memcpy(dec_iv, iv0, sizeof(dec_iv));
        memset(direct, 0, sizeof(direct));
        snprintf(msg, sizeof(msg), "cts3: compat decrypt %zu", len);
        ok(table.ccpad_cts3_decrypt_fn(dec, &dec_key, &dec_iv, len, out, direct) == len, msg);
        snprintf(msg, sizeof(msg), "cts3: decrypt %zu round trip", len);
        ok(memcmp(direct, pt, len) == 0, msg);

        ok(ccpad_cts3_init(dec, &ctx, 16, key, iv0) == 0, "cts3: direct init dec");
        memset(direct, 0, sizeof(direct));
        ok(cckpad_cts3_decrypt(dec, &ctx, len, out, len, direct) == 0, "cts3: direct decrypt");
        snprintf(msg, sizeof(msg), "cts3: decrypt %zu matches library", len);
        ok(memcmp(direct, pt, len) == 0, msg);
    }

    /* A short or undersized call is refused rather than reading past input. */
    {
        unsigned char iv[CCAES_BLOCK_SIZE];

        memcpy(iv, iv0, sizeof(iv));
        ok(table.ccpad_cts3_encrypt_fn(enc, &enc_key, &iv, 15, pt, out) == 0,
           "cts3: short input refused");
    }
}

/* ---- ChaCha20-Poly1305 ------------------------------------------------- */

static const char aead_key[] = "808182838485868788898a8b8c8d8e8f"
                               "909192939495969798999a9b9c9d9e9f";
static const char aead_nonce[] = "070000004041424344454647";
static const char aead_aad[] = "50515253c0c1c2c3c4c5c6c7";
static const char aead_plain[] = "Ladies and Gentlemen of the class of '99: If I could offer "
                                 "you only one tip for the future, sunscreen would be it.";
static const char aead_cipher[] = "d31a8d34648e60db7b86afbc53ef7ec2"
                                  "a4aded51296e08fea9e2b5a736ee62d6"
                                  "3dbea45e8ca9671282fafb69da92728b"
                                  "1a71de0a9e060b2905d6a5b67ecd3b36"
                                  "92ddbd7f2d778b8c9803aee328091b58"
                                  "fab324e4fad675945585808b4831d7bc"
                                  "3ff4def08e4b7a9de576d26586cec64b"
                                  "6116";
static const char aead_tag[] = "1ae10b594f09e26a7e902ecbd0600691";

#define AEAD_LEN 114u

static void test_chacha(void)
{
    const struct ccchacha20poly1305_fns *f = &ccchacha20poly1305_fns;
    const struct ccchacha20poly1305_info *info = f->info();
    unsigned char key[32];
    unsigned char nonce[12];
    unsigned char aad[12];
    unsigned char in[AEAD_LEN];
    unsigned char out[AEAD_LEN];
    unsigned char back[AEAD_LEN];
    unsigned char want[AEAD_LEN];
    unsigned char tag[16];
    unsigned char want_tag[16];
    struct ccchacha20poly1305_ctx ctx;

    ok(info != NULL, "aead: info returns a descriptor");
    ok(parse_hex(aead_key, key, sizeof(key)) == 32, "aead: key parses");
    ok(parse_hex(aead_nonce, nonce, sizeof(nonce)) == 12, "aead: nonce parses");
    ok(parse_hex(aead_aad, aad, sizeof(aad)) == 12, "aead: aad parses");
    ok(parse_hex(aead_cipher, want, sizeof(want)) == AEAD_LEN, "aead: ciphertext parses");
    ok(parse_hex(aead_tag, want_tag, sizeof(want_tag)) == 16, "aead: tag parses");
    memcpy(in, aead_plain, AEAD_LEN);

    memset(&ctx, 0, sizeof(ctx));
    ok(f->init(info, &ctx, key) == 0, "aead: vtable init");
    ok(f->setnonce(info, &ctx, nonce) == 0, "aead: vtable setnonce");
    ok(f->aad(info, &ctx, sizeof(aad), aad) == 0, "aead: vtable aad");
    ok(f->encrypt(info, &ctx, AEAD_LEN, in, out) == 0, "aead: vtable encrypt");
    ok(f->finalize(info, &ctx, tag) == 0, "aead: vtable finalize");
    ok(memcmp(out, want, AEAD_LEN) == 0, "aead: RFC 8439 2.8.2 ciphertext");
    ok(memcmp(tag, want_tag, sizeof(tag)) == 0, "aead: RFC 8439 2.8.2 tag");

    ok(f->reset(info, &ctx) == 0, "aead: vtable reset");
    ok(f->setnonce(info, &ctx, nonce) == 0, "aead: setnonce after reset");
    ok(f->aad(info, &ctx, sizeof(aad), aad) == 0, "aead: aad after reset");
    ok(f->encrypt(info, &ctx, AEAD_LEN, in, back) == 0, "aead: encrypt after reset");
    memset(tag, 0, sizeof(tag));
    ok(f->finalize(info, &ctx, tag) == 0, "aead: finalize after reset");
    ok(memcmp(back, want, AEAD_LEN) == 0, "aead: reset message agrees");
    ok(memcmp(tag, want_tag, sizeof(tag)) == 0, "aead: reset tag agrees");

    memset(&ctx, 0, sizeof(ctx));
    ok(f->init(info, &ctx, key) == 0, "aead: decrypt init");
    ok(f->setnonce(info, &ctx, nonce) == 0, "aead: decrypt setnonce");
    ok(f->aad(info, &ctx, sizeof(aad), aad) == 0, "aead: decrypt aad");
    ok(f->decrypt(info, &ctx, AEAD_LEN, want, back) == 0, "aead: vtable decrypt");
    ok(memcmp(back, in, AEAD_LEN) == 0, "aead: decrypt plaintext");
    ok(f->verify(info, &ctx, want_tag) == 0, "aead: vtable verify accepts");

    want_tag[0] = (unsigned char)(want_tag[0] ^ 0x01u);
    ok(f->verify(info, &ctx, want_tag) != 0, "aead: vtable verify rejects");
}

/* ---- RSA --------------------------------------------------------------- */

static const char rsa_modulus[] =
    "d3e698b952ea53da7699338357b34cc8495b88e92288416c99c3a9fbc9699068"
    "7c68efe0d5c9e2b5a1bbac792d307569968f29d34fc6aefd89810e72f82ed343"
    "053c11ba15425bea8d9f80d1a19b02898bc2ce3b0e34f4d5527acff546febaaa"
    "8c07261e16b2ad51d1d8213ff90db2ac265cd1f7cb894a55c2d60972fbbd819a"
    "0e2bdb4b429a9f334d4ad0819655c4652dcac74a67f65354c3f6b6eb630dd799"
    "8c7179e34a1ce77a216ad95417641f62a288556c4c67c795e22cf9951b6ae13f"
    "ccf386d0ad7012edaac768a70a2c9ee4615b535f622178a9b41fba0ef297937d"
    "b271eb893d49b0e4245adb4dcf1c203aff7421f7ac62fd84e696d65681f800bf";

static const char rsa_sig[] = "51d178843a7b53dfc8f2710936616a608a59e9ac1d34645a95877120565c35c0"
                              "c6f42cebade00b55e2de322e4535a30f0e44b8120da9caa25b079ad53efedc43"
                              "6ea1d70b7070d6d82fa1a1bf3213c55698f18ff613ed5733f8d4e7a24187bf86"
                              "63c8fcf2c2c7802d925e17d11483cca057d00f604669c140d130146f51d3a301"
                              "365528f878aad4c897e2743eaf2ef06fda1ddcc60a41355a5dc158b66e116990"
                              "31ef9de682a9599f98d97cff0366bf2692764bd20b5220dee1ff4035a2229ce0"
                              "85a1ef8c430d34ff97df4583d2fa8e16f87708a4e85018fb91248b7ca58b8f3b"
                              "3593cb28d5d00ef1b14e15eda732ef72ad178c27dc88de22017edc427679d994";

static const char rsa_digest[] = "ee463395615d0a657262c163b7e054082d9cc2d6893f578d9afe17a4a7a88b77";

/* Build a SubjectPublicKeyInfo around the given RSA OID.  Returns the start
 * of the encoding (which ends at `end`). */
static uint8_t *build_spki(const char *oid, const uint8_t *mod, size_t mod_len, const uint8_t *exp,
                           size_t exp_len, uint8_t *out, uint8_t *out_end, size_t *len)
{
    uint8_t *w;
    uint8_t *bs_start;
    struct cck_der_tag seq;

    seq.cls = CCK_DER_CLASS_UNIVERSAL;
    seq.constructed = 1;
    seq.number = CCK_DER_TAG_SEQUENCE;

    w = cck_der_encode_integer(0, exp, exp_len, out, out_end);
    if (w == NULL) {
        return NULL;
    }
    w = cck_der_encode_integer(0, mod, mod_len, out, w);
    if (w == NULL) {
        return NULL;
    }
    w = cck_der_encode_constructed(seq, out, w, out_end);
    if (w == NULL) {
        return NULL;
    }
    w = cck_der_encode_bit_string(w, (size_t)(out_end - w), 0, out, out_end);
    if (w == NULL) {
        return NULL;
    }
    bs_start = w;
    w = cck_der_encode_null(out, w);
    if (w == NULL) {
        return NULL;
    }
    w = cck_der_encode_oid(oid, out, w);
    if (w == NULL) {
        return NULL;
    }
    w = cck_der_encode_constructed(seq, out, w, bs_start);
    if (w == NULL) {
        return NULL;
    }
    w = cck_der_encode_constructed(seq, out, w, out_end);
    if (w == NULL) {
        return NULL;
    }
    *len = (size_t)(out_end - w);
    return w;
}

/* The table's own function, into the fixed-size key of keys.h. */
static int make_pub_through_table(struct rsa_public *key, size_t e_len, const uint8_t *e,
                                  size_t m_len, const uint8_t *m)
{
    ccrsa_ctx_n(rsa_public_key(key)) = ccn_nof(CCRSA_MAX_MODULUS_BITS);
    return rsa_public_made(key, table.ccrsa_make_pub_fn(rsa_public_key(key), e_len, e, m_len, m));
}

static void test_rsa(void)
{
    static const uint8_t exponent[] = {0x01, 0x00, 0x01};
    uint8_t mod[CCRSA_MAX_MODULUS_BYTES];
    uint8_t sig[CCRSA_MAX_MODULUS_BYTES];
    uint8_t digest[32];
    uint8_t der[1024];
    uint8_t trailing[1025];
    uint8_t big[CCRSA_MAX_MODULUS_BYTES + 1];
    struct rsa_public ctx;
    size_t mod_len;
    size_t sig_len;
    size_t der_len = 0;
    uint8_t *spki;

    mod_len = parse_hex(rsa_modulus, mod, sizeof(mod));
    sig_len = parse_hex(rsa_sig, sig, sizeof(sig));
    ok(mod_len == 256, "rsa: 2048-bit modulus parses");
    ok(sig_len == 256, "rsa: signature parses");
    ok(parse_hex(rsa_digest, digest, sizeof(digest)) == 32, "rsa: digest parses");

    spki = build_spki("1.2.840.113549.1.1.1", mod, mod_len, exponent, sizeof(exponent), der,
                      der + sizeof(der), &der_len);
    ok(spki != NULL, "rsa: SPKI encodes");
    if (spki == NULL) {
        return;
    }

    memset(&ctx, 0, sizeof(ctx));
    ok(rsa_public_import(&ctx, spki, der_len) == 0, "rsa: ccrsa_make_pub");
    ok(ctx.modulus_len == mod_len, "rsa: modulus length");
    ok(ctx.exponent_len == sizeof(exponent), "rsa: exponent length");
    ok(memcmp(ctx.modulus, mod, mod_len) == 0, "rsa: modulus bytes");
    ok(memcmp(ctx.exponent, exponent, sizeof(exponent)) == 0, "rsa: exponent bytes");
    ok(rsa_verify_pkcs1(&ctx, ccsha256_di(), digest, sig_len, sig) == 0,
       "rsa: signature verifies under imported key");

    /* The table-shaped entry point must import the same key. */
    memset(&ctx, 0, sizeof(ctx));
    ok(make_pub_through_table(&ctx, sizeof(exponent), exponent, mod_len, mod) == 0,
       "rsa: table entry imports key");
    ok(ctx.modulus_len == mod_len, "rsa: table modulus length");
    ok(rsa_verify_pkcs1(&ctx, ccsha256_di(), digest, sig_len, sig) == 0,
       "rsa: signature verifies under table key");

    /* Bare PKCS#1 RSAPublicKey is accepted too. */
    {
        uint8_t pkcs1[512];
        struct cck_der_tag seq = {CCK_DER_CLASS_UNIVERSAL, 1, CCK_DER_TAG_SEQUENCE};
        uint8_t *w;

        w = cck_der_encode_integer(0, exponent, sizeof(exponent), pkcs1, pkcs1 + sizeof(pkcs1));
        w = cck_der_encode_integer(0, mod, mod_len, pkcs1, w);
        w = cck_der_encode_constructed(seq, pkcs1, w, pkcs1 + sizeof(pkcs1));
        ok(w != NULL, "rsa: PKCS#1 encodes");
        memset(&ctx, 0, sizeof(ctx));
        ok(w != NULL && rsa_public_import(&ctx, w, (size_t)(pkcs1 + sizeof(pkcs1) - w)) == 0,
           "rsa: PKCS#1 RSAPublicKey accepted");
    }

    /* Wrong algorithm OID. */
    {
        uint8_t bad[1024];
        size_t bad_len = 0;
        uint8_t *p = build_spki("1.2.840.113549.1.1.5", mod, mod_len, exponent, sizeof(exponent),
                                bad, bad + sizeof(bad), &bad_len);

        ok(p != NULL, "rsa: wrong-OID SPKI encodes");
        memset(&ctx, 0, sizeof(ctx));
        ok(p != NULL && rsa_public_import(&ctx, p, bad_len) != 0, "rsa: non-RSA OID rejected");
    }

    /* Bytes after the key are not part of it: a key that CommonCrypto's own
     * tests publish has two. The sequence itself has to end where it says. */
    memcpy(trailing, spki, der_len);
    trailing[der_len] = 0x00;
    memset(&ctx, 0, sizeof(ctx));
    ok(rsa_public_import(&ctx, trailing, der_len + 1) == 0 && ctx.modulus_len == mod_len,
       "rsa: a byte after the key is not looked at");
    ok(rsa_public_import(&ctx, trailing, der_len - 1) != 0, "rsa: a key cut short rejected");

    /* Modulus wider than CCRSA_MAX_MODULUS_BITS (4097 bits). */
    memset(big, 0, sizeof(big));
    big[0] = 0x01;
    memset(&ctx, 0, sizeof(ctx));
    ok(make_pub_through_table(&ctx, sizeof(exponent), exponent, sizeof(big), big) != 0,
       "rsa: 4097-bit modulus rejected");
}

/*
 * The CBC context type must survive being written both ways XNU spells it in
 * one translation unit: `struct cccbc_ctx` (libkern/crypto/aes.h,
 * gss_krb5_mech.c) and `cccbc_ctx` (ccpad_compat.h, pad_cts3.c). When the
 * typedef named another tag (`struct ccaes_key`), the two spellings were
 * different types and 21 kernel units stopped compiling (wave-2-t0-boot,
 * Docs/STATUS.md). The declaration macro must also yield a context at least
 * as large as the CBC mode's own, with the AES schedule at offset 0 so the
 * CTS3 bridge can copy it in place.
 */
static void test_ccbc_ctx_type(void)
{
    const struct ccmode_cbc *cbc = ccaes_cbc_encrypt_mode();
    struct cccbc_ctx *tagged = NULL;
    cccbc_ctx *named = tagged;

    ok(sizeof(struct cccbc_ctx) >= (size_t)cbc->size, "ccbc: ctx fits the CBC mode's own");
    ok(offsetof(struct cccbc_ctx, key.aes) == 0, "ccbc: AES schedule at offset 0");

    cccbc_ctx_decl(cbc->size, ctx);
    (void)ctx;

    /* The two spellings are one type: the assignments must compile. */
    tagged = named;
    ok(tagged == NULL, "ccbc: struct cccbc_ctx and cccbc_ctx are one type");
}

int main(void)
{
    test_table();
    test_cts3();
    test_chacha();
    test_rsa();
    test_ccbc_ctx_type();

    printf("libcc_kext_table2: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
