/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The search of NSCollectionDifferenceCore.c on any host, without Foundation. Random arrays
 * over a small alphabet, where equal values are sometimes one object and sometimes two. Each
 * answer is checked against what a difference is, not against another implementation: its
 * order, that it turns `other` into `receiver`, that no shorter one exists (the longest common
 * subsequence, by the quadratic table), and the rule for moves.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "NSCollectionDifferenceCore.h"

enum { LONGEST = 48, ALPHABET = 12, COPIES = 3 };

static const int values[ALPHABET][COPIES];
static unsigned long long state;
static unsigned long failures;

static unsigned long random_below(unsigned long limit)
{
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned long)((state >> 33) % limit);
}

/* An object is the address of one of the copies of a value; the row is the value. */
static unsigned long value_of(const void *object)
{
    return (unsigned long)(((const int *)object - &values[0][0]) / COPIES);
}

static bool equal(const void *context, const void *left, const void *right)
{
    (void)context;
    return value_of(left) == value_of(right);
}

static unsigned long hash(const void *object)
{
    return value_of(object) * 2654435761UL;
}

static unsigned long common_length(const void *const *a, unsigned long n, const void *const *b,
                                   unsigned long m)
{
    static unsigned long table[LONGEST + 1][LONGEST + 1];

    for (unsigned long i = 0; i <= n; i++) {
        for (unsigned long j = 0; j <= m; j++) {
            if (i == 0 || j == 0)
                table[i][j] = 0;
            else if (equal(NULL, a[i - 1], b[j - 1]))
                table[i][j] = table[i - 1][j - 1] + 1;
            else
                table[i][j] = table[i - 1][j] > table[i][j - 1] ? table[i - 1][j] : table[i][j - 1];
        }
    }
    return table[n][m];
}

static void failed(const char *what, unsigned long round)
{
    failures++;
    if (failures <= 10)
        printf("FAIL round %lu: %s\n", round, what);
}

static unsigned long times_in(const CollectionChangeRecord *records, unsigned long count,
                              const void *const *objects, const void *object)
{
    unsigned long found = 0;

    for (unsigned long i = 0; i < count; i++) {
        if (equal(NULL, objects[records[i].index], object))
            found++;
    }
    return found;
}

