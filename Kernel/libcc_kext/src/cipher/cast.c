/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CAST-128 / CAST5 (RFC 2144). The key schedule in section 2.4 is
 * transcribed literally, one RFC line per source line, because the byte
 * shuffles between the z and x words are easy to get subtly wrong.
 * Round functions f1, f2 and f3 are section 3; the output of the last
 * round swaps the halves.
 */

#include <corecrypto/cast_sbox.h>
#include <corecrypto/cccast.h>

static uint32_t cast_get32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void cast_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t cast_rol32(uint32_t v, unsigned int s)
{
    s &= 31u;
    if (s == 0)
        return v;
    return (v << s) | (v >> (32u - s));
}

static uint32_t cast_f1(uint32_t d, uint32_t km, uint32_t kr)
{
    uint32_t i = cast_rol32(km + d, kr);

    return ((cast_s1[i >> 24] ^ cast_s2[(i >> 16) & 0xffu]) - cast_s3[(i >> 8) & 0xffu]) +
           cast_s4[i & 0xffu];
}

static uint32_t cast_f2(uint32_t d, uint32_t km, uint32_t kr)
{
    uint32_t i = cast_rol32(km ^ d, kr);

    return ((cast_s1[i >> 24] - cast_s2[(i >> 16) & 0xffu]) + cast_s3[(i >> 8) & 0xffu]) ^
           cast_s4[i & 0xffu];
}

static uint32_t cast_f3(uint32_t d, uint32_t km, uint32_t kr)
{
    uint32_t i = cast_rol32(km - d, kr);

    return ((cast_s1[i >> 24] + cast_s2[(i >> 16) & 0xffu]) ^ cast_s3[(i >> 8) & 0xffu]) -
           cast_s4[i & 0xffu];
}

static uint32_t cast_f(unsigned int round, uint32_t d, uint32_t km, uint32_t kr)
{
    switch (round % 3u) {
    case 0:
        return cast_f1(d, km, kr);
    case 1:
        return cast_f2(d, km, kr);
    default:
        return cast_f3(d, km, kr);
    }
}

