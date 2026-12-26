/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* malloc, of the sizes each of its zones serves. */

#include <malloc/malloc.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"

#define BLOCKS 2000

static size_t size_of(size_t i)
{
    /* Up to 128 KiB, small ones more often. */
    return (i * 2654435761u >> 7) % (1u << (4 + i % 14)) + 1;
}

static int holds(const unsigned char *block, size_t size, unsigned char value)
{
    for (size_t i = 0; i < size; i++) {
        if (block[i] != value)
            return 0;
    }
    return 1;
}

int main(void)
{
    static unsigned char *blocks[BLOCKS];
    size_t wrong = 0;
    size_t small = 0;
    size_t unaligned = 0;
    void *aligned = NULL;
    unsigned char *large;

    for (size_t i = 0; i < BLOCKS; i++) {
        blocks[i] = malloc(size_of(i));
        if (blocks[i] == NULL)
            abort();
        small += malloc_size(blocks[i]) < size_of(i);
        unaligned += (uintptr_t)blocks[i] % 16 != 0;
        memset(blocks[i], (int)(i % 251), size_of(i));
    }
    /* Every other one is freed and made anew, so that the zones use space again. */
    for (size_t i = 0; i < BLOCKS; i += 2) {
        wrong += !holds(blocks[i], size_of(i), (unsigned char)(i % 251));
        free(blocks[i]);
    }
    for (size_t i = 0; i < BLOCKS; i += 2) {
        blocks[i] = calloc(1, size_of(i));
        wrong += blocks[i] == NULL || !holds(blocks[i], size_of(i), 0);
    }
    for (size_t i = 1; i < BLOCKS; i += 2) {
        blocks[i] = realloc(blocks[i], size_of(i) * 3);
        wrong += blocks[i] == NULL || !holds(blocks[i], size_of(i), (unsigned char)(i % 251));
    }
    CHECK(wrong == 0);
    CHECK(small == 0);
    CHECK(unaligned == 0);
    for (size_t i = 0; i < BLOCKS; i++)
        free(blocks[i]);

    large = calloc(1, 64u << 20);
    CHECK(large != NULL && large[0] == 0 && large[(64u << 20) - 1] == 0);
    if (large != NULL)
        memset(large, 7, 64u << 20);
    CHECK(large != NULL && large[(64u << 20) - 1] == 7);
    free(large);
    CHECK(posix_memalign(&aligned, 65536, 100) == 0 && (uintptr_t)aligned % 65536 == 0);
    free(aligned);
    CHECK(malloc_zone_from_ptr(blocks) == NULL);
    return finish("memory");
}
