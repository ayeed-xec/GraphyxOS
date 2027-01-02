/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the small random arrays of core.c cannot show: long arrays, searches deeper than the
 * trace, how often the callbacks are asked, how much memory is held at once, and that a stopped
 * search gives everything back. The core is built with its allocator calls renamed to the
 * counting ones below (run.sh), so every byte it takes is seen here.
 *
 * An object is a number in a pointer; equal objects are equal numbers.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "NSCollectionDifferenceCore.h"

static size_t live, peak;
static unsigned long equalCalls, hashCalls;
static unsigned long stopAfter;
static bool stop;
static unsigned long failures;
static unsigned long long state = 88172645463325252ULL;

typedef union {
    size_t size;
    max_align_t align;
} Header;

void *counted_malloc(size_t size);
void *counted_calloc(size_t count, size_t size);
void *counted_realloc(void *pointer, size_t size);
void counted_free(void *pointer);

void *counted_malloc(size_t size)
{
    Header *const header = malloc(sizeof(Header) + size);

    if (header == NULL)
        return NULL;
    header->size = size;
    live += size;
    if (live > peak)
        peak = live;
    return header + 1;
}

void *counted_calloc(size_t count, size_t size)
{
    void *const pointer = counted_malloc(count * size);

    if (pointer != NULL)
        memset(pointer, 0, count * size);
    return pointer;
}

void *counted_realloc(void *pointer, size_t size)
{
    void *const grown = counted_malloc(size);

    if (grown == NULL)
        return NULL;
    if (pointer != NULL) {
        const size_t before = ((Header *)pointer - 1)->size;

        memcpy(grown, pointer, before < size ? before : size);
        counted_free(pointer);
    }
    return grown;
}

void counted_free(void *pointer)
{
    if (pointer == NULL)
        return;
    live -= ((Header *)pointer - 1)->size;
    free((Header *)pointer - 1);
}

static unsigned long random_below(unsigned long limit)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (unsigned long)((state >> 11) % limit);
}

static const void *object_of(unsigned long value)
{
    return (const void *)(uintptr_t)(value + 1);
}

static void count_call(unsigned long *calls)
{
    (*calls)++;
    if (stopAfter != 0 && equalCalls + hashCalls >= stopAfter)
        stop = true;
}

static bool equal(const void *context, const void *left, const void *right)
{
    (void)context;
    if (stop)
        return false;
    count_call(&equalCalls);
    return left == right;
}

static unsigned long hash(const void *context, const void *object)
{
    (void)context;
    if (stop)
        return 0;
    count_call(&hashCalls);
    return (unsigned long)(uintptr_t)object;
}

static void check(bool condition, const char *what)
{
    if (condition)
        return;
    failures++;
    printf("FAIL large: %s\n", what);
}

static void begin(void)
{
    equalCalls = hashCalls = 0;
    stopAfter = 0;
    stop = false;
    peak = live;
}

/* The length of the longest common subsequence, by the table, two rows at a time. */
static unsigned long common_length(const void *const *a, unsigned long n, const void *const *b,
                                   unsigned long m)
{
    unsigned long *rows = calloc(2 * (m + 1), sizeof(*rows));
    unsigned long *above = rows, *row = rows + m + 1, answer;

    for (unsigned long i = 1; i <= n; i++) {
        unsigned long *const swap = above;

        for (unsigned long j = 1; j <= m; j++) {
            if (a[i - 1] == b[j - 1])
                row[j] = above[j - 1] + 1;
            else
                row[j] = above[j] > row[j - 1] ? above[j] : row[j - 1];
        }
        above = row;
        row = swap;
        row[0] = 0;
    }
    answer = above[m];
    free(rows);
    return answer;
}

/* Ascending indexes, and removals from the top down then insertions from the bottom up give
   receiver. */
static bool applies(const CollectionDifferenceResult *result, const void *const *other,
                    unsigned long n, const void *const *receiver, unsigned long m)
{
    const void **kept = malloc((n + 1) * sizeof(*kept));
    unsigned long count = 0, removal = 0, insertion = 0, at = 0;
    bool good = n - result->removalCount + result->insertionCount == m;

    for (unsigned long i = 1; good && i < result->removalCount; i++)
        good = result->removals[i - 1].index < result->removals[i].index;
    for (unsigned long i = 1; good && i < result->insertionCount; i++)
        good = result->insertions[i - 1].index < result->insertions[i].index;
    /* What is left of other after the removals, in order. */
    for (unsigned long i = 0; good && i < n; i++) {
        if (removal < result->removalCount && result->removals[removal].index == i)
            removal++;
        else
            kept[count++] = other[i];
    }
    good = good && removal == result->removalCount;
    /* Receiver is the insertions at their indexes and the kept objects between them. */
    for (unsigned long j = 0; good && j < m; j++) {
        if (insertion < result->insertionCount && result->insertions[insertion].index == j)
            good = result->insertions[insertion++].object == receiver[j];
        else
            good = at < count && kept[at++] == receiver[j];
    }
    good = good && insertion == result->insertionCount && at == count;
    free(kept);
    return good;
}

