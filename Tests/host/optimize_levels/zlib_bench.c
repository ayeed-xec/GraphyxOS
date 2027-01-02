// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// zlib at one optimisation level: deflate at level 6, or inflate, of generated text.
//
//   zlib_bench deflate|inflate|none <bytes> <repetitions>
//
// "none" does everything but the timed call, so that a count of instructions for
// the whole process can have the setup taken off.
#include "bench.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

int main(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    size_t size = (size_t)strtoul(argv[2], NULL, 10);
    int reps = atoi(argv[3]);
    unsigned char *text = malloc(size);
    uLong bound = compressBound((uLong)size);
    unsigned char *packed = malloc(bound);
    unsigned char *back = malloc(size);
    if (text == NULL || packed == NULL || back == NULL)
        return 1;
    bench_text(text, size);
    uLongf packed_size = bound;
    if (compress2(packed, &packed_size, text, (uLong)size, 6) != Z_OK)
        return 1;

    uint64_t best = UINT64_MAX;
    uint64_t check = packed_size;
    for (int r = 0; r < reps; r++) {
        uint64_t start = bench_now();
        if (strcmp(argv[1], "deflate") == 0) {
            uLongf n = bound;
            if (compress2(packed, &n, text, (uLong)size, 6) != Z_OK || n != packed_size)
                return 1;
        }
        else if (strcmp(argv[1], "inflate") == 0) {
            uLongf n = (uLongf)size;
            if (uncompress(back, &n, packed, packed_size) != Z_OK || n != size)
                return 1;
            check += back[size / 2];
        }
        uint64_t took = bench_now() - start;
        if (took < best)
            best = took;
    }
    if (strcmp(argv[1], "inflate") == 0 && memcmp(text, back, size) != 0)
        return 1;
    bench_report(best, check);
    return 0;
}
