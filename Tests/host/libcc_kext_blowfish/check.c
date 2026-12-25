/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Blowfish: the published Eric Young vector set (schneier.com, vectors-2.txt)
 * in both directions, then CBC checked as a property - the first ciphertext
 * block must be the ECB of the plaintext block XORed with the IV, and the
 * round trip must return the plaintext.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccblowfish.h>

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
        printf("FAIL %s\n", what);
        failed++;
    }
}

static uint32_t load_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void store_be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void ecb(const char *what, const uint8_t *key, const uint8_t *plain, const uint8_t *want)
{
    struct ccblowfish_key sched;
    uint32_t l;
    uint32_t r;
    uint8_t got[8];

    ccblowfish_init(&sched, 8, key);
    l = load_be(plain);
    r = load_be(plain + 4);
    ccblowfish_encrypt_block(&sched, &l, &r);
    store_be(got, l);
    store_be(got + 4, r);
    if (memcmp(got, want, 8) != 0) {
        printf("FAIL %s encrypt\n", what);
        printf("  want ");
        for (int i = 0; i < 8; i++) {
            printf("%02x", want[i]);
        }
        printf("\n  got  ");
        for (int i = 0; i < 8; i++) {
            printf("%02x", got[i]);
        }
        printf("\n");
        failed++;
        return;
    }
    passed++;

    l = load_be(want);
    r = load_be(want + 4);
    ccblowfish_decrypt_block(&sched, &l, &r);
    store_be(got, l);
    store_be(got + 4, r);
    ok(memcmp(got, plain, 8) == 0, what);
}

int main(void)
{
    static const uint8_t k1[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t k2[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    static const uint8_t k3[8] = {0x30, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t k4[8] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11};
    static const uint8_t k5[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static const uint8_t p1[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t p2[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    static const uint8_t p3[8] = {0x10, 0, 0, 0, 0, 0, 0, 0x01};
    static const uint8_t c1[8] = {0x4e, 0xf9, 0x97, 0x45, 0x61, 0x98, 0xdd, 0x78};
    static const uint8_t c2[8] = {0x51, 0x86, 0x6f, 0xd5, 0xb8, 0x5e, 0xcb, 0x8a};
    static const uint8_t c3[8] = {0x7d, 0x85, 0x6f, 0x9a, 0x61, 0x30, 0x63, 0xf2};
    static const uint8_t c4[8] = {0x24, 0x66, 0xdd, 0x87, 0x8b, 0x96, 0x3c, 0x9d};
    static const uint8_t c5[8] = {0x61, 0xf9, 0xc3, 0x80, 0x22, 0x81, 0xb0, 0x96};
    static const uint8_t cbc_key[16] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
                                        0xf0, 0xe1, 0xd2, 0xc3, 0xb4, 0xa5, 0x96, 0x87};
    static const uint8_t cbc_iv[8] = {0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10};
    static const uint8_t plain[32] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k',
                                      'l', 'm', 'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v',
                                      'w', 'x', 'y', 'z', '0', '1', '2', '3', '4', '5'};
    uint8_t data[32];
    uint8_t iv[16];
    uint8_t first[8];
    uint8_t want_first[8];
    struct ccblowfish_key sched;
    uint32_t l;
    uint32_t r;

    ecb("blowfish zero key", k1, p1, c1);
    ecb("blowfish ff key", k2, p2, c2);
    ecb("blowfish 0x30 key", k3, p3, c3);
    ecb("blowfish repeating key", k4, k4, c4);
    ecb("blowfish key 0123456789abcdef", k5, k4, c5);

    ccblowfish_init(&sched, 16, cbc_key);
    cc_memset(iv, 0, sizeof(iv));
    cc_memcpy(iv, cbc_iv, 8);
    cc_memcpy(data, plain, sizeof(data));
    ccblowfish_encrypt_cbc(&sched, iv, sizeof(data), data, data);
    cc_memcpy(first, data, 8);

    l = load_be(plain) ^ load_be(cbc_iv);
    r = load_be(plain + 4) ^ load_be(cbc_iv + 4);
    ccblowfish_encrypt_block(&sched, &l, &r);
    store_be(want_first, l);
    store_be(want_first + 4, r);
    ok(memcmp(first, want_first, 8) == 0, "blowfish cbc chains through the iv");

    cc_memset(iv, 0, sizeof(iv));
    cc_memcpy(iv, cbc_iv, 8);
    ccblowfish_decrypt_cbc(&sched, iv, sizeof(data), data, data);
    ok(memcmp(data, plain, sizeof(data)) == 0, "blowfish cbc round trip");

    printf("libcc_kext_blowfish: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