static void check(const void *const *other, unsigned long n, const void *const *receiver,
                  unsigned long m, unsigned long options, unsigned long round)
{
    CollectionDifferenceResult result;
    const void *applied[2 * LONGEST];
    unsigned long count = n;
    const unsigned long none = ~0UL;

    if (!CollectionDifferenceCompute(other, n, receiver, m, options, equal, NULL, hash, &result)) {
        failed("out of memory", round);
        return;
    }
    if (result.removalCount + result.insertionCount !=
        n + m - 2 * common_length(other, n, receiver, m))
        failed("not the shortest difference", round);
    for (unsigned long i = 0; i < result.removalCount; i++) {
        const CollectionChangeRecord *const r = &result.removals[i];
        if (r->index >= n || (i > 0 && r->index <= result.removals[i - 1].index)) {
            failed("removals are not ascending indexes of other", round);
            goto done;
        }
        if (r->object != ((options & CollectionDiffOmitRemoved) ? NULL : other[r->index]))
            failed("a removal does not carry its object", round);
    }
    for (unsigned long i = 0; i < result.insertionCount; i++) {
        const CollectionChangeRecord *const r = &result.insertions[i];
        if (r->index >= m || (i > 0 && r->index <= result.insertions[i - 1].index)) {
            failed("insertions are not ascending indexes of receiver", round);
            goto done;
        }
        if (r->object != ((options & CollectionDiffOmitInserted) ? NULL : receiver[r->index]))
            failed("an insertion does not carry its object", round);
    }

    /* Removals from the highest index down, then insertions from the lowest up. */
    memcpy(applied, other, n * sizeof(*applied));
    for (unsigned long i = result.removalCount; i > 0; i--) {
        const unsigned long at = result.removals[i - 1].index;
        memmove(&applied[at], &applied[at + 1], (count - at - 1) * sizeof(*applied));
        count--;
    }
    for (unsigned long i = 0; i < result.insertionCount; i++) {
        const unsigned long at = result.insertions[i].index;
        if (at > count) {
            failed("an insertion is past the end", round);
            goto done;
        }
        memmove(&applied[at + 1], &applied[at], (count - at) * sizeof(*applied));
        applied[at] = receiver[at];
        count++;
    }
    if (count != m)
        failed("the result has another length", round);
    else {
        for (unsigned long i = 0; i < m; i++) {
            if (!equal(NULL, applied[i], receiver[i])) {
                failed("the difference does not give receiver", round);
                break;
            }
        }
    }

    /* A move joins a removal and an insertion of a value that is removed once and inserted
       once; every such pair is a move when moves are asked for, and nothing else is. */
    for (unsigned long i = 0; i < result.removalCount; i++) {
        const CollectionChangeRecord *const r = &result.removals[i];
        const void *const object = other[r->index];
        const bool single =
            times_in(result.removals, result.removalCount, other, object) == 1 &&
            times_in(result.insertions, result.insertionCount, receiver, object) == 1;
        const bool expected = single && (options & CollectionDiffInferMoves) != 0;

        if (!expected) {
            if (r->associatedIndex != none)
                failed("a removal is a move that should not be one", round);
            continue;
        }
        if (r->associatedIndex >= m || !equal(NULL, receiver[r->associatedIndex], object)) {
            failed("a removal's move does not name its insertion", round);
            continue;
        }
        for (unsigned long j = 0; j < result.insertionCount; j++) {
            if (result.insertions[j].index == r->associatedIndex &&
                result.insertions[j].associatedIndex != r->index)
                failed("an insertion's move does not name its removal", round);
        }
    }
    for (unsigned long j = 0; j < result.insertionCount; j++) {
        const CollectionChangeRecord *const r = &result.insertions[j];
        if (r->associatedIndex == none)
            continue;
        if (r->associatedIndex >= n || !equal(NULL, other[r->associatedIndex], receiver[r->index]))
            failed("an insertion is a move without a removal", round);
    }
done:
    CollectionDifferenceFree(&result);
    if (result.removals != NULL || result.insertions != NULL)
        failed("a freed result keeps its arrays", round);
}

int main(int argc, char **argv)
{
    const unsigned long rounds = argc > 1 ? strtoul(argv[1], NULL, 10) : 200000;
    const void *other[LONGEST], *receiver[LONGEST];

    state = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    for (unsigned long round = 0; round < rounds; round++) {
        /* Short arrays and a small alphabet now and then, so that equal runs are common. */
        const unsigned long longest = round % 4 == 0 ? 6 : LONGEST;
        const unsigned long alphabet = round % 3 == 0 ? 3 : ALPHABET;
        const unsigned long n = random_below(longest + 1);
        unsigned long m = random_below(longest + 1);

        for (unsigned long i = 0; i < n; i++)
            other[i] = &values[random_below(alphabet)][random_below(COPIES)];
        if (round % 5 == 0) {
            /* A few edits of `other`, the case a program has most. */
            m = n;
            memcpy(receiver, other, n * sizeof(*other));
            for (unsigned long edit = random_below(4); edit > 0 && m > 0; edit--)
                receiver[random_below(m)] = &values[random_below(alphabet)][random_below(COPIES)];
        }
        else {
            for (unsigned long i = 0; i < m; i++)
                receiver[i] = &values[random_below(alphabet)][random_below(COPIES)];
        }
        check(other, n, receiver, m, random_below(8), round);
    }
    printf("foundation_difference: %lu rounds, %lu failed\n", rounds, failures);
    return failures == 0 ? 0 : 1;
}
