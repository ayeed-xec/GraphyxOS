/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Side by side: our Myers search in NSCollectionDifferenceCore.c and Apple's
 * -[NSArray differenceFromArray:withOptions:] on the same inputs. Fixed cases first, then random
 * arrays over a small alphabet (equal objects are sometimes the same object and sometimes only
 * equal). The round that found a difference prints the inputs and both answers.
 */

#import <Foundation/Foundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "NSCollectionDifferenceCore.h"

#ifndef NO_TRACE
#define NO_TRACE 0
#endif

static unsigned long rounds;
static unsigned long failures;

static bool equalObjects(const void *context, const void *left, const void *right)
{
    id a = (id)left;
    id b = (id)right;
    return a == b || [a isEqual:b] ? true : false;
}

static unsigned long hashObject(const void *context, const void *object)
{
    return (unsigned long)[(id)object hash];
}

#if !NO_TRACE
static NSUInteger associatedOf(unsigned long value)
{
    return value == (unsigned long)-1 ? NSNotFound : (NSUInteger)value;
}
#endif

static NSString *describeOptions(unsigned long options)
{
    return
        [NSString stringWithFormat:@"%s%lu", (options & CollectionDiffInferMoves) ? "infer " : "",
                                   (unsigned long)(options & 3)];
}

static void report(const char *what, NSArray *receiver, NSArray *other, unsigned long options)
{
    failures++;
    if (failures <= 10)
        printf("FAIL %s receiver=%s other=%s options=%s\n", what,
               [[receiver componentsJoinedByString:@","] UTF8String],
               [[other componentsJoinedByString:@","] UTF8String],
               [describeOptions(options) UTF8String]);
}

/* Compares our result with Apple's and checks that it turns other into receiver. */
static void check(NSArray *receiver, NSArray *other, unsigned long options)
{
    NSOrderedCollectionDifference *apple =
        [receiver differenceFromArray:other
                          withOptions:(NSOrderedCollectionDifferenceCalculationOptions)options];
    NSUInteger const n = [other count];
    NSUInteger const m = [receiver count];
    const void *otherPtr[64], *receiverPtr[64];
    for (NSUInteger i = 0; i < n; i++)
        otherPtr[i] = (const void *)[other objectAtIndex:i];
    for (NSUInteger i = 0; i < m; i++)
        receiverPtr[i] = (const void *)[receiver objectAtIndex:i];
    CollectionDifferenceResult result;
    /* Without moves every other round asks the equality test alone, as a block does. */
    CollectionHash const hash =
        (options & CollectionDiffInferMoves) || rounds % 2 == 0 ? hashObject : NULL;
    CollectionDifferenceStatus const status = CollectionDifferenceCompute(
        otherPtr, n, receiverPtr, m, options, equalObjects, hash, NULL, NULL, &result);
    rounds++;
    if (status != CollectionDifferenceDone) {
        report("no result", receiver, other, options);
        return;
    }
#if NO_TRACE
    /* The linear-space search is minimal; a different shortest path is allowed. */
    NSUInteger appleCount = [[apple insertions] count] + [[apple removals] count];
    if (appleCount != result.insertionCount + result.removalCount) {
        report("linear edit count", receiver, other, options);
        CollectionDifferenceFree(&result);
        return;
    }
#else
    NSArray *const appleInsertions = [apple insertions];
    NSArray *const appleRemovals = [apple removals];
    bool same = [appleInsertions count] == result.insertionCount &&
                [appleRemovals count] == result.removalCount;
    for (NSUInteger i = 0; same && i < result.insertionCount; i++) {
        NSOrderedCollectionChange *c = [appleInsertions objectAtIndex:i];
        if ([c changeType] != NSCollectionChangeInsert || [c index] != result.insertions[i].index ||
            [c associatedIndex] != associatedOf(result.insertions[i].associatedIndex) ||
            (const void *)[c object] != result.insertions[i].object)
            same = false;
    }
    for (NSUInteger i = 0; same && i < result.removalCount; i++) {
        NSOrderedCollectionChange *c = [appleRemovals objectAtIndex:i];
        if ([c changeType] != NSCollectionChangeRemove || [c index] != result.removals[i].index ||
            [c associatedIndex] != associatedOf(result.removals[i].associatedIndex) ||
            (const void *)[c object] != result.removals[i].object)
            same = false;
    }
    if (!same) {
        report("difference", receiver, other, options);
        CollectionDifferenceFree(&result);
        return;
    }
#endif
    if ((options & 3) == 0) {
        NSMutableArray *applied = [other mutableCopy];
        bool valid = true;
        for (NSUInteger i = result.removalCount; i > 0 && valid; i--) {
            NSUInteger index = result.removals[i - 1].index;
            if (index >= [applied count]) {
                valid = false;
                break;
            }
            [applied removeObjectAtIndex:index];
        }
        for (NSUInteger i = 0; i < result.insertionCount && valid; i++) {
            NSUInteger index = result.insertions[i].index;
            if (index > [applied count] || result.insertions[i].object == NULL) {
                valid = false;
                break;
            }
            [applied insertObject:(id)result.insertions[i].object atIndex:index];
        }
        if (!valid || ![applied isEqual:receiver])
            report("apply", receiver, other, options);
    }
    CollectionDifferenceFree(&result);
}

