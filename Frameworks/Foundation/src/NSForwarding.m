/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The NSObject methods that describe a method a class does not implement, and the C half of
   the forwarding handler in NSInvocationTrampoline.c. */

#include "FoundationPrivate.h"

#include "NSMethodSignatureParse.h"
#include "NSMethodSignaturePrivate.h"
#include <objc/runtime.h>

#include <objc/message.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* These replace the NSObject methods the runtime leaves to Foundation when there is one. */
#pragma clang diagnostic ignored "-Wobjc-protocol-method-implementation"

#pragma GCC visibility push(hidden)
/* NSInvocationTrampoline.c: what the runtime calls for a message no class implements, and the
   same for a message whose result is in memory where that is another function. */
extern void NSFoundationForwardHandler(void);
extern void NSFoundationForwardHandlerStret(void);
void *NSFoundationForward(void *registers, void *stack, unsigned long stret);
/* NSInvocation.m */
NSInvocation *_NSInvocationCreateForwarded(NSMethodSignature *signature, const void *registers,
                                           const void *stack);
void _NSInvocationReturnForwarded(NSInvocation *invocation, void *registers, void *result);
#pragma GCC visibility pop

@interface NSObject (NSFoundationForwarding)
+ (NSMethodSignature *)methodSignatureForSelector:(SEL)selector;
+ (NSMethodSignature *)instanceMethodSignatureForSelector:(SEL)selector;
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector;

@end

static NSMethodSignature *signature_from_method(Method method)
{
    const char *types;

    if (method == NULL)
        return nil;
    types = method_getTypeEncoding(method);
    if (types == NULL)
        return nil;
    return [NSMethodSignature signatureWithObjCTypes:types];
}

@implementation NSObject (NSFoundationForwarding)

/* class_getInstanceMethod and class_getClassMethod resolve a missing selector through
   +resolveInstanceMethod: / +resolveClassMethod: themselves (LOOKUP_RESOLVER in the runtime). */
+ (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    if (selector == NULL)
        return nil;
    return signature_from_method(class_getClassMethod(self, selector));
}

+ (NSMethodSignature *)instanceMethodSignatureForSelector:(SEL)selector
{
    if (selector == NULL)
        return nil;
    return signature_from_method(class_getInstanceMethod(self, selector));
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    if (selector == NULL)
        return nil;
    return signature_from_method(class_getInstanceMethod(object_getClass(self), selector));
}

+ (void)doesNotRecognizeSelector:(SEL)selector
{
    _NSRaise(NSInvalidArgumentException, @"+[%s %s]: unrecognized selector sent to class %p",
             class_getName(self), selector != NULL ? sel_getName(selector) : "(null selector)",
             (void *)self);
}

- (void)doesNotRecognizeSelector:(SEL)selector
{
    _NSRaise(NSInvalidArgumentException, @"-[%s %s]: unrecognized selector sent to instance %p",
             object_getClassName(self),
             selector != NULL ? sel_getName(selector) : "(null selector)", (void *)self);
}

@end

/* A root class of a program's own may have none of the methods forwarding asks for. */
static bool responds(id receiver, SEL selector)
{
    return class_respondsToSelector(object_getClass(receiver), selector);
}

__attribute__((noreturn)) static void unrecognized(id receiver, SEL selector)
{
    if (responds(receiver, @selector(doesNotRecognizeSelector:)))
        [receiver doesNotRecognizeSelector:selector];
    _NSRaise(NSInvalidArgumentException, @"%c[%s %s]: unrecognized selector sent to %s %p",
             class_isMetaClass(object_getClass(receiver)) ? '+' : '-',
             object_getClassName(receiver), selector != NULL ? sel_getName(selector) : "(null)",
             class_isMetaClass(object_getClass(receiver)) ? "class" : "instance", (void *)receiver);
}

/* Called by the handlers with the argument registers they saved, which are the first part of a
   frame (MethodFrame.h), and the arguments on their caller's stack. Gives the method to go on
   with when another object takes the message, having put that object in the receiver's register;
   or NULL when -forwardInvocation: has run, with the result registers after the frame. */
void *NSFoundationForward(void *registers, void *stack, unsigned long stret)
{
    const struct frame_rules *const rules = frame_rules_native();
    /* With a result in memory the first register is its address where the standard says so. */
    unsigned char *const slot =
        (unsigned char *)registers + (stret && rules->result_address == 0 ? 8 : 0);
    id receiver, target = nil;
    SEL selector;
    NSMethodSignature *signature = nil;
    NSInvocation *invocation;

    memcpy(&receiver, slot, sizeof(receiver));
    memcpy(&selector, slot + 8, sizeof(selector));
    if (responds(receiver, @selector(forwardingTargetForSelector:)))
        target = [receiver forwardingTargetForSelector:selector];
    if (target != nil && target != receiver) {
        Class const cls = object_getClass(target);

        memcpy(slot, &target, sizeof(target));
#if defined(__x86_64__)
        if (stret)
            return (void *)class_getMethodImplementation_stret(cls, selector);
#endif
        return (void *)class_getMethodImplementation(cls, selector);
    }

    if (responds(receiver, @selector(methodSignatureForSelector:)))
        signature = [receiver methodSignatureForSelector:selector];
    if (signature == nil || !responds(receiver, @selector(forwardInvocation:)))
        unrecognized(receiver, selector);
    if (!_NSMethodSignatureIsCallable(signature)) {
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s %s]: the method signature has a value of unknown size, so the "
                 @"message cannot be forwarded",
                 object_getClassName(receiver), sel_getName(selector));
    }
    if (_NSMethodSignatureReturnInfo(signature)->place.indirect != (stret != 0) &&
        rules->result_address == 0) {
        /* The sender and the signature disagree about where the result is, so the registers
           cannot be read as the signature's frame. */
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s %s]: the method signature's return type '%s' does not agree with the "
                 @"message that was sent",
                 object_getClassName(receiver), sel_getName(selector),
                 [signature methodReturnType]);
    }
    invocation = _NSInvocationCreateForwarded(signature, registers, stack);
    [receiver forwardInvocation:invocation];
    _NSInvocationReturnForwarded(invocation, registers,
                                 (unsigned char *)registers + rules->register_bytes);
    return NULL;
}

__attribute__((constructor)) static void install_forward_handler(void)
{
    objc_setForwardHandler((void *)NSFoundationForwardHandler,
                           (void *)NSFoundationForwardHandlerStret);
}
