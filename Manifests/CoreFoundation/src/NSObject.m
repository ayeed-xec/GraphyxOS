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

#include <objc/objc-internal.h>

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
 * Bridged classes take Foundation's public class as superclass at startup (ADR-314):
 * __NSCFString becomes an NSString and __NSCFNumber an NSNumber when Foundation is
 * linked. They are compiled with NSObject (libobjc) as superclass so they exist and
 * work in a CoreFoundation-only process, where Foundation's classes are absent; each
 * implements its own reference counting, equality, hashing and description.
 */
#define CF_NSCF_LIFECYCLE(classTypeID)                                                             \
    -(id)retain                                                                                    \
    {                                                                                              \
        if (_objc_isTaggedPointer(self))                                                           \
            return self;                                                                           \
        return (id)_CFNonObjCRetain((CFTypeRef)self);                                              \
    }                                                                                              \
    -(oneway void)release                                                                          \
    {                                                                                              \
        if (_objc_isTaggedPointer(self))                                                           \
            return;                                                                                \
        _CFNonObjCRelease((CFTypeRef)self);                                                        \
    }                                                                                              \
    -(NSUInteger)retainCount                                                                       \
    {                                                                                              \
        if (_objc_isTaggedPointer(self))                                                           \
            return (NSUInteger) - 1;                                                               \
        return (NSUInteger)CFGetRetainCount((CFTypeRef)self);                                      \
    }                                                                                              \
    -(BOOL)_tryRetain                                                                              \
    {                                                                                              \
        return _objc_isTaggedPointer(self) || _CFTryRetain((CFTypeRef)self) != NULL;               \
    }                                                                                              \
    -(BOOL)_isDeallocating                                                                         \
    {                                                                                              \
        return !_objc_isTaggedPointer(self) && _CFIsDeallocating((CFTypeRef)self);                 \
    }                                                                                              \
    -(BOOL)allowsWeakReference                                                                     \
    {                                                                                              \
        return _objc_isTaggedPointer(self) || !_CFIsDeallocating((CFTypeRef)self);                 \
    }                                                                                              \
    -(BOOL)retainWeakReference                                                                     \
    {                                                                                              \
        return _objc_isTaggedPointer(self) || _CFTryRetain((CFTypeRef)self) != NULL;               \
    }                                                                                              \
    -(CFTypeID)_cfTypeID                                                                           \
    {                                                                                              \
        return (classTypeID);                                                                      \
    }

#pragma mark Strings

static const unsigned CF_stringTaggedCharacters = 49;
static const unsigned CF_stringTaggedLengthShift = 49;

/* ASCII of at most 7 bytes, or NULL: seven 7-bit characters and a 3-bit length. */
CF_EXPORT CFStringRef _CFTaggedStringCreate(const uint8_t *bytes, CFIndex length)
{
    if (length < 1 || length > 7)
        return NULL;
    uintptr_t payload = ((uintptr_t)(length - 1)) << CF_stringTaggedLengthShift;
    for (CFIndex i = 0; i < length; i++) {
        if (bytes[i] >= 0x80)
            return NULL;
        payload |= ((uintptr_t)bytes[i]) << (7 * i);
    }
    return (CFStringRef)_objc_makeTaggedPointer(OBJC_TAG_NSString, payload);
}

CF_INLINE CFIndex _CFTaggedStringLength(CFStringRef str)
{
    return (CFIndex)((_objc_getTaggedPointerValue(str) >> CF_stringTaggedLengthShift) & 7) + 1;
}

CF_INLINE UniChar _CFTaggedStringCharacter(CFStringRef str, CFIndex index)
{
    (void)CF_stringTaggedCharacters;
    return (UniChar)((_objc_getTaggedPointerValue(str) >> (7 * index)) & 0x7f);
}

extern Boolean _CFStringIsMutable(CFStringRef str);

__attribute__((visibility("hidden")))
@interface __NSCFString : NSObject
@end

@implementation __NSCFString

CF_NSCF_LIFECYCLE(CFStringGetTypeID())

- (NSUInteger)length
{
    return (NSUInteger)CFStringGetLength((CFStringRef)self);
}

- (unichar)characterAtIndex:(NSUInteger)index
{
    NSUInteger const length = [self length];
    if (index >= length)
        [NSException raise:(NSString *)CFSTR("NSRangeException")
                    format:(NSString *)CFSTR("*** -[%s characterAtIndex:]: Index %lu out of "
                                             "bounds; string length %lu"),
                           object_getClassName(self), (unsigned long)index, (unsigned long)length];
    return CFStringGetCharacterAtIndex((CFStringRef)self, (CFIndex)index);
}