/* A million objects against a million others: nothing to search, two calls of the hash each
   and next to none of the equality test. */
static void all_different(void)
{
    enum { COUNT = 1000000 };
    const void **other = malloc(COUNT * sizeof(*other));
    const void **receiver = malloc(COUNT * sizeof(*receiver));
    CollectionDifferenceResult result;

    for (unsigned long i = 0; i < COUNT; i++) {
        other[i] = object_of(i);
        receiver[i] = object_of(COUNT + i);
    }
    begin();
    check(CollectionDifferenceCompute(other, COUNT, receiver, COUNT, CollectionDiffInferMoves,
                                      equal, hash, NULL, &stop,
                                      &result) == CollectionDifferenceDone,
          "a million different objects have no difference");
    check(result.removalCount == COUNT && result.insertionCount == COUNT,
          "a million different objects are not all replaced");
    check(hashCalls == 2 * COUNT, "an object is not hashed exactly once");
    check(equalCalls <= 16, "objects with different hashes are compared");
    check(applies(&result, other, COUNT, receiver, COUNT), "all different: does not apply");
    CollectionDifferenceFree(&result);
    check(live == 0, "all different: memory is kept");

    /* And a million equal ones: the common start, by the equality test alone. */
    begin();
    check(CollectionDifferenceCompute(other, COUNT, other, COUNT, 0, equal, hash, NULL, &stop,
                                      &result) == CollectionDifferenceDone,
          "a million equal objects have no difference");
    check(result.removalCount == 0 && result.insertionCount == 0, "equal arrays differ");
    check(equalCalls == COUNT && hashCalls == 0, "equal arrays are not one pass");
    CollectionDifferenceFree(&result);
    free(other);
    free(receiver);
}

/* More edits than the trace holds, so the linear space search runs, with and without numbers:
   the difference must be a shortest one all the same. */
static void deeper_than_the_trace(void)
{
    enum { COUNT = 3000 };
    const void **other = malloc(COUNT * sizeof(*other));
    const void **receiver = malloc(COUNT * sizeof(*receiver));
    CollectionDifferenceResult result;
    unsigned long shortest;

    for (unsigned long i = 0; i < COUNT; i++)
        other[i] = receiver[i] = object_of(random_below(COUNT / 2));
    for (unsigned long i = 0; i < COUNT / 2; i++)
        receiver[random_below(COUNT)] = other[random_below(COUNT)];
    shortest = 2 * COUNT - 2 * common_length(other, COUNT, receiver, COUNT);
    check(shortest > 1100, "deep: the case is not deeper than the trace");
    for (int numbered = 0; numbered < 2; numbered++) {
        begin();
        check(CollectionDifferenceCompute(other, COUNT, receiver, COUNT, 0, equal,
                                          numbered ? hash : NULL, NULL, &stop,
                                          &result) == CollectionDifferenceDone,
              "deep: no difference");
        check(result.removalCount + result.insertionCount == shortest,
              "deep: not the shortest difference");
        check(applies(&result, other, COUNT, receiver, COUNT), "deep: does not apply");
        CollectionDifferenceFree(&result);
        check(live == 0, "deep: memory is kept");
    }
    free(other);
    free(receiver);
}

/* A reversed array with moves: every object but one is removed once and inserted once, and the
   pairing asks neither callback again. */
