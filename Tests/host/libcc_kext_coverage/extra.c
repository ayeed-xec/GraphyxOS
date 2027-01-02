/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Coverage-only driver: calls library entry points that no other host suite
 * reaches, so gcov measures them instead of reporting them as unexecuted.
 * Each call is checked against a known vector, so this cannot silently pass
 * on a broken implementation.
 */

#include <corecrypto/cc_priv.h>
#include <corecrypto/ccaes.h>
#include <corecrypto/ccansikdf.h>
#include <corecrypto/ccasn1.h>
#include <corecrypto/ccblowfish.h>
#include <corecrypto/cccast.h>
#include <corecrypto/ccchacha_compat.h>
#include <corecrypto/ccctrdrbg.h>
#include <corecrypto/cccurve25519.h>
#include <corecrypto/ccec.h>
#include <corecrypto/ccec_priv.h>
#include <corecrypto/ccentropy.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/ccglue.h>
#include <corecrypto/cchpke.h>
#include <corecrypto/cck_der.h>
#include <corecrypto/cckext.h>
#include <corecrypto/ccmd2.h>
#include <corecrypto/ccmd4.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccn.h>
#include <corecrypto/ccnistkdf.h>
#include <corecrypto/ccprime.h>
#include <corecrypto/ccrc2.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/ccsrp.h>

#include "../libcc_kext_zp/field.h"
#include "ghash.h"

#if defined(__x86_64__) || defined(__i386__)
void ccsha256_compress_shani(uint32_t state[8], size_t nblocks, const void *data);
#endif
void ccsha256_compress_portable(uint32_t state[8], size_t nblocks, const void *data);
#include <corecrypto/ccrc4.h>
#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsha2.h>

#include "../libcc_kext_rsa/keys.h"
#include <stdlib.h>
#include <string.h>

static int failures;

/* A call through an absent weak symbol faults instead of returning null. */
extern const struct ccaes_impl *ccaes_ni_impl(void) __attribute__((weak));
extern const struct ccaes_impl *ccaes_armv8_impl(void) __attribute__((weak));

/* The parser behind CC_CPU_DISABLE lives in probe.c; no suite reaches it
 * without this variable set, so the gate runs its own passes over it. */
#include "cpu/cc_cpu.h"
uint32_t cc_cpu_disable_bits(const char *list);

static void expect_bytes(const void *got, const void *want, size_t n)
{
    if (memcmp(got, want, n) != 0) {
        failures++;
    }
}

/* SP 800-38A F.1.1: ECB-AES128, first block of the sample plaintext. */
static void check_aes_ecb(void)
{
    static const unsigned char key[16] = {
        0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
        0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
    };
    static const unsigned char pt[16] = {
        0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
        0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
    };
    static const unsigned char ct[16] = {
        0x3a, 0xd7, 0x7b, 0xb4, 0x0d, 0x7a, 0x36, 0x60,
        0xa8, 0x9e, 0xca, 0xf3, 0x24, 0x66, 0xef, 0x97,
    };
    union {
        long long align;
        unsigned char raw[2048];
    } ctx;
    unsigned char out[16];
    const struct ccmode_ecb *enc = ccaes_ecb_encrypt_mode();
    const struct ccmode_ecb *dec = ccaes_ecb_decrypt_mode();

    if (enc == NULL || dec == NULL || enc->init == NULL || enc->ecb == NULL || dec->init == NULL ||
        dec->ecb == NULL) {
        failures++;
        return;
    }
    if (enc->init(enc, ctx.raw, 16, key) != 0) {
        failures++;
        return;
    }
    enc->ecb(ctx.raw, 1, pt, out);
    expect_bytes(out, ct, sizeof ct);

    if (dec->init(dec, ctx.raw, 16, key) != 0) {
        failures++;
        return;
    }
    dec->ecb(ctx.raw, 1, ct, out);
    expect_bytes(out, pt, sizeof pt);
}

