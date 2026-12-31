/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * dudect-style timing measurements for the libcc_kext modules that
 * Docs/design/LIBCC_KEXT-CONSTANT-TIME.md flags as variable-time.
 *
 * Each module runs one call per sample, alternating at random between two
 * fixed input classes (class 0: fixed key/bytes, class 1: a key or byte
 * stream drawn from a pool of random ones).  Every measurement is a pair of
 * lfence+rdtscp reads around the call, so the classes interleave and slow
 * drift on the machine hits both equally.  Welch's t-test then compares the
 * two class means, and a second pass compares them inside time-ordered
 * quantile buckets ("max t", as dudect does).
 *
 * The numbers are indicative: this is a shared VM, and a t-test detects
 * data-dependent timing, it does not prove that a function is constant time.
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <corecrypto/ccaes.h>
#include <corecrypto/cccmac.h>
#include <corecrypto/ccder_decode_eckey.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccdh_gp.h>
#include <corecrypto/ccec_priv.h>
#include <corecrypto/cch2c.h>
#include <corecrypto/cck_der.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccpad.h>
#include <corecrypto/ccrand.h>
#include <corecrypto/ccrsa_priv.h>
#include <corecrypto/ccsha.h>
#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsrp.h>

#include "../libcc_kext_pad_openssl/rejected.h"
#include "../libcc_kext_rsa/keys.h"
#include "../libcc_kext_rsa_openssl/keys.h"

/* Calls per input class in one module's measurement. */
#define SAMPLES_PER_CLASS 100000u
/* Modular exponentiation (RSA and SRP) is milliseconds per call, so those
   entry points get fewer samples; the test still needs 500 per class to keep
   99% of them after the crop. */
#define SLOW_SAMPLES_PER_CLASS 1000u
/* Untimed calls before the measured run, to warm caches and branch state. */
#define WARMUP_SAMPLES 2000u
#define MAX_SAMPLES (2u * SAMPLES_PER_CLASS)
/* Random keys/byte streams kept for the "random" class of each module. */
#define POOL_SIZE 1024u
/* Time-ordered buckets used for the max-t statistic. */
#define TIME_BUCKETS 20u
/* Percentage of the slowest measurements discarded as external interference. */
#define CROP_PERCENT 1u
/* dudect's usual threshold; a shared VM can false-positive near it. */
#define T_LEAK 10.0

#define AES_KEY_SIZE 16u
#define AES_KEY_MAX 32u
#define AES_KEY_SIZES 3u
#define DER_BUF_SIZE 64u

struct sample {
    uint64_t cycles;
    uint8_t cls;
};

static struct sample samples[MAX_SAMPLES];
static uint64_t ordered[MAX_SAMPLES];
static uint8_t classes[MAX_SAMPLES];

static volatile unsigned char sink;

static int passed;
static int failed;
static int leak_count;

/* ------------------------------------------------------------------ */
/* helpers                                                             */

static uint64_t xs64(uint64_t *s)
{
    uint64_t x = *s;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *s = x;
    return x;
}

static uint64_t rnd_state = 0x243f6a8885a308d3ull;

static uint64_t rnd64(void)
{
    return xs64(&rnd_state);
}

static unsigned hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return (unsigned)(c - '0');
    }
    return (unsigned)((c | 0x20) - 'a') + 10u;
}

static void from_hex(const char *hex, uint8_t *out, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        out[i] = (uint8_t)((hex_nibble(hex[2 * i]) << 4) | hex_nibble(hex[2 * i + 1]));
    }
}

