/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Differential test for the AES block cipher in Kernel/libcc_kext.
 *
 * The reference here is deliberately naive: a byte-oriented FIPS 197 state,
 * and an S-box built at startup from first principles. Each entry is the
 * multiplicative inverse in GF(2^8) (x^254, by square-and-multiply; zero maps
 * to zero) followed by the affine transform. No S-box table is copied from
 * anywhere, so a mistake shared with the implementation being tested is
 * unlikely.
 *
 * Random keys (16, 24 or 32 bytes) and blocks come from a fixed-seed
 * xorshift64, so every run exercises the same inputs.
 */

#include <corecrypto/ccaes.h>

#include <stdio.h>
#include <string.h>

#define BLOCK 16
#define MAXROUNDKEYS 60

static int passed;
static int failed;

static void result(int ok, const char *what, long iter)
{
    if (ok != 0) {
        passed++;
        return;
    }
    failed++;
    if (iter >= 0) {
        printf("FAIL %s (iteration %ld)\n", what, iter);
    }
    else {
        printf("FAIL %s\n", what);
    }
}

/* ---- GF(2^8) arithmetic, built only from shifts and xor ---- */

static uint8_t xtime(uint8_t a)
{
    uint8_t r = (uint8_t)(a << 1);

    if ((a & 0x80u) != 0) {
        r = (uint8_t)(r ^ 0x1bu);
    }
    return r;
}

static uint8_t gmul(uint8_t a, uint8_t b)
{
    uint8_t p = 0;
    unsigned i;

    for (i = 0; i < 8; i++) {
        if ((b & 1u) != 0) {
            p = (uint8_t)(p ^ a);
        }
        a = xtime(a);
        b = (uint8_t)(b >> 1);
    }
    return p;
}

/* x^254 is the multiplicative inverse for nonzero x, and 0 for 0. */
static uint8_t ginv(uint8_t x)
{
    uint8_t acc = 1;
    uint8_t base = x;
    unsigned e = 254;

    while (e != 0) {
        if ((e & 1u) != 0) {
            acc = gmul(acc, base);
        }
        base = gmul(base, base);
        e >>= 1;
    }
    return acc;
}

static uint8_t rotl8(uint8_t v, unsigned n)
{
    return (uint8_t)(((unsigned)v << n) | ((unsigned)v >> (8 - n)));
}

/* S(x) = a(x^-1) with a(b) = b ^ rotl(b,1) ^ rotl(b,2) ^ rotl(b,3) ^ rotl(b,4) ^ 0x63. */
static uint8_t affine(uint8_t b)
{
    uint8_t r = (uint8_t)(b ^ rotl8(b, 1) ^ rotl8(b, 2) ^ rotl8(b, 3) ^ rotl8(b, 4));

    return (uint8_t)(r ^ 0x63u);
}

static uint8_t sbox[256];
static uint8_t inv_sbox[256];

static void init_sboxes(void)
{
    unsigned i;

    for (i = 0; i < 256; i++) {
        uint8_t s = affine(ginv((uint8_t)i));

        sbox[i] = s;
        inv_sbox[s] = (uint8_t)i;
    }
}

/* ---- Byte-oriented AES (state row-major: s[r][c] at r*4+c) ---- */

struct ref_key {
    uint8_t rk[MAXROUNDKEYS * 4];
    unsigned nr;
};

static void ref_expand(struct ref_key *k, size_t key_len, const uint8_t *raw)
{
    unsigned nk = (unsigned)(key_len / 4);
    unsigned total = 4 * (nk + 7); /* 4 words per round, nr = nk + 6 */
    unsigned i;
    unsigned j;
    uint8_t rcon = 1;

    memset(k, 0, sizeof(*k));
    k->nr = nk + 6;
    for (i = 0; i < 4 * nk; i++) {
        k->rk[i] = raw[i];
    }
    for (i = nk; i < total; i++) {
        uint8_t t[4];

        t[0] = k->rk[4 * (i - 1) + 0];
        t[1] = k->rk[4 * (i - 1) + 1];
        t[2] = k->rk[4 * (i - 1) + 2];
        t[3] = k->rk[4 * (i - 1) + 3];
        if (i % nk == 0) {
            uint8_t first = t[0];

            t[0] = (uint8_t)(sbox[t[1]] ^ rcon);
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[first];
            rcon = xtime(rcon);
        }
        else if (nk > 6 && i % nk == 4) {
            for (j = 0; j < 4; j++) {
                t[j] = sbox[t[j]];
            }
        }
        for (j = 0; j < 4; j++) {
            k->rk[4 * i + j] = (uint8_t)(k->rk[4 * (i - nk) + j] ^ t[j]);
        }
    }
}

