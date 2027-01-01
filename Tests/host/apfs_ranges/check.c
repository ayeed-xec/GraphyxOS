/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The set of ranges of apfs.kext against an array that has a byte for each offset. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apfs_ranges.h"

#define SPAN 400u
/* An offset near the largest one: nothing may wrap around there. */
#define FAR (UINT64_MAX - SPAN)

static unsigned long checks;
static long allocated;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);                             \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

struct apfs_range *apfs_range_new(void)
{
    struct apfs_range *range = malloc(sizeof(*range));

    if (range == NULL)
        abort();
    allocated++;
    return range;
}

void apfs_range_free(struct apfs_range *range)
{
    allocated--;
    free(range);
}

static uint32_t dice(uint32_t limit)
{
    static uint64_t state = 88172645463325252ull;

    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 20) % limit;
}

static void compare(const struct apfs_ranges *r, const uint8_t *model)
{
    uint32_t ranges = 0;
    uint32_t bytes = 0;

    for (uint32_t i = 0; i < SPAN; i++) {
        bytes += model[i];
        ranges += model[i] && (i == 0 || !model[i - 1]);
    }
    CHECK(r->count == ranges); /* ranges that touch are one */
    CHECK(r->bytes == bytes);
    CHECK(allocated == (long)ranges);
}

static void ask(const struct apfs_ranges *r, const uint8_t *model, uint64_t base)
{
    const uint32_t at = dice(SPAN);
    const uint32_t end = at + 1 + dice(SPAN - at);
    uint32_t to = at;
    uint64_t start;
    uint64_t stop;
    bool in;

    while (to < end && model[to] == model[at])
        to++;
    CHECK(apfs_ranges_run(r, base + at, base + end, &in) == to - at);
    CHECK(in == model[at]);

    for (to = at; to < SPAN && !model[to]; to++)
        ;
    CHECK(apfs_ranges_next(r, base + at, &start, &stop) == (to < SPAN));
    if (to < SPAN) {
        CHECK(start == base + to);
        while (to < SPAN && model[to])
            to++;
        CHECK(stop == base + to);
    }
}

static void random_operations(uint64_t base, uint32_t longest)
{
    uint8_t model[SPAN] = {0};
    struct apfs_ranges r;

    apfs_ranges_init(&r);
    for (int i = 0; i < 60000; i++) {
        const uint32_t at = dice(SPAN);
        uint32_t end = at + dice(longest);
        const uint8_t in = dice(2) != 0;

        end = end > SPAN ? SPAN : end; /* an empty one changes nothing */
        if (in)
            apfs_ranges_add(&r, base + at, base + end);
        else
            apfs_ranges_remove(&r, base + at, base + end);
        memset(model + at, in, end - at);
        compare(&r, model);
        ask(&r, model, base);
    }
    apfs_ranges_remove(&r, 0, UINT64_MAX);
    CHECK(r.count == 0 && r.bytes == 0 && allocated == 0);
}

int main(void)
{
    random_operations(0, 6);
    random_operations(0, 80);
    random_operations(4096, 20);
    random_operations(FAR, 20);
    printf("apfs_ranges: %lu checks, 0 failed\n", checks);
    return 0;
}
