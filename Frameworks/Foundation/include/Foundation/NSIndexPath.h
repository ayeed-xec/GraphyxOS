/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSINDEXPATH_H
#define FOUNDATION_NSINDEXPATH_H

#include <Foundation/NSObjCRuntime.h>
#include <Foundation/NSObject.h>
#include <Foundation/NSRange.h>

NS_ASSUME_NONNULL_BEGIN

/* The way to a node in a tree: the index of the child to take at each level. */
@interface NSIndexPath : NSObject <NSCopying>
+ (instancetype)indexPathWithIndex:(NSUInteger)index;
+ (instancetype)indexPathWithIndexes:(const NSUInteger[_Nullable])indexes
                              length:(NSUInteger)length;
- (instancetype)initWithIndexes:(const NSUInteger[_Nullable])indexes
                         length:(NSUInteger)length NS_DESIGNATED_INITIALIZER;
- (instancetype)initWithIndex:(NSUInteger)index;

- (NSIndexPath *)indexPathByAddingIndex:(NSUInteger)index;
- (NSIndexPath *)indexPathByRemovingLastIndex;

/* NSNotFound for a position that the path does not have. */
- (NSUInteger)indexAtPosition:(NSUInteger)position;
@property(readonly) NSUInteger length;
- (void)getIndexes:(NSUInteger *)indexes range:(NSRange)positionRange API_AVAILABLE(macos(10.9));

- (NSComparisonResult)compare:(NSIndexPath *)otherObject;
@end

@interface NSIndexPath (NSDeprecated)
- (void)getIndexes:(NSUInteger *)indexes
    __attribute__((deprecated("Use -getIndexes:range: instead")));
@end

NS_ASSUME_NONNULL_END

#endif
