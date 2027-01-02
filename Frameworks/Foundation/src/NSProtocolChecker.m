/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <Foundation/NSInvocation.h>
#include <Foundation/NSMethodSignature.h>
#include <Foundation/NSProtocolChecker.h>
#include <Foundation/NSProxy.h>
#include <objc/runtime.h>
#include <string.h>

@interface NSConcreteProtocolChecker : NSProtocolChecker {
    id _target;
    Protocol *_protocol;
}
@end

@interface NSProtocolChecker (NSProtocolCheckerImplementation)
- (instancetype)initWithTarget:(nullable id)anObject protocol:(nullable Protocol *)aProtocol;
- (void)dealloc;
- (void)doesNotRecognizeSelector:(SEL)selector;
- (void)forwardInvocation:(NSInvocation *)invocation;
- (id)forwardingTargetForSelector:(SEL)selector;
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector;
- (BOOL)respondsToSelector:(SEL)selector;
@end

/* Whether the protocol carries the selector: always for a required method, for an optional one
   only when the target implements it. */
static BOOL checker_allows(id target, Protocol *protocol, SEL selector)
{
    struct objc_method_description description;

    if (protocol == NULL || selector == NULL)
        return NO;
    description = protocol_getMethodDescription(protocol, selector, YES, YES);
    if (description.name != NULL)
        return YES;
    description = protocol_getMethodDescription(protocol, selector, NO, YES);
    return description.name != NULL && target != nil && [target respondsToSelector:selector];
}

@implementation NSProtocolChecker

+ (id)allocWithZone:(NSZone *)zone
{
    if (self == [NSProtocolChecker class])
        self = [NSConcreteProtocolChecker class];
    return [super allocWithZone:zone];
}

+ (id)protocolCheckerWithTarget:(id)anObject protocol:(Protocol *)aProtocol
{
    return [[[self alloc] initWithTarget:anObject protocol:aProtocol] autorelease];
}

/* Only the private concrete class below, which +allocWithZone: picks for NSProtocolChecker
   itself, stores a target and a protocol. */
- (instancetype)initWithTarget:(id)anObject protocol:(Protocol *)aProtocol
{
    _NSRaise(NSInvalidArgumentException,
             @"*** initialization method -initWithTarget:protocol: cannot be sent to an abstract "
             @"object of class %s: Create a concrete instance!",
             object_getClassName(self));
}

- (Protocol *)protocol
{
    return NULL;
}

- (id)target
{
    return nil;
}

- (BOOL)conformsToProtocol:(Protocol *)protocol
{
    Protocol *allowed = [self protocol];

    return protocol != NULL && allowed != NULL && protocol_conformsToProtocol(allowed, protocol);
}

- (BOOL)respondsToSelector:(SEL)selector
{
    id target = [self target];

    return target != nil && [target respondsToSelector:selector] &&
           checker_allows(target, [self protocol], selector);
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    Protocol *protocol = [self protocol];
    id target = [self target];
    struct objc_method_description description;

    if (protocol == NULL || selector == NULL)
        return nil;
    description = protocol_getMethodDescription(protocol, selector, YES, YES);
    if (description.name == NULL) {
        if (target == nil || ![target respondsToSelector:selector])
            return nil;
        description = protocol_getMethodDescription(protocol, selector, NO, YES);
        if (description.name == NULL)
            return nil;
    }
    return [NSMethodSignature signatureWithObjCTypes:description.types];
}

- (id)forwardingTargetForSelector:(SEL)selector
{
    id target = [self target];

    return checker_allows(target, [self protocol], selector) ? target : nil;
}

- (void)forwardInvocation:(NSInvocation *)invocation
{
    SEL selector = [invocation selector];
    id target = [self target];

    if (checker_allows(target, [self protocol], selector))
        [invocation invokeWithTarget:target];
    else
        [self doesNotRecognizeSelector:selector];
}

- (void)doesNotRecognizeSelector:(SEL)selector
{
    _NSRaise(NSInvalidArgumentException,
             @"*** NSProtocolChecker: target protocol does not recognize selector: %s",
             selector != NULL ? sel_getName(selector) : "<null selector>");
}

@end

@implementation NSConcreteProtocolChecker

- (instancetype)initWithTarget:(id)anObject protocol:(Protocol *)aProtocol
{
    _target = [anObject retain];
    _protocol = aProtocol;
    return self;
}

- (Protocol *)protocol
{
    return _protocol;
}

- (id)target
{
    return _target;
}

- (void)dealloc
{
    [_target release];
    _target = nil;
    _protocol = NULL;
    [super dealloc];
}

@end
