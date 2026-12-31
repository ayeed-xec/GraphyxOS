/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSINVOCATION_H
#define FOUNDATION_NSINVOCATION_H

#include <Foundation/NSMethodSignature.h>
#include <Foundation/NSObjCRuntime.h>
#include <Foundation/NSObject.h>

NS_ASSUME_NONNULL_BEGIN

/* A message in a frame of its own: target, selector, arguments and return value can be read
   and written one by one and sent to any target with -invoke. */
@interface NSInvocation : NSObject <NSCopying>
+ (NSInvocation *)invocationWithMethodSignature:(NSMethodSignature *)signature;
@property(readonly, retain) NSMethodSignature *methodSignature;
- (void)retainArguments;
@property(readonly) BOOL argumentsRetained;
@property(assign) id target;
@property SEL selector;
- (void)getReturnValue:(void *)retLoc;
- (void)setReturnValue:(void *)retLoc;
- (void)getArgument:(void *)argumentLocation atIndex:(NSInteger)idx;
- (void)setArgument:(void *)argumentLocation atIndex:(NSInteger)idx;
- (void)invoke;
- (void)invokeWithTarget:(id)target;
- (void)invokeUsingIMP:(IMP)imp;
@end

NS_ASSUME_NONNULL_END

#endif /* FOUNDATION_NSINVOCATION_H */
