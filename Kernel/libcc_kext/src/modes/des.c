/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DES and Triple-DES EDE from FIPS 46-3 and SP 800-67: the published
 * permutation and S-box tables, a key schedule of sixteen 48-bit subkeys, and
 * the ECB and CBC modes over 8-byte blocks. Written from the standards; every
 * table below is the one printed there, numbered from the most significant bit
 * of the input as bit 1.
 */

#include <corecrypto/ccdes.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccmode_compat.h>

static uint64_t load_be64(const unsigned char *p)
{
    uint64_t v = 0;

    for (size_t i = 0; i < 8; i++) {
        v = (v << 8) | (uint64_t)p[i];
    }
    return v;
}

static void store_be64(uint64_t v, unsigned char *p)
{
    for (size_t i = 0; i < 8; i++) {
        p[7 - i] = (unsigned char)(v & 0xff);
        v >>= 8;
    }
}

/* Gathers `n` bits of `in` (whose width is `inbits`) in table order. */
static uint64_t permute(uint64_t in, size_t inbits, const unsigned char *table, size_t n)
{
    uint64_t out = 0;

    for (size_t i = 0; i < n; i++) {
        out = (out << 1) | ((in >> (inbits - table[i])) & 1);
    }
    return out;
}

static const unsigned char IP[64] = {
    58, 50, 42, 34, 26, 18, 10, 2,  60, 52, 44, 36, 28, 20, 12, 4,  62, 54, 46, 38, 30, 22,
    14, 6,  64, 56, 48, 40, 32, 24, 16, 8,  57, 49, 41, 33, 25, 17, 9,  1,  59, 51, 43, 35,
    27, 19, 11, 3,  61, 53, 45, 37, 29, 21, 13, 5,  63, 55, 47, 39, 31, 23, 15, 7,
};

static const unsigned char FP[64] = {
    40, 8,  48, 16, 56, 24, 64, 32, 39, 7,  47, 15, 55, 23, 63, 31, 38, 6,  46, 14, 54, 22,
    62, 30, 37, 5,  45, 13, 53, 21, 61, 29, 36, 4,  44, 12, 52, 20, 60, 28, 35, 3,  43, 11,
    51, 19, 59, 27, 34, 2,  42, 10, 50, 18, 58, 26, 33, 1,  41, 9,  49, 17, 57, 25,
};

static const unsigned char E[48] = {
    32, 1,  2,  3,  4,  5,  4,  5,  6,  7,  8,  9,  8,  9,  10, 11, 12, 13, 12, 13, 14, 15, 16, 17,
    16, 17, 18, 19, 20, 21, 20, 21, 22, 23, 24, 25, 24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32, 1,
};

static const unsigned char P[32] = {
    16, 7, 20, 21, 29, 12, 28, 17, 1,  15, 23, 26, 5,  18, 31, 10,
    2,  8, 24, 14, 32, 27, 3,  9,  19, 13, 30, 6,  22, 11, 4,  25,
};

static const unsigned char PC1[56] = {
    57, 49, 41, 33, 25, 17, 9,  1,  58, 50, 42, 34, 26, 18, 10, 2,  59, 51, 43,
    35, 27, 19, 11, 3,  60, 52, 44, 36, 63, 55, 47, 39, 31, 23, 15, 7,  62, 54,
    46, 38, 30, 22, 14, 6,  61, 53, 45, 37, 29, 21, 13, 5,  28, 20, 12, 4,
};

static const unsigned char PC2[48] = {
    14, 17, 11, 24, 1,  5,  3,  28, 15, 6,  21, 10, 23, 19, 12, 4,  26, 8,  16, 7,  27, 20, 13, 2,
    41, 52, 31, 37, 47, 55, 30, 40, 51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32,
};

static const unsigned char SHIFTS[16] = {
    1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1,
};

/*
 * FIPS 46-3 S-boxes S1-S8 as bit planes. Bit `six` of plane[b] is bit b of
 * S_i[row(six) * 16 + col(six)], where row(six) is the two outer bits and
 * col(six) the four inner bits. Looking up a six-bit S-box input is then
 * four fixed-address shifts instead of an indexed table read, so the secret
 * value in `six` selects neither a branch nor a memory address.
 */
