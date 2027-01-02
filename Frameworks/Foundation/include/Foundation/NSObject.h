/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSOBJECT_H
#define FOUNDATION_NSOBJECT_H

#include <Foundation/NSObjCRuntime.h>
#include <objc/NSObject.h>

NS_ASSUME_NONNULL_BEGIN

@class NSString;

@protocol NSCopying
- (id)copyWithZone:(nullable NSZone *)zone;
@end

@protocol NSMutableCopying
- (id)mutableCopyWithZone:(nullable NSZone *)zone;
@end

/* Content that can be released when no one is using it, and restored on demand. */
@protocol NSDiscardableContent
@required
- (BOOL)beginContentAccess;
- (void)endContentAccess;
- (void)discardContentIfPossible;
- (BOOL)isContentDiscarded;
@end

@interface NSObject (NSDiscardableContentProxy)
/* A proxy that keeps the content of a discardable object accessed while it is used. */
@property(readonly, retain) id autoContentAccessingProxy API_AVAILABLE(macos(10.6));
@end

@interface NSObject (NSObject)
+ (void)load;
+ (void)initialize;
- (instancetype)init;
- (NSString *)description;
- (NSString *)debugDescription;
- (id)copy;
- (id)mutableCopy;
@end

NS_ASSUME_NONNULL_END

#endif
