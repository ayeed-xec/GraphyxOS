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
