// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Prints the SHA-256 of its argument, or with "-a <count>" of that many 'a'
 * characters, for run.sh to compare with the digests of FIPS 180-4.
 */

#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char *argv[])
{
    uint8_t digest[32];
    if (argc == 3 && strcmp(argv[1], "-a") == 0) {
        size_t count = (size_t)strtoul(argv[2], NULL, 10);
        uint8_t *data = malloc(count == 0 ? 1 : count);
        if (data == NULL) {
            return 1;
        }
        memset(data, 'a', count);
        sha256(data, count, digest);
        free(data);
    }
    else if (argc == 2) {
        sha256((const uint8_t *)argv[1], strlen(argv[1]), digest);
    }
    else {
        return 2;
    }
    for (size_t i = 0; i < sizeof(digest); i++) {
        printf("%02x", digest[i]);
    }
    putchar('\n');
    return 0;
}
