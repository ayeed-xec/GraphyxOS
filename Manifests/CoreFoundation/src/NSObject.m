/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreFoundation's side of the Objective-C runtime: what it adds to NSObject, and the
 * classes of its own objects. libobjc's NSObject.mm names the methods that
 * CoreFoundation replaces.
 */

#include "CoreFoundation_Prefix.h"

#include "CFInternal.h"
#include "CFNumber_Private.h"
#include "CFRuntime_Internal.h"

#include <objc/objc-internal.h>

/* Every class here is that of a CoreFoundation type, which the compiler cannot know. */
#pragma clang diagnostic ignored "-Wbridge-cast"

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

extern CFTypeRef _CFNonObjCRetain(CFTypeRef cf);
extern CFIndex _CFNonObjCGetRetainCount(CFTypeRef cf);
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
    return (NSUInteger)_CFNonObjCGetRetainCount((CFTypeRef)self);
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
        return (NSUInteger)_CFNonObjCGetRetainCount((CFTypeRef)self);                              \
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
    return (UniChar)((_objc_getTaggedPointerValue(str) >> (7 * index)) & 0x7f);
}

CF_EXPORT CFIndex _CFTaggedStringGetBytes(CFStringRef str, uint8_t *buffer)
{
    if (!_objc_isTaggedPointer(str) || _objc_getTaggedPointerTag(str) != OBJC_TAG_NSString)
        return 0;
    CFIndex const length = _CFTaggedStringLength(str);
    if (buffer != NULL) {
        for (CFIndex i = 0; i < length; i++)
            buffer[i] = (uint8_t)_CFTaggedStringCharacter(str, i);
        buffer[length] = 0;
    }
    return length;
}

/* CoreFoundation's functions check their arguments in a debug build only. */
static void checkRange(id self, SEL selector, NSRange range, NSUInteger length)
{
    if (range.location > length || range.length > length - range.location)
        [NSException
             raise:(NSString *)CFSTR("NSRangeException")
            format:(NSString *)CFSTR("*** -[%s %s]: Range {%lu, %lu} out of bounds; "
                                     "string length %lu"),
                   object_getClassName(self), sel_getName(selector), (unsigned long)range.location,
                   (unsigned long)range.length, (unsigned long)length];
}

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
    checkRange(self, _cmd, range, [self length]);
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
    /* The new text can be any string: CFString asks it for its characters. */
    int const error = __CFStringCheckAndReplace(
        (CFMutableStringRef)self, CFRangeMake((CFIndex)range.location, (CFIndex)range.length),
        (CFStringRef)string);

    switch (error) {
    case _CFStringErrNone:
        return;
    case _CFStringErrNotMutable:
        [NSException raise:(NSString *)CFSTR("NSInvalidArgumentException")
                    format:(NSString *)CFSTR("Attempt to mutate immutable object with %s"),
                           sel_getName(_cmd)];
        return;
    case _CFStringErrNilArg:
        [NSException raise:(NSString *)CFSTR("NSInvalidArgumentException")
                    format:(NSString *)CFSTR("*** -[%s %s]: nil argument"),
                           object_getClassName(self), sel_getName(_cmd)];
        return;
    default:
        checkRange(self, _cmd, range, [self length]);
    }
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
    if (CF_IS_OBJC(_kCFRuntimeIDCFString, (const void *)other))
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
    checkRange(self, _cmd, range, [self length]);
    for (NSUInteger i = 0; i < range.length; i++)
        buffer[i] = _CFTaggedStringCharacter((CFStringRef)self, (CFIndex)(range.location + i));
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
    uint8_t bytes[8];
    CFIndex const length = _CFTaggedStringGetBytes((CFStringRef)self, bytes);

    return (NSUInteger)CFStringHashISOLatin1CString(bytes, length);
}

- (BOOL)isEqual:(id)other
{
    if (other == self)
        return YES;
    /* Two tagged strings of one text are one pointer. */
    if (other == nil || _objc_isTaggedPointer((const void *)other) ||
        CFGetTypeID((CFTypeRef)other) != _kCFRuntimeIDCFString)
        return NO;

    NSUInteger const length = [self length];
    UniChar units[7];
    if ((NSUInteger)CFStringGetLength((CFStringRef)other) != length)
        return NO;
    CFStringGetCharacters((CFStringRef)other, CFRangeMake(0, (CFIndex)length), units);
    for (NSUInteger i = 0; i < length; i++)
        if (units[i] != _CFTaggedStringCharacter((CFStringRef)self, (CFIndex)i))
            return NO;
    return YES;
}
@end

