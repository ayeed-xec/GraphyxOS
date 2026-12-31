/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSCOLLECTIONDIFFERENCECORE_H
#define FOUNDATION_NSCOLLECTIONDIFFERENCECORE_H

#include <stdbool.h>
#include <stddef.h>

/* One change: an index in the receiver (insertion) or in the other collection (removal). */
typedef struct GXCollectionChangeRecord {
    unsigned long index;
    unsigned long associatedIndex;
    const void *object;
} GXCollectionChangeRecord;

typedef struct GXCollectionDifferenceResult {
    GXCollectionChangeRecord *removals;
    unsigned long removalCount;
    GXCollectionChangeRecord *insertions;
    unsigned long insertionCount;
} GXCollectionDifferenceResult;

typedef bool (*GXCollectionEqual)(const void *context, const void *left, const void *right);
/* Returns false from the callback or a non-equal hash for equal objects is a misuse by the caller.
 */
typedef unsigned long (*GXCollectionHash)(const void *object);

enum {
    GXCollectionDiffOmitInserted = 1,
    GXCollectionDiffOmitRemoved = 2,
    GXCollectionDiffInferMoves = 4,
};

/*
 * Fills result with the changes that turn other into receiver: removals carry
 * indexes in other and insertions carry indexes in receiver, both ascending by
 * index. associatedIndex is (unsigned long)-1 when a change is not part of a
 * move. object is NULL for an omitted object. Returns false when out of memory.
 */
bool GXCollectionDifferenceCompute(const void *const *other, unsigned long otherCount,
                                   const void *const *receiver, unsigned long receiverCount,
                                   unsigned long options, GXCollectionEqual equal,
                                   const void *context, GXCollectionHash hash,
                                   GXCollectionDifferenceResult *result);

/* Frees the arrays of a result that is no longer needed. */
void GXCollectionDifferenceFree(GXCollectionDifferenceResult *result);

#endif