static const uint64_t SBOX_PLANES[8][4] = {
    {
        0x917be9066f81b478ull,
        0x27e9d492609f1f29ull,
        0xb0c7871b497826bdull,
        0x869d497a86e67619ull,
    },
    {
        0xcd235ad2b865168full,
        0x746a8b7462949fc3ull,
        0x68f93c169346c3e9ull,
        0xe196196e69c3a659ull,
    },
    {
        0x4b8d9c63a965569aull,
        0x76b9960c39c2b749ull,
        0xd96a863526f4794aull,
        0x96692d696b9c90d3ull,
    },
    {
        0x09b77c1ac34998e7ull,
        0xacd1168f692cce71ull,
        0xcb69718c74ca0e97ull,
        0x92c3e719ed90583eull,
    },
    {
        0xa4cd96d24b76b948ull,
        0xc70b39c692f05d2bull,
        0x695b9ca191666b96ull,
        0x429dcd6a79e1348eull,
    },
    {
        0x95a36a597c3ca34cull,
        0x52cbe13c6d9216daull,
        0xc69938d615e69a69ull,
        0xb44ab695c9a4695bull,
    },
    {
        0x348e9679497969a6ull,
        0x6a95f41a9e4b81f4ull,
        0x869cd96699e643c3ull,
        0x92c761f82c96d966ull,
    },
    {
        0x9f6281cd619c7c2bull,
        0xa71658a7c8f13f0cull,
        0x394e96b1596aa569ull,
        0xc17abd2438c716b9ull,
    },
};

static uint32_t rotl28(uint32_t v, unsigned n)
{
    return ((v << n) | (v >> (28 - n))) & 0x0fffffffu;
}

static void des_expand(uint64_t subkeys[16], const unsigned char raw[8])
{
    uint64_t cd = permute(load_be64(raw), 64, PC1, 56);
    uint32_t c = (uint32_t)(cd >> 28) & 0x0fffffffu;
    uint32_t d = (uint32_t)cd & 0x0fffffffu;

    for (size_t i = 0; i < 16; i++) {
        c = rotl28(c, SHIFTS[i]);
        d = rotl28(d, SHIFTS[i]);
        subkeys[i] = permute(((uint64_t)c << 28) | (uint64_t)d, 56, PC2, 48);
    }
}

/* On x86_64, arm64 and riscv64 a variable shift is one constant-latency
   instruction, and the plane address does not depend on `six`. */
static uint32_t des_sbox(unsigned index, unsigned six)
{
    const uint64_t *planes = SBOX_PLANES[index];
    uint32_t v = 0;

    for (unsigned b = 0; b < 4; b++) {
        v |= (uint32_t)((planes[b] >> six) & 1u) << b;
    }
    return v;
}

static uint32_t des_feistel(uint32_t r, uint64_t subkey)
{
    uint64_t x = permute(r, 32, E, 48) ^ subkey;
    uint32_t s = 0;

    for (size_t i = 0; i < 8; i++) {
        size_t shift = 42 - 6 * i;
        unsigned six = (unsigned)((x >> shift) & 0x3fu);

        s = (s << 4) | des_sbox((unsigned)i, six);
    }
    return (uint32_t)permute(s, 32, P, 32);
}

static void des_crypt(const uint64_t subkeys[16], const unsigned char in[8], unsigned char out[8],
                      int decrypt)
{
    uint64_t block = permute(load_be64(in), 64, IP, 64);
    uint32_t l = (uint32_t)(block >> 32);
    uint32_t r = (uint32_t)block;

    for (size_t i = 0; i < 16; i++) {
        uint64_t subkey = decrypt ? subkeys[15 - i] : subkeys[i];
        uint32_t t = l ^ des_feistel(r, subkey);

        l = r;
        r = t;
    }
    /* The halves are swapped after the last round, as FIPS 46-3 specifies. */
    store_be64(permute(((uint64_t)r << 32) | (uint64_t)l, 64, FP, 64), out);
}