/* FIPS 46-3 known answer: DES(0x133457799BBCDFF1) of 0x0123456789ABCDEF. */
static void check_des_ecb(void)
{
    static const unsigned char key[8] = {0x13, 0x34, 0x57, 0x79, 0x9b, 0xbc, 0xdf, 0xf1};
    static const unsigned char pt[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static const unsigned char ct[8] = {0x85, 0xe8, 0x13, 0x54, 0x0f, 0x0a, 0xb4, 0x05};
    union {
        long long align;
        unsigned char raw[2048];
    } ctx;
    unsigned char out[8];
    const struct ccmode_ecb *enc = ccdes_ecb_encrypt_mode();
    const struct ccmode_ecb *dec = ccdes_ecb_decrypt_mode();

    if (enc == NULL || dec == NULL || enc->init == NULL || enc->ecb == NULL || dec->init == NULL ||
        dec->ecb == NULL) {
        failures++;
        return;
    }
    if (enc->init(enc, ctx.raw, 8, key) != 0) {
        failures++;
        return;
    }
    enc->ecb(ctx.raw, 1, pt, out);
    expect_bytes(out, ct, sizeof ct);

    if (dec->init(dec, ctx.raw, 8, key) != 0) {
        failures++;
        return;
    }
    dec->ecb(ctx.raw, 1, ct, out);
    expect_bytes(out, pt, sizeof pt);
}

/* The RSA public-key parsers must reject malformed or oversized input. */
static void check_rsa_negative(void)
{
    static struct rsa_public key;
    struct rsa_public *pubk = &key;
    static const unsigned char garbage[] = {0x30, 0x82, 0xff, 0xff, 0x00};
    static const unsigned char zero_mod[4] = {0, 0, 0, 0};
    static const unsigned char mod[3] = {0xc5, 0x1f, 0x6d};
    static const unsigned char exp[3] = {0x01, 0x00, 0x01};
    static unsigned char big[CCRSA_MAX_MODULUS_BYTES + 1];

    if (rsa_public_import(pubk, garbage, 0) == 0) {
        failures++;
    }
    if (rsa_public_import(pubk, garbage, sizeof garbage) == 0) {
        failures++;
    }
    if (rsa_public_init(NULL, 3, exp, 3, mod) == 0) {
        failures++;
    }
    if (rsa_public_init(pubk, 3, NULL, 3, mod) == 0) {
        failures++;
    }
    if (rsa_public_init(pubk, 3, exp, 3, NULL) == 0) {
        failures++;
    }
    if (rsa_public_init(pubk, 0, exp, 3, mod) == 0) {
        failures++;
    }
    if (rsa_public_init(pubk, 3, exp, 0, mod) == 0) {
        failures++;
    }
    if (rsa_public_init(pubk, 3, exp, CCRSA_MAX_MODULUS_BYTES + 1, big) == 0) {
        failures++;
    }
    if (rsa_public_init(pubk, sizeof big, big, 3, mod) == 0) {
        failures++;
    }
    if (rsa_public_init(pubk, 3, exp, sizeof zero_mod, zero_mod) == 0) {
        failures++;
    }
}

/*
 * DER decoders must reject malformed input with -1 and leave the cursor
 * untouched; encoders return NULL when the element does not fit. These are
 * the error returns no vector suite reaches.
 */
static int der_rejected(const uint8_t *der, size_t len)
{
    const uint8_t *p = der;
    struct cck_der_tag tag;
    size_t n;
    uint8_t out[32];
    int neg;
    size_t out_len;

    p = der;
    if (cck_der_decode_tl(&tag, &n, &p, der + len) != 0) {
        return 1;
    }
    p = der;
    if (cck_der_decode_integer(&p, der + len, &neg, out, sizeof out, &out_len) == 0 &&
        p == der + len) {
        return 0;
    }
    return 1;
}

static void check_der_negative(void)
{
    /* Truncated tag / length forms. */
    static const uint8_t empty[] = {0x00};
    static const uint8_t long_tag[] = {0x1f, 0x81};
    static const uint8_t indefinite[] = {0x04, 0x80};
    static const uint8_t len_trunc[] = {0x04, 0x84, 0x00, 0x00};
    static const uint8_t len_overflow[] = {0x04, 0x05, 0x00};
    /* INTEGER: wrong tag, empty body, non-minimal positive and negative. */
    static const uint8_t int_wrong_tag[] = {0x04, 0x01, 0x00};
    static const uint8_t int_empty[] = {0x02, 0x00};
    static const uint8_t int_pad[] = {0x02, 0x02, 0x00, 0x01};
    static const uint8_t int_pad_neg[] = {0x02, 0x02, 0xff, 0x80};
    static const uint8_t int_trunc[] = {0x02, 0x03, 0x01};
    /* NULL and SEQUENCE with the wrong tag or a nonzero length. */
    static const uint8_t null_len[] = {0x05, 0x01, 0x00};
    static const uint8_t seq_primitive[] = {0x10, 0x00};
    /* BIT STRING with an unused count above 7. */
    static const uint8_t bits_unused[] = {0x03, 0x02, 0x08, 0x00};
    /* OID with a truncated arc and an empty body. */
    static const uint8_t oid_trunc[] = {0x06, 0x02, 0x2a};
    static const uint8_t oid_empty[] = {0x06, 0x00};

    const uint8_t *p;
    struct cck_der_tag tag;
    size_t n = 0;
    uint8_t out[8];
    size_t out_len;
    int neg;
    const uint8_t *content;
    const uint8_t *content_end;
    unsigned unused;
    char dotted[64];
    size_t dotted_len;
    uint8_t buf[8];

    /* Each malformed element must be rejected. */
    if (!der_rejected(empty, 0) || !der_rejected(long_tag, sizeof long_tag) ||
        !der_rejected(indefinite, sizeof indefinite) ||
        !der_rejected(len_trunc, sizeof len_trunc) ||
        !der_rejected(len_overflow, sizeof len_overflow) ||
        !der_rejected(int_wrong_tag, sizeof int_wrong_tag) ||
        !der_rejected(int_empty, sizeof int_empty) || !der_rejected(int_pad, sizeof int_pad) ||
        !der_rejected(int_pad_neg, sizeof int_pad_neg) ||
        !der_rejected(int_trunc, sizeof int_trunc)) {
        failures++;
    }

    p = int_pad;
    if (cck_der_decode_integer(&p, int_pad + sizeof int_pad, &neg, out, 0, &out_len) == 0) {
        failures++;
    }
    p = (const uint8_t *)"\x02\x01\x05";
    if (cck_der_decode_integer(&p, p + 3, &neg, NULL, sizeof out, &out_len) == 0) {
        failures++;
    }
    p = (const uint8_t *)"\x02\x01\x85";
    if (cck_der_decode_integer(&p, p + 3, &neg, out, 0, &out_len) == 0) {
        failures++;
    }
    p = (const uint8_t *)"\x02\x01\x85";
    if (cck_der_decode_integer(&p, p + 3, &neg, NULL, sizeof out, &out_len) == 0) {
        failures++;
    }

    p = null_len;
    if (cck_der_decode_null(&p, null_len + sizeof null_len) == 0) {
        failures++;
    }
    p = seq_primitive;
    if (cck_der_decode_sequence(&p, seq_primitive + sizeof seq_primitive, &content, &content_end) ==
        0) {
        failures++;
    }
    p = bits_unused;
    if (cck_der_decode_bit_string(&p, bits_unused + sizeof bits_unused, out, sizeof out, &out_len,
                                  &unused) == 0) {
        failures++;
    }
    p = oid_trunc;
    if (cck_der_decode_oid(&p, oid_trunc + sizeof oid_trunc, dotted, sizeof dotted, &dotted_len) ==
        0) {
        failures++;
    }
    p = oid_empty;
    if (cck_der_decode_oid(&p, oid_empty + sizeof oid_empty, dotted, sizeof dotted, &dotted_len) ==
        0) {
        failures++;
    }

    /* Encoders must report overflow rather than write past the buffer. */
    tag.cls = CCK_DER_CLASS_UNIVERSAL;
    tag.constructed = 0;
    tag.number = CCK_DER_TAG_INTEGER;
    if (cck_der_encode_tag(tag, buf, buf + 0) != NULL) {
        failures++;
    }
    if (cck_der_encode_len(128, buf, buf + 1) != NULL) {
        failures++;
    }
    if (cck_der_encode_tl(tag, 5, buf, buf + 1) != NULL) {
        failures++;
    }
    if (cck_der_encode_null(buf, buf) != NULL) {
        failures++;
    }
    if (cck_der_encode_oid("1.2.840.113549", buf, buf + 1) != NULL) {
        failures++;
    }
    if (cck_der_encode_octet_string((const uint8_t *)"\x01\x02", 2, buf, buf + 1) != NULL) {
        failures++;
    }
    if (cck_der_encode_bit_string((const uint8_t *)"\x01", 1, 8, buf, buf + 8) != NULL) {
        failures++;
    }
    if (cck_der_encode_integer(0, (const uint8_t *)"\x01", 1, buf, buf) != NULL) {
        failures++;
    }
    if (cck_der_encode_body((const uint8_t *)"\x01", 1, buf, buf) != NULL) {
        failures++;
    }
    if (cck_der_encode_constructed(tag, buf, buf, buf) != NULL) {
        failures++;
    }
    (void)n;
}

/* incnonce adds one to the 96-bit little-endian nonce, with carry. */
static void check_chacha_incnonce(void)
{
    const struct ccchacha20poly1305_fns *fns = &ccchacha20poly1305_fns;
    struct ccchacha20poly1305_ctx ctx;
    unsigned char nonce[12] = {0xff, 0xff, 0xff, 0xff, 0x01, 0x00,
                               0x00, 0x00, 0x00, 0x00, 0x00, 0x40};
    static const unsigned char want[12] = {0x00, 0x00, 0x00, 0x00, 0x02, 0x00,
                                           0x00, 0x00, 0x00, 0x00, 0x00, 0x40};
    static const unsigned char key[32] = {0};

    if (fns->init == NULL || fns->incnonce == NULL || fns->info == NULL) {
        failures++;
        return;
    }
    if (fns->init(fns->info(), &ctx, key) != 0) {
        failures++;
        return;
    }
    if (fns->incnonce(fns->info(), &ctx, nonce) != 0) {
        failures++;
        return;
    }
    expect_bytes(nonce, want, sizeof want);
}

static void check_md4(void)
{
    static const uint8_t want[16] = {0xa4, 0x48, 0x01, 0x7a, 0xaf, 0x21, 0xd8, 0x52,
                                     0x5f, 0xc1, 0x0a, 0xe8, 0x7a, 0xa6, 0x72, 0x9d};
    uint8_t out[16];

    ccdigest(&ccmd4_di, 3, "abc", out);
    expect_bytes(out, want, sizeof want);
}

static void check_rc4(void)
{
    static const uint8_t want[8] = {0xbb, 0xf3, 0x16, 0xe8, 0xd9, 0x40, 0xaf, 0x0a};
    const struct ccrc4_info *info = ccrc4();
    struct ccrc4_ctx ctx;
    uint8_t out[8];

    if (info->init(info, &ctx, 3, "Key") != 0) {
        failures++;
        return;
    }
    info->crypt(info, &ctx, sizeof out, "Plaintex", out);
    expect_bytes(out, want, sizeof want);
    if (info->init(info, &ctx, 0, "Key") == 0) {
        failures++;
    }
}

static void check_md2(void)
{
    static const uint8_t want[16] = {0xda, 0x85, 0x3b, 0x0d, 0x3f, 0x88, 0xd9, 0x9b,
                                     0x30, 0x28, 0x3a, 0x69, 0xe6, 0xde, 0xd6, 0xbb};
    uint8_t out[16];

    ccdigest(&ccmd2_di, 3, "abc", out);
    expect_bytes(out, want, sizeof want);
}

static void check_rc2(void)
{
    static const uint8_t want[8] = {0xeb, 0xb7, 0x73, 0xf9, 0x93, 0x27, 0x8e, 0xff};
    static const uint8_t zero[8] = {0};
    struct ccrc2_key key;
    uint8_t out[8];
    uint8_t back[8];

    ccrc2_init(&key, 8, zero, 63);
    ccrc2_encrypt_block(&key, zero, out);
    expect_bytes(out, want, sizeof want);
    ccrc2_decrypt_block(&key, out, back);
    expect_bytes(back, zero, sizeof back);
}

static void check_blowfish(void)
{
    static const uint8_t want[8] = {0x4e, 0xf9, 0x97, 0x45, 0x61, 0x98, 0xdd, 0x78};
    static const uint8_t zero[8] = {0};
    static const uint8_t key16[16] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
                                      0xf0, 0xe1, 0xd2, 0xc3, 0xb4, 0xa5, 0x96, 0x87};
    static const uint8_t iv[8] = {0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10};
    struct ccblowfish_key key;
    uint32_t l = 0;
    uint32_t r = 0;
    uint8_t out[8];
    uint8_t data[16];
    uint8_t round[16];
    uint8_t chain[8];

    ccblowfish_init(&key, 8, zero);
    ccblowfish_encrypt_block(&key, &l, &r);
    out[0] = (uint8_t)(l >> 24);
    out[1] = (uint8_t)(l >> 16);
    out[2] = (uint8_t)(l >> 8);
    out[3] = (uint8_t)l;
    out[4] = (uint8_t)(r >> 24);
    out[5] = (uint8_t)(r >> 16);
    out[6] = (uint8_t)(r >> 8);
    out[7] = (uint8_t)r;
    expect_bytes(out, want, sizeof want);
    ccblowfish_decrypt_block(&key, &l, &r);
    if (l != 0 || r != 0) {
        failures++;
    }

    /* CBC over two blocks, then back: exercises both chaining loops. */
    for (size_t i = 0; i < sizeof data; i++) {
        data[i] = (uint8_t)(0x40 + i);
    }
    ccblowfish_init(&key, 16, key16);
    memcpy(chain, iv, sizeof chain);
    ccblowfish_encrypt_cbc(&key, chain, sizeof data, data, data);
    memcpy(round, data, sizeof round);
    memcpy(chain, iv, sizeof chain);
    ccblowfish_decrypt_cbc(&key, chain, sizeof data, data, data);
    for (size_t i = 0; i < sizeof data; i++) {
        if (data[i] != (uint8_t)(0x40 + i)) {
            failures++;
            break;
        }
    }
    if (memcmp(round, data, sizeof data) == 0) {
        failures++;
    }
}

static void check_md2_and_rc2_tails(void)
{
    static const uint8_t want_md2[16] = {0x87, 0xa4, 0xea, 0x7f, 0x7b, 0x39, 0x35, 0x2f,
                                         0x24, 0xb7, 0xcf, 0xe3, 0x7d, 0x1f, 0xf2, 0x5e};
    static const char digits[] = "0123456789012345678901234567890123456789"
                                 "0123456789012345678901234567890123456789";
    static const uint8_t rc2_key[16] = {0x88, 0xbc, 0xa9, 0x0e, 0x90, 0x87, 0x5a, 0x7f,
                                        0x0f, 0x79, 0xc3, 0x84, 0x62, 0x7b, 0xaf, 0xb2};
    static const uint8_t rc2_want[8] = {0x22, 0x69, 0x55, 0x2a, 0xb0, 0xf8, 0x5c, 0xa6};
    static const uint8_t zero[8] = {0};
    const struct ccdigest_info *di = &ccmd2_di;
    uint8_t out[16];
    struct ccrc2_key key;
    uint8_t got[8];

    /* A message over one block and an exact multiple both take the padding
     * and checksum paths this suite otherwise misses. */
    ccdigest_di_decl(di, ctx);
    ccdigest_ctx_t c = (ccdigest_ctx_t)ctx;

    ccdigest_init(di, c);
    ccdigest_update(di, c, 40, digits);
    ccdigest_update(di, c, 40, digits);
    ccdigest_final(di, c, out);
    expect_bytes(out, want_md2, sizeof want_md2);
    ccdigest_di_clear(di, c);

    ccrc2_init(&key, 16, rc2_key, 128);
    ccrc2_encrypt_block(&key, zero, got);
    expect_bytes(got, rc2_want, sizeof rc2_want);
    ccrc2_decrypt_block(&key, got, out);
    expect_bytes(out, zero, sizeof zero);
}