static void add_round_key(uint8_t *s, const struct ref_key *k, unsigned round)
{
    unsigned r;
    unsigned c;

    /* The schedule holds column-major words; the state is row-major. */
    for (r = 0; r < 4; r++) {
        for (c = 0; c < 4; c++) {
            s[r * 4 + c] = (uint8_t)(s[r * 4 + c] ^ k->rk[round * BLOCK + 4 * c + r]);
        }
    }
}

static void sub_bytes(uint8_t *s)
{
    unsigned i;

    for (i = 0; i < BLOCK; i++) {
        s[i] = sbox[s[i]];
    }
}

static void inv_sub_bytes(uint8_t *s)
{
    unsigned i;

    for (i = 0; i < BLOCK; i++) {
        s[i] = inv_sbox[s[i]];
    }
}

static void shift_rows(uint8_t *s)
{
    uint8_t t[BLOCK];
    unsigned r;
    unsigned c;

    for (r = 0; r < 4; r++) {
        for (c = 0; c < 4; c++) {
            t[r * 4 + c] = s[r * 4 + ((c + r) & 3u)];
        }
    }
    memcpy(s, t, BLOCK);
}

static void inv_shift_rows(uint8_t *s)
{
    uint8_t t[BLOCK];
    unsigned r;
    unsigned c;

    for (r = 0; r < 4; r++) {
        for (c = 0; c < 4; c++) {
            t[r * 4 + c] = s[r * 4 + ((c + 4 - r) & 3u)];
        }
    }
    memcpy(s, t, BLOCK);
}

static void mix_columns(uint8_t *s)
{
    unsigned c;

    for (c = 0; c < 4; c++) {
        uint8_t a0 = s[0 * 4 + c];
        uint8_t a1 = s[1 * 4 + c];
        uint8_t a2 = s[2 * 4 + c];
        uint8_t a3 = s[3 * 4 + c];
        uint8_t all = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);

        s[0 * 4 + c] = (uint8_t)(a0 ^ all ^ xtime((uint8_t)(a0 ^ a1)));
        s[1 * 4 + c] = (uint8_t)(a1 ^ all ^ xtime((uint8_t)(a1 ^ a2)));
        s[2 * 4 + c] = (uint8_t)(a2 ^ all ^ xtime((uint8_t)(a2 ^ a3)));
        s[3 * 4 + c] = (uint8_t)(a3 ^ all ^ xtime((uint8_t)(a3 ^ a0)));
    }
}

static void inv_mix_columns(uint8_t *s)
{
    unsigned c;

    for (c = 0; c < 4; c++) {
        uint8_t a0 = s[0 * 4 + c];
        uint8_t a1 = s[1 * 4 + c];
        uint8_t a2 = s[2 * 4 + c];
        uint8_t a3 = s[3 * 4 + c];

        s[0 * 4 + c] = (uint8_t)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
        s[1 * 4 + c] = (uint8_t)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
        s[2 * 4 + c] = (uint8_t)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
        s[3 * 4 + c] = (uint8_t)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
    }
}