static void des3_crypt(const struct ccdes_key *key, const unsigned char in[8], unsigned char out[8],
                       int decrypt)
{
    unsigned char step[8];

    if (!decrypt) {
        des_crypt(key->subkeys3[0], in, step, 0);
        des_crypt(key->subkeys3[1], step, step, 1);
        des_crypt(key->subkeys3[2], step, out, 0);
    }
    else {
        des_crypt(key->subkeys3[2], in, step, 1);
        des_crypt(key->subkeys3[1], step, step, 0);
        des_crypt(key->subkeys3[0], step, out, 1);
    }
    cc_clear(sizeof(step), step);
}

void ccdes_init(struct ccdes_key *key, size_t key_len, const void *raw)
{
    const unsigned char *p = (const unsigned char *)raw;

    cc_clear(sizeof(*key), key);
    if (key_len == CCDES_KEY_SIZE) {
        des_expand(key->subkeys, p);
        for (size_t i = 0; i < 3; i++) {
            memcpy(key->subkeys3[i], key->subkeys, sizeof(key->subkeys));
        }
    }
    else if (key_len == CCDES3_KEY_SIZE) {
        des_expand(key->subkeys, p);
        for (size_t i = 0; i < 3; i++) {
            des_expand(key->subkeys3[i], p + 8 * i);
        }
    }
}

void ccdes_ecb_encrypt(const struct ccdes_key *key, const void *in, void *out)
{
    des_crypt(key->subkeys, (const unsigned char *)in, (unsigned char *)out, 0);
}

void ccdes_ecb_decrypt(const struct ccdes_key *key, const void *in, void *out)
{
    des_crypt(key->subkeys, (const unsigned char *)in, (unsigned char *)out, 1);
}

void ccdes_cbc_encrypt(const struct ccdes_key *key, void *iv, size_t nblocks, const void *in,
                       void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char chain[8];

    memcpy(chain, iv, sizeof(chain));
    for (size_t i = 0; i < nblocks; i++) {
        unsigned char block[8];

        for (size_t b = 0; b < 8; b++) {
            block[b] = (unsigned char)(src[8 * i + b] ^ chain[b]);
        }
        des_crypt(key->subkeys, block, chain, 0);
        memcpy(dst + 8 * i, chain, sizeof(chain));
        cc_clear(sizeof(block), block);
    }
    memcpy(iv, chain, sizeof(chain));
    cc_clear(sizeof(chain), chain);
}

void ccdes_cbc_decrypt(const struct ccdes_key *key, void *iv, size_t nblocks, const void *in,
                       void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char chain[8];

    memcpy(chain, iv, sizeof(chain));
    for (size_t i = 0; i < nblocks; i++) {
        unsigned char block[8];
        unsigned char next[8];

        /* The kernel decrypts in place: take the ciphertext before writing. */
        memcpy(next, src + 8 * i, sizeof(next));
        des_crypt(key->subkeys, next, block, 1);
        for (size_t b = 0; b < 8; b++) {
            dst[8 * i + b] = (unsigned char)(block[b] ^ chain[b]);
        }
        memcpy(chain, next, sizeof(chain));
        cc_clear(sizeof(block), block);
    }
    memcpy(iv, chain, sizeof(chain));
    cc_clear(sizeof(chain), chain);
}

/*
 * FIPS 113 (X9.9) message authentication: CBC encryption with a zero IV over
 * whole eight-byte blocks, the final block written to `out`. A zero length or
 * one that is not a multiple of eight is refused, with `out` zeroed so a
 * caller cannot take a partial chain for a checksum. The single-DES form and
 * the EDE form differ only in which schedule the chain runs under.
 */
int ccdes_cbc_mac(const struct ccdes_key *key, const void *in, size_t in_nbytes, void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char chain[8] = {0};

    if (in_nbytes == 0 || in_nbytes % 8 != 0) {
        memset(dst, 0, 8);
        return -1;
    }
    for (size_t i = 0; i < in_nbytes / 8; i++) {
        unsigned char block[8];

        for (size_t b = 0; b < 8; b++) {
            block[b] = (unsigned char)(src[8 * i + b] ^ chain[b]);
        }
        des_crypt(key->subkeys, block, chain, 0);
        cc_clear(sizeof(block), block);
    }
    memcpy(dst, chain, sizeof(chain));
    cc_clear(sizeof(chain), chain);
    return 0;
}