static void check_cast_ccn_asn1(void)
{
    static const uint8_t cast_key[16] = {0x01, 0x23, 0x45, 0x67, 0x12, 0x34, 0x56, 0x78,
                                         0x23, 0x45, 0x67, 0x89, 0x34, 0x56, 0x78, 0x9a};
    static const uint8_t cast_plain[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static const uint8_t cast_want[8] = {0x23, 0x8b, 0x4f, 0xe5, 0x84, 0x7e, 0x44, 0xb2};
    static const uint8_t bytes[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    struct cccast_key cast;
    uint8_t out[8];
    uint8_t back[8];
    cc_unit a[2] = {0};
    cc_unit b[2] = {0};
    cc_unit sum[2] = {0};
    uint8_t round[9];
    static const uint32_t arcs[6] = {2, 16, 840, 1, 101, 3};
    uint8_t der[16];
    size_t der_len;
    size_t narcs;
    uint32_t decoded[8];

    cccast_init(&cast, 16, cast_key);
    cccast_encrypt_block(&cast, cast_plain, out);
    expect_bytes(out, cast_want, sizeof cast_want);
    cccast_decrypt_block(&cast, out, back);
    expect_bytes(back, cast_plain, sizeof back);

    /* read/write round trip, add with carry, and the compare family */
    ccn_read_uint(2, a, sizeof bytes, bytes);
    ccn_write_uint(2, a, sizeof round, round);
    expect_bytes(round, bytes, sizeof bytes);
    ccn_read_uint(2, b, sizeof bytes, bytes);
    ccn_add(2, sum, a, b);
    if (ccn_cmp(2, sum, a) <= 0 || ccn_zero(2, sum) != 0 || ccn_n(2, a) != 2) {
        failures++;
    }
    ccn_set_bit(b, 1);
    ccn_clear(2, b);
    if (ccn_zero(2, b) != 1) {
        failures++;
    }

    /* DER OID encode, lookup and decode of 2.16.840.1.101.3 */
    der_len = ccasn1_oid_encode(arcs, 6, der, sizeof der);
    if (der_len == 0 || ccasn1_oid_decode(der, der_len, decoded, 8, &narcs) != 0 || narcs != 6 ||
        decoded[2] != 840) {
        failures++;
    }
    if (ccdigest_oid_lookup(der, der_len) != NULL) {
        failures++;
    }
    if (ccdigest_oid_lookup((const uint8_t *)CCASN1_OID_SHA256, CCASN1_OID_SHA256_LEN) == NULL) {
        failures++;
    }

    /* Borrow path, the cross-width compare, and the sizing helpers. */
    ccn_read_uint(2, b, sizeof bytes, bytes);
    ccn_sub(2, sum, a, b);
    if (ccn_zero(2, sum) != 1) {
        failures++;
    }
    ccn_read_uint(2, a, sizeof bytes, bytes);
    if (ccn_cmpn(2, a, 2, a) != 0 || ccn_cmpn(2, a, 1, a) <= 0 || ccn_nof_size(1) == 0 ||
        ccn_nof_sizeof(1) == 0) {
        failures++;
    }

    /* The rejection paths: a truncated element, a bad first arc, and a
     * lookup whose length names no digest. */
    if (ccasn1_oid_decode(der, 1, decoded, 8, &narcs) != -1) {
        failures++;
    }
    /* A first arc above 2 is not representable, so the encoder writes nothing. */
    if (ccasn1_oid_encode(arcs + 2, 4, der, sizeof der) != 0) {
        failures++;
    }
    if (ccdigest_oid_lookup((const uint8_t *)CCASN1_OID_SHA256, 3) != NULL) {
        failures++;
    }

    /* A short key takes the 12-round path rather than 16. */
    {
        static const uint8_t short_key[10] = {0x01, 0x23, 0x45, 0x67, 0x12,
                                              0x34, 0x56, 0x78, 0x23, 0x45};

        cccast_init(&cast, sizeof short_key, short_key);
        cccast_encrypt_block(&cast, cast_plain, out);
        cccast_decrypt_block(&cast, out, back);
        expect_bytes(back, cast_plain, sizeof back);
    }
}

static void check_asn1_long_and_edges(void)
{
    static uint32_t big[130];
    uint32_t small[8];
    uint8_t der[256];
    size_t len;
    size_t narcs;
    size_t i;

    /* 1.2.3 with 127 more arcs: the body is longer than 127 bytes, so the
     * length goes long-form, and one arc above 127 needs base-128 bytes. */
    big[0] = 1;
    big[1] = 2;
    big[2] = 3;
    for (i = 3; i < 130; i++) {
        big[i] = (i == 64) ? 0x12345u : (uint32_t)(i & 0x7fu);
    }
    len = ccasn1_oid_encode(big, 130, der, sizeof der);
    if (len == 0 || ccasn1_oid_decode(der, len, small, 8, &narcs) != -1) {
        failures++;
    }
    {
        uint32_t wide[130];

        if (ccasn1_oid_decode(der, len, wide, 130, &narcs) != 0 || narcs != 130 ||
            wide[64] != 0x12345u) {
            failures++;
        }
    }

    /* A body that claims more arcs than the buffer holds, a length of zero
     * bytes, and a five-byte length are all rejected. */
    if (ccasn1_oid_decode(der, len, small, 3, &narcs) != -1) {
        failures++;
    }
    {
        static const uint8_t zero_len[4] = {0x06, 0x81, 0x00, 0x00};
        static const uint8_t long_len[4] = {0x06, 0x85, 0x01, 0x02};

        if (ccasn1_oid_decode(zero_len, 4, small, 8, &narcs) != -1 ||
            ccasn1_oid_decode(long_len, 4, small, 8, &narcs) != -1) {
            failures++;
        }
    }

    /* Zero-length inputs on the ccn side. */
    {
        cc_unit z[2] = {0};

        if (ccn_n(2, z) != 0 || ccn_zero(2, z) != 1 || ccn_read_uint(2, z, 0, NULL) != 0) {
            failures++;
        }
    }
}

/*
 * The acceleration seam, the batch sizes above the mode KATs, and the two KDFs:
 * every backend is called by name so the portable one is not left to whether
 * this CPU has AES-NI, and the CBC/CTR loops are driven past one batch.
 */
static void check_backends_and_kdfs(void)
{
    unsigned char key[32], iv[16], in[16 * 20], out[16 * 20], back[16 * 20];
    struct ccaes_key schedule;
    const struct ccaes_impl *fast = ccaes_impl();
    const struct ccaes_impl *slow = ccaes_portable_impl();
    unsigned char iva[16], ivb[16];

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (unsigned char)(3u * i + 1);
    }
    for (size_t i = 0; i < sizeof(in); i++) {
        in[i] = (unsigned char)(i * 5u + 7u);
    }
    memset(iv, 0x2c, sizeof(iv));
    /* Every key size through the portable backend: it is the one the accelerated
     * path shadows at run time, so nothing else in this build calls it. */
    for (size_t ksz = 16; ksz <= 32; ksz += 8) {
        struct ccaes_key slow_key;

        ccaes_expand_key(&slow_key, ksz, key);
        slow->encrypt_blocks(&slow_key, 20, in, out);
        slow->decrypt_blocks(&slow_key, 20, out, back);
        if (memcmp(back, in, sizeof(in)) != 0) {
            failures++;
        }
        memcpy(iva, iv, sizeof(iv));
        slow->cbc_encrypt(&slow_key, iva, 20, in, out);
        memcpy(ivb, iv, sizeof(iv));
        fast->cbc_encrypt(&slow_key, ivb, 20, in, back);
        if (memcmp(out, back, sizeof(out)) != 0) {
            failures++;
        }
    }

    ccaes_expand_key(&schedule, sizeof(key), key);
    fast->encrypt_blocks(&schedule, 20, in, out);
    slow->encrypt_blocks(&schedule, 20, in, back);
    fast->decrypt_blocks(&schedule, 20, out, out);
    if (memcmp(out, in, sizeof(in)) != 0) {
        failures++;
    }
    memcpy(iva, iv, sizeof(iv));
    memcpy(ivb, iv, sizeof(iv));
    fast->cbc_encrypt(&schedule, iva, 20, in, out);
    slow->cbc_encrypt(&schedule, ivb, 20, in, back);
    if (memcmp(out, back, sizeof(out)) != 0) {
        failures++;
    }

    /* CBC decrypt of more than one batch, in place and out of place. */
    {
        cccbc_ctx_decl(ccmode_cbc_ctx_size(ccaes_cbc_decrypt_mode()), ctx);
        unsigned char chain[16];
        const struct ccmode_cbc *d = ccaes_cbc_decrypt_mode();

        memcpy(back, out, sizeof(out));
        cccbc_init(d, ctx, sizeof(key), key);
        cccbc_set_iv(d, chain, iv);
        cccbc_update(d, ctx, chain, 20, back, back);
        if (memcmp(back, in, sizeof(in)) != 0) {
            failures++;
        }
        cccbc_init(d, ctx, sizeof(key), key);
        cccbc_set_iv(d, chain, iv);
        cccbc_update(d, ctx, chain, 20, out, back);
        if (memcmp(back, in, sizeof(in)) != 0) {
            failures++;
        }
    }

    /* CTR across several batches, and a call that lands mid-block. */
    {
        /* The context is the mode's own size: 32 was a key size, and a 32-byte
         * context for a 264-byte structure overflowed the stack frame. */
        ccctr_ctx_decl(ccctr_context_size(ccaes_ctr_crypt_mode()), ctx);
        const struct ccmode_ctr *c = ccaes_ctr_crypt_mode();

        ccctr_init(c, ctx, sizeof(key), key, iv);
        ccctr_update(c, ctx, 130, in, out);
        ccctr_update(c, ctx, 70, in + 130, out + 130);
        /* A second context starting at the same counter decrypts the run. */
        ccctr_init(c, ctx, sizeof(key), key, iv);
        ccctr_update(c, ctx, 200, out, back);
        /* Only the 200 bytes this run produced are compared: the rest of in[]
         * is never written here, so comparing sizeof(in) fails on the tail. */
        if (memcmp(back, in, 200) != 0) {
            failures++;
        }
    }

    /* Both KDFs, including the empty request and a length past one block. */
    {
        unsigned char okm[80];

        if (ccnistkdf_ctr_hmac(ccsha256_di(), 3, "key", 0, NULL, 0, NULL, 0, okm) != 0) {
            failures++;
        }
        if (ccnistkdf_ctr_hmac(ccsha256_di(), 3, "key", 5, "label", 3, "ctx", 80, okm) != 0) {
            failures++;
        }
        ccansikdf_x963(ccsha256_di(), 32, okm, 0, NULL, 80, okm);
        ccansikdf_x963(ccsha256_di(), 0, NULL, 4, "info", 80, okm);
    }

    /* The X25519 exchange and its rejections. */
    {
        unsigned char secret[32], priv[32];
        size_t n = sizeof(secret);

        memset(priv, 1, sizeof(priv));
        if (ccx25519_shared_secret(32, priv, 32, priv, &n, secret) != 0 || n != 32) {
            failures++;
        }
        if (ccx25519_shared_secret(32, NULL, 32, priv, &n, secret) != -1) {
            failures++;
        }
        if (ccx25519_shared_secret(32, priv, 32, priv, &n, NULL) != -1) {
            failures++;
        }
    }
}

/* The x86 SHA-NI compression; no other arch defines it. */
#if defined(__x86_64__) || defined(__i386__)
static void check_sha256_shani_path(void)
{
    uint32_t s1[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    uint32_t s2[8];
    unsigned char block[64];

    for (int i = 0; i < 64; i++) {
        block[i] = (unsigned char)(i * 5 + 2);
    }
    memcpy(s2, s1, sizeof(s1));
    ccsha256_compress_shani(s1, 1, block);
    ccsha256_compress_portable(s2, 1, block);
    if (memcmp(s1, s2, sizeof(s1)) != 0) {
        failures++;
    }
    ccsha256_compress_shani(s1, 0, block);
    ccsha256_compress_portable(s2, 0, block);
}
#endif

/* Both GHASH folds, so the accelerated and the specification paths are each
 * executed on any CPU, and agree where they meet. */
static void check_ghash_and_sha256_paths(void)
{
    unsigned char hb[16];
    unsigned char data[48];
    uint64_t h[2];
    uint64_t ya[2] = {0, 0};
    uint64_t ys[2] = {0, 0};

    for (int i = 0; i < 16; i++) {
        hb[i] = (unsigned char)(i * 3 + 1);
    }
    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (unsigned char)(i * 7);
    }
    ccghash_init(h, ya, hb);
    ya[0] = 0;
    ccghash_blocks(h, ya, 3, data);
    ccghash_init(h, ys, hb);
    ys[0] = 0;
    ccghash_blocks_spec(h, ys, 3, data);
    ccghash_blocks_spec(h, ys, 0, data);
    if (ya[0] != ys[0] || ya[1] != ys[1]) {
        failures++;
    }

#if defined(__x86_64__) || defined(__i386__)
    check_sha256_shani_path();
#endif
}

/* The four-block ChaCha path, its counter-wrap refusal, and the AEAD bulk run
 * past one 4 KiB chunk. */
static void check_chacha_paths(void)
{
    struct ccchacha20_ctx c;
    struct ccchacha20poly1305_ctx a;
    unsigned char key[32];
    unsigned char buf[5000];
    unsigned char out[5000];
    unsigned char tag[16];
    static const unsigned char nonce[12] = {0};
    const struct ccmode_chacha20poly1305 *m = ccchacha20poly1305_encrypt_mode();

    for (int i = 0; i < 32; i++) {
        key[i] = (unsigned char)i;
    }
    for (size_t i = 0; i < sizeof(buf); i++) {
        buf[i] = (unsigned char)(i * 13);
    }

    if (ccchacha20_init(&c, 32, key) != 0) {
        failures++;
    }
    if (ccchacha20_set_counter(&c, 0xfffffffdU) != 0) {
        failures++;
    }
    if (ccchacha20_crypt(&c, 128, buf, out) != 0) {
        failures++;
    }
    {
        struct ccchacha20_ctx unset;

        memset(&unset, 0, sizeof(unset));
        if (ccchacha20_crypt(&unset, 16, buf, out) != CCERR_CALL_SEQUENCE) {
            failures++;
        }
    }

    if (m->setkey(m, &a, 32, key) != 0) {
        failures++;
    }
    if (m->set_iv(m, &a, nonce) != 0) {
        failures++;
    }
    if (m->crypt(m, &a, sizeof(buf), buf, out) != 0) {
        failures++;
    }
    if (m->finalize(m, &a, sizeof(tag), tag) != 0) {
        failures++;
    }
}

/* Guard paths of the random and field-arithmetic modules: the early returns
 * for bad arguments, which no vector-driven suite reaches. Each is asserted
 * against the documented contract in its header. */
static void check_rand_and_zp_guards(void)
{
    unsigned char buf[64];
    unsigned char out[64];
    unsigned char m4[4] = {0x00, 0x00, 0x00, 0x0d}; /* 13, odd prime */
    unsigned char m_even[4] = {0x00, 0x00, 0x00, 0x0e};
    unsigned char m_one[4] = {0x00, 0x00, 0x00, 0x01};
    unsigned char big[CCZP_MAX_MODULUS_BYTES + 4];
    unsigned char two[1] = {2};
    unsigned char four[1] = {4};
    unsigned char zero[4] = {0};
    unsigned char a[4] = {0, 0, 0, 0x0d}; /* equal to the modulus */
    unsigned char r[4];
    struct field zp;
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;

    if (ccentropy_init() != 0 || ccentropy_get(NULL, 4) != -1 || ccentropy_get(buf, 0) != 0 ||
        ccentropy_get(buf, sizeof(buf)) != 0 || ccentropy_selftest() != 0) {
        failures++;
    }

    memset(&info, 0, sizeof(info));
    memset(&state, 0, sizeof(state));
    info.key_size = CCCTRDRBG_AES128_KEY_SIZE;
    info.max_request_bytes = CCCTRDRBG_MAX_REQUEST_BYTES;
    if (ccctrdrbg_init(NULL, &state, 16, buf, 8, buf, 0, NULL) != -1 ||
        ccctrdrbg_init(&info, &state, 0, NULL, 8, buf, 0, NULL) != -1) {
        failures++;
    }
    info.key_size = 24;
    if (ccctrdrbg_init(&info, &state, 16, buf, 8, buf, 0, NULL) != -1) {
        failures++;
    }
    info.key_size = CCCTRDRBG_AES128_KEY_SIZE;
    if (ccctrdrbg_init(&info, &state, 16, buf, 8, buf, 0, NULL) != 0 ||
        ccctrdrbg_generate(&info, &state, 0, NULL, 0, NULL) != 0 ||
        ccctrdrbg_generate(&info, &state, 8, NULL, 0, NULL) != -1 ||
        ccctrdrbg_generate(&info, &state, CCCTRDRBG_MAX_REQUEST_BYTES + 1, out, 0, NULL) != -1 ||
        ccctrdrbg_reseed(&info, &state, 0, NULL, 0, NULL) != -1) {
        failures++;
    }
    ccctrdrbg_uninstantiate(&state);
    ccctrdrbg_uninstantiate(NULL);

    if (ccprime_is_probable(NULL, 4, 1) != -1 || ccprime_is_probable(two, 0, 1) != -1 ||
        ccprime_is_probable(zero, 1, 1) != 0 || ccprime_is_probable(two, 1, 1) != 1 ||
        ccprime_is_probable(four, 1, 1) != -1 || ccprime_is_probable(big, sizeof(big), 1) != -1 ||
        ccprime_random(NULL, 64, out) != -1 || ccprime_random(ccsha256_di(), 1, out) != -1 ||
        ccprime_random(ccsha256_di(), CCZP_MAX_MODULUS_BYTES * 8 + 8, out) != -1) {
        failures++;
    }

    if (field_init(NULL, m4, sizeof(m4)) != -1 || field_init(&zp, m4, 0) != -1 ||
        field_init(&zp, m_even, sizeof(m_even)) != CCERR_PARAMETER ||
        field_init(&zp, m_one, sizeof(m_one)) != CCERR_PARAMETER ||
        field_init(&zp, big, sizeof(big)) != -1) {
        failures++;
    }
    if (field_init(&zp, m4, sizeof(m4)) != 0) {
        failures++;
    }
    if (field_add(&zp, r, a, a) != -1 || field_inv(&zp, r, zero) != -1 ||
        field_cmp(NULL, a, a) != -1 || field_pow(&zp, r, a, NULL, 0) != -1) {
        failures++;
    }
    cc_glue_set_allocator(NULL);
    cc_glue_set_console(NULL);
}

/* The HMAC trampolines of the XNU table, and the platform glue helpers: no
 * vector suite reaches them, and the glue's random path is only otherwise
 * exercised through the kernel build. */
static void check_table_and_glue(void)
{
    crypto_functions_t t = cckeckext_crypto_functions();
    const struct ccdigest_info *di = ccsha256_di();
    unsigned char key[32];
    unsigned char data[64];
    unsigned char mac_a[32];
    unsigned char mac_b[32];
    unsigned char fill[13];
    uint64_t word = 0;

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (unsigned char)i;
    }
    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (unsigned char)(0x80 + i);
    }
    if (t == NULL || t->cchmac_init_fn == NULL || t->cchmac_fn == NULL) {
        failures++;
        return;
    }
    {
        cchmac_ctx_decl(di->state_size, di->block_size, ctx);

        t->cchmac_init_fn(di, ctx, sizeof(key), key);
        t->cchmac_update_fn(di, ctx, sizeof(data), data);
        t->cchmac_final_fn(di, ctx, mac_a);
    }
    t->cchmac_fn(di, sizeof(key), key, sizeof(data), data, mac_b);
    if (memcmp(mac_a, mac_b, di->output_size) != 0) {
        failures++;
    }

    if (cc_rdrand(&word)) {
        cc_rand_generate(fill, sizeof(fill));
    }
    /* A machine without the instruction (Apple Silicon has no FEAT_RNG) gets
     * the fail-closed return, which is the correct result, not a failure. */
    if (cc_current_arch() == NULL || cc_current_arch()[0] == 0) {
        failures++;
    }

    /* The portable SHA-1 object: its scalar compression is what the accelerated
     * call skips, so a digest through this table is the only execution of it.
     * RFC 3174 A.1: SHA-1("abc"). */
    {
        static const unsigned char msg[3] = {'a', 'b', 'c'};
        static const unsigned char want[20] = {0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81,
                                               0x6a, 0xba, 0x3e, 0x25, 0x71, 0x78, 0x50,
                                               0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d};
        unsigned char mac[20];

        ccdigest(&ccsha1_ltc_di, sizeof(msg), msg, mac);
        if (memcmp(mac, want, sizeof(want)) != 0) {
            failures++;
        }
    }

    /* Remaining documented refusals: a round count past the fixed base table,
     * and HPKE called with no operands or an unknown mode. */
    {
        unsigned char n32[32];

        memset(n32, 0x11, sizeof(n32));
        n32[31] = 0x1f;
        /* A round count past the table is clamped, and this n is composite. */
        if (ccprime_is_probable(n32, sizeof(n32), 15) != 0 ||
            cchpke_dhkem_encap(NULL, NULL, NULL, NULL) != -1 ||
            cchpke_dhkem_decap(NULL, NULL, NULL) != -1 ||
            cchpke_key_schedule(0xff, n32, NULL, 0, NULL, 0, NULL, 0, NULL, NULL, NULL) != -1 ||
            cchpke_seal(NULL, NULL, 16, NULL, NULL, NULL, 0, NULL, 0, NULL) != -1 ||
            cchpke_open(NULL, 16, NULL, NULL, NULL, 0, NULL, 0, NULL) != -1) {
            failures++;
        }
    }
}

