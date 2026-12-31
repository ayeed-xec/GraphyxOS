// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// XXH64 against values other programs publish: the reference implementation's
// own self-test (a buffer it generates, at lengths on each path through the
// algorithm) and the examples in the documentation of Python's xxhash.
#include <stdio.h>
#include <string.h>

#include "xxh64.h"

static int checks, failed;

static void check(const char *what, uint64_t got, uint64_t want)
{
    checks++;
    if (got != want) {
        failed++;
        printf("FAIL: %s: %016llx, not %016llx\n", what, (unsigned long long)got,
               (unsigned long long)want);
    }
}

int main(void)
{
    static const uint64_t seed = 2654435761u;
    uint8_t buffer[222];
    uint64_t generator = seed;

    for (size_t i = 0; i < sizeof(buffer); i++) {
        buffer[i] = (uint8_t)(generator >> 56);
        generator *= 11400714785074694797ull;
    }
    check("0 bytes", xxh64(buffer, 0, 0), 0xef46db3751d8e999);
    check("0 bytes, seed", xxh64(buffer, 0, seed), 0xac75fda2929b17ef);
    check("1 byte", xxh64(buffer, 1, 0), 0xe934a84adb052768);
    check("1 byte, seed", xxh64(buffer, 1, seed), 0x5014607643a9b4c3);
    check("4 bytes", xxh64(buffer, 4, 0), 0x9136a0dca57457ee);
    check("14 bytes", xxh64(buffer, 14, 0), 0x8282dcc4994e35c8);
    check("14 bytes, seed", xxh64(buffer, 14, seed), 0xc3bd6bf63deb6df0);
    check("222 bytes", xxh64(buffer, 222, 0), 0xb641ae8cb691c174);
    check("222 bytes, seed", xxh64(buffer, 222, seed), 0x20cb8ab7ae10c14a);
    check("a string", xxh64("xxhash", 6, 0), 0x32dd38952c4bc720);
    check("a string, seed", xxh64("xxhash", 6, 20141025), 0xb559b98d844e0635);
    printf("iographics_support: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
