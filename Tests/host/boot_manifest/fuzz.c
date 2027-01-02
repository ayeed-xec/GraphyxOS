// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The manifest verifier on bytes nobody signed. With libFuzzer the input is
// the whole file, and a second pass gives it a valid signature so the parser
// behind the signature check is reached too. Standalone (FUZZ_STANDALONE) a
// fixed generator alters a good manifest the same two ways.
#include "manifest.h"
#include "policy.h"

#include <corecrypto/cced25519.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// RFC 8032 section 7.1, TEST 1.
static const uint8_t seed[32] = {0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60, 0xba, 0x84, 0x4a,
                                 0xf4, 0x92, 0xec, 0x2c, 0xc4, 0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32,
                                 0x69, 0x19, 0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60};
static const uint8_t public_key[32] = {
    0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe, 0xd3, 0xc9, 0x64, 0x07, 0x3a,
    0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6, 0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68, 0xf7, 0x07, 0x51, 0x1a};
static const struct manifest_key ring[] = {{1, public_key}, {2, public_key}};

static unsigned long accepted_signed;

// What an accepted manifest must satisfy, whatever its bytes were.
static void hold(const struct boot_manifest *m)
{
    if (!m->objects[MANIFEST_KERNEL].present ||
        m->command_line_length > MANIFEST_COMMAND_LINE_MAX ||
        m->command_line[m->command_line_length] != 0 ||
        strlen(m->command_line) != m->command_line_length ||
        policy_check(m->key_id, m->policy, m->command_line, m->command_line_length) != POLICY_OK)
        abort();
    for (int k = 0; k < MANIFEST_OBJECTS; k++) {
        if (m->objects[k].present &&
            (m->objects[k].size == 0 ||
             m->objects[k].size > manifest_object_limit((enum manifest_object)k)))
            abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static struct boot_manifest m;
    // As it came: unsigned bytes must never be accepted.
    uint8_t *copy = malloc(size + 1);
    if (copy == NULL)
        return 0;
    memcpy(copy, data, size);
    if (manifest_verify(copy, size, ring, 2, MANIFEST_ARCH_X86_64, &m).reason == TRUST_OK)
        abort();
    // Signed: the parser sees bytes a signer could have written.
    if (size >= 192 && size <= MANIFEST_MAX_BYTES) {
        memcpy(copy, "BOOTMNFT", 8);
        copy[8] = 1;
        copy[9] = copy[10] = copy[11] = 0;
        copy[12] = (uint8_t)size;
        copy[13] = (uint8_t)(size >> 8);
        copy[14] = copy[15] = 0;
        copy[16] = (uint8_t)(1 + (copy[16] & 1));
        copy[17] = copy[18] = copy[19] = 0;
        cced25519_sign(copy + size - 64, copy, size - 64, seed);
        if (manifest_verify(copy, size, ring, 2, MANIFEST_ARCH_X86_64, &m).reason == TRUST_OK) {
            hold(&m);
            accepted_signed++;
        }
    }
    free(copy);
    return 0;
}

#ifdef FUZZ_STANDALONE
static uint64_t state = 0x9e3779b97f4a7c15ull;

static uint32_t next(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 16);
}

int main(void)
{
    // A good developer manifest with three objects to start from.
    static const char line[] = "serial=3 -v rd=md0";
    uint8_t base[MANIFEST_MAX_BYTES];
    size_t body = 64 + 3 * 64 + sizeof(line) - 1;
    memset(base, 0, sizeof(base));
    memcpy(base, "BOOTMNFT", 8);
    base[8] = 1;
    base[12] = (uint8_t)(body + 64);
    base[13] = (uint8_t)((body + 64) >> 8);
    base[16] = 2;
    base[20] = 0x07;
    base[23] = 0x01;
    base[32] = 1;
    base[56] = 3;
    base[60] = sizeof(line) - 1;
    memcpy(base + 64, "krnl", 4);
    memcpy(base + 128, "trst", 4);
    memcpy(base + 192, "rdsk", 4);
    base[64 + 8] = base[128 + 8] = base[192 + 8] = 9;
    memcpy(base + 256, line, sizeof(line) - 1);
    cced25519_sign(base + body, base, body, seed);
    static struct boot_manifest m;
    if (manifest_verify(base, body + 64, ring, 2, MANIFEST_ARCH_X86_64, &m).reason != TRUST_OK) {
        printf("boot_manifest fuzz: the starting manifest is refused\n");
        return 1;
    }

    const unsigned long rounds = 20000;
    for (unsigned long r = 0; r < rounds; r++) {
        uint8_t buf[MANIFEST_MAX_BYTES + 8];
        size_t size = body + 64;
        memcpy(buf, base, size);
        memset(buf + size, 0, sizeof(buf) - size);
        uint32_t changes = 1 + next() % 4;
        for (uint32_t c = 0; c < changes; c++) {
            size_t at = next() % (body + 64);
            // Mostly the fields behind the signature check.
            if (next() % 4 != 0)
                at = 16 + next() % (body - 16);
            buf[at] = (uint8_t)(next() % 3 == 0 ? next() : buf[at] ^ (1u << (next() % 8)));
        }
        if (next() % 16 == 0)
            size = 150 + next() % 400;
        // A change that wrote a byte's old value back altered nothing.
        if (size == body + 64 && memcmp(buf, base, size) == 0)
            continue;
        LLVMFuzzerTestOneInput(buf, size);
    }
    if (accepted_signed == 0 || accepted_signed == rounds) {
        printf("boot_manifest fuzz: %lu of %lu signed inputs accepted\n", accepted_signed, rounds);
        return 1;
    }
    printf("boot_manifest fuzz: %lu rounds, %lu signed inputs accepted, none wrongly\n", rounds,
           accepted_signed);
    return 0;
}
#endif
