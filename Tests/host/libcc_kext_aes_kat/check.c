/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES known-answer tests against the standards: FIPS 197 Appendix C (one block
 * at each key size) and NIST SP 800-38A F.1.1 (ECB-AES128, four blocks). Every
 * vector is checked in both directions, plus a round trip at each key size on
 * a block that is neither all zeros nor one of the published plaintexts.
 *
 * Only the public <corecrypto/ccaes.h> interface is used, so the suite holds
 * for any conforming implementation of the block cipher.
 */

#include <corecrypto/ccaes.h>

#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

static void result(int ok, const char *name)
{
    if (ok != 0) {
        passed++;
        printf("ok   %s\n", name);
    }
    else {
        failed++;
        printf("FAIL %s\n", name);
    }
}

static int nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* Decode hex into out; returns the byte count, or (size_t)-1 on bad input. */
static size_t from_hex(uint8_t *out, size_t cap, const char *hex)
{
    size_t len = strlen(hex);
    size_t n;

    if (len % 2 != 0) {
        return (size_t)-1;
    }
    n = len / 2;
    if (n > cap) {
        return (size_t)-1;
    }
    for (size_t i = 0; i < n; i++) {
        int hi = nibble(hex[2 * i]);
        int lo = nibble(hex[2 * i + 1]);

        if (hi < 0 || lo < 0) {
            return (size_t)-1;
        }
        out[i] = (uint8_t)((unsigned)hi << 4 | (unsigned)lo);
    }
    return n;
}

/* One key, one plaintext/ciphertext pair: encrypt then decrypt. */
static void vector(const char *name, const char *key_hex, const char *pt_hex, const char *ct_hex)
{
    struct ccaes_key key;
    uint8_t raw[32];
    uint8_t pt[CCAES_BLOCK_SIZE];
    uint8_t ct[CCAES_BLOCK_SIZE];
    uint8_t got[CCAES_BLOCK_SIZE];
    size_t key_len = from_hex(raw, sizeof(raw), key_hex);
    size_t pt_len = from_hex(pt, sizeof(pt), pt_hex);
    size_t ct_len = from_hex(ct, sizeof(ct), ct_hex);
    char label[160];

    if (key_len == (size_t)-1 || pt_len != CCAES_BLOCK_SIZE || ct_len != CCAES_BLOCK_SIZE) {
        result(0, name);
        return;
    }

    ccaes_expand_key(&key, key_len, raw);
    ccaes_encrypt_block(&key, pt, got);
    snprintf(label, sizeof(label), "%s encrypt", name);
    result(memcmp(got, ct, CCAES_BLOCK_SIZE) == 0, label);

    ccaes_decrypt_block(&key, ct, got);
    snprintf(label, sizeof(label), "%s decrypt", name);
    result(memcmp(got, pt, CCAES_BLOCK_SIZE) == 0, label);
}

/* Fresh key schedule at key_len, a block unlike the published plaintexts, and
 * the two directions back to the start. */
static void roundtrip(size_t key_len)
{
    static const uint8_t block[CCAES_BLOCK_SIZE] = {0x10, 0x32, 0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe,
                                                    0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    struct ccaes_key key;
    uint8_t raw[32];
    uint8_t enc[CCAES_BLOCK_SIZE];
    uint8_t dec[CCAES_BLOCK_SIZE];
    char label[80];

    for (size_t i = 0; i < key_len; i++) {
        raw[i] = (uint8_t)(i * 7 + 3);
    }
    ccaes_expand_key(&key, key_len, raw);
    ccaes_encrypt_block(&key, block, enc);
    ccaes_decrypt_block(&key, enc, dec);
    snprintf(label, sizeof(label), "round trip AES-%u", (unsigned)(key_len * 8));
    result(memcmp(enc, block, CCAES_BLOCK_SIZE) != 0 && memcmp(dec, block, CCAES_BLOCK_SIZE) == 0,
           label);
}

int main(void)
{
    /* FIPS 197 Appendix C.1-C.3: one block, 128-, 192- and 256-bit keys. */
    vector("FIPS 197 C.1", "000102030405060708090a0b0c0d0e0f", "00112233445566778899aabbccddeeff",
           "69c4e0d86a7b0430d8cdb78070b4c55a");
    vector("FIPS 197 C.2", "000102030405060708090a0b0c0d0e0f1011121314151617",
           "00112233445566778899aabbccddeeff", "dda97ca4864cdfe06eaf70a0ec0d7191");
    vector("FIPS 197 C.3", "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
           "00112233445566778899aabbccddeeff", "8ea2b7ca516745bfeafc49904b496089");

    /* NIST SP 800-38A F.1.1 ECB-AES128: four consecutive blocks. */
    vector("SP 800-38A F.1.1 block 1", "2b7e151628aed2a6abf7158809cf4f3c",
           "6bc1bee22e409f96e93d7e117393172a", "3ad77bb40d7a3660a89ecaf32466ef97");
    vector("SP 800-38A F.1.1 block 2", "2b7e151628aed2a6abf7158809cf4f3c",
           "ae2d8a571e03ac9c9eb76fac45af8e51", "f5d3d58503b9699de785895a96fdbaaf");
    vector("SP 800-38A F.1.1 block 3", "2b7e151628aed2a6abf7158809cf4f3c",
           "30c81c46a35ce411e5fbc1191a0a52ef", "43b1cd7f598ece23881b00e3ed030688");
    vector("SP 800-38A F.1.1 block 4", "2b7e151628aed2a6abf7158809cf4f3c",
           "f69f2445df4f9b17ad2b417be66c3710", "7b0c785e27e8ad3f8223207104725dd4");

    /* Round trips at all three key sizes. */
    roundtrip(16);
    roundtrip(24);
    roundtrip(32);

    printf("libcc_kext_aes_kat: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
