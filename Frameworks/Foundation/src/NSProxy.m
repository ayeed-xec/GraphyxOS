/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <Foundation/NSInvocation.h>
#include <Foundation/NSMethodSignature.h>
#include <Foundation/NSProxy.h>
#include <Foundation/NSString.h>
#include <limits.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <string.h>

/* The class-side methods are not in a header: NSProxy is a root class and implements the
   class-object side of the NSObject protocol itself. */
@interface NSProxy (NSProxyImplementation)
+ (BOOL)allowsWeakReference;
+ (id)autorelease;
+ (BOOL)conformsToProtocol:(Protocol *)protocol;
+ (id)copy;
+ (id)copyWithZone:(NSZone *)zone;
+ (void)dealloc;
+ (NSString *)debugDescription;
+ (NSString *)description;
+ (void)doesNotRecognizeSelector:(SEL)selector;
+ (void)finalize;
+ (void)forwardInvocation:(NSInvocation *)invocation;
+ (id)forwardingTargetForSelector:(SEL)selector;
+ (NSUInteger)hash;
+ (id)init;
+ (void)initialize;
+ (IMP)instanceMethodForSelector:(SEL)selector;
+ (nullable NSMethodSignature *)instanceMethodSignatureForSelector:(SEL)selector;
+ (BOOL)instancesRespondToSelector:(SEL)selector;
+ (BOOL)isAncestorOfObject:(id)object;
+ (BOOL)isEqual:(id)object;
+ (BOOL)isFault;
+ (BOOL)isKindOfClass:(Class)cls;
+ (BOOL)isMemberOfClass:(Class)cls;
+ (BOOL)isProxy;
+ (BOOL)isSubclassOfClass:(Class)cls;
+ (IMP)methodForSelector:(SEL)selector;
+ (nullable NSMethodSignature *)methodSignatureForSelector:(SEL)selector;
+ (id)mutableCopy;
+ (id)mutableCopyWithZone:(NSZone *)zone;
+ (id)performSelector:(SEL)selector;
+ (id)performSelector:(SEL)selector withObject:(id)object;
+ (id)performSelector:(SEL)selector withObject:(id)object1 withObject:(id)object2;
+ (oneway void)release;
+ (id)retain;
+ (NSUInteger)retainCount;
+ (BOOL)retainWeakReference;
+ (id)self;
+ (Class)superclass;
+ (NSZone *)zone;

- (void)doesNotRecognizeSelector:(SEL)selector;
- (void)finalize;
- (id)forwardingTargetForSelector:(SEL)selector;
- (BOOL)isFault;
@end

/* A boolean method whose argument is a Class, a Protocol or a SEL pointer. Sends the message the
   way -methodSignatureForSelector: and -forwardInvocation: describe it, so a subclass forwards
   it like any other message and its target's answer comes back as the result. */
static BOOL forward_boolean(id object, SEL selector, void *argument)
{
    NSMethodSignature *signature = [object methodSignatureForSelector:selector];
    NSInvocation *invocation;
    BOOL result = NO;

    if (signature == nil) {
        [object doesNotRecognizeSelector:selector];
        return NO;
    }
    invocation = [NSInvocation invocationWithMethodSignature:signature];
    [invocation setSelector:selector];
    [invocation setTarget:object];
    [invocation setArgument:&argument atIndex:2];
    [object forwardInvocation:invocation];
    [invocation getReturnValue:&result];
    return result;
}

@implementation NSProxy

#pragma clang diagnostic ignored "-Wincomplete-implementation"

+ (void)initialize
{
}

+ (id)alloc
{
    return _objc_rootAlloc(self);
}

+ (id)allocWithZone:(NSZone *)zone
{
    return _objc_rootAllocWithZone(self, (objc_zone_t)zone);
}

+ (id)init
{
    _NSRaise(NSInvalidArgumentException, @"*** +[%s<%p> init]: cannot init a class object.",
             class_getName(self), (void *)self);
}

+ (void)dealloc
{
    _NSRaise(NSInvalidArgumentException, @"*** +[%s<%p> dealloc]: cannot dealloc a class object.",
             class_getName(self), (void *)self);
}

