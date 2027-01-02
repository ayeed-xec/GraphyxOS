/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSPROXY_H
#define FOUNDATION_NSPROXY_H

#include <Foundation/NSObject.h>

NS_ASSUME_NONNULL_BEGIN

@class NSInvocation, NSMethodSignature, NSString;

/* The root class of objects that stand for other objects. A message the class does not handle
   goes to -methodSignatureForSelector: and then -forwardInvocation:, after
   -forwardingTargetForSelector: has had the first chance. NSProxy raises on the methods a
   forwarding subclass overrides unless the subclass does. */
__attribute__((objc_root_class))
@interface NSProxy<NSObject> {
    Class isa;
}

+ (id)alloc;
+ (id)allocWithZone:(nullable NSZone *)zone NS_AUTOMATED_REFCOUNT_UNAVAILABLE;
+ (Class)class;

- (void)forwardInvocation:(NSInvocation *)invocation;
- (nullable NSMethodSignature *)methodSignatureForSelector:(SEL)selector;

@property(readonly, copy) NSString *description;
@property(readonly, copy) NSString *debugDescription;

+ (BOOL)respondsToSelector:(SEL)aSelector;

- (BOOL)allowsWeakReference;
- (BOOL)retainWeakReference;

@end

NS_ASSUME_NONNULL_END

#endif /* FOUNDATION_NSPROXY_H */