- (void)getCharacters:(unichar *)buffer range:(NSRange)range
{
    CFStringGetCharacters((CFStringRef)self,
                          CFRangeMake((CFIndex)range.location, (CFIndex)range.length),
                          (UniChar *)buffer);
}

- (BOOL)_cfIsMutable
{
    return _CFStringIsMutable((CFStringRef)self);
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    if (!_CFStringIsMutable((CFStringRef)self))
        return [(id)self retain];
    return (id)CFStringCreateCopy(kCFAllocatorDefault, (CFStringRef)self);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return (id)CFStringCreateMutableCopy(kCFAllocatorDefault, 0, (CFStringRef)self);
}

- (void)replaceCharactersInRange:(NSRange)range withString:(id)string
{
    if (!_CFStringIsMutable((CFStringRef)self))
        [NSException raise:(NSString *)CFSTR("NSInvalidArgumentException")
                    format:(NSString *)CFSTR("Attempt to mutate immutable object with "
                                             "replaceCharactersInRange:withString:")];
    CFStringRef replacement = (CFStringRef)string;
    CFStringRef owned = NULL;
    if (CF_IS_OBJC(_kCFRuntimeIDCFString, (const void *)replacement)) {
        UniChar *units = (UniChar *)malloc(sizeof(UniChar) * ([(NSString *)string length] + 1));
        if (units == NULL)
            return;
        [(NSString *)string getCharacters:units range:NSMakeRange(0, [(NSString *)string length])];
        owned = CFStringCreateWithCharacters(kCFAllocatorDefault, units,
                                             (CFIndex)[(NSString *)string length]);
        free(units);
        replacement = owned;
    }
    CFStringReplace((CFMutableStringRef)self,
                    CFRangeMake((CFIndex)range.location, (CFIndex)range.length), replacement);
    if (owned != NULL)
        CFRelease(owned);
}

- (NSString *)description
{
    return (NSString *)self;
}

- (NSUInteger)hash
{
    return (NSUInteger)_CFNonObjCHash((CFTypeRef)self);
}

- (BOOL)isEqual:(id)other
{
    if (other == self)
        return YES;
    if (other == nil)
        return NO;
    if (_objc_isTaggedPointer((__bridge const void *)other) ||
        CF_IS_OBJC(_kCFRuntimeIDCFString, (const void *)other))
        return [(NSString *)other isEqual:self];
    return _CFNonObjCEqual((CFTypeRef)self, (CFTypeRef)other);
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

- (NSUInteger)retainCount
{
    return (NSUInteger)-1;
}

- (BOOL)_tryRetain
{
    return YES;
}

- (BOOL)_isDeallocating
{
    return NO;
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return self;
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return (id)CFStringCreateMutableCopy(kCFAllocatorDefault, 0, (CFStringRef)self);
}
@end

@interface NSTaggedPointerString : NSObject
@end

@implementation NSTaggedPointerString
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
    return (NSUInteger)-1;
}

- (BOOL)_tryRetain
{
    return YES;
}

- (BOOL)_isDeallocating
{
    return NO;
}

- (BOOL)allowsWeakReference
{
    return YES;
}

- (BOOL)retainWeakReference
{
    return YES;
}

- (CFTypeID)_cfTypeID
{
    return CFStringGetTypeID();
}

- (NSUInteger)length
{
    return (NSUInteger)_CFTaggedStringLength((CFStringRef)self);
}

- (unichar)characterAtIndex:(NSUInteger)index
{
    NSUInteger const length = [self length];
    if (index >= length)
        [NSException raise:(NSString *)CFSTR("NSRangeException")
                    format:(NSString *)CFSTR("*** -[%s characterAtIndex:]: Index %lu out of "
                                             "bounds; string length %lu"),
                           object_getClassName(self), (unsigned long)index, (unsigned long)length];
    return _CFTaggedStringCharacter((CFStringRef)self, (CFIndex)index);
}

- (void)getCharacters:(unichar *)buffer range:(NSRange)range
{
    NSUInteger const length = [self length];
    for (NSUInteger i = 0; i < range.length; i++) {
        NSUInteger const index = range.location + i;
        buffer[i] =
            index < length ? _CFTaggedStringCharacter((CFStringRef)self, (CFIndex)index) : 0;
    }
}

- (BOOL)_cfIsMutable
{
    return NO;
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return self;
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    NSUInteger const length = [self length];
    UniChar units[8];
    [self getCharacters:units range:NSMakeRange(0, length)];
    CFMutableStringRef result = CFStringCreateMutable(kCFAllocatorDefault, 0);
    if (result != NULL)
        CFStringAppendCharacters(result, units, (CFIndex)length);
    return (id)result;
}

