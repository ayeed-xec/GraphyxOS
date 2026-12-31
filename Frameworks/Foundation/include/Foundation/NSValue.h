/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSVALUE_H
#define FOUNDATION_NSVALUE_H

#include <Foundation/NSGeometry.h>
#include <Foundation/NSObjCRuntime.h>
#include <Foundation/NSObject.h>
#include <Foundation/NSRange.h>

NS_ASSUME_NONNULL_BEGIN

@interface NSValue : NSObject <NSCopying>
- (instancetype)initWithBytes:(const void *)value objCType:(const char *)type;
+ (NSValue *)valueWithBytes:(const void *)value objCType:(const char *)type;
+ (NSValue *)value:(const void *)value withObjCType:(const char *)type;
+ (NSValue *)valueWithPoint:(NSPoint)aPoint;
+ (NSValue *)valueWithSize:(NSSize)size;
+ (NSValue *)valueWithRect:(NSRect)rect;
+ (NSValue *)valueWithEdgeInsets:(NSEdgeInsets)insets API_AVAILABLE(macos(10.10));
+ (NSValue *)valueWithRange:(NSRange)range;
+ (NSValue *)valueWithNonretainedObject:(nullable id)anObject;
+ (NSValue *)valueWithPointer:(nullable const void *)pointer;
- (void)getValue:(void *)value;
- (void)getValue:(void *)value size:(NSUInteger)size;
@property(readonly) const char *objCType;
- (NSPoint)pointValue;
- (NSSize)sizeValue;
- (NSRect)rectValue;
- (NSEdgeInsets)edgeInsetsValue API_AVAILABLE(macos(10.10));
- (NSRange)rangeValue;
- (nullable id)nonretainedObjectValue;
- (nullable void *)pointerValue;
- (BOOL)isEqualToValue:(NSValue *)value;
- (NSUInteger)hash;
- (NSString *)description;
- (id)copyWithZone:(nullable NSZone *)zone;
@end

/* The size and alignment of the first type of an encoding, and the rest of the text. */
FOUNDATION_EXPORT const char *NSGetSizeAndAlignment(const char *typePtr,
                                                    NSUInteger *_Nullable sizep,
                                                    NSUInteger *_Nullable alignp);

NS_ASSUME_NONNULL_END

#endif