#pragma mark Numbers

/*
 * A tagged number holds a signed 40-bit integer, below the smallest value 26.3 was measured
 * not to tag (ADR-317), and above it the CFNumberType that it was made with. The exact limit
 * of macOS is an open point.
 */
static const unsigned CF_numberTaggedBits = 40;
static const uint64_t CF_numberTaggedMask = ((uint64_t)1 << CF_numberTaggedBits) - 1;

CF_EXPORT CFNumberRef _CFTaggedNumberCreate(CFNumberType type, int64_t value)
{
    int64_t const limit = (int64_t)1 << (CF_numberTaggedBits - 1);

    if (type < kCFNumberSInt8Type || type > kCFNumberSInt64Type || value < -limit || value >= limit)
        return NULL;
    return (CFNumberRef)_objc_makeTaggedPointer(OBJC_TAG_NSNumber,
                                                ((uintptr_t)type << CF_numberTaggedBits) |
                                                    ((uintptr_t)value & CF_numberTaggedMask));
}

/* The type that holds every value of the C type: CFNumber has no unsigned ones. */
static CFNumberType typeForEncoding(char encoding)
{
    switch (encoding) {
    case 'c':
    case 'B':
        return kCFNumberSInt8Type;
    case 'C':
    case 's':
        return kCFNumberSInt16Type;
    case 'S':
    case 'i':
    case 'l':
        return kCFNumberSInt32Type;
    case 'I':
    case 'L':
    case 'q':
        return kCFNumberSInt64Type;
    case 'Q':
        return kCFNumberSInt128Type;
    case 'f':
        return kCFNumberFloat32Type;
    case 'd':
        return kCFNumberFloat64Type;
    default:
        return 0;
    }
}

/* A subclass says what it holds with the two methods of NSValue. */
static void getContentsOfSubclass(NSNumber *number, _CFNumberContents *contents)
{
    const char *const encoding = [number objCType];
    char const code = encoding != NULL && encoding[0] != 0 && encoding[1] == 0 ? encoding[0] : 0;
    union {
        char c;
        unsigned char C;
        short s;
        unsigned short S;
        int i;
        unsigned int I;
        long long q;
        unsigned long long Q;
        float f;
        double d;
        long double all;
    } value;

    contents->type = typeForEncoding(code);
    if (contents->type == 0)
        [NSException raise:(NSString *)CFSTR("NSInvalidArgumentException")
                    format:(NSString *)CFSTR("*** -[%s objCType]: '%s' is not the type of a "
                                             "number"),
                           object_getClassName(number), encoding != NULL ? encoding : "(null)"];
    memset(&value, 0, sizeof(value));
    [number getValue:&value];
    switch (code) {
    case 'c':
        contents->integer = value.c;
        break;
    case 'B':
    case 'C':
        contents->integer = value.C;
        break;
    case 's':
        contents->integer = value.s;
        break;
    case 'S':
        contents->integer = value.S;
        break;
    case 'i':
    case 'l':
        contents->integer = value.i;
        break;
    case 'I':
    case 'L':
        contents->integer = value.I;
        break;
    case 'q':
        contents->integer = value.q;
        break;
    case 'Q':
        contents->integer = value.Q;
        if (value.Q <= INT64_MAX)
            contents->type = kCFNumberSInt64Type;
        break;
    case 'f':
        contents->real = value.f;
        break;
    case 'd':
        contents->real = value.d;
        break;
    }
}

CF_EXPORT Boolean _CFNumberContentsAreReal(const _CFNumberContents *contents)
{
    return contents->type == kCFNumberFloat32Type || contents->type == kCFNumberFloat64Type;
}

/* CFNumber has the high half of a 128-bit integer first, and C has it last. */
static __int128 getWideInteger(CFNumberRef number)
{
    CFSInt128Struct halves = {0, 0};

    CFNumberGetValue(number, kCFNumberSInt128Type, &halves);
    return (__int128)(((unsigned __int128)(uint64_t)halves.high << 64) | halves.low);
}

