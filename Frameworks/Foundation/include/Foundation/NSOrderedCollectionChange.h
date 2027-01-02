/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSORDEREDCOLLECTIONCHANGE_H
#define FOUNDATION_NSORDEREDCOLLECTIONCHANGE_H

#include <Foundation/NSObject.h>
#include <Foundation/NSRange.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, NSCollectionChangeType) {
    NSCollectionChangeInsert,
    NSCollectionChangeRemove
} API_AVAILABLE(macos(10.15));

/* One insertion or removal in an ordered collection difference. */
API_AVAILABLE(macos(10.15))
@interface NSOrderedCollectionChange<ObjectType> : NSObject
+ (NSOrderedCollectionChange<ObjectType> *)changeWithObject:(nullable ObjectType)anObject
                                                       type:(NSCollectionChangeType)type
                                                      index:(NSUInteger)index;
+ (NSOrderedCollectionChange<ObjectType> *)changeWithObject:(nullable ObjectType)anObject
                                                       type:(NSCollectionChangeType)type
                                                      index:(NSUInteger)index
                                            associatedIndex:(NSUInteger)associatedIndex;
@property(readonly, strong, nullable) ObjectType object;
@property(readonly) NSCollectionChangeType changeType;
@property(readonly) NSUInteger index;
@property(readonly) NSUInteger associatedIndex;
- (id)init NS_UNAVAILABLE;
- (instancetype)initWithObject:(nullable ObjectType)anObject
                          type:(NSCollectionChangeType)type
                         index:(NSUInteger)index;
- (instancetype)initWithObject:(nullable ObjectType)anObject
                          type:(NSCollectionChangeType)type
                         index:(NSUInteger)index
               associatedIndex:(NSUInteger)associatedIndex;
@end

NS_ASSUME_NONNULL_END

#endif