+ (void)finalize
{
    _NSRaise(NSInvalidArgumentException, @"*** +[%s<%p> finalize]: cannot finalize a class object",
             class_getName(self), (void *)self);
}

+ (void)doesNotRecognizeSelector:(SEL)selector
{
    _NSRaise(NSInvalidArgumentException, @"*** +[%s %s]: unrecognized selector sent to class %p",
             class_getName(self), selector != NULL ? sel_getName(selector) : "(null selector)",
             (void *)self);
}

+ (id)self
{
    return self;
}

+ (Class)class
{
    return self;
}

+ (Class)superclass
{
    return class_getSuperclass(self);
}

+ (NSUInteger)hash
{
    return (NSUInteger)_objc_rootHash((id)self);
}

+ (BOOL)isEqual:(id)object
{
    return (id)self == object;
}

+ (BOOL)isKindOfClass:(Class)cls
{
    for (Class kind = object_getClass((id)self); kind != Nil; kind = class_getSuperclass(kind)) {
        if (kind == cls)
            return YES;
    }
    return NO;
}

+ (BOOL)isMemberOfClass:(Class)cls
{
    return object_getClass((id)self) == cls;
}

+ (BOOL)isSubclassOfClass:(Class)cls
{
    for (Class kind = self; kind != Nil; kind = class_getSuperclass(kind)) {
        if (kind == cls)
            return YES;
    }
    return NO;
}

+ (BOOL)isAncestorOfObject:(id)object
{
    for (Class kind = object_getClass(object); kind != Nil; kind = class_getSuperclass(kind)) {
        if (kind == self)
            return YES;
    }
    return NO;
}

+ (BOOL)isProxy
{
    return NO;
}

+ (BOOL)isFault
{
    return NO;
}

+ (BOOL)conformsToProtocol:(Protocol *)protocol
{
    if (protocol == NULL)
        return NO;
    for (Class kind = self; kind != Nil; kind = class_getSuperclass(kind)) {
        if (class_conformsToProtocol(kind, protocol))
            return YES;
    }
    return NO;
}

+ (BOOL)instancesRespondToSelector:(SEL)selector
{
    return selector != NULL && class_getInstanceMethod(self, selector) != NULL;
}

+ (BOOL)respondsToSelector:(SEL)selector
{
    return selector != NULL && class_getClassMethod(self, selector) != NULL;
}

+ (IMP)instanceMethodForSelector:(SEL)selector
{
    return class_getMethodImplementation(self, selector);
}

+ (IMP)methodForSelector:(SEL)selector
{
    return class_getMethodImplementation(object_getClass((id)self), selector);
}

+ (NSMethodSignature *)instanceMethodSignatureForSelector:(SEL)selector
{
    Method method;

    if (selector == NULL)
        return nil;
    method = class_getInstanceMethod(self, selector);
    if (method == NULL)
        return nil;
    return [NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(method)];
}

/* NSProxy never claims a signature for a class method: a class object cannot be forwarded. */
+ (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    return nil;
}

+ (id)forwardingTargetForSelector:(SEL)selector
{
    return nil;
}

+ (void)forwardInvocation:(NSInvocation *)invocation
{
    _NSRaise(NSInvalidArgumentException, @"*** +[NSProxy forwardInvocation:] called!");
}

+ (id)performSelector:(SEL)selector
{
    if (selector == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** +[%s %s]: null selector", class_getName(self),
                 sel_getName(_cmd));
    return ((id(*)(id, SEL))objc_msgSend)((id)self, selector);
}

+ (id)performSelector:(SEL)selector withObject:(id)object
{
    if (selector == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** +[%s %s]: null selector", class_getName(self),
                 sel_getName(_cmd));
    return ((id(*)(id, SEL, id))objc_msgSend)((id)self, selector, object);
}

+ (id)performSelector:(SEL)selector withObject:(id)object1 withObject:(id)object2
{
    if (selector == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** +[%s %s]: null selector", class_getName(self),
                 sel_getName(_cmd));
    return ((id(*)(id, SEL, id, id))objc_msgSend)((id)self, selector, object1, object2);
}

+ (id)retain
{
    return self;
}