CF_EXPORT CFNumberRef _CFNumberCreateWithContents(const _CFNumberContents *contents)
{
    CFSInt128Struct const halves = {(int64_t)(contents->integer >> 64),
                                    (uint64_t)contents->integer};
    float const single = (float)contents->real;
    void const *source = &contents->integer; /* whose low bytes are the shorter types */

    if (contents->type == kCFNumberSInt128Type)
        source = &halves;
    else if (contents->type == kCFNumberFloat32Type)
        source = &single;
    else if (contents->type == kCFNumberFloat64Type)
        source = &contents->real;
    return CFNumberCreate(kCFAllocatorDefault, contents->type, source);
}

CF_EXPORT void _CFNumberGetContents(CFTypeRef number, _CFNumberContents *contents)
{
    contents->real = 0;
    contents->integer = 0;
    if (_objc_isTaggedPointer(number) && _objc_getTaggedPointerTag(number) == OBJC_TAG_NSNumber) {
        uint64_t const payload = _objc_getTaggedPointerValue(number);
        unsigned const unused = 64 - CF_numberTaggedBits;

        contents->type = (CFNumberType)(payload >> CF_numberTaggedBits);
        contents->integer = (int64_t)(payload << unused) >> unused;
    }
    else if (number == (CFTypeRef)kCFBooleanTrue || number == (CFTypeRef)kCFBooleanFalse) {
        contents->type = kCFNumberSInt8Type;
        contents->integer = number == (CFTypeRef)kCFBooleanTrue;
    }
    else if (CF_IS_OBJC(_kCFRuntimeIDCFNumber, number)) {
        getContentsOfSubclass((NSNumber *)number, contents);
    }
    else {
        contents->type = _CFNumberGetType2((CFNumberRef)number);
        if (_CFNumberContentsAreReal(contents))
            CFNumberGetValue((CFNumberRef)number, kCFNumberFloat64Type, &contents->real);
        else
            contents->integer = getWideInteger((CFNumberRef)number);
    }
}

/* The order of CFNumberCompare, for the numbers that it sends a message to. */
static CFComparisonResult compareReals(double first, double second)
{
    Boolean const negative = signbit(first) != 0, other = signbit(second) != 0;

    if (isnan(first) || isnan(second)) {
        if (isnan(first) && isnan(second))
            return kCFCompareEqualTo;
        if (isnan(first))
            return other ? kCFCompareGreaterThan : kCFCompareLessThan;
        return negative ? kCFCompareLessThan : kCFCompareGreaterThan;
    }
    if (negative != other)
        return negative ? kCFCompareLessThan : kCFCompareGreaterThan;
    if (first == second)
        return kCFCompareEqualTo;
    return first < second ? kCFCompareLessThan : kCFCompareGreaterThan;
}

static CFComparisonResult compareRealToInteger(double real, __int128 integer)
{
    if (isnan(real))
        return integer < 0 ? kCFCompareGreaterThan : kCFCompareLessThan;
    if (real < -0x1p127)
        return kCFCompareLessThan;
    if (real >= 0x1p127)
        return kCFCompareGreaterThan;

    __int128 const whole = (__int128)real;
    if (whole != integer)
        return whole < integer ? kCFCompareLessThan : kCFCompareGreaterThan;
    /* `integer` is a double's whole part, so it is a double itself. */
    return compareReals(real, (double)integer);
}

CF_EXPORT CFComparisonResult _CFNumberContentsCompare(const _CFNumberContents *first,
                                                      const _CFNumberContents *second)
{
    Boolean const real = _CFNumberContentsAreReal(first), other = _CFNumberContentsAreReal(second);

    if (real && other)
        return compareReals(first->real, second->real);
    if (real)
        return compareRealToInteger(first->real, second->integer);
    if (other)
        return -compareRealToInteger(second->real, first->integer);
    if (first->integer == second->integer)
        return kCFCompareEqualTo;
    return first->integer < second->integer ? kCFCompareLessThan : kCFCompareGreaterThan;
}

/* The hash of CFNumber: that of the double nearest to the value. */
CF_EXPORT CFHashCode _CFNumberContentsHash(const _CFNumberContents *contents)
{
    return _CFHashDouble(_CFNumberContentsAreReal(contents) ? contents->real
                                                            : (double)contents->integer);
}