- (NSString *)description
{
    return (NSString *)self;
}

- (NSUInteger)hash
{
    NSUInteger const length = [self length];
    UniChar units[8];
    [self getCharacters:units range:NSMakeRange(0, length)];
    CFStringRef copy = CFStringCreateWithCharacters(kCFAllocatorDefault, units, (CFIndex)length);
    NSUInteger const hash = copy != NULL ? (NSUInteger)_CFNonObjCHash((CFTypeRef)copy) : 0;
    if (copy != NULL)
        CFRelease(copy);
    return hash;
}

- (BOOL)isEqual:(id)other
{
    if (other == self)
        return YES;
    if (other == nil)
        return NO;
    NSUInteger const length = [self length];
    Class const stringClass = objc_lookUpClass("NSString");
    if (stringClass != Nil && [other isKindOfClass:stringClass]) {
        NSString *string = (NSString *)other;
        if ([string length] != length)
            return NO;
        for (NSUInteger i = 0; i < length; i++)
            if ([string characterAtIndex:i] !=
                _CFTaggedStringCharacter((CFStringRef)self, (CFIndex)i))
                return NO;
        return YES;
    }
    return NO;
}
@end

#pragma mark Numbers

/*
 * Tagged numbers hold a signed 40-bit integer, below the smallest value 26.3 was
 * measured not to tag (ADR-317). The exact macOS limit is an open point.
 */
static const uint64_t CF_numberTaggedMask = ((uint64_t)1 << 40) - 1;

CF_EXPORT id _CFTaggedNumberCreate(int64_t value)
{
    if (value < -((int64_t)1 << 39) || value > (((int64_t)1 << 39) - 1))
        return nil;
    return (id)_objc_makeTaggedPointer(OBJC_TAG_NSNumber, (uintptr_t)value & CF_numberTaggedMask);
}

CF_INLINE int64_t _CFTaggedNumberValue(id number)
{
    uint64_t const raw = _objc_getTaggedPointerValue((const void *)number) & CF_numberTaggedMask;
    return raw & (((uint64_t)1 << 39)) ? (int64_t)(raw | ~CF_numberTaggedMask) : (int64_t)raw;
}

__attribute__((visibility("hidden")))
@interface __NSCFNumber : NSObject
@end

static const char *CFObjCTypeForCFNumberType(CFNumberType type)
{
    switch (type) {
    case kCFNumberSInt8Type:
        return "c";
    case kCFNumberSInt16Type:
        return "s";
    case kCFNumberSInt32Type:
        return "i";
    case kCFNumberSInt64Type:
        return "q";
    case kCFNumberFloat32Type:
        return "f";
    case kCFNumberFloat64Type:
        return "d";
    case kCFNumberCharType:
        return "c";
    case kCFNumberShortType:
        return "s";
    case kCFNumberIntType:
        return "i";
    case kCFNumberLongType:
        return "q";
    case kCFNumberLongLongType:
        return "q";
    case kCFNumberFloatType:
        return "f";
    case kCFNumberDoubleType:
        return "d";
    case kCFNumberCFIndexType:
        return "q";
    case kCFNumberNSIntegerType:
        return "q";
    case kCFNumberCGFloatType:
        return "d";
    default:
        return "q";
    }
}

@implementation __NSCFNumber

CF_NSCF_LIFECYCLE(CFNumberGetTypeID())

- (const char *)objCType
{
    if (_objc_isTaggedPointer(self))
        return "q";
    return CFObjCTypeForCFNumberType(CFNumberGetType((CFNumberRef)self));
}

- (void)getValue:(void *)value
{
    if (_objc_isTaggedPointer(self)) {
        if (value != NULL)
            *(int64_t *)value = _CFTaggedNumberValue(self);
        return;
    }
    CFNumberType const type = CFNumberGetType((CFNumberRef)self);
    if (value != NULL)
        CFNumberGetValue((CFNumberRef)self, type, value);
}

- (BOOL)boolValue
{
    if (_objc_isTaggedPointer(self))
        return _CFTaggedNumberValue(self) != 0;
    char value = 0;
    if (!CFNumberGetValue((CFNumberRef)self, kCFNumberCharType, &value))
        return NO;
    return value != 0;
}