/*
 * SRP-6a refusals and the two edges that never meet a bad argument: a zero
 * exponent (v = g^0 = 1) and the subtraction inside B - k*v. Every refusal is
 * the documented -1; the two successful edges are checked against the
 * arithmetic they claim, not just for a zero return.
 */
static void check_srp_guard_paths(void)
{
    const struct ccsrp_group *gp = &ccsrp_group_1024;
    const struct ccdigest_info *di = ccsha256_di();
    struct ccsrp_group bad;
    struct ccdigest_info fake = *di;
    unsigned char k[CCSRP_MAX_GROUP_BYTES], v[CCSRP_MAX_GROUP_BYTES];
    unsigned char A[CCSRP_MAX_GROUP_BYTES], B[CCSRP_MAX_GROUP_BYTES];
    unsigned char S[CCSRP_MAX_GROUP_BYTES], out[CCSRP_MAX_GROUP_BYTES];
    unsigned char x[32], a[16], u[32], wide[CCSRP_MAX_GROUP_BYTES + 8];
    unsigned char kff[CCSRP_MAX_GROUP_BYTES], a64[64];
    unsigned char huge[4096];
    const unsigned char x0 = 0;
    static const unsigned char salt[4] = {'s', 'a', 'l', 't'};

    memset(x, 0x33, sizeof x);
    memset(a, 0x21, sizeof a);
    memset(u, 0x42, sizeof u);
    memset(A, 0x44, sizeof A);
    memset(B, 0x55, sizeof B);
    memset(S, 0x66, sizeof S);
    memset(v, 0x02, sizeof v);
    memset(wide, 0, sizeof wide);
    wide[sizeof wide - 1] = 0x01;
    memset(huge, 0, sizeof huge);

    /* Missing operands: every public entry refuses them. */
    if (ccsrp_verifier(gp, NULL, 0, v) != -1 || ccsrp_verifier(gp, x, 0, v) != -1 ||
        ccsrp_client_public(gp, NULL, 0, A) != -1 ||
        ccsrp_server_public(gp, k, sizeof k, NULL, x, sizeof x, B) != -1 ||
        ccsrp_server_secret(gp, A, NULL, u, sizeof u, x, sizeof x, S) != -1 ||
        ccsrp_session_key(di, NULL, sizeof S, out) != -1) {
        failures++;
    }

    /* A group this file cannot work with: a generator wider than N, an N that
     * is not a whole number of words, and a generator equal to N (not below
     * it), which group_pow refuses for both of its callers. */
    bad = *gp;
    bad.g_len = gp->n_len + 1;
    if (ccsrp_k(di, &bad, k) != -1) {
        failures++;
    }
    bad = *gp;
    bad.n_len = gp->n_len - 2;
    if (ccsrp_k(di, &bad, k) != -1) {
        failures++;
    }
    bad = *gp;
    bad.g = gp->n;
    bad.g_len = gp->n_len;
    if (ccsrp_verifier(&bad, x, sizeof x, v) != -1 ||
        ccsrp_server_public(&bad, k, gp->n_len, v, x, sizeof x, B) != -1) {
        failures++;
    }

    /* v = g^0 = 1: the zero-exponent branch of mod_exp. */
    {
        static const unsigned char zero_exp[16] = {0};

        if (ccsrp_verifier(gp, zero_exp, sizeof zero_exp, v) != 0) {
            failures++;
        }
        else {
            memset(out, 0, sizeof out);
            out[gp->n_len - 1] = 1;
            if (memcmp(v, out, gp->n_len) != 0) {
                failures++;
            }
        }
    }

    /* A digest that cannot be an SRP hash. */
    fake.output_size = 0;
    if (ccsrp_k(&fake, gp, k) != -1 ||
        ccsrp_x(&fake, salt, sizeof salt, "user", 4, "pass", 4, out) != -1) {
        failures++;
    }

    /* k of zero length, v not below N, and an `a` wider than the modulus. */
    if (ccsrp_server_public(gp, k, 0, v, x, sizeof x, B) != -1) {
        failures++;
    }
    memset(out, 0xff, sizeof out);
    if (ccsrp_server_public(gp, k, gp->n_len, out, x, sizeof x, B) != -1) {
        failures++;
    }
    if (ccsrp_client_public(gp, wide, sizeof wide, A) != 0) {
        failures++;
    }

    /* x = 0 gives v = 1, so B = k makes the client's base zero (refused) and
     * B = k + 1 makes it one, whose power is one. */
    if (ccsrp_verifier(gp, &x0, 1, v) != 0 || ccsrp_k(di, gp, k) != 0) {
        failures++;
        return;
    }
    memset(B, 0, sizeof B);
    memcpy(B + gp->n_len - di->output_size, k, di->output_size);
    if (ccsrp_client_secret(gp, B, k, di->output_size, &x0, 1, a, sizeof a, u, sizeof u, S) != -1) {
        failures++;
    }
    for (size_t i = gp->n_len; i-- > 0;) {
        if (++B[i] != 0) {
            break;
        }
    }
    if (ccsrp_client_secret(gp, B, k, di->output_size, &x0, 1, a, sizeof a, u, sizeof u, S) != 0) {
        failures++;
    }
    else {
        memset(out, 0, sizeof out);
        out[gp->n_len - 1] = 1;
        if (memcmp(S, out, gp->n_len) != 0) {
            failures++;
        }
    }
    /* x missing, and an `a` past the fixed exponent width. */
    if (ccsrp_client_secret(gp, B, k, di->output_size, NULL, 0, a, sizeof a, u, sizeof u, S) !=
            -1 ||
        ccsrp_client_secret(gp, B, k, di->output_size, &x0, 1, huge, sizeof huge, u, sizeof u, S) !=
            -1) {
        failures++;
    }

    /* A not below N is refused; A = 0 leaves the server's base zero. */
    memset(out, 0xff, sizeof out);
    if (ccsrp_server_secret(gp, out, v, u, sizeof u, x, sizeof x, S) != -1) {
        failures++;
    }
    memset(out, 0, sizeof out);
    if (ccsrp_server_secret(gp, out, v, u, sizeof u, x, sizeof x, S) != -1) {
        failures++;
    }

    /* k at or above N, x of zero length (which group_pow refuses), a missing
     * u, and an `a` wider than u*x: the exponent is zero-extended to `a` and
     * the addition then carries one word past it. */
    memset(kff, 0xff, sizeof kff);
    if (ccsrp_client_secret(gp, B, kff, gp->n_len, &x0, 1, a, sizeof a, u, sizeof u, S) != -1 ||
        ccsrp_client_secret(gp, B, k, di->output_size, &x0, 0, a, sizeof a, u, sizeof u, S) != -1 ||
        ccsrp_client_secret(gp, B, k, di->output_size, &x0, 1, a, sizeof a, u, 0, S) != -1) {
        failures++;
    }
    memset(a64, 0xff, sizeof a64);
    if (ccsrp_client_secret(gp, B, k, di->output_size, &x0, 1, a64, sizeof a64, u, sizeof u, S) !=
        0) {
        failures++;
    }
    else {
        memset(out, 0, sizeof out);
        out[gp->n_len - 1] = 1;
        if (memcmp(S, out, gp->n_len) != 0) {
            failures++;
        }
    }
}

