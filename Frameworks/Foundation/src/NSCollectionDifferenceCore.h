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

typedef enum CollectionDifferenceStatus {
    CollectionDifferenceDone = 0,
    /* No memory, or more elements than the search can number. */
    CollectionDifferenceNoMemory,
    /* The caller set its stop flag, from a callback. */
    CollectionDifferenceStopped,
    /* Moves were asked for without a hash. */
    CollectionDifferenceInvalid,
} CollectionDifferenceStatus;

/*
 * The callbacks must not unwind through the search: C frames have no cleanup. A callback that
 * cannot answer sets the caller's stop flag and returns anything; the search then frees what it
 * holds and returns CollectionDifferenceStopped.
 */
typedef bool (*CollectionEqual)(const void *context, const void *left, const void *right);
/* Equal objects must have equal hashes; objects with different hashes are taken as different. */
typedef unsigned long (*CollectionHash)(const void *context, const void *object);

enum {
    CollectionDiffOmitInserted = 1,
    CollectionDiffOmitRemoved = 2,
    CollectionDiffInferMoves = 4,
};

/*
 * Fills result with the changes that turn other into receiver: removals carry
 * indexes in other and insertions carry indexes in receiver, both ascending by
 * index. associatedIndex is (unsigned long)-1 when a change is not part of a
 * move. object is NULL for an omitted object.
 *
 * With a hash every element is hashed once and equal elements get one number, so the search
 * compares numbers, and elements with no equal on the other side take no part in it. Without a
 * hash (hash is NULL) every comparison of the search is a call of equal. stop may be NULL.
 * On any status but CollectionDifferenceDone the result is empty.
 */
CollectionDifferenceStatus CollectionDifferenceCompute(
    const void *const *other, unsigned long otherCount, const void *const *receiver,
    unsigned long receiverCount, unsigned long options, CollectionEqual equal, CollectionHash hash,
    const void *context, const bool *stop, CollectionDifferenceResult *result);

/* Frees the arrays of a result that is no longer needed. */
void CollectionDifferenceFree(CollectionDifferenceResult *result);

#pragma GCC visibility pop

#endif