/* See ccdes_cbc_mac; EDE schedule. */
int ccdes3_cbc_mac(const struct ccdes_key *key, const void *in, size_t in_nbytes, void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char chain[8] = {0};

    if (in_nbytes == 0 || in_nbytes % 8 != 0) {
        memset(dst, 0, 8);
        return -1;
    }
    for (size_t i = 0; i < in_nbytes / 8; i++) {
        unsigned char block[8];

        for (size_t b = 0; b < 8; b++) {
            block[b] = (unsigned char)(src[8 * i + b] ^ chain[b]);
        }
        des3_crypt(key, block, chain, 0);
        cc_clear(sizeof(block), block);
    }
    memcpy(dst, chain, sizeof(chain));
    cc_clear(sizeof(chain), chain);
    return 0;
}

/* DES_cbc_cksum() of the DES library that CommonCrypto's interface comes from. */
uint32_t ccdes_cbc_cksum(const void *in, void *out, size_t in_nbytes, const void *key,
                         size_t key_nbytes, const void *iv)
{
    const unsigned char *src = (const unsigned char *)in;
    struct ccdes_key schedule;
    unsigned char chain[8] = {0};
    uint32_t last;

    if (key == NULL || iv == NULL || (in == NULL && in_nbytes != 0) ||
        (key_nbytes != CCDES_KEY_SIZE && key_nbytes != CCDES3_KEY_SIZE)) {
        if (out != NULL) {
            memset(out, 0, sizeof(chain));
        }
        return 0;
    }
    ccdes_init(&schedule, key_nbytes, key);
    memcpy(chain, iv, sizeof(chain));
    while (in_nbytes > 0) {
        const size_t take = in_nbytes < sizeof(chain) ? in_nbytes : sizeof(chain);

        /* What a short last block lacks counts as zeros. */
        for (size_t b = 0; b < take; b++) {
            chain[b] = (unsigned char)(chain[b] ^ src[b]);
        }
        /* One key fills all three schedules, which gives plain DES. */
        des3_crypt(&schedule, chain, chain, 0);
        src += take;
        in_nbytes -= take;
    }
    if (out != NULL) {
        memcpy(out, chain, sizeof(chain));
    }
    last = (uint32_t)chain[4] << 24 | (uint32_t)chain[5] << 16 | (uint32_t)chain[6] << 8 | chain[7];
    cc_clear(sizeof(schedule), &schedule);
    cc_clear(sizeof(chain), chain);
    return last;
}

void ccdes3_ecb_encrypt(const struct ccdes_key *key, const void *in, void *out)
{
    des3_crypt(key, (const unsigned char *)in, (unsigned char *)out, 0);
}

void ccdes3_ecb_decrypt(const struct ccdes_key *key, const void *in, void *out)
{
    des3_crypt(key, (const unsigned char *)in, (unsigned char *)out, 1);
}

void ccdes3_cbc_encrypt(const struct ccdes_key *key, void *iv, size_t nblocks, const void *in,
                        void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char chain[8];

    memcpy(chain, iv, sizeof(chain));
    for (size_t i = 0; i < nblocks; i++) {
        unsigned char block[8];

        for (size_t b = 0; b < 8; b++) {
            block[b] = (unsigned char)(src[8 * i + b] ^ chain[b]);
        }
        des3_crypt(key, block, chain, 0);
        memcpy(dst + 8 * i, chain, sizeof(chain));
        cc_clear(sizeof(block), block);
    }
    memcpy(iv, chain, sizeof(chain));
    cc_clear(sizeof(chain), chain);
}

void ccdes3_cbc_decrypt(const struct ccdes_key *key, void *iv, size_t nblocks, const void *in,
                        void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    unsigned char chain[8];

    memcpy(chain, iv, sizeof(chain));
    for (size_t i = 0; i < nblocks; i++) {
        unsigned char block[8];
        unsigned char next[8];

        memcpy(next, src + 8 * i, sizeof(next));
        des3_crypt(key, next, block, 1);
        for (size_t b = 0; b < 8; b++) {
            dst[8 * i + b] = (unsigned char)(block[b] ^ chain[b]);
        }
        memcpy(chain, next, sizeof(chain));
        cc_clear(sizeof(block), block);
    }
    memcpy(iv, chain, sizeof(chain));
    cc_clear(sizeof(chain), chain);
}