CF_EXPORT Boolean _CFNumberContentsGetValue(const _CFNumberContents *contents, CFNumberType type,
                                            void *value)
{
    CFNumberRef number;
    Boolean exact;

    if (type == contents->type || (type == kCFNumberSInt64Type && contents->type < type)) {
        int64_t const integer = (int64_t)contents->integer;

        switch (type) {
        case kCFNumberSInt8Type:
        case kCFNumberSInt16Type:
        case kCFNumberSInt32Type:
        case kCFNumberSInt64Type:
            if (value != NULL)
                memcpy(value, &integer, (size_t)1 << (type - kCFNumberSInt8Type));
            return true;
        default:
            break;
        }
    }
    /* CFNumber says what each of the other conversions gives. */
    number = _CFNumberCreateWithContents(contents);
    if (number == NULL)
        return false;
    exact = CFNumberGetValue(number, type, value);
    CFRelease(number);
    return exact;
}

CF_EXPORT CFStringRef _CFNumberContentsCopyText(const _CFNumberContents *contents,
                                                CFDictionaryRef locale)
{
    __int128 const integer = contents->integer;
    unsigned __int128 rest = integer < 0 ? -(unsigned __int128)integer : (unsigned __int128)integer;
    char digits[41]; /* 39 of them, the sign and the end */
    char *first = digits + sizeof(digits) - 1;

    /* The formats that NSNumber documents for its description. */
    if (contents->type == kCFNumberFloat32Type)
        return CFStringCreateWithFormat(kCFAllocatorDefault, locale, CFSTR("%0.7g"),
                                        contents->real);
    if (contents->type == kCFNumberFloat64Type)
        return CFStringCreateWithFormat(kCFAllocatorDefault, locale, CFSTR("%0.16g"),
                                        contents->real);
    if (integer >= INT64_MIN && integer <= INT64_MAX)
        return CFStringCreateWithFormat(kCFAllocatorDefault, locale, CFSTR("%lld"),
                                        (long long)integer);
    if (integer > 0 && integer <= UINT64_MAX)
        return CFStringCreateWithFormat(kCFAllocatorDefault, locale, CFSTR("%llu"),
                                        (unsigned long long)integer);
    /* Only CFNumber's own 128-bit type gets here, and no format has it. */
    for (*first = '\0'; rest != 0; rest /= 10)
        *--first = (char)('0' + (int)(rest % 10));
    if (integer < 0)
        *--first = '-';
    return CFStringCreateWithCString(kCFAllocatorDefault, first, kCFStringEncodingASCII);
}

static Boolean equalNumbers(CFTypeRef number, CFTypeRef other)
{
    _CFNumberContents mine, theirs;
    CFTypeID type;

    if (other == number)
        return true;
    if (other == NULL)
        return false;
    type = CFGetTypeID(other);
    if (type != _kCFRuntimeIDCFNumber && type != _kCFRuntimeIDCFBoolean)
        return false;
    _CFNumberGetContents(number, &mine);
    _CFNumberGetContents(other, &theirs);
    return _CFNumberContentsCompare(&mine, &theirs) == kCFCompareEqualTo;
}

__attribute__((visibility("hidden")))
@interface __NSCFNumber : NSObject
@end

/*
 * CFNumber.c sends these messages to a number that is not a CFNumber: a tagged one, a boolean
 * or an object of a subclass. NSNumber answers them the same way for the subclass.
 */
@implementation __NSCFNumber

CF_NSCF_LIFECYCLE(CFNumberGetTypeID())

- (const char *)objCType
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    switch (contents.type) {
    case kCFNumberSInt8Type:
        return "c";
    case kCFNumberSInt16Type:
        return "s";
    case kCFNumberSInt32Type:
        return "i";
    case kCFNumberFloat32Type:
        return "f";
    case kCFNumberFloat64Type:
        return "d";
    case kCFNumberSInt128Type:
        return "Q";
    default:
        return "q";
    }
}

