/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The NSObject methods that describe a method a class does not implement, and the C half of
   the forwarding handler in NSInvocationTrampoline.c. */

#include "FoundationPrivate.h"

#include <objc/runtime.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* These replace the NSObject methods the runtime leaves to Foundation when there is one. */
#pragma clang diagnostic ignored "-Wobjc-protocol-method-implementation"

/* Register part of a frame, as laid out by NSMethodSignature: x0-x7 at 0..56, x8 at 64, q0-q7
   at 80..192. Stack arguments follow at 224. */
#define FORWARD_REGISTER_BYTES 224

/* Defined in NSInvocationTrampoline.c: the arm64 entry point the runtime calls for a message
   no class implements. */
extern void NSFoundationForwardHandler(void) __attribute__((visibility("hidden")));

/* Defined in NSInvocation.m. */
#pragma GCC visibility push(hidden)
extern NSInvocation *_NSInvocationCreateFromFrame(NSMethodSignature *signature, const void *frame);
extern void _NSInvocationCopyReturnIntoCallerFrame(NSInvocation *invocation, void *callerFrame);
#pragma GCC visibility pop

@interface NSObject (NSFoundationForwarding)
+ (NSMethodSignature *)methodSignatureForSelector:(SEL)selector;
+ (NSMethodSignature *)instanceMethodSignatureForSelector:(SEL)selector;
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector;
+ (void)doesNotRecognizeSelector:(SEL)selector;
- (void)doesNotRecognizeSelector:(SEL)selector;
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

/* Called by NSFoundationForwardHandler with the 224 register bytes of the frame and the stack
   arguments that follow them. Returns the IMP to continue with for a forwarding target, or NULL
   after forwardInvocation: has left the return value in the frame. */
__attribute__((visibility("hidden"))) void *NSFoundationForward(void *frame, void *stackArgs)
{
    unsigned char *const registers = frame;
    id const receiver = *(id *)registers;
    SEL const selector = *(SEL *)(registers + 8);
    id target;
    NSMethodSignature *signature;
    NSInvocation *invocation;
    size_t length;
    unsigned char *arguments;

    if (receiver != nil) {
        target = [receiver forwardingTargetForSelector:selector];
        if (target != nil && target != receiver) {
            /* The handler reloads the argument registers from the frame before jumping to the
               IMP, so the target takes the message in place of the receiver. */
            *(id *)registers = target;
            return (void *)class_getMethodImplementation(object_getClass(target), selector);
        }
    }

    signature = receiver != nil ? [receiver methodSignatureForSelector:selector] : nil;
    if (signature == nil) {
        if (receiver != nil)
            [receiver doesNotRecognizeSelector:selector];
        __builtin_trap();
    }

    length = [signature frameLength];
    if (length < FORWARD_REGISTER_BYTES)
        length = FORWARD_REGISTER_BYTES;
    arguments = calloc(1, length);
    if (arguments == NULL)
        abort();
    memcpy(arguments, registers, FORWARD_REGISTER_BYTES);
    if (length > FORWARD_REGISTER_BYTES)
        memcpy(arguments + FORWARD_REGISTER_BYTES, stackArgs, length - FORWARD_REGISTER_BYTES);

    invocation = _NSInvocationCreateFromFrame(signature, arguments);
    free(arguments);
    if (invocation == nil)
        abort();
    [receiver forwardInvocation:invocation];
    _NSInvocationCopyReturnIntoCallerFrame(invocation, frame);
    return NULL;
}

__attribute__((constructor)) static void install_forward_handler(void)
{
    objc_setForwardHandler((void *)NSFoundationForwardHandler, (void *)NSFoundationForwardHandler);
}
