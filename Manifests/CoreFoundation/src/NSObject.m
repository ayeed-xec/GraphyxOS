/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreFoundation's side of the Objective-C runtime: what it adds to NSObject, and the
 * classes of its own objects. libobjc's NSObject.mm names the methods that
 * CoreFoundation replaces.
 */

#include "CoreFoundation_Prefix.h"

#include "CFInternal.h"
#include "CFRuntime_Internal.h"

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

extern CFTypeRef _CFNonObjCRetain(CFTypeRef cf);
extern void _CFNonObjCRelease(CFTypeRef cf);
extern Boolean _CFNonObjCEqual(CFTypeRef cf1, CFTypeRef cf2);
extern CFHashCode _CFNonObjCHash(CFTypeRef cf);
extern CFTypeRef _CFTryRetain(CFTypeRef cf);
extern Boolean _CFIsDeallocating(CFTypeRef cf);
CF_PRIVATE CFTypeID _CFGetNonObjCTypeID(CFTypeRef cf);

#pragma mark Every object

__attribute__((noreturn)) static void unrecognized(id self, SEL selector)
{
    Boolean const isClass = object_isClass(self);

    [NSException raise:(NSString *)CFSTR("NSInvalidArgumentException")
                format:(NSString *)CFSTR("%c[%s %s]: unrecognized selector sent to %s %p"),
                       isClass ? '+' : '-',
                       isClass ? class_getName((Class)self) : object_getClassName(self),
                       sel_getName(selector), isClass ? "class" : "instance", self];
    __builtin_unreachable();
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wobjc-protocol-method-implementation"
@implementation NSObject (CoreFoundation)

+ (NSString *)description
{
    return (NSString *)CFAutorelease(CFStringCreateWithCString(
        kCFAllocatorSystemDefault, class_getName(self), kCFStringEncodingUTF8));
}

- (NSString *)description
{
    return (NSString *)CFAutorelease(CFStringCreateWithFormat(
        kCFAllocatorSystemDefault, NULL, CFSTR("<%s: %p>"), object_getClassName(self), self));
}

+ (void)doesNotRecognizeSelector:(SEL)selector
{
    unrecognized(self, selector);
}

- (void)doesNotRecognizeSelector:(SEL)selector
{
    unrecognized(self, selector);
}

+ (CFTypeID)_cfTypeID
{
    return _kCFRuntimeIDCFType;
}

- (CFTypeID)_cfTypeID
{
    return _kCFRuntimeIDCFType;
}

+ (CFStringRef)_copyDescription
{
    return (CFStringRef)[[self description] retain];
}

- (CFStringRef)_copyDescription
{
    return (CFStringRef)[[self description] retain];
}

@end
#pragma clang diagnostic pop

#pragma mark CoreFoundation's objects

/*
 * CFRuntime.c counts the references of these objects, finds them equal and frees them.
 * A CF function sends a message to an instance of a subclass, whose methods end here.
 */
@implementation __NSCFType

+ (id)allocWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return nil;
}

- (id)retain
{
    return (id)_CFNonObjCRetain((CFTypeRef)self);
}

- (oneway void)release
{
    _CFNonObjCRelease((CFTypeRef)self);
}

- (NSUInteger)retainCount
{
    return (NSUInteger)CFGetRetainCount((CFTypeRef)self);
}

- (BOOL)_tryRetain
{
    return _CFTryRetain((CFTypeRef)self) != NULL;
}

- (BOOL)_isDeallocating
{
    return _CFIsDeallocating((CFTypeRef)self);
}

- (BOOL)allowsWeakReference
{
    return !_CFIsDeallocating((CFTypeRef)self);
}

- (BOOL)retainWeakReference
{
    return _CFTryRetain((CFTypeRef)self) != NULL;
}

- (BOOL)isEqual:(id)other
{
    return other != nil && _CFNonObjCEqual((CFTypeRef)self, (CFTypeRef)other);
}

- (NSUInteger)hash
{
    return _CFNonObjCHash((CFTypeRef)self);
}