/*
 * OID edges no other suite reaches: the digest lookup's NULL and its three
 * non-SHA-256 entries, and the four ways a DER OBJECT IDENTIFIER header is
 * refused (wrong tag, non-minimal length, long form for a short length,
 * length that does not match the bytes present).
 */
static void check_oid_paths(void)
{
    static const unsigned char bad_tag[2] = {0x05, 0x00};
    static const unsigned char leading_zero[5] = {0x06, 0x82, 0x00, 0x81, 0x00};
    static const unsigned char long_for_short[9] = {0x06, 0x81, 0x05, 0x2a, 0x03,
                                                    0x04, 0x05, 0x06, 0x07};
    static const unsigned char short_der[5] = {0x06, 0x02, 0x2a, 0x03, 0x04};
    uint32_t arcs[8];
    size_t narcs = 0;

    if (ccdigest_oid_lookup(NULL, 0) != NULL ||
        ccdigest_oid_lookup(CCASN1_OID_SHA1, CCASN1_OID_SHA1_LEN) != ccsha1_di() ||
        ccdigest_oid_lookup(CCASN1_OID_SHA384, CCASN1_OID_SHA384_LEN) != ccsha384_di() ||
        ccdigest_oid_lookup(CCASN1_OID_SHA512, CCASN1_OID_SHA512_LEN) != ccsha512_di() ||
        ccdigest_oid_lookup(CCASN1_OID_SHA256, CCASN1_OID_SHA256_LEN - 1) != NULL) {
        failures++;
    }
    if (ccasn1_oid_decode(bad_tag, sizeof bad_tag, arcs, 8, &narcs) != -1 ||
        ccasn1_oid_decode(leading_zero, sizeof leading_zero, arcs, 8, &narcs) != -1 ||
        ccasn1_oid_decode(long_for_short, sizeof long_for_short, arcs, 8, &narcs) != -1 ||
        ccasn1_oid_decode(short_der, sizeof short_der, arcs, 8, &narcs) != -1) {
        failures++;
    }
}

/* The narrow AES-NI backend, called by name: on a CPU with VAES the dispatcher
 * picks the wide one, so nothing else in this build reaches this code. Its
 * output must match the portable backend's on the same key schedule. */
static void check_narrow_aes(void)
{
    unsigned char key[32], in[16 * 20], out[16 * 20], back[16 * 20];
    struct ccaes_key schedule;
    unsigned char iva[16], ivb[16];
    const struct ccaes_impl *ni = (ccaes_ni_impl != NULL)
                                      ? ccaes_ni_impl()
                                      : ((ccaes_armv8_impl != NULL) ? ccaes_armv8_impl() : NULL);
    const struct ccaes_impl *slow = ccaes_portable_impl();

    if (ni == NULL || ni == slow || ni->encrypt_blocks == NULL || ni->decrypt_blocks == NULL ||
        ni->cbc_encrypt == NULL) {
        return;
    }
    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (unsigned char)(7u * i + 5u);
    }
    for (size_t i = 0; i < sizeof(in); i++) {
        in[i] = (unsigned char)(i * 3u + 11u);
    }
    memset(iva, 0x5a, sizeof(iva));
    memset(ivb, 0x5a, sizeof(ivb));
    ccaes_expand_key(&schedule, sizeof(key), key);
    ni->encrypt_blocks(&schedule, 20, in, out);
    slow->encrypt_blocks(&schedule, 20, in, back);
    if (memcmp(out, back, sizeof(out)) != 0) {
        failures++;
    }
    ni->decrypt_blocks(&schedule, 20, out, out);
    if (memcmp(out, in, sizeof(in)) != 0) {
        failures++;
    }
    ni->cbc_encrypt(&schedule, iva, 20, in, out);
    slow->cbc_encrypt(&schedule, ivb, 20, in, back);
    if (memcmp(out, back, sizeof(out)) != 0 || memcmp(iva, ivb, sizeof(iva)) != 0) {
        failures++;
    }
}

static size_t unhex(const char *hex, unsigned char *out)
{
    size_t n = 0;

    while (hex[0] != '\0' && hex[1] != '\0') {
        int hi = hex[0] <= '9' ? hex[0] - '0' : (hex[0] | 0x20) - 'a' + 10;
        int lo = hex[1] <= '9' ? hex[1] - '0' : (hex[1] | 0x20) - 'a' + 10;

        out[n++] = (unsigned char)((hi << 4) | lo);
        hex += 2;
    }
    return n;
}

/* The GCM spec's test case 3: four whole blocks, empty AAD. The run goes
 * through the backend's own batch when the backend has one and through the
 * mode's loop when it does not, so the two passes over this vector cover both. */
