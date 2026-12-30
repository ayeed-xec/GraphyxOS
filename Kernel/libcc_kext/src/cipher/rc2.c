/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RC2 (RFC 2268). The PITABLE is the one printed in the RFC's own text; the
 * key expansion and the mix/mash rounds are transcribed from sections 2-4,
 * including the "composite word" term that makes RC2 more than a rotate.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccrc2.h>

static const uint8_t rc2_pitable[256] = {
    0xd9, 0x78, 0xf9, 0xc4, 0x19, 0xdd, 0xb5, 0xed, 0x28, 0xe9, 0xfd, 0x79, 0x4a, 0xa0, 0xd8, 0x9d,
    0xc6, 0x7e, 0x37, 0x83, 0x2b, 0x76, 0x53, 0x8e, 0x62, 0x4c, 0x64, 0x88, 0x44, 0x8b, 0xfb, 0xa2,
    0x17, 0x9a, 0x59, 0xf5, 0x87, 0xb3, 0x4f, 0x13, 0x61, 0x45, 0x6d, 0x8d, 0x09, 0x81, 0x7d, 0x32,
    0xbd, 0x8f, 0x40, 0xeb, 0x86, 0xb7, 0x7b, 0x0b, 0xf0, 0x95, 0x21, 0x22, 0x5c, 0x6b, 0x4e, 0x82,
    0x54, 0xd6, 0x65, 0x93, 0xce, 0x60, 0xb2, 0x1c, 0x73, 0x56, 0xc0, 0x14, 0xa7, 0x8c, 0xf1, 0xdc,
    0x12, 0x75, 0xca, 0x1f, 0x3b, 0xbe, 0xe4, 0xd1, 0x42, 0x3d, 0xd4, 0x30, 0xa3, 0x3c, 0xb6, 0x26,
    0x6f, 0xbf, 0x0e, 0xda, 0x46, 0x69, 0x07, 0x57, 0x27, 0xf2, 0x1d, 0x9b, 0xbc, 0x94, 0x43, 0x03,
    0xf8, 0x11, 0xc7, 0xf6, 0x90, 0xef, 0x3e, 0xe7, 0x06, 0xc3, 0xd5, 0x2f, 0xc8, 0x66, 0x1e, 0xd7,
    0x08, 0xe8, 0xea, 0xde, 0x80, 0x52, 0xee, 0xf7, 0x84, 0xaa, 0x72, 0xac, 0x35, 0x4d, 0x6a, 0x2a,
    0x96, 0x1a, 0xd2, 0x71, 0x5a, 0x15, 0x49, 0x74, 0x4b, 0x9f, 0xd0, 0x5e, 0x04, 0x18, 0xa4, 0xec,
    0xc2, 0xe0, 0x41, 0x6e, 0x0f, 0x51, 0xcb, 0xcc, 0x24, 0x91, 0xaf, 0x50, 0xa1, 0xf4, 0x70, 0x39,
    0x99, 0x7c, 0x3a, 0x85, 0x23, 0xb8, 0xb4, 0x7a, 0xfc, 0x02, 0x36, 0x5b, 0x25, 0x55, 0x97, 0x31,
    0x2d, 0x5d, 0xfa, 0x98, 0xe3, 0x8a, 0x92, 0xae, 0x05, 0xdf, 0x29, 0x10, 0x67, 0x6c, 0xba, 0xc9,
    0xd3, 0x00, 0xe6, 0xcf, 0xe1, 0x9e, 0xa8, 0x2c, 0x63, 0x16, 0x01, 0x3f, 0x58, 0xe2, 0x89, 0xa9,
    0x0d, 0x38, 0x34, 0x1b, 0xab, 0x33, 0xff, 0xb0, 0xbb, 0x48, 0x0c, 0x5f, 0xb9, 0xb1, 0xcd, 0x2e,
    0xc5, 0xf3, 0xdb, 0x47, 0xe5, 0xa5, 0x9c, 0x77, 0x0a, 0xa6, 0x20, 0x68, 0xfe, 0x7f, 0xc1, 0xad,
};

/* RFC 2268 sections 3.1 and 4.1: s[0..3] = 1, 2, 3, 5. */
static const unsigned int rc2_s[4] = {1, 2, 3, 5};

/* RFC 2268 section 2 fixes the word order: K[i] = L[2i] + 256*L[2i+1], so a
 * word is the little-endian pair (low byte first). */
static uint16_t rc2_load16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void rc2_store16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)(v >> 8);
}