+ (oneway void)release
{
}

+ (id)autorelease
{
    return self;
}

+ (NSUInteger)retainCount
{
    return ULONG_MAX;
}

+ (id)copy
{
    return self;
}

+ (id)mutableCopy
{
    return self;
}

+ (id)copyWithZone:(NSZone *)zone
{
    return self;
}

+ (id)mutableCopyWithZone:(NSZone *)zone
{
    return self;
}

+ (NSZone *)zone
{
    return (NSZone *)_objc_rootZone((id)self);
}

+ (BOOL)allowsWeakReference
{
    return YES;
}

+ (BOOL)retainWeakReference
{
    return YES;
}

- (BOOL)isProxy
{
    return YES;
}

- (BOOL)isFault
{
    return NO;
}

- (id)self
{
    return self;
}

- (Class)class
{
    return object_getClass(self);
}

- (Class)superclass
{
    return class_getSuperclass(object_getClass(self));
}

- (NSUInteger)hash
{
    return (NSUInteger)_objc_rootHash(self);
}

- (BOOL)isEqual:(id)object
{
    return self == object;
}

- (BOOL)isKindOfClass:(Class)cls
{
    return forward_boolean(self, _cmd, (void *)cls);
}

- (BOOL)isMemberOfClass:(Class)cls
{
    return forward_boolean(self, _cmd, (void *)cls);
}

- (BOOL)conformsToProtocol:(Protocol *)protocol
{
    return forward_boolean(self, _cmd, (void *)protocol);
}

- (BOOL)respondsToSelector:(SEL)selector
{
    return forward_boolean(self, _cmd, (void *)selector);
}

- (NSString *)description
{
    return [NSString stringWithFormat:@"<%s: %p>", object_getClassName(self), (void *)self];
}

- (NSString *)debugDescription
{
    return [self description];
}

+ (NSString *)description
{
    return [NSString stringWithFormat:@"%s", class_getName(self)];
}

+ (NSString *)debugDescription
{
    return [self description];
}

- (id)performSelector:(SEL)selector
{
    if (selector == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: null selector",
                 object_getClassName(self), sel_getName(_cmd));
    return ((id(*)(id, SEL))objc_msgSend)(self, selector);
}

- (id)performSelector:(SEL)selector withObject:(id)object
{
    if (selector == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: null selector",
                 object_getClassName(self), sel_getName(_cmd));
    return ((id(*)(id, SEL, id))objc_msgSend)(self, selector, object);
}

- (id)performSelector:(SEL)selector withObject:(id)object1 withObject:(id)object2
{
    if (selector == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: null selector",
                 object_getClassName(self), sel_getName(_cmd));
    return ((id(*)(id, SEL, id, id))objc_msgSend)(self, selector, object1, object2);
}

- (id)retain
{
    return _objc_rootRetain(self);
}

- (oneway void)release
{
    _objc_rootRelease(self);
}

- (id)autorelease
{
    return _objc_rootAutorelease(self);
}

- (NSUInteger)retainCount
{
    return (NSUInteger)_objc_rootRetainCount(self);
}

- (void)dealloc
{
    _objc_rootDealloc(self);
}

- (void)finalize
{
}

- (NSZone *)zone
{
    return (NSZone *)_objc_rootZone(self);
}

- (BOOL)allowsWeakReference
{
    return !_objc_rootIsDeallocating(self);
}

- (BOOL)retainWeakReference
{
    return _objc_rootTryRetain(self);
}

- (id)forwardingTargetForSelector:(SEL)selector
{
    return nil;
}

- (void)doesNotRecognizeSelector:(SEL)selector
{
    _NSRaise(NSInvalidArgumentException, @"*** -[NSProxy doesNotRecognizeSelector:%s] called!",
             selector != NULL ? sel_getName(selector) : "<null selector>");
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    _NSRaise(NSInvalidArgumentException, @"*** -[NSProxy methodSignatureForSelector:] called!");
}

- (void)forwardInvocation:(NSInvocation *)invocation
{
    _NSRaise(NSInvalidArgumentException, @"*** -[NSProxy forwardInvocation:] called!");
}

@end