static void check(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

/* Serialises the two clock reads around the call under test. */
static uint64_t now_cycles(void)
{
#if defined(__x86_64__) || defined(__i386__)
    uint32_t lo, hi, aux;

    __asm__ __volatile__("lfence\n\trdtscp" : "=a"(lo), "=d"(hi), "=c"(aux) : : "memory");
    (void)aux;
    return ((uint64_t)hi << 32) | (uint64_t)lo;
#else
    uint64_t ticks;

    __asm__ __volatile__("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks) : : "memory");
    return ticks;
#endif
}

static void setup_classes(size_t per_class)
{
    size_t i, n = 2u * per_class;

    for (i = 0; i < per_class; i++) {
        classes[i] = 0;
        classes[per_class + i] = 1;
    }
    for (i = n; i > 1; i--) {
        size_t j = (size_t)(rnd64() % (uint64_t)i);
        uint8_t tmp = classes[i - 1];

        classes[i - 1] = classes[j];
        classes[j] = tmp;
    }
}

/* ------------------------------------------------------------------ */
/* input pools                                                         */

static const size_t aes_sizes[AES_KEY_SIZES] = {16u, 24u, 32u};
static uint8_t aes_raw_all[AES_KEY_SIZES][POOL_SIZE][AES_KEY_MAX];
static struct ccaes_key aes_keys_all[AES_KEY_SIZES][POOL_SIZE];
static struct ccaes_key aes_fixed_all[AES_KEY_SIZES];
static uint8_t aes_pt[AES_KEY_SIZE];
static uint8_t aes_in[AES_KEY_SIZE];
static uint8_t aes_out[AES_KEY_SIZE];
static uint8_t aes_dec_out[AES_KEY_SIZE];

static struct ccdes_key des_fixed;
static uint8_t des_pt[8];
static uint8_t des_out[8];

static struct ccdes_key des3_fixed;

static uint8_t cmac_raw[POOL_SIZE][AES_KEY_SIZE];
static uint8_t cmac_fixed[AES_KEY_SIZE];
static uint8_t cmac_tag[16];

static struct ccpad_cts3_ctx cts_pool[POOL_SIZE];
static struct ccpad_cts3_ctx cts_fixed;
static const struct ccmode_cbc *cts_mode;
static uint8_t cts_in[48];
static uint8_t cts_in_pool[POOL_SIZE][48];
static uint8_t cts_out[48];

static uint64_t bound_pool[POOL_SIZE];

static uint8_t der_pool[POOL_SIZE][DER_BUF_SIZE];
static size_t der_pool_len[POOL_SIZE];
static uint8_t der_fixed[DER_BUF_SIZE];
static size_t der_fixed_len;

static uint8_t des_in[8];

static struct rsa_private rsa_crt;
static struct rsa_private rsa_direct;
static uint8_t rsa_digest[32];
static uint8_t rsa_sig[CCRSA_MAX_MODULUS_BYTES];

static const struct ccsrp_group *srp_gp;
static uint8_t srp_k[20];
static uint8_t srp_x_fixed[20];
static uint8_t srp_a_fixed[32];
static uint8_t srp_b_fixed[32];
static uint8_t srp_v[CCSRP_MAX_GROUP_BYTES];
static uint8_t srp_A[CCSRP_MAX_GROUP_BYTES];
static uint8_t srp_B[CCSRP_MAX_GROUP_BYTES];
static uint8_t srp_u[20];
static uint8_t srp_x_in[20];
static uint8_t srp_a_in[32];
static uint8_t srp_b_in[32];
static uint8_t srp_out[CCSRP_MAX_GROUP_BYTES];

/* RFC 5054 Appendix B, the published 1024-bit SRP-6a handshake. */
static const char *const rfc_srp_s = "beb25379d1a8581eb5a727673a2441ee";
static const char *const rfc_srp_k = "7556aa045aef2cdd07abaf0f665c3e818913186f";
static const char *const rfc_srp_x = "94b7555aabe9127cc58ccf4993db6cf84d16c124";
static const char *const rfc_srp_v =
    "7e273de8696ffc4f4e337d05b4b375beb0dde1569e8fa00a9886d8129bada1f18"
    "22223ca1a605b530e379ba4729fdc59f"
    "105b4787e5186f5c671085a1447b52a48cf1970b4fb6f8400bbf4cebfbb168152"
    "e08ab5ea53d15c1aff87b2b9da6e04e"
    "058ad51cc72bfc9033b564e26480d78e955a5e29e7ab245db2be315e2099afb";
static const char *const rfc_srp_a =
    "60975527035cf2ad1989806f0407210bc81edc04e2762a56afd529ddda2d4393";
static const char *const rfc_srp_b =
    "e487cb59d31ac550471e81f00f6928e01dda08e974a004f49e61f5d105284d20";
static const char *const rfc_srp_A =
    "61d5e490f6f1b79547b0704c436f523dd0e560f0c64115bb72557ec44352e8903"
    "211c04692272d8b2d1a5358a2cf1b6e"
    "0bfcf99f921530ec8e39356179eae45e42ba92aeaced825171e1e8b9af6d9c03e"
    "1327f44be087ef06530e69f66615261"
    "eef54073ca11cf5858f0edfdfe15efeab349ef5d76988a3672fac47b0769447b";
static const char *const rfc_srp_B =
    "bd0c61512c692c0cb6d041fa01bb152d4916a1e77af46ae105393011baf38964d"
    "c46a0670dd125b95a981652236f99d9"
    "b681cbf87837ec996c6da04453728610d0c6ddb58b318885d7d82c7f8deb75ce7"
    "bd4fbaa37089e6f9c6059f388838e7a"
    "00030b331eb76840910440b1b27aaeaeeb4012b7d7665238a8e3fb004b117b58";
static const char *const rfc_srp_u = "ce38b9593487da98554ed47d70a7ae5f462ef019";
static const char *const rfc_srp_S =
    "b0dc82babcf30674ae450c0287745e7990a3381f63b387aaf271a10d233861e35"
    "9b48220f7c4693c9ae12b0a6f67809f"
    "0876e2d013800d6c41bb59b6d5979b5c00a172b4a2a5903a0bdcaf8a709585eb2"
    "afafa8f3499b200210dcc1f10eb3394"
    "3cd67fc88a2f39a4be5bec4ec0a3212dc346d7e474b29ede8a469ffeca686e5a";

/* The 2048-bit RSA key and PKCS#1 v1.5 signature vector from
   Tests/host/libcc_kext_rsa_sign, made with OpenSSL. */
static const char *const rsa_modulus_hex =
    "c30e99ba56d3a4d335da1e4628f0115690f01a1ab8d1ac1c1f5c6e45c5745753"
    "be544bd2b3fcbdb4850082765956bb484828aabb64f2aa0eddba2e9b18053717"
    "d4e94163b20ad0eed7f44a442c5e440c697217aed1bfff0c2bce6cbd37c11622"
    "e313aa94dcd27c92679cca00a5451f138c37a6c4ea934e7cd6360887f973e1af"
    "597ba6cbce23d5310987533d8105485c0c49e257f0856b1c6c53533c99a9e887"
    "1d7f845299ba9b627f1f3bafe4d623894c619f434a8b454a4a04d802ee6ce422"
    "e768508c4eac40ff2b1eee6c75b972779eaad253854f7f8b78f57e6b187a5259"
    "b8fba9204c544b2e02a5036910e3a65f4f2a46b1b7062f249d285f734861dbef";
static const char *const rsa_exponent_hex = "010001";
static const char *const rsa_d_hex =
    "340a582f63ecf183bc51665457a5bd2a785ee6c80c593c6f005afbbcb7b2937d"
    "ef40b43e11f13377cf2854a658ad9027f7c089d497593acfde8e46d2f034abff"
    "3ab9c4cd617a0b463ded9a46d8038a6a3953cc47c304537a9ed1632794917a63"
    "726c13cdc5a08ec5ccc90307eb1026fb632491e4e5a4c982faefcd94e193ee39"
    "10005071b1e1c69ab09ee705b75c73be083e9aa91871e5f21ee83d4df9ba49ca"
    "288fed1467e125ec01d63be1ca9ab78ebab8651b1d50e16f9409e2d03152ea5b"
    "a82bdbe004a6ed2e61c3e1c8589ea2724547a88937dbc453978ae21407421b8a"
    "242d6c3b3e403e036e2804aaa45855d4cb6a731b02536ea9458515ede7cf9981";
static const char *const rsa_p_hex =
    "e5e6fa0f77bd3100bedb58709ec33bd39c98d2965e49398d4a103a99525c3f5f"
    "5f3ab9b4281dbb165812940a40f4eba0b664debc27a2b669c42408a35787d1c0"
    "69ffdba988457ab89f6b5bda923f9230bc5a8457fb43abed8cd0475a39e10b3c"
    "dd022fc502789fec2657cd71f6be01ac4779ae652e9332489b98c82b5ffef641";
static const char *const rsa_q_hex =
    "d933030f4291e9d462d5eac61d2fa1006065a1c304e78c2c3877a79eae453fca"
    "8c1f23c74b0a3bcd5d2c939e1b8501991c1ce091e073d3fdb5dd6e1c7cb703f8"
    "3005ac196c2f06087b97a4d6b22a41b7063e797430e1ca0d0ceb7d9f6cd991e5"
    "5be2bebb2a889b24666f1b8b01ae9bc42f9193cfe306feb920d7ffd550c5262f";
static const char *const rsa_digest_hex =
    "36f4bf079ffbe7db89c8ac963ab7111b2ea65c7156e6280075c9076719edd64d";
static const char *const rsa_sig_hex =
    "7fbdd68b7cf7831fd7a79a07762500d1456dba7c4b344a22e7098dfd483ef272"
    "c11825d213b90040d890c7dbb9f6aea5436623ebac6126bc6215aa117dabb538"
    "bec6faaa01f969c8a9234643b8ae295e1afb5ee98a74ee51e484bb81dbaf7c50"
    "657f78ef3edf1798962a146b65f2e6e5e4678fa1102ed8fff608841d27db4329"
    "b91d117b3605929f3ffcf7f83dedf7416a13382e23fdbaa667a5c72b6da1f8eb"
    "ed7d12a8a453fe0cde8d3b97a77d8360eae20db0e338d310939cf9066cc6e15b"
    "f7092300b8801cdb5091f132fc78785fec540cfca6180424e2ba406b89b67db7"
    "b99404c2dc5dcf9326532104a332c523864dcd11266833048eab80d5f7d3c04f";

/*
 * Builds a short DER SEQUENCE { INTEGER, OCTET STRING, BIT STRING }.  Class 0
 * is a fixed encoding; class 1 varies the lengths and the contents, so the
 * decoder walks a different number of bytes and a different value range.
 */
static size_t der_build(uint8_t *out, unsigned cls, size_t idx)
{
    uint8_t body[DER_BUF_SIZE];
    size_t n = 0;
    size_t l1, l2, l3, i;

    (void)idx;
    /* Both classes build the same shape, so only the byte values differ; the
       lengths of a DER are public structure, not the secret being measured. */
    l1 = 8;
    l2 = 16;
    l3 = 8;

    body[n++] = 0x02;
    body[n++] = (uint8_t)l1;
    for (i = 0; i < l1; i++) {
        body[n++] = cls == 0 ? (uint8_t)(0x01u + i) : (uint8_t)(1u + rnd64() % 0x7fu);
    }
    body[n++] = 0x04;
    body[n++] = (uint8_t)l2;
    for (i = 0; i < l2; i++) {
        body[n++] = cls == 0 ? (uint8_t)(0xa0u + i) : (uint8_t)rnd64();
    }
    body[n++] = 0x03;
    body[n++] = (uint8_t)(l3 + 1u);
    body[n++] = 0x00;
    for (i = 0; i < l3; i++) {
        body[n++] = cls == 0 ? (uint8_t)(0x10u + i) : (uint8_t)rnd64();
    }

    out[0] = 0x30;
    out[1] = (uint8_t)n;
    memcpy(out + 2, body, n);
    return n + 2u;
}

/* The AES entry points are measured once per key size; the op under test reads
   this selector, which is set before the measurement and never during it. */
static size_t aes_cur;

static void init_pools(void)
{
    static const char *des_key_hex = "133457799BBCDFF1";
    static const char *des3_key_hex = "0123456789ABCDEF23456789ABCDEF01456789ABCDEF0123";
    uint8_t raw[24];
    uint8_t iv[CCAES_BLOCK_SIZE];
    size_t i, j, k, s;

    from_hex("00112233445566778899aabbccddeeff", aes_pt, AES_KEY_SIZE);
    for (s = 0; s < AES_KEY_SIZES; s++) {
        size_t len = aes_sizes[s];

        for (i = 0; i < POOL_SIZE; i++) {
            if (i == 0) {
                for (k = 0; k < len; k++) {
                    aes_raw_all[s][i][k] = (uint8_t)(s * 0x40u + k);
                }
            }
            else {
                for (k = 0; k < len; k++) {
                    aes_raw_all[s][i][k] = (uint8_t)rnd64();
                }
            }
            ccaes_expand_key(&aes_keys_all[s][i], len, aes_raw_all[s][i]);
        }
        ccaes_expand_key(&aes_fixed_all[s], len, aes_raw_all[s][0]);
    }

    from_hex(des_key_hex, raw, 8);
    ccdes_init(&des_fixed, 8, raw);
    from_hex("0123456789ABCDEF", des_pt, 8);
    from_hex(des3_key_hex, raw, 24);
    ccdes_init(&des3_fixed, 24, raw);

    memcpy(cmac_fixed, aes_raw_all[0][0], AES_KEY_SIZE);
    memcpy(cmac_raw[0], aes_raw_all[0][0], AES_KEY_SIZE);
    for (i = 1; i < POOL_SIZE; i++) {
        for (j = 0; j < AES_KEY_SIZE; j++) {
            cmac_raw[i][j] = (uint8_t)rnd64();
        }
    }

    cts_mode = ccaes_cbc_encrypt_mode();
    memset(iv, 0, sizeof iv);
    (void)ccpad_cts3_init(cts_mode, &cts_fixed, AES_KEY_SIZE, aes_raw_all[0][0], iv);
    for (i = 0; i < POOL_SIZE; i++) {
        if (i != 0) {
            for (j = 0; j < CCAES_BLOCK_SIZE; j++) {
                iv[j] = (uint8_t)rnd64();
            }
        }
        (void)ccpad_cts3_init(cts_mode, &cts_pool[i], AES_KEY_SIZE, aes_raw_all[0][i], iv);
    }
    for (i = 0; i < sizeof cts_in; i++) {
        cts_in[i] = (uint8_t)(0xc0u + i);
    }
    for (j = 0; j < POOL_SIZE; j++) {
        for (i = 0; i < sizeof cts_in_pool[0]; i++) {
            cts_in_pool[j][i] = (uint8_t)rnd64();
        }
    }
    for (i = 0; i < POOL_SIZE; i++) {
        /* Wide bounds so the rejection loop and bit width both vary. */
        bound_pool[i] = 2u + rnd64() % 0xfffffffeull;
    }
    der_fixed_len = der_build(der_fixed, 0, 0);
    for (i = 0; i < POOL_SIZE; i++) {
        der_pool_len[i] = der_build(der_pool[i], 1, i);
    }
}

static void init_slow_pools(void)
{
    const struct ccdigest_info *di = &ccsha1_ltc_di;
    uint8_t modulus[256], exponent[3], d[256];
    uint8_t p[128], q[128];
    struct rsa_numbers key;
    size_t i;

    from_hex(rsa_modulus_hex, modulus, sizeof modulus);
    from_hex(rsa_exponent_hex, exponent, sizeof exponent);
    from_hex(rsa_d_hex, d, sizeof d);
    from_hex(rsa_p_hex, p, sizeof p);
    from_hex(rsa_q_hex, q, sizeof q);
    memset(&key, 0, sizeof key);
    key.modulus = modulus;
    key.modulus_len = sizeof modulus;
    key.exponent = exponent;
    key.exponent_len = sizeof exponent;
    key.d = d;
    key.d_len = sizeof d;
    key.p = p;
    key.p_len = sizeof p;
    key.q = q;
    key.q_len = sizeof q;
    (void)rsa_private_init(&rsa_crt, &key);
    key.p = key.q = NULL;
    key.p_len = key.q_len = 0;
    (void)rsa_private_init(&rsa_direct, &key);

    srp_gp = &ccsrp_group_1024;
    for (i = 0; i < sizeof srp_x_fixed; i++) {
        srp_x_fixed[i] = (uint8_t)(0x10u + i);
    }
    for (i = 0; i < sizeof srp_a_fixed; i++) {
        srp_a_fixed[i] = (uint8_t)(0x40u + i);
    }
    for (i = 0; i < sizeof srp_b_fixed; i++) {
        srp_b_fixed[i] = (uint8_t)(0x80u + i);
    }
    (void)ccsrp_k(di, srp_gp, srp_k);
    (void)ccsrp_verifier(srp_gp, srp_x_fixed, sizeof srp_x_fixed, srp_v);
    (void)ccsrp_client_public(srp_gp, srp_a_fixed, sizeof srp_a_fixed, srp_A);
    (void)ccsrp_server_public(srp_gp, srp_k, sizeof srp_k, srp_v, srp_b_fixed, sizeof srp_b_fixed,
                              srp_B);
    (void)ccsrp_u(di, srp_A, srp_B, srp_gp->n_len, srp_u);
}

/* ------------------------------------------------------------------ */
/* operations under test: one call per sample                           */

static void op_aes_expand_key(unsigned cls, size_t idx)
{
    struct ccaes_key key;
    size_t s = aes_cur;
    const uint8_t *raw = cls == 0 ? aes_raw_all[s][0] : aes_raw_all[s][idx % POOL_SIZE];

    ccaes_expand_key(&key, aes_sizes[s], raw);
    sink ^= (unsigned char)key.rk[0];
}

/* The block is written into one fixed buffer with the same instructions for
   both classes; only the value differs, so no cache-locality difference is
   measured instead of the cipher. */
static void fill_bytes(uint8_t *b, size_t n, uint64_t v)
{
    size_t i;

    for (i = 0; i < n; i++) {
        v ^= v >> 30;
        v *= 0xbf58476d1ce4e5b9ull;
        v ^= v >> 27;
        b[i] = (uint8_t)v;
    }
}

static void fill_block(uint8_t b[16], uint64_t v)
{
    fill_bytes(b, 16, v);
}

static void op_aes_encrypt_block(unsigned cls, size_t idx)
{
    size_t s = aes_cur;

    fill_block(aes_in, cls == 0 ? 0x0011223344556677ull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    ccaes_encrypt_block(&aes_fixed_all[s], aes_in, aes_out);
    sink ^= aes_out[0];
}

static void op_aes_decrypt_block(unsigned cls, size_t idx)
{
    size_t s = aes_cur;

    fill_block(aes_in, cls == 0 ? 0x0011223344556677ull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    ccaes_decrypt_block(&aes_fixed_all[s], aes_in, aes_dec_out);
    sink ^= aes_dec_out[0];
}

/* The expanded key stays at one address and only the data block varies.  An
   earlier version picked the key schedule out of a pool for class 1, which
   measured the pool's cache distance rather than the cipher. */
static void op_des_ecb_encrypt(unsigned cls, size_t idx)
{
    fill_bytes(des_in, sizeof des_in,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    ccdes_ecb_encrypt(&des_fixed, des_in, des_out);
    sink ^= des_out[0];
}

static void op_des3_ecb_encrypt(unsigned cls, size_t idx)
{
    fill_bytes(des_in, sizeof des_in,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    ccdes3_ecb_encrypt(&des3_fixed, des_in, des_out);
    sink ^= des_out[7];
}

static void op_des_expand_key(unsigned cls, size_t idx)
{
    struct ccdes_key key;
    uint8_t raw[8];

    fill_bytes(raw, sizeof raw,
               cls == 0 ? 0x133457799bbcdff1ull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    ccdes_init(&key, 8, raw);
    sink ^= (unsigned char)key.subkeys[0];
}

static void op_des3_expand_key(unsigned cls, size_t idx)
{
    struct ccdes_key key;
    uint8_t raw[24];

    fill_bytes(raw, sizeof raw,
               cls == 0 ? 0x133457799bbcdff1ull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    ccdes_init(&key, 24, raw);
    sink ^= (unsigned char)key.subkeys3[0][0];
}

static void op_rsa_sign_crt(unsigned cls, size_t idx)
{
    fill_bytes(rsa_digest, sizeof rsa_digest,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    if (rsa_sign_pkcs1(&rsa_crt, ccsha256_di(), rsa_digest, 256, rsa_sig) == 0) {
        sink ^= rsa_sig[0];
    }
}

static void op_rsa_sign_direct(unsigned cls, size_t idx)
{
    fill_bytes(rsa_digest, sizeof rsa_digest,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    if (rsa_sign_pkcs1(&rsa_direct, ccsha256_di(), rsa_digest, 256, rsa_sig) == 0) {
        sink ^= rsa_sig[0];
    }
}

static void op_srp_verifier(unsigned cls, size_t idx)
{
    fill_bytes(srp_x_in, sizeof srp_x_in,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    if (ccsrp_verifier(srp_gp, srp_x_in, sizeof srp_x_in, srp_out) == 0) {
        sink ^= srp_out[0];
    }
}

static void op_srp_client_public(unsigned cls, size_t idx)
{
    fill_bytes(srp_a_in, sizeof srp_a_in,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    if (ccsrp_client_public(srp_gp, srp_a_in, sizeof srp_a_in, srp_out) == 0) {
        sink ^= srp_out[0];
    }
}

static void op_srp_server_public(unsigned cls, size_t idx)
{
    fill_bytes(srp_b_in, sizeof srp_b_in,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    if (ccsrp_server_public(srp_gp, srp_k, sizeof srp_k, srp_v, srp_b_in, sizeof srp_b_in,
                            srp_out) == 0) {
        sink ^= srp_out[0];
    }
}

static void op_srp_client_secret(unsigned cls, size_t idx)
{
    uint64_t v = cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull;

    fill_bytes(srp_a_in, sizeof srp_a_in, v);
    fill_bytes(srp_x_in, sizeof srp_x_in, v ^ 0x5555555555555555ull);
    if (ccsrp_client_secret(srp_gp, srp_B, srp_k, sizeof srp_k, srp_x_in, sizeof srp_x_in, srp_a_in,
                            sizeof srp_a_in, srp_u, sizeof srp_u, srp_out) == 0) {
        sink ^= srp_out[0];
    }
}

static void op_srp_server_secret(unsigned cls, size_t idx)
{
    fill_bytes(srp_b_in, sizeof srp_b_in,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    if (ccsrp_server_secret(srp_gp, srp_A, srp_v, srp_u, sizeof srp_u, srp_b_in, sizeof srp_b_in,
                            srp_out) == 0) {
        sink ^= srp_out[0];
    }
}

static void op_cccmac_one_shot(unsigned cls, size_t idx)
{
    const uint8_t *key = cls == 0 ? cmac_fixed : cmac_raw[idx % POOL_SIZE];

    (void)cccmac_one_shot(AES_KEY_SIZE, key, 0, NULL, cmac_tag);
    sink ^= cmac_tag[0];
}

static void op_ccpad_cts3_encrypt(unsigned cls, size_t idx)
{
    const uint8_t *in = cls == 0 ? cts_in : cts_in_pool[idx % POOL_SIZE];

    (void)cckpad_cts3_encrypt(cts_mode, (void *)&cts_fixed, sizeof cts_in, in, sizeof cts_out,
                              cts_out);
    sink ^= cts_out[0];
}

struct ct_rng {
    struct ccrng_state base;
    uint64_t s;
};

static int ct_rng_generate(struct ccrng_state *rng, size_t out_len, void *out)
{
    struct ct_rng *r = (struct ct_rng *)(void *)rng;
    uint8_t *p = out;
    size_t i;

    for (i = 0; i < out_len; i++) {
        p[i] = (uint8_t)(xs64(&r->s) & 0xffu);
    }
    return 0;
}

static struct ct_rng rng;

/* Keys whose private number is fixed in class 0 and random in class 1. */
#define EC_SIZES 5u
static const size_t ec_bits[EC_SIZES] = {192, 224, 256, 384, 521};
static size_t ec_cur;
static uint8_t ec_scalar[66];

static ccec_const_cp_t ec_key(unsigned cls, size_t idx, ccec_full_ctx_t key)
{
    ccec_const_cp_t cp = ccec_get_cp(ec_bits[ec_cur]);
    const size_t bytes = ccec_cp_prime_size(cp);

    fill_bytes(ec_scalar, sizeof ec_scalar,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    /* Under every order, whatever the bytes are. */
    ec_scalar[0] = 0;
    ec_scalar[1] &= 0x7f;
    ccec_ctx_init(cp, ccec_ctx_public(key));
    if (ccn_read_uint(ccec_cp_n(cp), ccec_ctx_k(key), bytes, ec_scalar) != 0) {
        failed++;
    }
    return cp;
}

static uint8_t ec_public[EC_SIZES][1 + 2 * 66];
static uint8_t ec_out[200];

static void op_ec_sign(unsigned cls, size_t idx)
{
    static const uint8_t digest[32] = "one digest for both classes";
    size_t len = sizeof ec_out;
    ccec_full_ctx_decl_cp(ccec_cp_521(), key);

    (void)ec_key(cls, idx, key);
    if (ccec_sign(key, sizeof digest, digest, &len, ec_out, &rng.base) == 0) {
        sink ^= ec_out[len - 1];
    }
}

static void op_ec_secret(unsigned cls, size_t idx)
{
    size_t len = sizeof ec_out;
    ccec_const_cp_t cp;
    ccec_full_ctx_decl_cp(ccec_cp_521(), key);
    ccec_pub_ctx_decl_cp(ccec_cp_521(), other);

    cp = ec_key(cls, idx, key);
    if (ccec_x963_import_pub(cp, 1 + 2 * ccec_cp_prime_size(cp), ec_public[ec_cur], other) == 0 &&
        ccecdh_compute_shared_secret(key, other, &len, ec_out, &rng.base) == 0) {
        sink ^= ec_out[0];
    }
}

static const struct cch2c_info *const h2c_infos[EC_SIZES] = {
    NULL,
    NULL,
    &cch2c_p256_sha256_sswu_ro_info,
    &cch2c_p384_sha384_sswu_ro_info,
    &cch2c_p521_sha512_sswu_ro_info,
};

static void op_h2c(unsigned cls, size_t idx)
{
    ccec_pub_ctx_decl_cp(ccec_cp_521(), key);

    fill_bytes(ec_scalar, 32,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    if (cch2c(h2c_infos[ec_cur], 3, "tag", 32, ec_scalar, key) == 0) {
        sink ^= (uint8_t)ccec_ctx_x(key)[0];
    }
}

static void op_dh_secret(unsigned cls, size_t idx)
{
    ccdh_const_gp_t gp = ccdh_gp_rfc3526group05();
    static const uint8_t four = 4;
    uint8_t secret[192], bytes[32];
    size_t len = sizeof secret;
    ccdh_full_ctx_decl_gp(gp, key);
    ccdh_pub_ctx_decl_gp(gp, other);

    fill_bytes(bytes, sizeof bytes,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    if (ccdh_import_pub(gp, 1, &four, ccdh_ctx_public(key)) == 0 &&
        ccdh_import_pub(gp, 1, &four, other) == 0 &&
        ccn_read_uint(ccdh_gp_n(gp), ccdh_ctx_x(key), sizeof bytes, bytes) == 0 &&
        ccdh_compute_shared_secret(key, other, &len, secret, &rng.base) == 0) {
        sink ^= secret[0];
    }
}

/* Both sides of a key agreement get the same secret, and a signature is good. */
static void guard_public_key(void)
{
    int ok = 1;

    for (ec_cur = 0; ec_cur < EC_SIZES; ec_cur++) {
        ccec_const_cp_t cp = ccec_get_cp(ec_bits[ec_cur]);
        uint8_t file[1 + 3 * 66], ours[66], theirs[66];
        const uint8_t digest[32] = "one digest for both classes";
        size_t len = sizeof ours;
        bool valid = false;
        ccec_full_ctx_decl_cp(ccec_cp_521(), other);
        ccec_full_ctx_decl_cp(ccec_cp_521(), key);

        ok &= ccec_generate_key(cp, ccrng(NULL), other) == 0;
        ccec_x963_export(0, ec_public[ec_cur], other);
        /* The number of class 0 with the point that belongs to it. */
        (void)ec_key(0, 0, key);
        ok &= ccec_generate_key(cp, ccrng(NULL), key) == 0;
        ccec_x963_export(1, file, key);
        ok &= ccec_x963_import_priv(cp, 1 + 3 * ccec_cp_prime_size(cp), file, key) == 0;
        ok &= ccecdh_compute_shared_secret(key, ccec_ctx_public(other), &len, ours, NULL) == 0;
        ok &= ccecdh_compute_shared_secret(other, ccec_ctx_public(key), &len, theirs, NULL) == 0;
        ok &= memcmp(ours, theirs, len) == 0;
        len = sizeof ec_out;
        ok &= ccec_sign(key, sizeof digest, digest, &len, ec_out, ccrng(NULL)) == 0;
        ok &= ccec_verify(ccec_ctx_public(key), sizeof digest, digest, len, ec_out, &valid) == 0;
        ok &= valid;
    }
    check(ok, "ECDH and ECDSA on all five curves agree with themselves");
}

/* What a decryption has found has to stay unknown, or who may ask often enough
   reads messages with it (Bleichenbacher, Manger). The two classes are blocks
   that are refused, or answered, for different reasons. */
#define PAD_K 256u
#define PAD_N (PAD_K / sizeof(cc_unit))
enum { PAD_PKCS1, PAD_OAEP, PAD_SAFE, PAD_KINDS };
static cc_unit pad_blocks[PAD_KINDS][2][PAD_N];
static cc_unit pad_room[8 * PAD_N + 64];
static ccrsa_full_ctx_t pad_key = (ccrsa_full_ctx_t)pad_room;
static uint8_t pad_out[PAD_K];

/* A long key, whose size is not a whole number of limbs or bytes. */
#define LONG_N ((4097u + 63u) / 64u)
static cc_unit long_room[8 * LONG_N + 64];
static ccrsa_full_ctx_t long_key = (ccrsa_full_ctx_t)long_room;

static void op_pkcs1_decode(unsigned cls, size_t idx)
{
    size_t len = PAD_K;

    (void)idx;
    sink ^= (uint8_t)ccrsa_eme_pkcs1v15_decode(&len, pad_out, PAD_K, pad_blocks[PAD_PKCS1][cls]);
}

static void op_oaep_decode(unsigned cls, size_t idx)
{
    size_t len = PAD_K;

    (void)idx;
    sink ^=
        (uint8_t)ccrsa_oaep_decode(ccsha256_di(), &len, pad_out, PAD_K, pad_blocks[PAD_OAEP][cls]);
}

static void op_pkcs1_decode_safe(unsigned cls, size_t idx)
{
    size_t len = PAD_K;

    (void)idx;
    sink ^= (uint8_t)ccrsa_eme_pkcs1v15_decode_safe(pad_key, &len, pad_out, PAD_K,
                                                    pad_blocks[PAD_SAFE][cls]);
}

static void op_rsa_private_long(unsigned cls, size_t idx)
{
    cc_unit x[LONG_N];

    fill_bytes((uint8_t *)x, sizeof x,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    x[LONG_N - 1] = 0;
    if (ccrsa_priv_crypt(long_key, x, x) == 0) {
        sink ^= (uint8_t)x[0];
    }
}

/* The scalar of ec_key in a file of SEC 1 without the point, which is made. */
static void op_ec_import(unsigned cls, size_t idx)
{
    ccec_const_cp_t cp = ccec_cp_256();
    uint8_t file[39] = {0x30, 37, 2, 1, 1, 4, 32};
    ccec_full_ctx_decl_cp(cp, key);

    fill_bytes(file + 7, 32,
               cls == 0 ? 0x0123456789abcdefull : (uint64_t)idx * 0x9e3779b97f4a7c15ull);
    file[7] = 0;
    if (ccec_der_import_priv(cp, sizeof file, file, key) == 0) {
        sink ^= (uint8_t)ccec_ctx_x(key)[0];
    }
}

static uint8_t session_block[2 + 1 + 64 + 1 + 48];
static size_t session_len;

/* Refused either way, since the block is for the key of neither class. */
static void op_rfc6637_unwrap(unsigned cls, size_t idx)
{
    uint8_t algorithm = 0;
    size_t len = sizeof ec_out;
    ccec_full_ctx_decl_cp(ccec_cp_256(), key);

    ec_cur = 2;
    (void)ec_key(cls, idx, key);
    sink ^= (uint8_t)ccec_rfc6637_unwrap_key(
        key, &len, ec_out, 0, &algorithm, &ccec_rfc6637_dh_curve_p256,
        &ccec_rfc6637_unwrap_sha256_kek_aes128, (const uint8_t *)"a fingerprint 20 long",
        session_len, session_block);
}

static int read_block(cc_unit *block, const uint8_t *em)
{
    return ccn_read_uint(PAD_N, block, PAD_K, em);
}

static void guard_padding(void)
{
    static const uint8_t f4[] = {1, 0, 1};
    static const uint8_t message[48] = "a message as long as a secret of TLS";
    uint8_t em[PAD_K];
    cc_unit good[PAD_N];
    size_t len = PAD_K;
    struct ccrng_state *random = ccrng(NULL);
    int ok = 1;

    ccrsa_ctx_n(pad_key) = PAD_N;
    ok &= ccrsa_make_priv(pad_key, 3, f4, sizeof p_2048, p_2048, sizeof q_2048, q_2048) == 0;
    ccrsa_ctx_n(long_key) = LONG_N;
    ok &= ccrsa_make_priv(long_key, 3, f4, sizeof p_4097, p_4097, sizeof q_4097, q_4097) == 0;

    /* The wrong type of block; and no end of the padding. */
    ok &= ccrsa_eme_pkcs1v15_encode(random, PAD_K, good, sizeof message, message) == 0;
    ok &= ccrsa_eme_pkcs1v15_decode(&len, pad_out, PAD_K, good) == 0 && len == sizeof message;
    ccn_write_uint_padded(PAD_N, good, PAD_K, em);
    em[1] = 1;
    ok &= read_block(pad_blocks[PAD_PKCS1][0], em) == 0;
    em[1] = 2;
    ok &= read_block(pad_blocks[PAD_SAFE][0], em) == 0; /* a message */
    for (size_t i = 2; i < PAD_K; i++) {
        em[i] |= 1;
    }
    ok &= read_block(pad_blocks[PAD_PKCS1][1], em) == 0;
    ok &= read_block(pad_blocks[PAD_SAFE][1], em) == 0;

    /* A first byte that is not zero; and another label. */
    len = PAD_K;
    ok &= ccrsa_oaep_encode(ccsha256_di(), random, PAD_K, good, sizeof message, message) == 0;
    ok &=
        ccrsa_oaep_decode(ccsha256_di(), &len, pad_out, PAD_K, good) == 0 && len == sizeof message;
    ccn_write_uint_padded(PAD_N, good, PAD_K, em);
    em[0] = 1;
    ok &= read_block(pad_blocks[PAD_OAEP][0], em) == 0;
    em[0] = 0;
    em[40] ^= 1;
    ok &= read_block(pad_blocks[PAD_OAEP][1], em) == 0;
    for (int kind = 0; kind < PAD_KINDS; kind++) {
        for (int cls = 0; cls < 2; cls++) {
            int status;

            len = PAD_K;
            status =
                kind == PAD_PKCS1
                    ? ccrsa_eme_pkcs1v15_decode(&len, pad_out, PAD_K, pad_blocks[kind][cls])
                : kind == PAD_OAEP
                    ? ccrsa_oaep_decode(ccsha256_di(), &len, pad_out, PAD_K, pad_blocks[kind][cls])
                    : ccrsa_eme_pkcs1v15_decode_safe(pad_key, &len, pad_out, PAD_K,
                                                     pad_blocks[kind][cls]);
            ok &= status == (kind == PAD_SAFE ? 0 : CCERR_RSA_PADDING);
        }
    }

    {
        const uint8_t *fingerprint = (const uint8_t *)"a fingerprint 20 long";
        uint8_t algorithm = 0;
        ccec_full_ctx_decl_cp(ccec_cp_256(), key);

        ok &= ccec_generate_key(ccec_cp_256(), random, key) == 0;
        session_len = ccec_rfc6637_wrap_key_size(ccec_ctx_pub(key), 0, 32);
        ok &= session_len != 0 && session_len <= sizeof session_block;
        ok &= ccec_rfc6637_wrap_key(ccec_ctx_pub(key), session_block, 0, 9, 32, message,
                                    &ccec_rfc6637_dh_curve_p256,
                                    &ccec_rfc6637_wrap_sha256_kek_aes128, fingerprint, random) == 0;
        len = sizeof ec_out;
        ok &= ccec_rfc6637_unwrap_key(key, &len, ec_out, 0, &algorithm, &ccec_rfc6637_dh_curve_p256,
                                      &ccec_rfc6637_unwrap_sha256_kek_aes128, fingerprint,
                                      session_len, session_block) == 0 &&
              len == 32 && memcmp(ec_out, message, 32) == 0;
    }
    check(ok, "paddings, a long key and a session key do what the timed calls need");
}

static void op_ccrng_uniform(unsigned cls, size_t idx)
{
    uint64_t bound = cls == 0 ? 1000u : bound_pool[idx % POOL_SIZE];

    uint64_t value;

    sink ^= (unsigned char)(ccrng_uniform(&rng.base, bound, &value) ^ (int)value);
}

static void op_cck_der_decode(unsigned cls, size_t idx)
{
    const uint8_t *buf = cls == 0 ? der_fixed : der_pool[idx % POOL_SIZE];
    size_t len = cls == 0 ? der_fixed_len : der_pool_len[idx % POOL_SIZE];
    const uint8_t *p = buf, *end = buf + len, *content, *content_end, *q;
    uint8_t mag[16], oct[16], bits[16];
    unsigned unused = 0;
    size_t out_len = 0;
    int negative = 0;

    if (cck_der_decode_sequence(&p, end, &content, &content_end) == 0 && p == end) {
        q = content;
        if (cck_der_decode_integer(&q, content_end, &negative, mag, sizeof mag, &out_len) == 0 &&
            cck_der_decode_octet_string(&q, content_end, oct, sizeof oct, &out_len) == 0 &&
            cck_der_decode_bit_string(&q, content_end, bits, sizeof bits, &out_len, &unused) == 0) {
            sink ^= (unsigned char)(mag[0] ^ bits[0] ^ (uint8_t)unused);
        }
    }
}

/* ------------------------------------------------------------------ */
/* statistics                                                          */

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;

    return (x > y) - (x < y);
}

static int cmp_sample(const void *a, const void *b)
{
    uint64_t x = ((const struct sample *)a)->cycles;
    uint64_t y = ((const struct sample *)b)->cycles;

    return (x > y) - (x < y);
}

static double welch_t(const struct sample *v, size_t n)
{
    double mean_a = 0.0, mean_b = 0.0, var_a = 0.0, var_b = 0.0;
    size_t count_a = 0, count_b = 0, i;
    double den;

    for (i = 0; i < n; i++) {
        if (v[i].cls == 0) {
            mean_a += (double)v[i].cycles;
            count_a++;
        }
        else {
            mean_b += (double)v[i].cycles;
            count_b++;
        }
    }
    if (count_a < 2 || count_b < 2) {
        return 0.0;
    }
    mean_a /= (double)count_a;
    mean_b /= (double)count_b;
    for (i = 0; i < n; i++) {
        double d = (double)v[i].cycles - (v[i].cls == 0 ? mean_a : mean_b);

        if (v[i].cls == 0) {
            var_a += d * d;
        }
        else {
            var_b += d * d;
        }
    }
    var_a /= (double)(count_a - 1);
    var_b /= (double)(count_b - 1);
    den = sqrt(var_a / (double)count_a + var_b / (double)count_b);
    if (den <= 0.0) {
        return 0.0;
    }
    return (mean_a - mean_b) / den;
}

static void measure_n(const char *name, void (*op)(unsigned, size_t), size_t per_class)
{
    size_t i, n = 2u * per_class, kept, bucket;
    size_t warmup = n / 10u;
    double t, max_t = 0.0;
    int leak;

    if (warmup > WARMUP_SAMPLES) {
        warmup = WARMUP_SAMPLES;
    }
    setup_classes(per_class);
    for (i = 0; i < warmup; i++) {
        op((unsigned)classes[i], i);
    }
    for (i = 0; i < n; i++) {
        uint64_t begin, finish;
        unsigned cls = (unsigned)classes[i];

        begin = now_cycles();
        op(cls, i);
        finish = now_cycles();
        samples[i].cycles = finish - begin;
        samples[i].cls = (uint8_t)cls;
    }

    for (i = 0; i < n; i++) {
        ordered[i] = samples[i].cycles;
    }
    qsort(ordered, n, sizeof ordered[0], cmp_u64);
    kept = n - n * CROP_PERCENT / 100u;
    {
        uint64_t limit = ordered[kept - 1];
        size_t k = 0;

        for (i = 0; i < n; i++) {
            if (samples[i].cycles <= limit) {
                samples[k++] = samples[i];
            }
        }
        kept = k;
    }

    t = welch_t(samples, kept);

    qsort(samples, kept, sizeof samples[0], cmp_sample);
    for (bucket = 0; bucket < TIME_BUCKETS; bucket++) {
        size_t lo = kept * bucket / TIME_BUCKETS;
        size_t hi = kept * (bucket + 1u) / TIME_BUCKETS;
        double tb = welch_t(&samples[lo], hi - lo);

        if (fabs(tb) > max_t) {
            max_t = fabs(tb);
        }
    }

    leak = fabs(t) > T_LEAK || max_t > T_LEAK;
    if (leak) {
        leak_count++;
    }
    printf("  %-20s %7zu  %+8.2f  %+8.2f   %s\n", name, kept, t, max_t,
           leak ? "LEAK" : "NO SIGNAL");
    if (kept < 1000u || !isfinite(t) || !isfinite(max_t)) {
        failed++;
    }
    else {
        passed++;
    }
}

static void measure(const char *name, void (*op)(unsigned, size_t))
{
    measure_n(name, op, SAMPLES_PER_CLASS);
}

static void measure_slow(const char *name, void (*op)(unsigned, size_t))
{
    measure_n(name, op, SLOW_SAMPLES_PER_CLASS);
}

/* ------------------------------------------------------------------ */
/* correctness guards                                                  */

static void guard_aes(void)
{
    struct ccaes_key key;
    uint8_t raw[AES_KEY_SIZE], pt[AES_KEY_SIZE], want[AES_KEY_SIZE], got[AES_KEY_SIZE];

    from_hex("000102030405060708090a0b0c0d0e0f", raw, AES_KEY_SIZE);
    from_hex("00112233445566778899aabbccddeeff", pt, AES_KEY_SIZE);
    from_hex("69c4e0d86a7b0430d8cdb78070b4c55a", want, AES_KEY_SIZE);
    ccaes_expand_key(&key, AES_KEY_SIZE, raw);
    ccaes_encrypt_block(&key, pt, got);
    check(memcmp(got, want, AES_KEY_SIZE) == 0, "AES-128 FIPS-197 block vector");
}

static void guard_des(void)
{
    struct ccdes_key key;
    uint8_t raw[24], pt[8], want[8], got[8];

    from_hex("133457799BBCDFF1", raw, 8);
    from_hex("0123456789ABCDEF", pt, 8);
    from_hex("85E813540F0AB405", want, 8);
    ccdes_init(&key, 8, raw);
    ccdes_ecb_encrypt(&key, pt, got);
    check(memcmp(got, want, 8) == 0, "DES FIPS 46-3 block vector");

    from_hex("0123456789ABCDEF23456789ABCDEF01456789ABCDEF0123", raw, 24);
    from_hex("54686520717566636B2062726F776E20", pt, 8);
    from_hex("A826FD8CE53B855F", want, 8);
    ccdes_init(&key, 24, raw);
    ccdes3_ecb_encrypt(&key, pt, got);
    check(memcmp(got, want, 8) == 0, "3DES SP 800-67 B.2 block vector");
}

static void guard_cmac(void)
{
    uint8_t raw[AES_KEY_SIZE], want[16], got[16];

    from_hex("2b7e151628aed2a6abf7158809cf4f3c", raw, AES_KEY_SIZE);
    from_hex("bb1d6929e95937287fa37d129b756746", want, 16);
    check(cccmac_one_shot(AES_KEY_SIZE, raw, 0, NULL, got) == 0 && memcmp(got, want, 16) == 0,
          "AES-CMAC RFC 4493 empty-message vector");
}

static void guard_cts3(void)
{
    struct ccpad_cts3_ctx ctx;
    uint8_t key[AES_KEY_SIZE], iv[CCAES_BLOCK_SIZE], pt[AES_KEY_SIZE], want[AES_KEY_SIZE];
    uint8_t got[AES_KEY_SIZE];
    const struct ccmode_cbc *mode = ccaes_cbc_encrypt_mode();

    from_hex("2b7e151628aed2a6abf7158809cf4f3c", key, AES_KEY_SIZE);
    from_hex("000102030405060708090a0b0c0d0e0f", iv, CCAES_BLOCK_SIZE);
    from_hex("6bc1bee22e409f96e93d7e117393172a", pt, AES_KEY_SIZE);
    from_hex("7649abac8119b246cee98e9b12e9197d", want, AES_KEY_SIZE);
    check(ccpad_cts3_init(mode, &ctx, AES_KEY_SIZE, key, iv) == 0 &&
              cckpad_cts3_encrypt(mode, &ctx, sizeof pt, pt, sizeof got, got) == 0 &&
              memcmp(got, want, sizeof want) == 0,
          "CBC-CS3 NIST F.2.1 16-byte vector");
}

static void guard_rng(void)
{
    struct ct_rng r;
    uint64_t value;
    int ok = 1;
    size_t i;

    memset(&r, 0, sizeof r);
    r.base.generate = ct_rng_generate;
    r.s = 0x0123456789abcdefull;

    ok = ccrng_uniform(&r.base, 0, &value) != 0 && value == 0;
    ok &= ccrng_uniform(&r.base, 1, &value) == 0 && value == 0;
    for (i = 0; i < 1000; i++) {
        if (ccrng_uniform(&r.base, 1000u, &value) != 0 || value >= 1000u) {
            ok = 0;
        }
    }
    check(ok, "ccrng_uniform refuses bound 0, gives 0 for bound 1 and stays below its bound");
}

static void guard_der(void)
{
    static const uint8_t blob[] = {0x30, 0x09, 0x02, 0x03, 0x01, 0x02,
                                   0x03, 0x04, 0x02, 0xaa, 0xbb};
    const uint8_t *p = blob, *end = blob + sizeof blob, *content, *content_end, *q;
    uint8_t mag[8], oct[8];
    size_t mag_len = 0, oct_len = 0;
    int negative = 1;
    int ok;

    ok = cck_der_decode_sequence(&p, end, &content, &content_end) == 0 && p == end;
    q = content;
    ok = ok && cck_der_decode_integer(&q, content_end, &negative, mag, sizeof mag, &mag_len) == 0 &&
         mag_len == 3 && mag[0] == 0x01 && mag[1] == 0x02 && mag[2] == 0x03 && negative == 0;
    ok = ok && cck_der_decode_octet_string(&q, content_end, oct, sizeof oct, &oct_len) == 0 &&
         oct_len == 2 && oct[0] == 0xaa && oct[1] == 0xbb && q == content_end;
    check(ok, "cck_der_decode SEQUENCE/INTEGER/OCTET STRING known encoding");
}

static void guard_rsa(void)
{
    uint8_t want[256];
    int ok;

    from_hex(rsa_digest_hex, rsa_digest, sizeof rsa_digest);
    from_hex(rsa_sig_hex, want, sizeof want);
    ok = rsa_sign_pkcs1(&rsa_crt, ccsha256_di(), rsa_digest, 256, rsa_sig) == 0 &&
         memcmp(rsa_sig, want, sizeof want) == 0;
    ok = ok && rsa_sign_pkcs1(&rsa_direct, ccsha256_di(), rsa_digest, 256, rsa_sig) == 0 &&
         memcmp(rsa_sig, want, sizeof want) == 0;
    check(ok, "RSA PKCS#1 v1.5 CRT and direct signatures match the OpenSSL vector");
}

static void guard_srp(void)
{
    const struct ccdigest_info *di = &ccsha1_ltc_di;
    uint8_t s[16], k[20], x[20], a[32], b[32], u[20];
    uint8_t v[128], A[128], B[128], S1[128], S2[128];
    uint8_t want_k[20], want_x[20], want_a[32], want_b[32], want_u[20];
    uint8_t want_v[128], want_A[128], want_B[128], want_S[128];
    int ok;

    from_hex(rfc_srp_s, s, sizeof s);
    from_hex(rfc_srp_k, want_k, sizeof want_k);
    from_hex(rfc_srp_x, want_x, sizeof want_x);
    from_hex(rfc_srp_v, want_v, sizeof want_v);
    from_hex(rfc_srp_a, want_a, sizeof want_a);
    from_hex(rfc_srp_b, want_b, sizeof want_b);
    from_hex(rfc_srp_u, want_u, sizeof want_u);
    from_hex(rfc_srp_A, want_A, sizeof want_A);
    from_hex(rfc_srp_B, want_B, sizeof want_B);
    from_hex(rfc_srp_S, want_S, sizeof want_S);
    memcpy(a, want_a, sizeof a);
    memcpy(b, want_b, sizeof b);

    ok = ccsrp_k(di, srp_gp, k) == 0 && memcmp(k, want_k, sizeof k) == 0;
    ok = ok && ccsrp_x(di, s, sizeof s, "alice", 5, "password123", 11, x) == 0 &&
         memcmp(x, want_x, sizeof x) == 0;
    ok = ok && ccsrp_verifier(srp_gp, x, sizeof x, v) == 0 && memcmp(v, want_v, sizeof v) == 0;
    ok = ok && ccsrp_client_public(srp_gp, a, sizeof a, A) == 0 && memcmp(A, want_A, sizeof A) == 0;
    ok = ok && ccsrp_server_public(srp_gp, k, sizeof k, v, b, sizeof b, B) == 0 &&
         memcmp(B, want_B, sizeof B) == 0;
    ok = ok && ccsrp_u(di, A, B, srp_gp->n_len, u) == 0 && memcmp(u, want_u, sizeof u) == 0;
    ok = ok &&
         ccsrp_client_secret(srp_gp, B, k, sizeof k, x, sizeof x, a, sizeof a, u, sizeof u, S1) ==
             0 &&
         memcmp(S1, want_S, sizeof S1) == 0;
    ok = ok && ccsrp_server_secret(srp_gp, A, v, u, sizeof u, b, sizeof b, S2) == 0 &&
         memcmp(S2, want_S, sizeof S2) == 0 && memcmp(S1, S2, sizeof S1) == 0;
    check(ok, "SRP-6a RFC 5054 Appendix B handshake matches the published values");
}

/* ------------------------------------------------------------------ */

int main(void)
{
    printf("libcc_kext_ct: dudect-style timing, %u samples/class, |t| > %.0f is LEAK\n",
           SAMPLES_PER_CLASS, T_LEAK);
    printf("  (shared VM: absolute numbers are indicative, not a proof)\n");

    setup_classes(SAMPLES_PER_CLASS);
    init_pools();
    init_slow_pools();

    /* A broken build must not be able to "pass" by timing nothing. */
    guard_aes();
    guard_des();
    guard_cmac();
    guard_cts3();
    guard_rng();
    guard_der();
    guard_rsa();
    guard_srp();
    {
        const uint8_t seed[48] = "keys of a timing test are no secrets";

        check(ccrng_seed(sizeof seed, seed, 0, NULL, 0, NULL) == 0, "the generator takes a seed");
    }
    guard_public_key();
    guard_padding();
    if (failed != 0) {
        printf("libcc_kext_ct: %d passed, %d failed\n", passed, failed);
        return 1;
    }

    memset(&rng, 0, sizeof rng);
    rng.base.generate = ct_rng_generate;
    rng.s = 0xdeadbeefcafef00dull;

    printf("  %-20s %7s  %8s  %8s   %s\n", "module", "samples", "t", "max |t|", "verdict");

    for (aes_cur = 0; aes_cur < AES_KEY_SIZES; aes_cur++) {
        static const char *const sizes[AES_KEY_SIZES] = {"aes128", "aes192", "aes256"};
        char name[24];

        snprintf(name, sizeof name, "%s_expand", sizes[aes_cur]);
        measure(name, op_aes_expand_key);
        snprintf(name, sizeof name, "%s_encrypt", sizes[aes_cur]);
        measure(name, op_aes_encrypt_block);
        snprintf(name, sizeof name, "%s_decrypt", sizes[aes_cur]);
        measure(name, op_aes_decrypt_block);
    }
    measure("des_expand_key", op_des_expand_key);
    measure("des_ecb_encrypt", op_des_ecb_encrypt);
    measure("des3_expand_key", op_des3_expand_key);
    measure("des3_ecb_encrypt", op_des3_ecb_encrypt);
    measure("cccmac_one_shot", op_cccmac_one_shot);
    measure("ccpad_cts3_encrypt", op_ccpad_cts3_encrypt);
    measure("ccrng_uniform", op_ccrng_uniform);
    measure("cck_der_decode", op_cck_der_decode);
    measure_slow("rsa_sign_crt", op_rsa_sign_crt);
    measure_slow("rsa_sign_direct", op_rsa_sign_direct);
    measure_slow("srp_verifier", op_srp_verifier);
    measure_slow("srp_client_public", op_srp_client_public);
    measure_slow("srp_server_public", op_srp_server_public);
    measure_slow("srp_client_secret", op_srp_client_secret);
    measure_slow("srp_server_secret", op_srp_server_secret);
    for (ec_cur = 0; ec_cur < EC_SIZES; ec_cur++) {
        char name[24];

        snprintf(name, sizeof name, "ecdsa_sign_p%zu", ec_bits[ec_cur]);
        measure_slow(name, op_ec_sign);
        snprintf(name, sizeof name, "ecdh_p%zu", ec_bits[ec_cur]);
        measure_slow(name, op_ec_secret);
        if (h2c_infos[ec_cur] != NULL) {
            snprintf(name, sizeof name, "hash_to_p%zu", ec_bits[ec_cur]);
            measure_slow(name, op_h2c);
        }
    }
    measure_slow("dh_secret", op_dh_secret);
    measure("rsa_pkcs1_decode", op_pkcs1_decode);
    measure("rsa_oaep_decode", op_oaep_decode);
    measure_n("rsa_pkcs1_safe", op_pkcs1_decode_safe, SAMPLES_PER_CLASS / 5u);
    measure_slow("rsa_private_4097", op_rsa_private_long);
    measure_slow("ec_der_import", op_ec_import);
    measure_slow("rfc6637_unwrap", op_rfc6637_unwrap);

    printf("libcc_kext_ct: %d of %d entry points report a timing signal\n", leak_count,
           passed + failed);
    printf("libcc_kext_ct: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