static void ref_encrypt(const uint8_t *raw, size_t key_len, const uint8_t *in, uint8_t *out)
{
    struct ref_key k;
    uint8_t s[BLOCK];
    unsigned r;
    unsigned c;
    unsigned round;

    ref_expand(&k, key_len, raw);
    for (c = 0; c < 4; c++) {
        for (r = 0; r < 4; r++) {
            s[r * 4 + c] = in[4 * c + r];
        }
    }
    add_round_key(s, &k, 0);
    for (round = 1; round < k.nr; round++) {
        sub_bytes(s);
        shift_rows(s);
        mix_columns(s);
        add_round_key(s, &k, round);
    }
    sub_bytes(s);
    shift_rows(s);
    add_round_key(s, &k, k.nr);
    for (c = 0; c < 4; c++) {
        for (r = 0; r < 4; r++) {
            out[4 * c + r] = s[r * 4 + c];
        }
    }
}

static void ref_decrypt(const uint8_t *raw, size_t key_len, const uint8_t *in, uint8_t *out)
{
    struct ref_key k;
    uint8_t s[BLOCK];
    unsigned r;
    unsigned c;
    unsigned round;

    ref_expand(&k, key_len, raw);
    for (c = 0; c < 4; c++) {
        for (r = 0; r < 4; r++) {
            s[r * 4 + c] = in[4 * c + r];
        }
    }
    add_round_key(s, &k, k.nr);
    for (round = k.nr; round-- > 1;) {
        inv_shift_rows(s);
        inv_sub_bytes(s);
        add_round_key(s, &k, round);
        inv_mix_columns(s);
    }
    inv_shift_rows(s);
    inv_sub_bytes(s);
    add_round_key(s, &k, 0);
    for (c = 0; c < 4; c++) {
        for (r = 0; r < 4; r++) {
            out[4 * c + r] = s[r * 4 + c];
        }
    }
}

/* ---- Deterministic PRNG ---- */

static uint64_t rng_state = 0x243F6A8885A308D3ull;

static uint64_t rng_next(void)
{
    uint64_t x = rng_state;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return x;
}

static void random_bytes(uint8_t *out, size_t n)
{
    uint64_t word = 0;
    size_t i;

    for (i = 0; i < n; i++) {
        if (i % 8 == 0) {
            word = rng_next();
        }
        out[i] = (uint8_t)((word >> (8 * (i % 8))) & 0xffu);
    }
}

/* ---- Differential checks ---- */

static void check_block(const char *label, const uint8_t *key, size_t key_len, const uint8_t *pt,
                        long iter)
{
    struct ccaes_key ck;
    uint8_t ct[BLOCK];
    uint8_t back[BLOCK];
    uint8_t rct[BLOCK];
    uint8_t rback[BLOCK];
    char name[128];

    ccaes_expand_key(&ck, key_len, key);
    ccaes_encrypt_block(&ck, pt, ct);
    ref_encrypt(key, key_len, pt, rct);
    snprintf(name, sizeof(name), "%s encrypt", label);
    result(memcmp(ct, rct, BLOCK) == 0, name, iter);

    ccaes_decrypt_block(&ck, ct, back);
    snprintf(name, sizeof(name), "%s decrypt round trip", label);
    result(memcmp(back, pt, BLOCK) == 0, name, iter);

    ref_decrypt(key, key_len, ct, rback);
    snprintf(name, sizeof(name), "%s reference decrypt round trip", label);
    result(memcmp(rback, pt, BLOCK) == 0, name, iter);
}

int main(void)
{
    static const size_t key_lengths[3] = {16, 24, 32};
    uint8_t key[32];
    uint8_t block[BLOCK];
    static uint8_t zero[32];
    uint8_t ones[32];
    long iter;
    size_t i;

    init_sboxes();

    memset(ones, 0xff, sizeof(ones));

    /* Fixed cases first: all-zero and all-ones key and block, every key size. */
    for (i = 0; i < 3; i++) {
        check_block("all-zero key/block", zero, key_lengths[i], zero, -1);
        check_block("all-ones key/block", ones, key_lengths[i], ones, -1);
    }

    for (iter = 0; iter < 5000; iter++) {
        size_t key_len = key_lengths[(size_t)(rng_next() % 3u)];

        random_bytes(key, key_len);
        random_bytes(block, BLOCK);
        check_block("random key/block", key, key_len, block, iter);
    }

    printf("libcc_kext_aes_ref: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