static void cast_schedule(const uint8_t x0[16], struct cccast_key *key)
{
    uint8_t x[16], z[16];
    uint32_t k[32];

    cc_memcpy(x, x0, sizeof(x));

    cast_put32(z + 0, cast_get32(x + 0) ^ cast_s5[x[0xd]] ^ cast_s6[x[0xf]] ^ cast_s7[x[0xc]] ^
                          cast_s8[x[0xe]] ^ cast_s7[x[8]]);
    cast_put32(z + 4, cast_get32(x + 8) ^ cast_s5[z[0]] ^ cast_s6[z[2]] ^ cast_s7[z[1]] ^
                          cast_s8[z[3]] ^ cast_s8[x[0xa]]);
    cast_put32(z + 8, cast_get32(x + 12) ^ cast_s5[z[7]] ^ cast_s6[z[6]] ^ cast_s7[z[5]] ^
                          cast_s8[z[4]] ^ cast_s5[x[9]]);
    cast_put32(z + 12, cast_get32(x + 4) ^ cast_s5[z[10]] ^ cast_s6[z[9]] ^ cast_s7[z[11]] ^
                           cast_s8[z[8]] ^ cast_s6[x[0xb]]);
    k[0] = cast_s5[z[8]] ^ cast_s6[z[9]] ^ cast_s7[z[7]] ^ cast_s8[z[6]] ^ cast_s5[z[2]];
    k[1] = cast_s5[z[10]] ^ cast_s6[z[11]] ^ cast_s7[z[5]] ^ cast_s8[z[4]] ^ cast_s6[z[6]];
    k[2] = cast_s5[z[12]] ^ cast_s6[z[13]] ^ cast_s7[z[3]] ^ cast_s8[z[2]] ^ cast_s7[z[9]];
    k[3] = cast_s5[z[14]] ^ cast_s6[z[15]] ^ cast_s7[z[1]] ^ cast_s8[z[0]] ^ cast_s8[z[12]];

    cast_put32(x + 0, cast_get32(z + 8) ^ cast_s5[z[5]] ^ cast_s6[z[7]] ^ cast_s7[z[4]] ^
                          cast_s8[z[6]] ^ cast_s7[z[0]]);
    cast_put32(x + 4, cast_get32(z + 0) ^ cast_s5[x[0]] ^ cast_s6[x[2]] ^ cast_s7[x[1]] ^
                          cast_s8[x[3]] ^ cast_s8[z[2]]);
    cast_put32(x + 8, cast_get32(z + 4) ^ cast_s5[x[7]] ^ cast_s6[x[6]] ^ cast_s7[x[5]] ^
                          cast_s8[x[4]] ^ cast_s5[z[1]]);
    cast_put32(x + 12, cast_get32(z + 12) ^ cast_s5[x[10]] ^ cast_s6[x[9]] ^ cast_s7[x[11]] ^
                           cast_s8[x[8]] ^ cast_s6[z[3]]);
    k[4] = cast_s5[x[3]] ^ cast_s6[x[2]] ^ cast_s7[x[12]] ^ cast_s8[x[13]] ^ cast_s5[x[8]];
    k[5] = cast_s5[x[1]] ^ cast_s6[x[0]] ^ cast_s7[x[14]] ^ cast_s8[x[15]] ^ cast_s6[x[13]];
    k[6] = cast_s5[x[7]] ^ cast_s6[x[6]] ^ cast_s7[x[8]] ^ cast_s8[x[9]] ^ cast_s7[x[3]];
    k[7] = cast_s5[x[5]] ^ cast_s6[x[4]] ^ cast_s7[x[10]] ^ cast_s8[x[11]] ^ cast_s8[x[7]];

    cast_put32(z + 0, cast_get32(x + 0) ^ cast_s5[x[0xd]] ^ cast_s6[x[0xf]] ^ cast_s7[x[0xc]] ^
                          cast_s8[x[0xe]] ^ cast_s7[x[8]]);
    cast_put32(z + 4, cast_get32(x + 8) ^ cast_s5[z[0]] ^ cast_s6[z[2]] ^ cast_s7[z[1]] ^
                          cast_s8[z[3]] ^ cast_s8[x[0xa]]);
    cast_put32(z + 8, cast_get32(x + 12) ^ cast_s5[z[7]] ^ cast_s6[z[6]] ^ cast_s7[z[5]] ^
                          cast_s8[z[4]] ^ cast_s5[x[9]]);
    cast_put32(z + 12, cast_get32(x + 4) ^ cast_s5[z[10]] ^ cast_s6[z[9]] ^ cast_s7[z[11]] ^
                           cast_s8[z[8]] ^ cast_s6[x[0xb]]);
    k[8] = cast_s5[z[3]] ^ cast_s6[z[2]] ^ cast_s7[z[12]] ^ cast_s8[z[13]] ^ cast_s5[z[9]];
    k[9] = cast_s5[z[1]] ^ cast_s6[z[0]] ^ cast_s7[z[14]] ^ cast_s8[z[15]] ^ cast_s6[z[12]];
    k[10] = cast_s5[z[7]] ^ cast_s6[z[6]] ^ cast_s7[z[8]] ^ cast_s8[z[9]] ^ cast_s7[z[2]];
    k[11] = cast_s5[z[5]] ^ cast_s6[z[4]] ^ cast_s7[z[10]] ^ cast_s8[z[11]] ^ cast_s8[z[6]];

    cast_put32(x + 0, cast_get32(z + 8) ^ cast_s5[z[5]] ^ cast_s6[z[7]] ^ cast_s7[z[4]] ^
                          cast_s8[z[6]] ^ cast_s7[z[0]]);
    cast_put32(x + 4, cast_get32(z + 0) ^ cast_s5[x[0]] ^ cast_s6[x[2]] ^ cast_s7[x[1]] ^
                          cast_s8[x[3]] ^ cast_s8[z[2]]);
    cast_put32(x + 8, cast_get32(z + 4) ^ cast_s5[x[7]] ^ cast_s6[x[6]] ^ cast_s7[x[5]] ^
                          cast_s8[x[4]] ^ cast_s5[z[1]]);
    cast_put32(x + 12, cast_get32(z + 12) ^ cast_s5[x[10]] ^ cast_s6[x[9]] ^ cast_s7[x[11]] ^
                           cast_s8[x[8]] ^ cast_s6[z[3]]);
    k[12] = cast_s5[x[8]] ^ cast_s6[x[9]] ^ cast_s7[x[7]] ^ cast_s8[x[6]] ^ cast_s5[x[3]];
    k[13] = cast_s5[x[10]] ^ cast_s6[x[11]] ^ cast_s7[x[5]] ^ cast_s8[x[4]] ^ cast_s6[x[7]];
    k[14] = cast_s5[x[12]] ^ cast_s6[x[13]] ^ cast_s7[x[3]] ^ cast_s8[x[2]] ^ cast_s7[x[8]];
    k[15] = cast_s5[x[14]] ^ cast_s6[x[15]] ^ cast_s7[x[1]] ^ cast_s8[x[0]] ^ cast_s8[x[13]];

    cast_put32(z + 0, cast_get32(x + 0) ^ cast_s5[x[0xd]] ^ cast_s6[x[0xf]] ^ cast_s7[x[0xc]] ^
                          cast_s8[x[0xe]] ^ cast_s7[x[8]]);
    cast_put32(z + 4, cast_get32(x + 8) ^ cast_s5[z[0]] ^ cast_s6[z[2]] ^ cast_s7[z[1]] ^
                          cast_s8[z[3]] ^ cast_s8[x[0xa]]);
    cast_put32(z + 8, cast_get32(x + 12) ^ cast_s5[z[7]] ^ cast_s6[z[6]] ^ cast_s7[z[5]] ^
                          cast_s8[z[4]] ^ cast_s5[x[9]]);
    cast_put32(z + 12, cast_get32(x + 4) ^ cast_s5[z[10]] ^ cast_s6[z[9]] ^ cast_s7[z[11]] ^
                           cast_s8[z[8]] ^ cast_s6[x[0xb]]);
    k[16] = cast_s5[z[8]] ^ cast_s6[z[9]] ^ cast_s7[z[7]] ^ cast_s8[z[6]] ^ cast_s5[z[2]];
    k[17] = cast_s5[z[10]] ^ cast_s6[z[11]] ^ cast_s7[z[5]] ^ cast_s8[z[4]] ^ cast_s6[z[6]];
    k[18] = cast_s5[z[12]] ^ cast_s6[z[13]] ^ cast_s7[z[3]] ^ cast_s8[z[2]] ^ cast_s7[z[9]];
    k[19] = cast_s5[z[14]] ^ cast_s6[z[15]] ^ cast_s7[z[1]] ^ cast_s8[z[0]] ^ cast_s8[z[12]];

    cast_put32(x + 0, cast_get32(z + 8) ^ cast_s5[z[5]] ^ cast_s6[z[7]] ^ cast_s7[z[4]] ^
                          cast_s8[z[6]] ^ cast_s7[z[0]]);
    cast_put32(x + 4, cast_get32(z + 0) ^ cast_s5[x[0]] ^ cast_s6[x[2]] ^ cast_s7[x[1]] ^
                          cast_s8[x[3]] ^ cast_s8[z[2]]);
    cast_put32(x + 8, cast_get32(z + 4) ^ cast_s5[x[7]] ^ cast_s6[x[6]] ^ cast_s7[x[5]] ^
                          cast_s8[x[4]] ^ cast_s5[z[1]]);
    cast_put32(x + 12, cast_get32(z + 12) ^ cast_s5[x[10]] ^ cast_s6[x[9]] ^ cast_s7[x[11]] ^
                           cast_s8[x[8]] ^ cast_s6[z[3]]);
    k[20] = cast_s5[x[3]] ^ cast_s6[x[2]] ^ cast_s7[x[12]] ^ cast_s8[x[13]] ^ cast_s5[x[8]];
    k[21] = cast_s5[x[1]] ^ cast_s6[x[0]] ^ cast_s7[x[14]] ^ cast_s8[x[15]] ^ cast_s6[x[13]];
    k[22] = cast_s5[x[7]] ^ cast_s6[x[6]] ^ cast_s7[x[8]] ^ cast_s8[x[9]] ^ cast_s7[x[3]];
    k[23] = cast_s5[x[5]] ^ cast_s6[x[4]] ^ cast_s7[x[10]] ^ cast_s8[x[11]] ^ cast_s8[x[7]];

    cast_put32(z + 0, cast_get32(x + 0) ^ cast_s5[x[0xd]] ^ cast_s6[x[0xf]] ^ cast_s7[x[0xc]] ^
                          cast_s8[x[0xe]] ^ cast_s7[x[8]]);
    cast_put32(z + 4, cast_get32(x + 8) ^ cast_s5[z[0]] ^ cast_s6[z[2]] ^ cast_s7[z[1]] ^
                          cast_s8[z[3]] ^ cast_s8[x[0xa]]);
    cast_put32(z + 8, cast_get32(x + 12) ^ cast_s5[z[7]] ^ cast_s6[z[6]] ^ cast_s7[z[5]] ^
                          cast_s8[z[4]] ^ cast_s5[x[9]]);
    cast_put32(z + 12, cast_get32(x + 4) ^ cast_s5[z[10]] ^ cast_s6[z[9]] ^ cast_s7[z[11]] ^
                           cast_s8[z[8]] ^ cast_s6[x[0xb]]);
    k[24] = cast_s5[z[3]] ^ cast_s6[z[2]] ^ cast_s7[z[12]] ^ cast_s8[z[13]] ^ cast_s5[z[9]];
    k[25] = cast_s5[z[1]] ^ cast_s6[z[0]] ^ cast_s7[z[14]] ^ cast_s8[z[15]] ^ cast_s6[z[12]];
    k[26] = cast_s5[z[7]] ^ cast_s6[z[6]] ^ cast_s7[z[8]] ^ cast_s8[z[9]] ^ cast_s7[z[2]];
    k[27] = cast_s5[z[5]] ^ cast_s6[z[4]] ^ cast_s7[z[10]] ^ cast_s8[z[11]] ^ cast_s8[z[6]];

    cast_put32(x + 0, cast_get32(z + 8) ^ cast_s5[z[5]] ^ cast_s6[z[7]] ^ cast_s7[z[4]] ^
                          cast_s8[z[6]] ^ cast_s7[z[0]]);
    cast_put32(x + 4, cast_get32(z + 0) ^ cast_s5[x[0]] ^ cast_s6[x[2]] ^ cast_s7[x[1]] ^
                          cast_s8[x[3]] ^ cast_s8[z[2]]);
    cast_put32(x + 8, cast_get32(z + 4) ^ cast_s5[x[7]] ^ cast_s6[x[6]] ^ cast_s7[x[5]] ^
                          cast_s8[x[4]] ^ cast_s5[z[1]]);
    cast_put32(x + 12, cast_get32(z + 12) ^ cast_s5[x[10]] ^ cast_s6[x[9]] ^ cast_s7[x[11]] ^
                           cast_s8[x[8]] ^ cast_s6[z[3]]);
    k[28] = cast_s5[x[8]] ^ cast_s6[x[9]] ^ cast_s7[x[7]] ^ cast_s8[x[6]] ^ cast_s5[x[3]];
    k[29] = cast_s5[x[10]] ^ cast_s6[x[11]] ^ cast_s7[x[5]] ^ cast_s8[x[4]] ^ cast_s6[x[7]];
    k[30] = cast_s5[x[12]] ^ cast_s6[x[13]] ^ cast_s7[x[3]] ^ cast_s8[x[2]] ^ cast_s7[x[8]];
    k[31] = cast_s5[x[14]] ^ cast_s6[x[15]] ^ cast_s7[x[1]] ^ cast_s8[x[0]] ^ cast_s8[x[13]];

    for (unsigned int i = 0; i < 16; i++) {
        key->km[i] = k[i];
        key->kr[i] = k[16 + i];
    }
    cc_clear(sizeof(x), x);
    cc_clear(sizeof(z), z);
    cc_clear(sizeof(k), k);
}

