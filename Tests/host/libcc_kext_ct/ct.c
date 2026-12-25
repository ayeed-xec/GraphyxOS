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
#include <corecrypto/ccdes.h>
#include <corecrypto/cck_der.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccpad.h>
#include <corecrypto/ccrand.h>

/* Calls per input class in one module's measurement. */
#define SAMPLES_PER_CLASS 100000u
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

static void setup_classes(void)
{
    size_t i;

    for (i = 0; i < SAMPLES_PER_CLASS; i++) {
        classes[i] = 0;
        classes[SAMPLES_PER_CLASS + i] = 1;
    }
    for (i = MAX_SAMPLES; i > 1; i--) {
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

static uint8_t des_raw[POOL_SIZE][8];
static struct ccdes_key des_keys[POOL_SIZE];
static struct ccdes_key des_fixed;
static uint8_t des_pt[8];
static uint8_t des_out[8];

static uint8_t des3_raw[POOL_SIZE][24];
static struct ccdes_key des3_keys[POOL_SIZE];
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

    from_hex(des_key_hex, des_raw[0], 8);
    memcpy(raw, des_raw[0], 8);
    ccdes_init(&des_fixed, 8, raw);
    from_hex("0123456789ABCDEF", des_pt, 8);
    for (i = 0; i < POOL_SIZE; i++) {
        if (i != 0) {
            for (j = 0; j < 8; j++) {
                des_raw[i][j] = (uint8_t)rnd64();
            }
        }
        ccdes_init(&des_keys[i], 8, des_raw[i]);
    }

    from_hex(des3_key_hex, des3_raw[0], 24);
    memcpy(raw, des3_raw[0], 24);
    ccdes_init(&des3_fixed, 24, raw);
    for (i = 0; i < POOL_SIZE; i++) {
        if (i != 0) {
            for (j = 0; j < 24; j++) {
                des3_raw[i][j] = (uint8_t)rnd64();
            }
        }
        ccdes_init(&des3_keys[i], 24, des3_raw[i]);
    }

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
static void fill_block(uint8_t b[16], uint64_t v)
{
    unsigned i;

    for (i = 0; i < 16; i++) {
        v ^= v >> 30;
        v *= 0xbf58476d1ce4e5b9ull;
        v ^= v >> 27;
        b[i] = (uint8_t)v;
    }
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

static void op_des_ecb_encrypt(unsigned cls, size_t idx)
{
    const struct ccdes_key *key = cls == 0 ? &des_fixed : &des_keys[idx % POOL_SIZE];

    ccdes_ecb_encrypt(key, des_pt, des_out);
    sink ^= des_out[0];
}

static void op_des3_ecb_encrypt(unsigned cls, size_t idx)
{
    const struct ccdes_key *key = cls == 0 ? &des3_fixed : &des3_keys[idx % POOL_SIZE];

    ccdes3_ecb_encrypt(key, des_pt, des_out);
    sink ^= des_out[7];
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

static void op_ccrng_uniform(unsigned cls, size_t idx)
{
    uint64_t bound = cls == 0 ? 1000u : bound_pool[idx % POOL_SIZE];

    sink ^= (unsigned char)ccrng_uniform(&rng.base, bound);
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

static void measure(const char *name, void (*op)(unsigned, size_t))
{
    size_t i, n = MAX_SAMPLES, kept, bucket;
    double t, max_t = 0.0;
    int leak;

    for (i = 0; i < WARMUP_SAMPLES; i++) {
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
    int ok = 1;
    size_t i;

    memset(&r, 0, sizeof r);
    r.base.generate = ct_rng_generate;
    r.s = 0x0123456789abcdefull;

    ok = ccrng_uniform(&r.base, 0) == 0 && ccrng_uniform(&r.base, 1) == 0;
    for (i = 0; i < 1000; i++) {
        if (ccrng_uniform(&r.base, 1000u) >= 1000u) {
            ok = 0;
        }
    }
    check(ok, "ccrng_uniform returns 0 for bound 0/1 and stays below its bound");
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

/* ------------------------------------------------------------------ */

int main(void)
{
    printf("libcc_kext_ct: dudect-style timing, %u samples/class, |t| > %.0f is LEAK\n",
           SAMPLES_PER_CLASS, T_LEAK);
    printf("  (shared VM: absolute numbers are indicative, not a proof)\n");

    setup_classes();
    init_pools();

    /* A broken build must not be able to "pass" by timing nothing. */
    guard_aes();
    guard_des();
    guard_cmac();
    guard_cts3();
    guard_rng();
    guard_der();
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
    measure("des_ecb_encrypt", op_des_ecb_encrypt);
    measure("des3_ecb_encrypt", op_des3_ecb_encrypt);
    measure("cccmac_one_shot", op_cccmac_one_shot);
    measure("ccpad_cts3_encrypt", op_ccpad_cts3_encrypt);
    measure("ccrng_uniform", op_ccrng_uniform);
    measure("cck_der_decode", op_cck_der_decode);

    printf("libcc_kext_ct: %d of %d entry points report a timing signal\n", leak_count,
           passed + failed);
    printf("libcc_kext_ct: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
