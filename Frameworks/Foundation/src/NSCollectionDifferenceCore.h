/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSCOLLECTIONDIFFERENCECORE_H
#define FOUNDATION_NSCOLLECTIONDIFFERENCECORE_H

#include <stdbool.h>
#include <stddef.h>

#pragma GCC visibility push(hidden)

/* One change: an index in the receiver (insertion) or in the other collection (removal). */
typedef struct CollectionChangeRecord {
    unsigned long index;
    unsigned long associatedIndex;
    const void *object;
} CollectionChangeRecord;

typedef struct CollectionDifferenceResult {
    CollectionChangeRecord *removals;
    unsigned long removalCount;
    CollectionChangeRecord *insertions;
    unsigned long insertionCount;
} CollectionDifferenceResult;

typedef bool (*CollectionEqual)(const void *context, const void *left, const void *right);
/* Returns false from the callback or a non-equal hash for equal objects is a misuse by the caller.
 */
typedef unsigned long (*CollectionHash)(const void *object);

enum {
    CollectionDiffOmitInserted = 1,
    CollectionDiffOmitRemoved = 2,
    CollectionDiffInferMoves = 4,
};

/*
 * Fills result with the changes that turn other into receiver: removals carry
 * indexes in other and insertions carry indexes in receiver, both ascending by
 * index. associatedIndex is (unsigned long)-1 when a change is not part of a
 * move. object is NULL for an omitted object. Returns false when out of memory.
 */
bool CollectionDifferenceCompute(const void *const *other, unsigned long otherCount,
                                 const void *const *receiver, unsigned long receiverCount,
                                 unsigned long options, CollectionEqual equal, const void *context,
                                 CollectionHash hash, CollectionDifferenceResult *result);

/* Frees the arrays of a result that is no longer needed. */
void CollectionDifferenceFree(CollectionDifferenceResult *result);

#pragma GCC visibility pop

#endif