- (void)getValue:(void *)value
{
    _CFNumberContents contents;

    if (value == NULL)
        return;
    _CFNumberGetContents(self, &contents);
    switch (contents.type) {
    case kCFNumberFloat32Type:
        *(float *)value = (float)contents.real;
        break;
    case kCFNumberFloat64Type:
        *(double *)value = contents.real;
        break;
    case kCFNumberSInt128Type:
        *(unsigned long long *)value = (unsigned long long)contents.integer;
        break;
    default:
        _CFNumberContentsGetValue(&contents, contents.type, value);
        break;
    }
}

- (BOOL)boolValue
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    return _CFNumberContentsAreReal(&contents) ? contents.real != 0 : contents.integer != 0;
}

- (NSString *)description
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    return (NSString *)CFAutorelease(_CFNumberContentsCopyText(&contents, NULL));
}

- (NSUInteger)hash
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    return (NSUInteger)_CFNumberContentsHash(&contents);
}

- (BOOL)isEqual:(id)other
{
    return equalNumbers(self, other);
}

- (CFNumberType)_cfNumberType
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    return contents.type;
}

- (Boolean)_getValue:(void *)value forType:(CFNumberType)type
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    return _CFNumberContentsGetValue(&contents, type, value);
}

- (CFComparisonResult)compare:(NSNumber *)other
{
    _CFNumberContents mine, theirs;

    if (other == nil)
        [NSException raise:(NSString *)CFSTR("NSInvalidArgumentException")
                    format:(NSString *)CFSTR("*** -[%s %s]: nil argument"),
                           object_getClassName(self), sel_getName(_cmd)];
    _CFNumberGetContents(self, &mine);
    _CFNumberGetContents(other, &theirs);
    return _CFNumberContentsCompare(&mine, &theirs);
}

- (CFComparisonResult)_reverseCompare:(NSNumber *)other
{
    _CFNumberContents mine, theirs;

    _CFNumberGetContents(self, &mine);
    _CFNumberGetContents(other, &theirs);
    return _CFNumberContentsCompare(&theirs, &mine);
}

@end

__attribute__((visibility("hidden")))
@interface __NSCFBoolean : __NSCFNumber
@end

/* A number of type char, 1 or 0, that keeps its own type for CoreFoundation. */
@implementation __NSCFBoolean

CF_NSCF_LIFECYCLE(CFBooleanGetTypeID())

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

/* CFCollections.m: what a `for (object in collection)` does when the collection changed. */
CF_PRIVATE __attribute__((noreturn)) void __CFRaiseMutated(id collection);

CF_PRIVATE void __CFInitializeObjC(void)
{
    Class const stringClass = objc_lookUpClass("NSString");
    Class const mutableStringClass = objc_lookUpClass("NSMutableString");
    Class const numberClass = objc_lookUpClass("NSNumber");
    Class const errorClass = objc_lookUpClass("NSError");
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
    if (errorClass != Nil)
        _CFAttachFoundationSuperclass("__NSCFError", errorClass);

    uintptr_t const base = (uintptr_t)[__NSCFType class];

    for (CFTypeID type = 1; type < __CFRuntimeClassTableSize; type++)
        _SetCFRuntimeObjcClass(base, type);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFString class], _kCFRuntimeIDCFString);
    _SetCFRuntimeObjcClass((uintptr_t)[NSNull class], _kCFRuntimeIDCFNull);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFBoolean class], _kCFRuntimeIDCFBoolean);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFNumber class], _kCFRuntimeIDCFNumber);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFArray class], _kCFRuntimeIDCFArray);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFDictionary class], _kCFRuntimeIDCFDictionary);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFSet class], _kCFRuntimeIDCFSet);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFData class], _kCFRuntimeIDCFData);
    _SetCFRuntimeObjcClass((uintptr_t)[__NSCFError class], _kCFRuntimeIDCFError);
    _objc_registerTaggedPointerClass(OBJC_TAG_NSString, [NSTaggedPointerString class]);
    _objc_registerTaggedPointerClass(OBJC_TAG_NSNumber, [__NSCFNumber class]);
#if defined(__x86_64__)
    objc_setForwardHandler((void *)_CF_forwarding_prep_0, (void *)_CF_forwarding_prep_1);
#else
    objc_setForwardHandler((void *)_CF_forwarding_prep_0, NULL);
#endif
    objc_setEnumerationMutationHandler(__CFRaiseMutated);
    __CFInitializeBlocks();
    __CFInitializeExceptions();
}