static void checkFixed(void)
{
    NSArray *const cases[][2] = {
        {@[], @[]},
        {@[ @"a" ], @[]},
        {@[], @[ @"a" ]},
        {@[ @"a", @"c" ], @[ @"a", @"b", @"c" ]},
        {@[ @"a", @"b", @"c" ], @[ @"a", @"c" ]},
        {@[ @"a", @"b" ], @[ @"a", @"c" ]},
        {@[ @"a", @"b", @"c" ], @[ @"c", @"b", @"a" ]},
        {@[ @"a", @"b", @"c", @"d" ], @[ @"b", @"c", @"d", @"a" ]},
        {@[ @"a", @"b", @"c", @"d", @"e" ], @[ @"x", @"b", @"d", @"y", @"z" ]},
        {@[ @"a", @"c", @"a", @"b" ], @[ @"a", @"b", @"a", @"c" ]},
        {@[ @"1", @"4", @"2", @"3", @"5" ], @[ @"1", @"2", @"3", @"4" ]},
        {@[ @"a", @"a", @"a", @"b" ], @[ @"b", @"a", @"a", @"a" ]},
        {@[ @"a", @"b", @"a", @"b", @"a" ], @[ @"b", @"a", @"b", @"a", @"b" ]},
        {@[ @"x" ], @[ @"x" ]},
        {@[ @"x", @"y", @"z" ], @[ @"z", @"y", @"x" ]},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        for (unsigned long options = 0; options < 8; options++)
            check(cases[i][0], cases[i][1], options);
}

static unsigned long long state = 0x9e3779b97f4a7c15ULL;

static unsigned long nextRandom(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (unsigned long)(state >> 11);
}

static NSString *poolValue(NSArray *pool, unsigned long alphabet)
{
    return [pool objectAtIndex:nextRandom() % alphabet];
}

int main(int argc, char **argv)
{
    unsigned long const randomRounds = argc > 1 ? strtoul(argv[1], NULL, 10) : 1000000;
    @autoreleasepool {
        NSMutableArray *pool = [NSMutableArray array];
        for (int i = 0; i < 8; i++) {
            /* Two equal objects that are not one: a short immutable string is a tagged
               pointer, and two of those with the same text are the same pointer. */
            [pool addObject:[NSMutableString stringWithFormat:@"v%d", i]];
            [pool addObject:[NSMutableString stringWithFormat:@"v%d", i]];
        }
        checkFixed();
        for (unsigned long round = 0; round < randomRounds; round++) {
            unsigned long alphabet = 1 + nextRandom() % 6;
            unsigned long n = nextRandom() % (round % 4 == 0 ? 4 : 11);
            unsigned long m = nextRandom() % (round % 4 == 0 ? 4 : 11);
            NSMutableArray *other = [NSMutableArray array];
            NSMutableArray *receiver = [NSMutableArray array];
            for (unsigned long i = 0; i < n; i++)
                [other addObject:poolValue(pool, alphabet * 2)];
            for (unsigned long i = 0; i < m; i++)
                [receiver addObject:poolValue(pool, alphabet * 2)];
            unsigned long options = nextRandom() % 8;
            check(receiver, other, options);
            if (failures > 10)
                break;
        }
        printf("foundation_difference: %lu rounds, %lu failed\n", rounds, failures);
        return failures == 0 ? 0 : 1;
    }
}