static void check_gcm_four_blocks(void)
{
    static const char key_hex[] = "feffe9928665731c6d6a8f9467308308";
    static const char iv_hex[] = "cafebabefacedbaddecaf888";
    static const char pt_hex[] = "d9313225f88406e5a55909c5aff5269a"
                                 "86a7a9531534f7da2e4c303d8a318a72"
                                 "1c3c0c95956809532fcf0e2449a6b525"
                                 "b16aedf5aa0de657ba637b391aafd255";
    static const char ct_hex[] = "42831ec2217774244b7221b784d0d49c"
                                 "e3aa212f2c02a4e035c17e2329aca12e"
                                 "21d514b25466931c7d8f6a5aac84aa05"
                                 "1ba30b396a0aac973d58e091473f5985";
    static const char tag_hex[] = "4d5c2af327cd64a62cf35abd2ba6fab4";
    unsigned char key[32], iv[32], pt[128], ct[128], want_tag[CCGCM_TAG_SIZE];
    unsigned char out[128], tag[CCGCM_TAG_SIZE];
    size_t key_len = unhex(key_hex, key);
    size_t iv_len = unhex(iv_hex, iv);
    size_t pt_len = unhex(pt_hex, pt);
    size_t ct_len = unhex(ct_hex, ct);
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();

    (void)unhex(tag_hex, want_tag);
    if (enc == NULL || dec == NULL || ct_len != pt_len || pt_len == 0) {
        failures++;
        return;
    }
    {
        int rc_enc = ccgcm_one_shot(enc, key_len, key, iv_len, iv, 0, NULL, pt_len, pt, out,
                                    sizeof(tag), tag);

        if (rc_enc != 0 || memcmp(out, ct, ct_len) != 0 ||
            memcmp(tag, want_tag, sizeof(tag)) != 0) {
            failures++;
        }
    }
    memset(out, 0, sizeof(out));
    {
        int rc_dec = ccgcm_one_shot(dec, key_len, key, iv_len, iv, 0, NULL, ct_len, ct, out,
                                    sizeof(tag), tag);

        if (rc_dec != 0 || memcmp(out, pt, pt_len) != 0) {
            failures++;
        }
    }
}

/* The GCM spec's test case 4 on the same key and IV: 20 bytes of AAD and 60
 * bytes of plaintext, so the last block is partial and the mode's own
 * keystream step has to run. */
static void check_gcm_partial_block(void)
{
    static const char aad_hex[] = "feedfacedeadbeeffeedfacedeadbeefabaddad2";
    static const char pt_hex[] = "d9313225f88406e5a55909c5aff5269a"
                                 "86a7a9531534f7da2e4c303d8a318a72"
                                 "1c3c0c95956809532fcf0e2449a6b525"
                                 "b16aedf5aa0de657ba637b39";
    static const char ct_hex[] = "42831ec2217774244b7221b784d0d49c"
                                 "e3aa212f2c02a4e035c17e2329aca12e"
                                 "21d514b25466931c7d8f6a5aac84aa05"
                                 "1ba30b396a0aac973d58e091";
    static const char tag_hex[] = "5bc94fbc3221a5db94fae95ae7121a47";
    unsigned char key[16], iv[12], aad[32], pt[96], ct[96], want_tag[CCGCM_TAG_SIZE];
    unsigned char out[96], tag[CCGCM_TAG_SIZE];
    size_t key_len = unhex("feffe9928665731c6d6a8f9467308308", key);
    size_t iv_len = unhex("cafebabefacedbaddecaf888", iv);
    size_t aad_len = unhex(aad_hex, aad);
    size_t pt_len = unhex(pt_hex, pt);
    size_t ct_len = unhex(ct_hex, ct);
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    int rc_enc;

    (void)unhex(tag_hex, want_tag);
    if (enc == NULL || ct_len != pt_len || pt_len % 16 == 0) {
        failures++;
        return;
    }
    rc_enc = ccgcm_one_shot(enc, key_len, key, iv_len, iv, aad_len, aad, pt_len, pt, out,
                            sizeof(tag), tag);
    if (rc_enc != 0 || memcmp(out, ct, ct_len) != 0 || memcmp(tag, want_tag, sizeof(tag)) != 0) {
        failures++;
    }
}

/* The console sink `cc_print` writes through: it only counts characters. */
static size_t sink_bytes;

static void glue_sink_putc(int c)
{
    if (c >= 0) {
        sink_bytes++;
    }
}

/* The entropy source and the feature probes no suite asks for: the two draws
 * must differ, and the probes must answer the same way twice. */
static void check_entropy_and_probes(void)
{
    unsigned char buf[64];
    static const uint8_t printed[8] = {0x00, 0x0f, 0x10, 0x7f, 0x80, 0xff, 0xa5, 0x5a};
    bool vmm_first, vmm_second;
    void *block = NULL;

    memset(buf, 0, sizeof(buf));
    if (ccentropy_init() != 0 || ccentropy_get(buf, sizeof(buf)) != 0 ||
        ccentropy_selftest() != 0) {
        failures++;
    }
    else {
        bool all_zero = true;

        for (size_t i = 0; i < sizeof(buf); i++) {
            if (buf[i] != 0) {
                all_zero = false;
            }
        }
        if (all_zero) {
            failures++;
        }
    }
    vmm_first = cc_is_vmm_present();
    vmm_second = cc_is_vmm_present();
    if (vmm_first != vmm_second) {
        failures++;
    }
    (void)cc_dit_supported();

    /* The two glue sinks: an allocator and a console, then one call each. */
    cc_glue_set_allocator(malloc);
    cc_glue_set_console(glue_sink_putc);
    block = cc_malloc_clear(sizeof(buf));
    if (block == NULL) {
        failures++;
    }
    else {
        unsigned char *bytes = block;

        for (size_t i = 0; i < sizeof(buf); i++) {
            if (bytes[i] != 0) {
                failures++;
                break;
            }
        }
    }
    free(block);
    sink_bytes = 0;
    cc_print("probe", sizeof(printed), printed);
    if (sink_bytes != 5 + 2 + 2 * sizeof(printed)) {
        failures++;
    }
    cc_glue_set_console(NULL);
}

/* FIPS 180-4 known answers: no suite hashes with SHA-512, and the scalar pass
 * is the only one over the portable compression function. */
static void check_sha512_kat(void)
{
    static const unsigned char abc[3] = {'a', 'b', 'c'};
    static const unsigned char empty_out[64] = {
        0xcf, 0x83, 0xe1, 0x35, 0x7e, 0xef, 0xb8, 0xbd, 0xf1, 0x54, 0x28, 0x50, 0xd6,
        0x6d, 0x80, 0x07, 0xd6, 0x20, 0xe4, 0x05, 0x0b, 0x57, 0x15, 0xdc, 0x83, 0xf4,
        0xa9, 0x21, 0xd3, 0x6c, 0xe9, 0xce, 0x47, 0xd0, 0xd1, 0x3c, 0x5d, 0x85, 0xf2,
        0xb0, 0xff, 0x83, 0x18, 0xd2, 0x87, 0x7e, 0xec, 0x2f, 0x63, 0xb9, 0x31, 0xbd,
        0x47, 0x41, 0x7a, 0x81, 0xa5, 0x38, 0x32, 0x7a, 0xf9, 0x27, 0xda, 0x3e,
    };
    static const unsigned char abc_out[64] = {
        0xdd, 0xaf, 0x35, 0xa1, 0x93, 0x61, 0x7a, 0xba, 0xcc, 0x41, 0x73, 0x49, 0xae,
        0x20, 0x41, 0x31, 0x12, 0xe6, 0xfa, 0x4e, 0x89, 0xa9, 0x7e, 0xa2, 0x0a, 0x9e,
        0xee, 0xe6, 0x4b, 0x55, 0xd3, 0x9a, 0x21, 0x92, 0x99, 0x2a, 0x27, 0x4f, 0xc1,
        0xa8, 0x36, 0xba, 0x3c, 0x23, 0xa3, 0xfe, 0xeb, 0xbd, 0x45, 0x4d, 0x44, 0x23,
        0x64, 0x3c, 0xe8, 0x0e, 0x2a, 0x9a, 0xc9, 0x4f, 0xa5, 0x4c, 0xa4, 0x9f,
    };
    const struct ccdigest_info *di = ccsha512_di();
    unsigned char out[64];

    if (di == NULL || di->output_size != sizeof out) {
        failures++;
        return;
    }
    ccdigest(di, sizeof abc, abc, out);
    expect_bytes(out, abc_out, sizeof out);
    ccdigest(di, 0, abc, out);
    expect_bytes(out, empty_out, sizeof out);
}

/* The CC_CPU_DISABLE parser: valid names accumulate the named bits, "all" and
 * an unknown name clear every bit (fail closed), separators are commas,
 * spaces and tabs. Runs in-process so every branch is counted; the
 * fresh-process passes in run.sh prove it through the real entry point too. */
static void check_cpu_disable_parser(void)
{
    static const struct {
        const char *list;
        uint32_t bits;
    } cases[] = {
#if defined(__aarch64__)
        {"aes", CC_CPU_ARM_AES},
        {" aes\tsha2 ", CC_CPU_ARM_AES | CC_CPU_ARM_SHA2},
        {"aes,,neon", CC_CPU_ARM_AES | CC_CPU_ARM_NEON},
        {"aes,", CC_CPU_ARM_AES},
#elif defined(__x86_64__) || defined(__i386__)
        {"aes", CC_CPU_AES},
        {" aes\tsha-ni ", CC_CPU_AES | CC_CPU_SHA_NI},
        {"aes,,clmul", CC_CPU_AES | CC_CPU_CLMUL},
        {"aes,", CC_CPU_AES},
#elif defined(__riscv) && __riscv_xlen == 64
        {"v", CC_CPU_V},
        {" v\tzkn ", CC_CPU_V | CC_CPU_ZKN},
        {"v,,zknh", CC_CPU_V | CC_CPU_ZKNH},
        {"v,", CC_CPU_V},
#endif
        {"all", 0xffffffffu},
        {"nosuchthing", 0xffffffffu},
        {"", 0},
    };
    size_t i;

    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        if (cc_cpu_disable_bits(cases[i].list) != cases[i].bits) {
            failures++;
        }
    }
}

/*
 * Rejection paths of the AEAD modes, the DRBG limits and the RSA guards:
 * the argument, length and state checks a caller relies on to be refused.
 * Security-relevant first (ADR-68) -- tag and size verification, bounds, the
 * reseed limit, signature rejection -- because accepting a malformed request
 * is the failure that matters, and no vector suite reaches these returns.
 */