static void reversed_with_moves(void)
{
    enum { COUNT = 3000 };
    const void **other = malloc(COUNT * sizeof(*other));
    const void **receiver = malloc(COUNT * sizeof(*receiver));
    CollectionDifferenceResult result;
    unsigned long moves = 0;
    bool paired = true;

    for (unsigned long i = 0; i < COUNT; i++) {
        other[i] = object_of(i);
        receiver[COUNT - 1 - i] = object_of(i);
    }
    begin();
    check(CollectionDifferenceCompute(other, COUNT, receiver, COUNT, CollectionDiffInferMoves,
                                      equal, hash, NULL, &stop,
                                      &result) == CollectionDifferenceDone,
          "reversed: no difference");
    check(result.removalCount == COUNT - 1 && result.insertionCount == COUNT - 1,
          "reversed: not the shortest difference");
    check(hashCalls == 2 * COUNT && equalCalls <= 2 * COUNT,
          "reversed: the callbacks are asked more than once for an object");
    for (unsigned long r = 0; r < result.removalCount; r++) {
        const CollectionChangeRecord *const removal = &result.removals[r];

        if (removal->associatedIndex == ~0UL)
            continue;
        moves++;
        paired = paired && removal->associatedIndex == COUNT - 1 - removal->index;
    }
    for (unsigned long i = 0; i < result.insertionCount; i++) {
        const CollectionChangeRecord *const insertion = &result.insertions[i];

        paired = paired && insertion->associatedIndex == COUNT - 1 - insertion->index;
    }
    check(moves == COUNT - 1 && paired, "reversed: the moves are not all found");
    check(applies(&result, other, COUNT, receiver, COUNT), "reversed: does not apply");
    CollectionDifferenceFree(&result);
    check(live == 0, "reversed: memory is kept");
    free(other);
    free(receiver);
}

/* Two long arrays a few thousand edits apart: what is held at once is a fixed number of words
   for each element, and the trace, which has a fixed limit. */
static void memory_at_once(void)
{
    enum { COUNT = 100000, CHANGES = 2000, WORDS_EACH = 8, TRACE_BYTES = 1024 * 1024 * 5 };
    const void **other = malloc(COUNT * sizeof(*other));
    const void **receiver = malloc(COUNT * sizeof(*receiver));
    CollectionDifferenceResult result;

    for (unsigned long i = 0; i < COUNT; i++)
        other[i] = receiver[i] = object_of(i);
    for (unsigned long i = 0; i < CHANGES; i++)
        receiver[random_below(COUNT)] = other[random_below(COUNT)];
    for (int numbered = 0; numbered < 2; numbered++) {
        begin();
        check(CollectionDifferenceCompute(other, COUNT, receiver, COUNT, 0, equal,
                                          numbered ? hash : NULL, NULL, &stop,
                                          &result) == CollectionDifferenceDone,
              "memory: no difference");
        check(result.removalCount + result.insertionCount > 2 * 1024,
              "memory: the case is not deeper than the trace");
        check(peak <= TRACE_BYTES + (size_t)WORDS_EACH * 2 * COUNT * sizeof(long),
              "memory: more than a few words for each element are held at once");
        check(applies(&result, other, COUNT, receiver, COUNT), "memory: does not apply");
        printf("large: %lu edits of 2 x %d %s: %zu bytes at once\n",
               result.removalCount + result.insertionCount, COUNT,
               numbered ? "with numbers" : "by the equality test", peak);
        CollectionDifferenceFree(&result);
        check(live == 0, "memory: memory is kept");
    }
    free(other);
    free(receiver);
}

/* A callback that gives up at its k-th call, wherever the search is then: the search returns
   with nothing held. */
static void stopped(void)
{
    enum { COUNT = 1500 };
    const void **other = malloc(COUNT * sizeof(*other));
    const void **receiver = malloc(COUNT * sizeof(*receiver));
    CollectionDifferenceResult result;
    unsigned long seen = 0;

    for (unsigned long i = 0; i < COUNT; i++) {
        other[i] = object_of(random_below(COUNT));
        receiver[i] = object_of(random_below(COUNT));
    }
    for (int numbered = 0; numbered < 2; numbered++) {
        for (unsigned long after = 1; after < 4000000; after = after * 3 + 1) {
            CollectionDifferenceStatus status;

            begin();
            stopAfter = after;
            status = CollectionDifferenceCompute(other, COUNT, receiver, COUNT, 0, equal,
                                                 numbered ? hash : NULL, NULL, &stop, &result);
            check(status == (stop ? CollectionDifferenceStopped : CollectionDifferenceDone),
                  "stopped: the status does not say so");
            if (status == CollectionDifferenceStopped) {
                seen++;
                check(result.removals == NULL && result.insertions == NULL,
                      "stopped: a result is left");
            }
            CollectionDifferenceFree(&result);
            check(live == 0, "stopped: memory is kept");
        }
    }
    check(seen >= 10, "stopped: the search was never stopped");
    free(other);
    free(receiver);
}

int main(void)
{
    all_different();
    deeper_than_the_trace();
    reversed_with_moves();
    memory_at_once();
    stopped();
    printf("foundation_difference large: %lu failed\n", failures);
    return failures == 0 ? 0 : 1;
}