- (CFTypeID)_cfTypeID
{
    return _CFGetNonObjCTypeID((CFTypeRef)self);
}

- (NSString *)description
{
    return (NSString *)CFAutorelease(CFCopyDescription((CFTypeRef)self));
}

@end

/*
 * The types with a class of their own, which is all that tells them apart in a message.
 * Foundation's NSString, NSNumber and the other public classes go between these and
 * NSObject; until it exists they have the methods of every CF object.
 */
__attribute__((visibility("hidden")))
@interface __NSCFString : __NSCFType
@end

@implementation __NSCFString
- (NSString *)description
{
    return (NSString *)self;
}
@end

@interface __NSCFConstantString : __NSCFString
@end

@implementation __NSCFConstantString
- (id)retain
{
    return self;
}

- (oneway void)release
{
}

- (id)autorelease
{
    return self;
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return self;
}
@end

__attribute__((visibility("hidden")))
@interface __NSCFBoolean : __NSCFType
@end

@implementation __NSCFBoolean
@end

__attribute__((visibility("hidden")))
@interface __NSCFNumber : __NSCFType
@end

@implementation __NSCFNumber
@end

@implementation NSNull

+ (NSNull *)null
{
    return (NSNull *)kCFNull;
}

+ (id)allocWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return (id)kCFNull;
}

- (id)init
{
    return self;
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return self;
}

- (id)retain
{
    return self;
}

- (oneway void)release
{
}

- (id)autorelease
{
    return self;
}

- (NSUInteger)retainCount
{
    return NSUIntegerMax;
}

- (CFTypeID)_cfTypeID
{
    return _kCFRuntimeIDCFNull;
}

- (NSString *)description
{
    return (NSString *)CFSTR("<null>");
}

@end

#pragma mark Messages without a method

extern void _CF_forwarding_prep_0(void);
#if defined(__x86_64__)
extern void _CF_forwarding_prep_1(void);
#endif

/*
 * The receiver that takes a message for `self`, for CFForwarding.S. If there is none, the
 * object says that it does not know the message, which raises an exception.
 */
CF_PRIVATE id ___forwarding___(id self, SEL selector)
{
    Class const class = object_getClass(self);

    if (class_respondsToSelector(class, @selector(forwardingTargetForSelector:))) {
        id const target = [self forwardingTargetForSelector:selector];
        if (target != nil && target != self)
            return target;
    }
    if (class_respondsToSelector(class, @selector(doesNotRecognizeSelector:)))
        [self doesNotRecognizeSelector:selector];
    else
        unrecognized(self, selector);
    return nil;
}

#pragma mark Autorelease pools

uintptr_t _CFAutoreleasePoolPush(void)
{
    return (uintptr_t)objc_autoreleasePoolPush();
}

void _CFAutoreleasePoolPop(uintptr_t pool)
{
    objc_autoreleasePoolPop((void *)pool);
}

#pragma mark Start

CF_PRIVATE void __CFInitializeBlocks(void);
CF_PRIVATE void __CFInitializeExceptions(void);

CF_PRIVATE void __CFInitializeObjC(void)
{
    uintptr_t const base = (uintptr_t)[__NSCFType class];

    for (CFTypeID type = 1; type < __CFRuntimeClassTableSize; type++)
        _SetCFRuntimeObjcClass(base, type);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFString class], _kCFRuntimeIDCFString);
    _SetCFRuntimeObjcClass((uintptr_t)[NSNull class], _kCFRuntimeIDCFNull);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFBoolean class], _kCFRuntimeIDCFBoolean);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFNumber class], _kCFRuntimeIDCFNumber);
#if defined(__x86_64__)
    objc_setForwardHandler((void *)_CF_forwarding_prep_0, (void *)_CF_forwarding_prep_1);
#else
    objc_setForwardHandler((void *)_CF_forwarding_prep_0, NULL);
#endif
    __CFInitializeBlocks();
    __CFInitializeExceptions();
}
