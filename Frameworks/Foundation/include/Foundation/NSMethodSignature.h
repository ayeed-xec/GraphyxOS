/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSMETHODSIGNATURE_H
#define FOUNDATION_NSMETHODSIGNATURE_H

#include <Foundation/NSObjCRuntime.h>
#include <Foundation/NSObject.h>

NS_ASSUME_NONNULL_BEGIN

/* The types of a method, read from one of its type encodings and shared for the same text.
   It answers the number and types of its arguments, the type and length of its return value
   and the frame it needs. */
@interface NSMethodSignature : NSObject
@property(readonly) NSUInteger numberOfArguments;
- (const char *)getArgumentTypeAtIndex:(NSUInteger)idx;
@property(readonly) NSUInteger frameLength;
- (BOOL)isOneway;
@property(readonly) const char *methodReturnType;
@property(readonly) NSUInteger methodReturnLength;
@end

@interface NSMethodSignature (NSMethodSignatureCreation)
+ (nullable NSMethodSignature *)signatureWithObjCTypes:(const char *)types;
@end

NS_ASSUME_NONNULL_END

#endif /* FOUNDATION_NSMETHODSIGNATURE_H */
