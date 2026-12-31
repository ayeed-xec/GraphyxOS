/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSINDEXSET_H
#define FOUNDATION_NSINDEXSET_H

#include <Foundation/NSObjCRuntime.h>
#include <Foundation/NSObject.h>
#include <Foundation/NSRange.h>

NS_ASSUME_NONNULL_BEGIN

/* Whole numbers from 0 to NSNotFound - 1, each at most once, in ascending order. */
@interface NSIndexSet : NSObject <NSCopying, NSMutableCopying>
+ (instancetype)indexSet;
+ (instancetype)indexSetWithIndex:(NSUInteger)value;
+ (instancetype)indexSetWithIndexesInRange:(NSRange)range;
- (instancetype)initWithIndexesInRange:(NSRange)range NS_DESIGNATED_INITIALIZER;
- (instancetype)initWithIndexSet:(NSIndexSet *)indexSet NS_DESIGNATED_INITIALIZER;
- (instancetype)initWithIndex:(NSUInteger)value;

- (BOOL)isEqualToIndexSet:(NSIndexSet *)indexSet;
@property(readonly) NSUInteger count;

/* NSNotFound where there is no such index. */
@property(readonly) NSUInteger firstIndex;
@property(readonly) NSUInteger lastIndex;
- (NSUInteger)indexGreaterThanIndex:(NSUInteger)value;
- (NSUInteger)indexLessThanIndex:(NSUInteger)value;
- (NSUInteger)indexGreaterThanOrEqualToIndex:(NSUInteger)value;
- (NSUInteger)indexLessThanOrEqualToIndex:(NSUInteger)value;

- (NSUInteger)getIndexes:(NSUInteger *)indexBuffer
                maxCount:(NSUInteger)bufferSize
            inIndexRange:(nullable NSRangePointer)range;
- (NSUInteger)countOfIndexesInRange:(NSRange)range API_AVAILABLE(macos(10.5));
- (BOOL)containsIndex:(NSUInteger)value;
- (BOOL)containsIndexesInRange:(NSRange)range;
- (BOOL)containsIndexes:(NSIndexSet *)indexSet;
- (BOOL)intersectsIndexesInRange:(NSRange)range;

- (void)enumerateIndexesUsingBlock:(void(NS_NOESCAPE ^)(NSUInteger idx, BOOL *stop))block
    API_AVAILABLE(macos(10.6));
- (void)enumerateIndexesWithOptions:(NSEnumerationOptions)opts
                         usingBlock:(void(NS_NOESCAPE ^)(NSUInteger idx, BOOL *stop))block
    API_AVAILABLE(macos(10.6));
- (void)enumerateIndexesInRange:(NSRange)range
                        options:(NSEnumerationOptions)opts
                     usingBlock:(void(NS_NOESCAPE ^)(NSUInteger idx, BOOL *stop))block
    API_AVAILABLE(macos(10.6));

- (NSUInteger)indexPassingTest:(BOOL(NS_NOESCAPE ^)(NSUInteger idx, BOOL *stop))predicate
    API_AVAILABLE(macos(10.6));
- (NSUInteger)indexWithOptions:(NSEnumerationOptions)opts
                   passingTest:(BOOL(NS_NOESCAPE ^)(NSUInteger idx, BOOL *stop))predicate
    API_AVAILABLE(macos(10.6));
- (NSUInteger)indexInRange:(NSRange)range
                   options:(NSEnumerationOptions)opts
               passingTest:(BOOL(NS_NOESCAPE ^)(NSUInteger idx, BOOL *stop))predicate
    API_AVAILABLE(macos(10.6));
- (NSIndexSet *)indexesPassingTest:(BOOL(NS_NOESCAPE ^)(NSUInteger idx, BOOL *stop))predicate
    API_AVAILABLE(macos(10.6));
- (NSIndexSet *)indexesWithOptions:(NSEnumerationOptions)opts
                       passingTest:(BOOL(NS_NOESCAPE ^)(NSUInteger idx, BOOL *stop))predicate
    API_AVAILABLE(macos(10.6));
- (NSIndexSet *)indexesInRange:(NSRange)range
                       options:(NSEnumerationOptions)opts
                   passingTest:(BOOL(NS_NOESCAPE ^)(NSUInteger idx, BOOL *stop))predicate
    API_AVAILABLE(macos(10.6));

/* The longest ranges in which every index is in the set. */
- (void)enumerateRangesUsingBlock:(void(NS_NOESCAPE ^)(NSRange range, BOOL *stop))block
    API_AVAILABLE(macos(10.7));
- (void)enumerateRangesWithOptions:(NSEnumerationOptions)opts
                        usingBlock:(void(NS_NOESCAPE ^)(NSRange range, BOOL *stop))block
    API_AVAILABLE(macos(10.7));
- (void)enumerateRangesInRange:(NSRange)range
                       options:(NSEnumerationOptions)opts
                    usingBlock:(void(NS_NOESCAPE ^)(NSRange range, BOOL *stop))block
    API_AVAILABLE(macos(10.7));
@end

@interface NSMutableIndexSet : NSIndexSet
- (void)addIndexes:(NSIndexSet *)indexSet;
- (void)removeIndexes:(NSIndexSet *)indexSet;
- (void)removeAllIndexes;
- (void)addIndex:(NSUInteger)value;
- (void)removeIndex:(NSUInteger)value;
- (void)addIndexesInRange:(NSRange)range;
- (void)removeIndexesInRange:(NSRange)range;

/* Moves the indexes from `index` on. A negative delta removes those that are in the way. */
- (void)shiftIndexesStartingAtIndex:(NSUInteger)index by:(NSInteger)delta;
@end

NS_ASSUME_NONNULL_END

#endif