void ccrc2_init(struct ccrc2_key *key, size_t key_len, const void *key_bytes, size_t effective_bits)
{
    const uint8_t *k = key_bytes;
    uint8_t l[128];
    size_t t8;
    uint8_t tm;

    cc_memset(l, 0, sizeof(l));
    cc_memcpy(l, k, key_len);

    t8 = (effective_bits + 7) / 8;
    tm = (uint8_t)(0xff >> (8 * t8 - effective_bits));

    /* Stage 1: spread the T key bytes over all 128 with the PITABLE. */
    for (size_t i = key_len; i < 128; i++) {
        l[i] = rc2_pitable[(uint8_t)(l[i - 1] + l[i - key_len])];
    }
    /* Stage 2: mask the effective-key byte. */
    l[128 - t8] = rc2_pitable[l[128 - t8] & tm];
    /* Stage 3: back-fill the lower bytes from the masked one. */
    for (size_t i = 127 - t8; i + 1 > 0; i--) {
        l[i] = rc2_pitable[(uint8_t)(l[i + 1] ^ l[i + t8])];
    }

    for (size_t i = 0; i < 64; i++) {
        key->k[i] = (uint16_t)(l[2 * i] + 256u * l[2 * i + 1]);
    }
    cc_clear(sizeof(l), l);
}

static uint16_t rc2_rol(uint16_t x, unsigned int s)
{
    return (uint16_t)(((x << s) | (x >> (16 - s))) & 0xffff);
}

static uint16_t rc2_ror(uint16_t x, unsigned int s)
{
    return (uint16_t)(((x >> s) | (x << (16 - s))) & 0xffff);
}

static void rc2_mix_round(uint16_t r[4], const struct ccrc2_key *key, int *j)
{
    for (int i = 0; i < 4; i++) {
        uint16_t composite =
            (uint16_t)((r[(i + 3) & 3] & r[(i + 2) & 3]) + (~r[(i + 3) & 3] & r[(i + 1) & 3]));

        r[i] = (uint16_t)(r[i] + key->k[*j] + composite);
        (*j)++;
        r[i] = rc2_rol(r[i], rc2_s[i]);
    }
}

static void rc2_rmix_round(uint16_t r[4], const struct ccrc2_key *key, int *j)
{
    for (int i = 3; i >= 0; i--) {
        uint16_t composite;

        r[i] = rc2_ror(r[i], rc2_s[i]);
        composite =
            (uint16_t)((r[(i + 3) & 3] & r[(i + 2) & 3]) + (~r[(i + 3) & 3] & r[(i + 1) & 3]));
        r[i] = (uint16_t)(r[i] - key->k[*j] - composite);
        (*j)--;
    }
}

static void rc2_mash(uint16_t r[4], const struct ccrc2_key *key)
{
    for (int i = 0; i < 4; i++) {
        r[i] = (uint16_t)(r[i] + key->k[r[(i + 3) & 3] & 63]);
    }
}

static void rc2_rmash(uint16_t r[4], const struct ccrc2_key *key)
{
    for (int i = 3; i >= 0; i--) {
        r[i] = (uint16_t)(r[i] - key->k[r[(i + 3) & 3] & 63]);
    }
}

void ccrc2_encrypt_block(const struct ccrc2_key *key, const void *in, void *out)
{
    const uint8_t *src = in;
    uint8_t *dst = out;
    uint16_t r[4];
    int j = 0;

    for (int i = 0; i < 4; i++) {
        r[i] = rc2_load16(src + 2 * i);
    }
    for (int round = 0; round < 16; round++) {
        rc2_mix_round(r, key, &j);
        if (round == 4 || round == 10) {
            rc2_mash(r, key);
        }
    }
    for (int i = 0; i < 4; i++) {
        rc2_store16(dst + 2 * i, r[i]);
    }
}

void ccrc2_decrypt_block(const struct ccrc2_key *key, const void *in, void *out)
{
    const uint8_t *src = in;
    uint8_t *dst = out;
    uint16_t r[4];
    int j = 63;

    for (int i = 0; i < 4; i++) {
        r[i] = rc2_load16(src + 2 * i);
    }
    for (int round = 15; round >= 0; round--) {
        if (round == 10 || round == 4) {
            rc2_rmash(r, key);
        }
        rc2_rmix_round(r, key, &j);
    }
    for (int i = 0; i < 4; i++) {
        rc2_store16(dst + 2 * i, r[i]);
    }
}
