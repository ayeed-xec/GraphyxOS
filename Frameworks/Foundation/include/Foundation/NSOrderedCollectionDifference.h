/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSORDEREDCOLLECTIONDIFFERENCE_H
#define FOUNDATION_NSORDEREDCOLLECTIONDIFFERENCE_H

#include <Foundation/NSEnumerator.h>
#include <Foundation/NSObject.h>
#include <Foundation/NSOrderedCollectionChange.h>
#include <Foundation/NSRange.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_OPTIONS(NSUInteger, NSOrderedCollectionDifferenceCalculationOptions) {
    /* Insertion changes do not store a reference to the inserted object. */
    NSOrderedCollectionDifferenceCalculationOmitInsertedObjects = (1 << 0UL),
    /* Removal changes do not store a reference to the removed object. */
    NSOrderedCollectionDifferenceCalculationOmitRemovedObjects = (1 << 1UL),
    /* Assume objects that were removed and inserted are moves of one object. */
    NSOrderedCollectionDifferenceCalculationInferMoves = (1 << 2UL)
} API_AVAILABLE(macos(10.15));

@class NSArray<ObjectType>, NSIndexSet;

/* The set of changes that turn one ordered collection into another. */
API_AVAILABLE(macos(10.15))
@interface NSOrderedCollectionDifference<__covariant ObjectType> : NSObject <NSFastEnumeration>
- (instancetype)initWithChanges:(NSArray<NSOrderedCollectionChange<ObjectType> *> *)changes;
- (instancetype)initWithInsertIndexes:(NSIndexSet *)inserts
                      insertedObjects:(nullable NSArray<ObjectType> *)insertedObjects
                        removeIndexes:(NSIndexSet *)removes
                       removedObjects:(nullable NSArray<ObjectType> *)removedObjects
                    additionalChanges:(NSArray<NSOrderedCollectionChange<ObjectType> *> *)changes
    NS_DESIGNATED_INITIALIZER;
- (instancetype)initWithInsertIndexes:(NSIndexSet *)inserts
                      insertedObjects:(nullable NSArray<ObjectType> *)insertedObjects
                        removeIndexes:(NSIndexSet *)removes
                       removedObjects:(nullable NSArray<ObjectType> *)removedObjects;
@property(strong, readonly) NSArray<NSOrderedCollectionChange<ObjectType> *> *insertions;
@property(strong, readonly) NSArray<NSOrderedCollectionChange<ObjectType> *> *removals;
@property(assign, readonly) BOOL hasChanges;
- (NSOrderedCollectionDifference<id> *)differenceByTransformingChangesWithBlock:
    (NSOrderedCollectionChange<id> *(NS_NOESCAPE ^)(NSOrderedCollectionChange<ObjectType> *))block;
- (instancetype)inverseDifference;
@end

NS_ASSUME_NONNULL_END

#endif