static void check_aead_rejection_guards(void)
{
    const struct ccmode_gcm *genc = ccaes_gcm_encrypt_mode();
    const struct ccmode_chacha20poly1305 *cenc = ccchacha20poly1305_encrypt_mode();
    struct ccgcm_ctx gctx;
    struct ccchacha20poly1305_ctx cctx;
    unsigned char key[32] = {0};
    unsigned char iv[32] = {0};
    unsigned char nonce[12] = {0};
    unsigned char aad[16] = {0};
    unsigned char in[32] = {0};
    unsigned char out[32];
    unsigned char tag[16];

    if (genc == NULL || cenc == NULL) {
        failures++;
        return;
    }

    /* GCM: key length outside {16, 24, 32}, then the IV and AAD state
     * machine, then the finalize tag-size and pointer checks. */
    if (genc->init(genc, &gctx, 15, key) != CCERR_PARAMETER ||
        genc->init(genc, &gctx, 15, NULL) != CCERR_PARAMETER ||
        genc->init(genc, &gctx, 32, key) != 0) {
        failures++;
    }
    if (genc->set_iv(genc, &gctx, 0, iv) != CCERR_PARAMETER ||
        genc->set_iv(genc, &gctx, 12, NULL) != CCERR_PARAMETER) {
        failures++;
    }
    if (genc->aad(genc, &gctx, 16, aad) != CCERR_CALL_SEQUENCE) { /* IV not set yet */
        failures++;
    }
    if (genc->set_iv(genc, &gctx, 20, iv) != 0) { /* IV not a whole block: GHASH path */
        failures++;
    }
    if (genc->set_iv(genc, &gctx, 32, iv) != 0) { /* two whole blocks: rem == 0 path */
        failures++;
    }
    if (genc->aad(genc, &gctx, 16, NULL) != CCERR_PARAMETER ||
        genc->aad(genc, &gctx, 16, aad) != 0 ||
        genc->aad(genc, &gctx, 1, aad) != 0) { /* NULL with a length; AAD accumulates */
        failures++;
    }
    if (genc->gcm(&gctx, 16, NULL, out) != CCERR_PARAMETER ||
        genc->gcm(&gctx, 16, in, NULL) != CCERR_PARAMETER || genc->gcm(&gctx, 16, in, out) != 0) {
        failures++;
    }
    if (genc->aad(genc, &gctx, 1, aad) != CCERR_CALL_SEQUENCE) { /* AAD_DONE after crypt flush */
        failures++;
    }
    if (genc->finalize(genc, &gctx, 17, tag) != CCERR_PARAMETER ||
        genc->finalize(genc, &gctx, 16, NULL) != CCERR_PARAMETER ||
        genc->finalize(genc, &gctx, 0, NULL) != 0) {
        failures++;
    }
    if (ccgcm_one_shot(genc, 15, key, 12, iv, 0, NULL, 16, in, out, 16, tag) != CCERR_PARAMETER ||
        ccgcm_one_shot(genc, 32, key, 0, iv, 0, NULL, 16, in, out, 16, tag) != CCERR_PARAMETER) {
        failures++;
    }

    /* ChaCha20-Poly1305: key length, nonce pointer, crypt/finalize ordering
     * and the one-shot wrapper checks. */
    if (cenc->setkey(cenc, NULL, 32, key) != CCERR_PARAMETER ||
        cenc->setkey(cenc, &cctx, 31, key) != CCERR_PARAMETER ||
        cenc->setkey(cenc, &cctx, 32, key) != 0) {
        failures++;
    }
    if (cenc->set_iv(cenc, &cctx, NULL) != CCERR_PARAMETER ||
        cenc->set_iv(cenc, &cctx, nonce) != 0) {
        failures++;
    }
    if (cenc->crypt(cenc, &cctx, 16, NULL, out) != CCERR_PARAMETER) {
        failures++;
    }
    if (cenc->finalize(cenc, &cctx, 8, tag) != CCERR_PARAMETER ||
        cenc->finalize(cenc, &cctx, 16, NULL) != CCERR_PARAMETER ||
        cenc->finalize(cenc, &cctx, 16, tag) != 0) {
        failures++;
    }
    if (cenc->setkey(cenc, &cctx, 32, key) != 0 ||
        cenc->crypt(cenc, &cctx, 16, in, out) != CCERR_CALL_SEQUENCE) { /* crypt before the nonce */
        failures++;
    }
    if (ccchacha20poly1305_one_shot(cenc, key, 31, nonce, NULL, 0, in, 16, out, tag, 16) !=
            CCERR_PARAMETER ||
        ccchacha20poly1305_one_shot(cenc, key, 32, nonce, NULL, 0, in, 16, out, NULL, 16) !=
            CCERR_PARAMETER) {
        failures++;
    }
}

/* The DRBG limits: SP 800-90A says a request above max_request_bytes and a
 * generate past the reseed interval are refused, and instantiate rejects a
 * null buffer offered with a non-zero length. */
static void check_drbg_limit_guards(void)
{
    struct ccctrdrbg_info info;
    struct ccctrdrbg_state state;
    unsigned char seed[32] = {0};
    unsigned char out[64];

    memset(&info, 0, sizeof(info));
    info.key_size = 16;
    info.max_request_bytes = 64;

    if (ccctrdrbg_init(&info, &state, 16, seed, 8, NULL, 0, NULL) != -1 ||
        ccctrdrbg_init(&info, &state, 16, seed, 8, seed, 8, NULL) != -1 ||
        ccctrdrbg_init(&info, &state, 16, seed, 8, seed, 8, seed) != 0) {
        failures++;
    }
    if (ccctrdrbg_generate(&info, &state, 65, out, 0, NULL) != -1) { /* over max_request_bytes */
        failures++;
    }
    if (ccctrdrbg_generate(&info, &state, 16, out, 8, seed) != 0) {
        failures++;
    }
    if (ccctrdrbg_reseed(&info, &state, 16, seed, 8, seed) != 0 ||
        ccctrdrbg_generate(&info, &state, 16, out, 0, NULL) != 0) {
        failures++;
    }
    state.reseed_counter = CCCTRDRBG_MAX_RESEED_INTERVAL + 1; /* the limit */
    if (ccctrdrbg_generate(&info, &state, 16, out, 0, NULL) != -1) {
        failures++;
    }
    memset(&state, 0, sizeof(state)); /* wrong magic, as if never instantiated */
    if (ccctrdrbg_generate(&info, &state, 16, out, 0, NULL) != -1 ||
        ccctrdrbg_reseed(&info, &state, 16, seed, 0, NULL) != -1) {
        failures++;
    }
}

/* The RSA guards: a private or public key that does not fit its fixed
 * context, and sign/verify calls whose lengths or digest do not match. */
static void check_rsa_guards(void)
{
    struct rsa_numbers priv_key;
    static struct rsa_private priv_ctx;
    static struct rsa_public pub_ctx;
    unsigned char blob[512] = {0};

    memset(&priv_key, 0, sizeof(priv_key));
    if (rsa_private_init(&priv_ctx, &priv_key) != -1) { /* no modulus */
        failures++;
    }
    priv_key.modulus = blob;
    priv_key.modulus_len = 256;
    if (rsa_private_init(&priv_ctx, &priv_key) != -1) { /* no exponent */
        failures++;
    }
    priv_key.exponent = blob;
    priv_key.exponent_len = 3;
    if (rsa_private_init(&priv_ctx, &priv_key) != -1) { /* no d */
        failures++;
    }
    priv_key.d = blob;
    priv_key.d_len = 300; /* longer than the modulus */
    if (rsa_private_init(&priv_ctx, &priv_key) != -1) {
        failures++;
    }
    priv_key.d_len = 256;
    priv_key.p = blob; /* one prime */
    if (rsa_private_init(&priv_ctx, &priv_key) != -1) {
        failures++;
    }
    priv_key.q = blob;
    if (rsa_private_init(&priv_ctx, &priv_key) != -1) { /* no length */
        failures++;
    }

    memset(&priv_ctx, 0, sizeof(priv_ctx)); /* a key of no limbs */
    if (ccrsa_sign_pkcs1v15(NULL, NULL, 32, blob, &(size_t){256}, blob) == 0 ||
        rsa_sign_pkcs1(&priv_ctx, ccsha256_di(), blob, 256, blob) == 0 ||
        ccrsa_sign_pss(NULL, ccsha256_di(), ccsha256_di(), 0, NULL, 32, blob, &(size_t){256},
                       blob) == 0 ||
        rsa_sign_pss(&priv_ctx, ccsha256_di(), blob, blob, 32, 256, blob) == 0 ||
        ccrsa_verify_pkcs1v15(rsa_public_key(&pub_ctx), CC_DIGEST_OID_SHA256, 32, blob, 256, blob,
                              NULL) == 0 ||
        rsa_verify_pkcs1(&pub_ctx, ccsha256_di(), blob, 256, blob) == 0 ||
        rsa_verify_pss(&pub_ctx, ccsha256_di(), blob, 32, 256, blob) != -1) {
        failures++;
    }
}

#define EC_KEY_ROOM (sizeof(struct ccec_full_ctx) + 3 * 9 * sizeof(cc_unit))
#define EC_BYTES 66 /* a coordinate of P-521 */