/* The four weak keys (all bits of each half equal) and twelve semi-weak keys
 * (each half a complemented mirror of the other), odd parity, FIPS 74. */
static const unsigned char WEAK_KEYS[16][8] = {
    {0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01},
    {0xfe, 0xfe, 0xfe, 0xfe, 0xfe, 0xfe, 0xfe, 0xfe},
    {0xe0, 0xe0, 0xe0, 0xe0, 0xf1, 0xf1, 0xf1, 0xf1},
    {0x1f, 0x1f, 0x1f, 0x1f, 0x0e, 0x0e, 0x0e, 0x0e},
    {0x01, 0xfe, 0x01, 0xfe, 0x01, 0xfe, 0x01, 0xfe},
    {0xfe, 0x01, 0xfe, 0x01, 0xfe, 0x01, 0xfe, 0x01},
    {0x1f, 0xe0, 0x1f, 0xe0, 0x0e, 0xf1, 0x0e, 0xf1},
    {0xe0, 0x1f, 0xe0, 0x1f, 0xf1, 0x0e, 0xf1, 0x0e},
    {0x01, 0xe0, 0x01, 0xe0, 0x01, 0xf1, 0x01, 0xf1},
    {0xe0, 0x01, 0xe0, 0x01, 0xf1, 0x01, 0xf1, 0x01},
    {0x1f, 0xfe, 0x1f, 0xfe, 0x0e, 0xfe, 0x0e, 0xfe},
    {0xfe, 0x1f, 0xfe, 0x1f, 0xfe, 0x0e, 0xfe, 0x0e},
    {0x01, 0x1f, 0x01, 0x1f, 0x01, 0x0e, 0x01, 0x0e},
    {0x1f, 0x01, 0x1f, 0x01, 0x0e, 0x01, 0x0e, 0x01},
    {0xe0, 0xfe, 0xe0, 0xfe, 0xf1, 0xfe, 0xf1, 0xfe},
    {0xfe, 0xe0, 0xfe, 0xe0, 0xfe, 0xf1, 0xfe, 0xf1},
};

/* Equal keying material regardless of the parity bits, which DES ignores. */
static int same_key(const unsigned char *a, const unsigned char *b)
{
    for (size_t i = 0; i < 8; i++) {
        if ((a[i] & 0xfe) != (b[i] & 0xfe)) {
            return 0;
        }
    }
    return 1;
}

static int des8_is_weak(const unsigned char *k)
{
    for (size_t i = 0; i < 16; i++) {
        if (same_key(k, WEAK_KEYS[i])) {
            return 1;
        }
    }
    return 0;
}

int ccdes_key_is_weak(const void *key, size_t key_len)
{
    const unsigned char *k = (const unsigned char *)key;

    if (k == NULL) {
        return 0;
    }
    if (key_len == CCDES_KEY_SIZE) {
        return des8_is_weak(k);
    }
    if (key_len == CCDES3_KEY_SIZE) {
        if (des8_is_weak(k) || des8_is_weak(k + 8) || des8_is_weak(k + 16)) {
            return 1;
        }
        /* K1=K2, K2=K3 or K1=K3 collapses the EDE cascade. */
        return same_key(k, k + 8) || same_key(k + 8, k + 16) || same_key(k, k + 16);
    }
    return 0;
}

void cckeckext_des_key_set_odd_parity(void *key, size_t key_len)
{
    unsigned char *p = (unsigned char *)key;

    for (size_t i = 0; i < key_len; i++) {
        unsigned b = p[i] & 0xfeu;
        unsigned ones = 0;

        for (unsigned v = b; v != 0; v >>= 1) {
            ones += v & 1u;
        }
        p[i] = (unsigned char)(b | (ones & 1u ? 0u : 1u));
    }
}

#if !defined(KERNEL) && !defined(__KERNEL__)
void ccdes_key_set_odd_parity(void *key, size_t key_len)
{
    cckeckext_des_key_set_odd_parity(key, key_len);
}
#endif
