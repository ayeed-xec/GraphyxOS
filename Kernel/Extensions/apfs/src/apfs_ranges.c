/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "apfs_ranges.h"

static int range_order(const struct apfs_range *a, const struct apfs_range *b)
{
    return a->start < b->start ? -1 : a->start > b->start;
}

RB_PROTOTYPE_SC(static __attribute__((unused)), apfs_range_tree, apfs_range, link, range_order);
RB_GENERATE(apfs_range_tree, apfs_range, link, range_order)

void apfs_ranges_init(struct apfs_ranges *r)
{
    RB_INIT(&r->tree);
    r->count = 0;
    r->bytes = 0;
}

/* The first range that ends after an offset. */
static struct apfs_range *first_after(const struct apfs_ranges *r, uint64_t offset)
{
    struct apfs_range *at = RB_ROOT(&r->tree);
    struct apfs_range *found = NULL;

    while (at != NULL) {
        if (at->end > offset) {
            found = at;
            at = RB_LEFT(at, link);
        }
        else {
            at = RB_RIGHT(at, link);
        }
    }
    return found;
}

static void drop(struct apfs_ranges *r, struct apfs_range *range)
{
    RB_REMOVE(apfs_range_tree, &r->tree, range);
    r->count--;
    r->bytes -= range->end - range->start;
    apfs_range_free(range);
}

static void insert(struct apfs_ranges *r, uint64_t start, uint64_t end)
{
    struct apfs_range *range = apfs_range_new();

    range->start = start;
    range->end = end;
    RB_INSERT(apfs_range_tree, &r->tree, range);
    r->count++;
    r->bytes += end - start;
}

void apfs_ranges_add(struct apfs_ranges *r, uint64_t start, uint64_t end)
{
    struct apfs_range *range;
    struct apfs_range *next;

    if (start >= end)
        return;
    range = first_after(r, start == 0 ? 0 : start - 1);
    if (range == NULL || range->start > end) {
        insert(r, start, end);
        return;
    }
    /* It takes in the new one, and all that this one reaches. */
    if (start < range->start) {
        r->bytes += range->start - start;
        range->start = start; /* still after the one before it */
    }
    while ((next = RB_NEXT(apfs_range_tree, &r->tree, range)) != NULL && next->start <= end) {
        if (next->end > end)
            end = next->end;
        drop(r, next);
    }
    if (end > range->end) {
        r->bytes += end - range->end;
        range->end = end;
    }
}

void apfs_ranges_remove(struct apfs_ranges *r, uint64_t start, uint64_t end)
{
    struct apfs_range *range = start < end ? first_after(r, start) : NULL;

    while (range != NULL && range->start < end) {
        struct apfs_range *next = RB_NEXT(apfs_range_tree, &r->tree, range);
        const uint64_t was = range->end;

        if (start > range->start) {
            r->bytes -= was - start;
            range->end = start;
            if (was > end)
                insert(r, end, was);
        }
        else if (was > end) {
            r->bytes -= end - range->start;
            range->start = end;
        }
        else {
            drop(r, range);
        }
        range = next;
    }
}

uint64_t apfs_ranges_run(const struct apfs_ranges *r, uint64_t at, uint64_t end, bool *in)
{
    const struct apfs_range *range = first_after(r, at);
    uint64_t to = end;

    *in = range != NULL && range->start <= at;
    if (*in)
        to = range->end;
    else if (range != NULL)
        to = range->start;
    return (to < end ? to : end) - at;
}

bool apfs_ranges_next(const struct apfs_ranges *r, uint64_t from, uint64_t *start, uint64_t *end)
{
    const struct apfs_range *range = first_after(r, from);

    if (range == NULL)
        return false;
    *start = range->start > from ? range->start : from;
    *end = range->end;
    return true;
}