- (NSString *)description
{
    NSString *result = nil;
    if (_objc_isTaggedPointer(self)) {
        char buffer[32];
        snprintf(buffer, sizeof(buffer), "%lld", (long long)_CFTaggedNumberValue(self));
        return (NSString *)CFAutorelease(
            CFStringCreateWithCString(kCFAllocatorDefault, buffer, kCFStringEncodingUTF8));
    }
    return (NSString *)CFAutorelease(CFCopyDescription((CFTypeRef)self));
}

- (NSUInteger)hash
{
    if (_objc_isTaggedPointer(self)) {
        int64_t const value = _CFTaggedNumberValue(self);
        CFNumberRef copy = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &value);
        if (copy == NULL)
            return 0;
        NSUInteger const hash = (NSUInteger)_CFNonObjCHash((CFTypeRef)copy);
        CFRelease(copy);
        return hash;
    }
    return (NSUInteger)_CFNonObjCHash((CFTypeRef)self);
}

- (BOOL)isEqual:(id)other
{
    if (other == self)
        return YES;
    if (other == nil)
        return NO;
    if (_objc_isTaggedPointer(self)) {
        Class const numberClass = objc_lookUpClass("NSNumber");
        if (numberClass != Nil && [other isKindOfClass:numberClass]) {
            double mine, theirs;
            [self getValue:&mine];
            [other getValue:&theirs];
            return mine == theirs;
        }
        return NO;
    }
    return _CFNonObjCEqual((CFTypeRef)self, (CFTypeRef)other);
}
@end

__attribute__((visibility("hidden")))
@interface __NSCFBoolean : __NSCFNumber
@end

@implementation __NSCFBoolean

CF_NSCF_LIFECYCLE(CFBooleanGetTypeID())

- (const char *)objCType
{
    return "c";
}

- (void)getValue:(void *)value
{
    if (value != NULL)
        *(char *)value = CFBooleanGetValue((CFBooleanRef)self) ? 1 : 0;
}

- (BOOL)boolValue
{
    return CFBooleanGetValue((CFBooleanRef)self) ? YES : NO;
}

- (NSUInteger)hash
{
    return (NSUInteger)_CFNonObjCHash((CFTypeRef)self);
}

- (BOOL)isEqual:(id)other
{
    if (other == self)
        return YES;
    if (other == nil)
        return NO;
    return _CFNonObjCEqual((CFTypeRef)self, (CFTypeRef)other);
}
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

static void _CFAttachFoundationSuperclass(const char *className, Class superclass)
{
    Class const cls = objc_lookUpClass(className);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (cls != Nil)
        class_setSuperclass(cls, superclass);
#pragma clang diagnostic pop
}

CF_PRIVATE void __CFInitializeObjC(void)
{
    Class const stringClass = objc_lookUpClass("NSString");
    Class const mutableStringClass = objc_lookUpClass("NSMutableString");
    Class const numberClass = objc_lookUpClass("NSNumber");
    /* On macOS an NSMutableString object is an __NSCFString (probe result
       `cluster kind=nsmutablestring class=__NSCFString`), and the mutable methods
       (appendString:, setString:) live on NSMutableString and call the
       replaceCharactersInRange:withString: that __NSCFString implements. */
    Class const cfStringSuperclass = mutableStringClass != Nil ? mutableStringClass : stringClass;
    if (cfStringSuperclass != Nil)
        _CFAttachFoundationSuperclass("__NSCFString", cfStringSuperclass);
    if (stringClass != Nil)
        _CFAttachFoundationSuperclass("NSTaggedPointerString", stringClass);
    if (numberClass != Nil)
        _CFAttachFoundationSuperclass("__NSCFNumber", numberClass);

    uintptr_t const base = (uintptr_t)[__NSCFType class];

    for (CFTypeID type = 1; type < __CFRuntimeClassTableSize; type++)
        _SetCFRuntimeObjcClass(base, type);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFString class], _kCFRuntimeIDCFString);
    _SetCFRuntimeObjcClass((uintptr_t)[NSNull class], _kCFRuntimeIDCFNull);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFBoolean class], _kCFRuntimeIDCFBoolean);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFNumber class], _kCFRuntimeIDCFNumber);
    _objc_registerTaggedPointerClass(OBJC_TAG_NSString, [NSTaggedPointerString class]);
    _objc_registerTaggedPointerClass(OBJC_TAG_NSNumber, [__NSCFNumber class]);
#if defined(__x86_64__)
    objc_setForwardHandler((void *)_CF_forwarding_prep_0, (void *)_CF_forwarding_prep_1);
#else
    objc_setForwardHandler((void *)_CF_forwarding_prep_0, NULL);
#endif
    __CFInitializeBlocks();
    __CFInitializeExceptions();
}