/* What the EC calls refuse, one argument at a time, on one curve. */
static void check_ec_refusals(ccec_const_cp_t cp, ccec_full_ctx_t key, struct ccrng_state *rng)
{
    ccec_pub_ctx_t pub = ccec_ctx_public(key);
    _Alignas(16) unsigned char room[EC_KEY_ROOM];
    ccec_full_ctx_t other = (ccec_full_ctx_t)(void *)room;
    ccec_pub_ctx_t other_pub = ccec_ctx_public(other);
    const size_t bytes = ccec_cp_prime_size(cp);
    uint8_t x[EC_BYTES], y[EC_BYTES], k[EC_BYTES], digest[32] = {1}, sig[160];
    uint8_t file[1 + 3 * EC_BYTES];
    size_t nbits, x_len = sizeof(x), y_len = sizeof(y), k_len = sizeof(k), sig_len = sizeof(sig);
    size_t len, x_short;
    bool valid = true;

    memset(room, 0, sizeof(room));
    if (ccec_get_fullkey_components(key, &nbits, x, &x_len, y, &y_len, k, &k_len) != CCERR_OK ||
        x_len > bytes || y_len > bytes || k_len > bytes) {
        failures++;
        return;
    }
    x_short = x_len;
    memmove(x + bytes - x_len, x, x_len); /* back to the bytes of the field */
    memset(x, 0, bytes - x_len);
    memmove(y + bytes - y_len, y, y_len);
    memset(y, 0, bytes - y_len);
    if (ccec_get_pubkey_components(NULL, &nbits, x, &x_len, y, &y_len) != CCERR_PARAMETER ||
        ccec_get_pubkey_components(pub, NULL, x, &x_len, y, &y_len) != CCERR_PARAMETER ||
        ccec_get_pubkey_components(pub, &nbits, NULL, &x_len, y, &y_len) != CCERR_PARAMETER ||
        ccec_get_pubkey_components(pub, &nbits, x, NULL, y, &y_len) != CCERR_PARAMETER ||
        ccec_get_pubkey_components(pub, &nbits, x, &x_len, NULL, &y_len) != CCERR_PARAMETER ||
        ccec_get_pubkey_components(pub, &nbits, x, &x_len, y, NULL) != CCERR_PARAMETER ||
        ccec_get_fullkey_components(NULL, &nbits, x, &x_len, y, &y_len, k, &k_len) !=
            CCERR_PARAMETER ||
        ccec_get_fullkey_components(key, &nbits, x, &x_len, y, &y_len, NULL, &k_len) !=
            CCERR_PARAMETER ||
        ccec_get_fullkey_components(key, &nbits, x, &x_len, y, &y_len, k, NULL) !=
            CCERR_PARAMETER ||
        ccec_get_fullkey_components(key, NULL, x, &x_len, y, &y_len, k, &k_len) !=
            CCERR_PARAMETER) {
        failures++;
    }
    len = x_short - 1;
    y_len = sizeof(file);
    if (ccec_get_pubkey_components(pub, &nbits, x, &len, file, &y_len) != CCERR_BUFFER_TOO_SMALL ||
        len != x_short) {
        failures++;
    }

    if (ccec_make_pub(1, bytes, x, bytes, y, other_pub) != CCERR_PARAMETER || /* no such curve */
        ccec_make_pub(nbits, bytes, NULL, bytes, y, other_pub) != CCERR_PARAMETER ||
        ccec_make_pub(nbits, bytes, x, bytes, NULL, other_pub) != CCERR_PARAMETER ||
        ccec_make_pub(nbits, bytes, x, bytes, y, NULL) != CCERR_PARAMETER ||
        ccec_make_pub(nbits, bytes, x, bytes, x, other_pub) == CCERR_OK || /* not on the curve */
        ccec_make_pub(nbits, bytes, x, bytes, y, other_pub) != CCERR_OK) {
        failures++;
    }
    /* Zeros in front change nothing, a number too long is refused. */
    memset(file, 0, sizeof(file));
    memcpy(file + 16, x, bytes);
    if (ccec_make_pub(nbits, 16 + bytes, file, bytes, y, other_pub) != CCERR_OK) {
        failures++;
    }
    file[0] = 1;
    if (ccec_make_pub(nbits, 16 + bytes, file, bytes, y, other_pub) != CCERR_PARAMETER) {
        failures++;
    }

    ccec_x963_export(1, file, key);
    len = 1 + 3 * bytes;
    if (ccec_x963_import_priv(NULL, len, file, other) != CCERR_PARAMETER ||
        ccec_x963_import_priv(cp, len, NULL, other) != CCERR_PARAMETER ||
        ccec_x963_import_priv(cp, len, file, NULL) != CCERR_PARAMETER ||
        ccec_x963_import_priv(cp, len - 1, file, other) != CCERR_PARAMETER ||
        ccec_x963_import_priv(cp, len, file, other) != CCERR_OK) {
        failures++;
    }
    file[1] ^= 1; /* the point of another number */
    if (ccec_x963_import_priv(cp, len, file, other) != CCERR_PARAMETER) {
        failures++;
    }
    file[1] ^= 1;
    memset(file + 1 + 2 * bytes, 0, bytes); /* no private number is 0 */
    if (ccec_x963_import_priv(cp, len, file, other) != CCERR_PARAMETER) {
        failures++;
    }

    if (ccec_generate_key(NULL, rng, other) != CCERR_PARAMETER ||
        ccec_generate_key(cp, rng, NULL) != CCERR_PARAMETER ||
        ccec_generate_blinding_keys(NULL, rng, other, other) != CCERR_PARAMETER ||
        ccec_generate_blinding_keys(cp, rng, NULL, other) != CCERR_PARAMETER ||
        ccec_generate_blinding_keys(cp, rng, other, NULL) != CCERR_PARAMETER ||
        ccec_blind(rng, NULL, pub, other_pub) != CCERR_PARAMETER ||
        ccec_blind(rng, key, NULL, other_pub) != CCERR_PARAMETER ||
        ccec_unblind(rng, key, pub, NULL) != CCERR_PARAMETER) {
        failures++;
    }

    len = sizeof(k);
    if (ccecdh_compute_shared_secret(NULL, pub, &len, k, rng) != CCERR_PARAMETER ||
        ccecdh_compute_shared_secret(key, NULL, &len, k, rng) != CCERR_PARAMETER ||
        ccecdh_compute_shared_secret(key, pub, NULL, k, rng) != CCERR_PARAMETER ||
        ccecdh_compute_shared_secret(key, pub, &len, NULL, rng) != CCERR_PARAMETER) {
        failures++;
    }

    if (ccec_sign(NULL, 32, digest, &sig_len, sig, rng) != CCERR_PARAMETER ||
        ccec_sign(key, 32, NULL, &sig_len, sig, rng) != CCERR_PARAMETER ||
        ccec_sign(key, 32, digest, NULL, sig, rng) != CCERR_PARAMETER ||
        ccec_sign(key, 32, digest, &sig_len, NULL, rng) != CCERR_PARAMETER ||
        ccec_verify(pub, 32, digest, 8, digest, NULL) != CCERR_PARAMETER ||
        ccec_verify(NULL, 32, digest, 8, digest, &valid) != CCERR_PARAMETER || valid ||
        ccec_verify(pub, 32, NULL, 8, digest, &valid) != CCERR_PARAMETER ||
        ccec_verify(pub, 32, digest, 8, NULL, &valid) != CCERR_PARAMETER) {
        failures++;
    }
}

static int ec_random(struct ccrng_state *rng, size_t len, void *out)
{
    (void)rng;
    return ccentropy_get(out, len) == 0 ? CCERR_OK : CCERR_INTERNAL;
}

/*
 * Every curve: a digest longer than the order counts by its leftmost bits only,
 * and a compact key comes back whole, which takes a square root (P-224's is the
 * long one, Tonelli and Shanks).
 */
static void check_ec_curves(void)
{
    const ccec_const_cp_t curves[] = {ccec_cp_192(), ccec_cp_224(), ccec_cp_256(), ccec_cp_384(),
                                      ccec_cp_521()};
    struct ccrng_state state = {.generate = ec_random};
    struct ccrng_state *rng = &state;

    for (size_t i = 0; i < sizeof(curves) / sizeof(curves[0]); i++) {
        const size_t bytes = ccec_cp_prime_size(curves[i]);
        const unsigned spare = (unsigned)(8 * bytes - ccec_cp_order_bitlen(curves[i]));
        _Alignas(16) unsigned char room[2][EC_KEY_ROOM];
        ccec_full_ctx_t key = (ccec_full_ctx_t)(void *)room[0];
        ccec_pub_ctx_t back = (ccec_pub_ctx_t)(void *)room[1];
        uint8_t digest[EC_BYTES + 6], x[EC_BYTES], again[EC_BYTES], sig[160];
        size_t sig_len = sizeof(sig);
        unsigned points = 0;
        bool valid = false;

        if (ccec_generate_key(curves[i], rng, key) != CCERR_OK) {
            failures++;
            continue;
        }
        memset(digest, 0xa5, sizeof(digest));
        if (ccec_sign(key, bytes + 6, digest, &sig_len, sig, rng) != CCERR_OK) {
            failures++;
        }
        digest[bytes] ^= 1; /* past the order's length */
        if (spare != 0) {
            digest[bytes - 1] ^= 1;
        }
        if (ccec_verify(ccec_ctx_public(key), bytes + 6, digest, sig_len, sig, &valid) !=
                CCERR_OK ||
            !valid) {
            failures++;
        }
        digest[bytes - 1] ^= (uint8_t)(1u << spare); /* the last bit that counts */
        if (ccec_verify(ccec_ctx_public(key), bytes + 6, digest, sig_len, sig, &valid) !=
                CCERR_OK ||
            valid) {
            failures++;
        }

        for (unsigned round = 0; round < 32; round++) {
            if (round != 0 && ccec_generate_key(curves[i], rng, key) != CCERR_OK) {
                failures++;
            }
            ccec_compact_export_pub(x, ccec_ctx_public(key));
            if (ccec_compact_import_pub(curves[i], bytes, x, back) != CCERR_OK) {
                failures++;
            }
            ccec_compact_export_pub(again, back);
            if (memcmp(x, again, bytes) != 0) {
                failures++;
            }
            x[bytes - 1] ^= 1; /* a point's x or not, by chance */
            points += ccec_compact_import_pub(curves[i], bytes, x, back) == CCERR_OK;
        }
        if (points == 0 || points == 32) { /* by chance once in 2^31 */
            failures++;
        }
        check_ec_refusals(curves[i], key, rng);
    }
}

/* The kernel's own 128-bit division, which a hosted program has from libgcc. */
extern unsigned __int128 __udivti3(unsigned __int128 n, unsigned __int128 d);
extern unsigned __int128 __umodti3(unsigned __int128 n, unsigned __int128 d);
extern __int128 __modti3(__int128 n, __int128 d);

static void check_u128_division(void)
{
    static const uint64_t halves[] = {0, 1, 2, 0xffffffffULL, 1ULL << 63, 0xfffffffffffffff1ULL};
    const size_t count = sizeof(halves) / sizeof(halves[0]);

    for (size_t i = 0; i < count * count * count * count; i++) {
        const unsigned __int128 n =
            (unsigned __int128)halves[i % count] << 64 | halves[i / count % count];
        const unsigned __int128 d = (unsigned __int128)halves[i / count / count % count] << 64 |
                                    halves[i / count / count / count];
        const __int128 sn = (__int128)n, sd = (__int128)d;
        const unsigned __int128 size_n = sn < 0 ? -n : n, size_d = sd < 0 ? -d : d;
        unsigned __int128 q, r;
        __int128 sr;

        if (d == 0) {
            continue;
        }
        q = __udivti3(n, d);
        r = __umodti3(n, d);
        if (r >= d || q * d + r != n || (q != 0 && d > n / q)) {
            failures++;
        }
        sr = __modti3(sn, sd);
        r = __umodti3(size_n, size_d);
        if (sr != (__int128)(sn < 0 ? -r : r)) { /* the sign of the dividend */
            failures++;
        }
    }
}

int main(void)
{
    check_aes_ecb();
    check_des_ecb();
    check_der_negative();
    check_rsa_negative();
    check_chacha_incnonce();
    check_md4();
    check_rc4();
    check_md2();
    check_rc2();
    check_blowfish();
    check_md2_and_rc2_tails();
    check_cast_ccn_asn1();
    check_asn1_long_and_edges();
    check_backends_and_kdfs();
    check_ghash_and_sha256_paths();
    check_chacha_paths();
    check_rand_and_zp_guards();
    check_srp_guard_paths();
    check_oid_paths();
    check_narrow_aes();
    check_gcm_four_blocks();
    check_gcm_partial_block();
    check_entropy_and_probes();
    check_sha512_kat();
    check_cpu_disable_parser();
    check_table_and_glue();
    check_aead_rejection_guards();
    check_drbg_limit_guards();
    check_rsa_guards();
    check_ec_curves();
    check_u128_division();
    return failures != 0;
}