void cccast_init(struct cccast_key *key, size_t key_len, const void *key_bytes)
{
    uint8_t raw[16];

    cc_memset(raw, 0, sizeof(raw));
    if (key_len > sizeof(raw))
        key_len = sizeof(raw);
    cc_memcpy(raw, key_bytes, key_len);

    key->rounds = (key_len * 8u <= 80u) ? 12u : 16u;
    cast_schedule(raw, key);
    cc_clear(sizeof(raw), raw);
}

void cccast_encrypt_block(const struct cccast_key *key, const void *in, void *out)
{
    const uint8_t *p = in;
    uint8_t *q = out;
    uint32_t l = cast_get32(p);
    uint32_t r = cast_get32(p + 4);

    for (unsigned int i = 0; i < key->rounds; i++) {
        uint32_t t = l ^ cast_f(i, r, key->km[i], key->kr[i]);

        l = r;
        r = t;
    }

    cast_put32(q, r);
    cast_put32(q + 4, l);
}

void cccast_decrypt_block(const struct cccast_key *key, const void *in, void *out)
{
    const uint8_t *p = in;
    uint8_t *q = out;
    uint32_t l = cast_get32(p + 4);
    uint32_t r = cast_get32(p);

    for (unsigned int i = key->rounds; i-- > 0;) {
        uint32_t t = r ^ cast_f(i, l, key->km[i], key->kr[i]);

        r = l;
        l = t;
    }

    cast_put32(q, l);
    cast_put32(q + 4, r);
}
