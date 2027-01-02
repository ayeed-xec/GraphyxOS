/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include "NSStringNumber.h"

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <xlocale.h>

#include <unicode/unorm2.h>

#pragma mark Strings for CoreFoundation

/*
 * CoreFoundation does the work of these classes. A function of CFString sends a message to a
 * string that is not its own, and the methods here are what answers, so they must not hand such
 * a string back to it. They hand it a view: the string itself if it is a CFString, and otherwise
 * a CFString on the stack over its characters. That takes no memory for a tagged string or a
 * short one, and nothing keeps it: no view leaves the method that made it, and none goes to a
 * method of another object, which could retain it.
 */
typedef struct {
    /* What the compiler makes of a string constant. */
    struct {
        const void *isa;
        uint64_t info;
        const void *characters;
        long length;
    } constant;
    CFStringRef string;
    unichar *allocated;
    unichar inline_characters[64];
} StringView;

static void CloseView(StringView *view)
{
    free(view->allocated);
}

/* A view that is not open yet has nothing to free: a method can return or raise before it is. */
#define STRING_VIEW(name)                                                                          \
    __attribute__((cleanup(CloseView))) StringView name;                                           \
    name.allocated = NULL

__attribute__((noreturn)) static void RaiseOutOfMemory(NSUInteger size)
{
    _NSRaise(NSMallocException, @"*** Out of memory for a string of %lu bytes",
             (unsigned long)size);
}

static unichar *AllocateCharacters(NSUInteger length)
{
    size_t size;
    unichar *characters = NULL;

    if (!__builtin_mul_overflow(length, sizeof(unichar), &size))
        characters = (unichar *)malloc(size);
    if (characters == NULL)
        RaiseOutOfMemory(length > SIZE_MAX / sizeof(unichar) ? SIZE_MAX : size);
    return characters;
}

/* YES for an object that CFString.c made: its functions do not send it a message. */
static inline BOOL IsCFString(NSString *string)
{
    return !_CFIsObjC(CFStringGetTypeID(), (void *)string);
}

static CFStringRef OpenView(StringView *view, NSString *string)
{
    view->allocated = NULL;
    if (IsCFString(string)) {
        view->string = (CFStringRef)string;
        return view->string;
    }
    CFIndex const tagged =
        _CFTaggedStringGetBytes((CFStringRef)string, (uint8_t *)view->inline_characters);
    if (tagged > 0) {
        /* ASCII with a zero at its end, as CFSTR has it. */
        memcpy(&view->constant, (const void *)CFSTR("ascii"), sizeof(view->constant));
        view->constant.length = tagged;
        view->constant.characters = view->inline_characters;
    }
    else {
        NSUInteger const length = [string length];
        unichar *characters = view->inline_characters;

        if (length > sizeof(view->inline_characters) / sizeof(unichar)) {
            characters = AllocateCharacters(length);
            view->allocated = characters;
        }
        [string getCharacters:characters range:NSMakeRange(0, length)];
        memcpy(&view->constant, (const void *)CFSTR("\u4E2D"), sizeof(view->constant));
        view->constant.length = (long)length;
        view->constant.characters = characters;
    }
    view->string = (CFStringRef)(const void *)&view->constant;
    return view->string;
}

/* A string that does not change any more, tagged if this one is. The caller releases it. */
CFStringRef _NSCreateCFString(NSString *string)
{
    CFStringRef result;

    if (IsCFString(string)) {
        result = CFStringCreateCopy(kCFAllocatorDefault, (CFStringRef)string);
    }
    else if (_CFTaggedStringGetBytes((CFStringRef)string, NULL) > 0) {
        result = (CFStringRef)string;
    }
    else {
        STRING_VIEW(view);
        OpenView(&view, string);
        result = CFStringCreateWithCharacters(
            kCFAllocatorDefault, (const UniChar *)view.constant.characters, view.constant.length);
    }
    if (result == NULL)
        RaiseOutOfMemory([string length] * sizeof(unichar));
    return result;
}

static CFMutableStringRef CreateMutableCopy(NSString *string)
{
    STRING_VIEW(view);
    CFMutableStringRef const result =
        CFStringCreateMutableCopy(kCFAllocatorDefault, 0, OpenView(&view, string));

    if (result == NULL)
        RaiseOutOfMemory([string length] * sizeof(unichar));
    return result;
}

/* The same text, tagged if it can be. It takes the place of `string`, which it releases. */
static NSString *Compact(CFStringRef string)
{
    CFIndex const length = string != NULL ? CFStringGetLength(string) : 0;

    if (length >= 1 && length <= 7 && IsCFString((NSString *)string)) {
        uint8_t bytes[7];
        CFStringRef tagged = NULL;

        if (CFStringGetBytes(string, CFRangeMake(0, length), kCFStringEncodingASCII, 0, false,
                             bytes, sizeof(bytes), NULL) == length)
            tagged = _CFTaggedStringCreate(bytes, length);
        if (tagged != NULL) {
            CFRelease(string);
            return (NSString *)tagged;
        }
    }
    return (NSString *)string;
}

/* The string that a method returns: it does not change any more. It releases `string`. */
static NSString *Finish(CFMutableStringRef string)
{
    CFStringRef const result = CFStringCreateCopy(kCFAllocatorDefault, string);

    CFRelease(string);
    if (result == NULL)
        RaiseOutOfMemory(0);
    return [Compact(result) autorelease];
}

#pragma mark Arguments

static void CheckRange(NSString *receiver, SEL selector, NSRange range, NSUInteger length)
{
    if (range.location > length || range.length > length - range.location)
        _NSRaiseRange(receiver, selector, range, length);
}

static void CheckArgument(id receiver, SEL selector, id argument)
{
    if (argument == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: nil argument",
                 object_getClassName(receiver), sel_getName(selector));
}

__attribute__((noreturn)) static void RaiseAbstract(id receiver, SEL selector)
{
    _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: method only defined for abstract class",
             object_getClassName(receiver), sel_getName(selector));
}

static CFRange RangeForCF(NSRange range)
{
    return CFRangeMake((CFIndex)range.location, (CFIndex)range.length);
}

/* The length of a buffer: CoreFoundation counts with a sign. */
static CFIndex LengthForCF(NSUInteger length)
{
    return length > NSIntegerMax ? NSIntegerMax : (CFIndex)length;
}

/* The options have the values of CFStringCompareFlags, but for the one that means the reverse. */
static CFStringCompareFlags CFFlagsFromCompareOptions(NSStringCompareOptions options)
{
    CFStringCompareFlags const same = kCFCompareCaseInsensitive | kCFCompareBackwards |
                                      kCFCompareAnchored | kCFCompareNumerically |
                                      kCFCompareDiacriticInsensitive | kCFCompareWidthInsensitive |
                                      kCFCompareForcedOrdering;
    CFStringCompareFlags const flags = (CFStringCompareFlags)options & same;

    return (options & NSLiteralSearch) ? flags : flags | kCFCompareNonliteral;
}

/* What CFString asks for each %@: the object's own description, not CoreFoundation's. */
static CFStringRef CopyDescription(void *object, const void *locale)
{
    (void)locale;
    return (CFStringRef)[[(id)object description] retain];
}

CFStringRef _NSCreateStringWithFormat(NSString *format, CFLocaleRef locale, va_list arguments)
{
    STRING_VIEW(view);

    return _CFStringCreateWithFormatAndArgumentsAux(kCFAllocatorDefault, CopyDescription,
                                                    (CFDictionaryRef)locale,
                                                    OpenView(&view, format), arguments);
}

#pragma mark Making strings

/* +alloc of the two public classes gives an object that the initializer replaces. */
static BOOL IsPlaceholder(id object)
{
    Class const cls = object_getClass(object);

    return cls == [NSString class] || cls == [NSMutableString class];
}

/*
 * Ends an initializer of `self` whose text is in `result`, which it releases. A subclass has
 * storage of its own, and gets the characters through the initializer it has to implement.
 */
static NSString *FinishInit(id self, CFStringRef result)
{
    if (result == NULL) {
        [self release];
        return nil;
    }
    if (object_getClass(self) == [NSString class]) {
        [self release];
        return Compact(result);
    }
    if (object_getClass(self) == [NSMutableString class]) {
        CFMutableStringRef const copy = CFStringCreateMutableCopy(kCFAllocatorDefault, 0, result);

        CFRelease(result);
        [self release];
        return (NSString *)copy;
    }
    NSUInteger const length = (NSUInteger)CFStringGetLength(result);
    unichar *const characters = AllocateCharacters(length + 1);

    CFStringGetCharacters(result, CFRangeMake(0, (CFIndex)length), characters);
    CFRelease(result);
    return [self initWithCharactersNoCopy:characters length:length freeWhenDone:YES];
}

@implementation NSString

- (instancetype)init
{
    if (!IsPlaceholder(self))
        return self;
    return FinishInit(self, CFStringCreateWithCharacters(kCFAllocatorDefault, NULL, 0));
}

- (instancetype)initWithCharacters:(const unichar *)characters length:(NSUInteger)length
{
    if (characters == NULL && length > 0) {
        [self release];
        return nil;
    }
    return FinishInit(
        self, CFStringCreateWithCharacters(kCFAllocatorDefault, characters, (CFIndex)length));
}

- (instancetype)initWithCharactersNoCopy:(unichar *)characters
                                  length:(NSUInteger)length
                            freeWhenDone:(BOOL)freeBuffer
{
    if (!IsPlaceholder(self))
        _NSRaiseNotConcrete(self, _cmd);
    NSString *string = [self initWithCharacters:characters length:length];
    if (freeBuffer)
        free(characters);
    return string;
}

- (nullable instancetype)initWithUTF8String:(const char *)nullTerminatedCString
{
    return [self initWithCString:nullTerminatedCString encoding:NSUTF8StringEncoding];
}

- (nullable instancetype)initWithCString:(const char *)nullTerminatedCString
                                encoding:(NSStringEncoding)encoding
{
    if (nullTerminatedCString == NULL) {
        [self release];
        return nil;
    }
    return [self initWithBytes:nullTerminatedCString
                        length:strlen(nullTerminatedCString)
                      encoding:encoding];
}

- (nullable instancetype)initWithBytes:(const void *)bytes
                                length:(NSUInteger)len
                              encoding:(NSStringEncoding)encoding
{
    if (bytes == NULL && len > 0) {
        [self release];
        return nil;
    }

    /* UTF-16 of no given byte order says it with a mark, which is not of the text. Without one it
       is big-endian. CoreFoundation does both for bytes from outside. */
    return FinishInit(self,
                      CFStringCreateWithBytes(kCFAllocatorDefault, bytes, (CFIndex)len,
                                              CFStringConvertNSStringEncodingToEncoding(encoding),
                                              encoding == NSUnicodeStringEncoding));
}

- (nullable instancetype)initWithBytesNoCopy:(void *)bytes
                                      length:(NSUInteger)len
                                    encoding:(NSStringEncoding)encoding
                                freeWhenDone:(BOOL)freeBuffer
{
    NSString *string = [self initWithBytes:bytes length:len encoding:encoding];
    if (freeBuffer && string != nil)
        free(bytes);
    return string;
}

- (instancetype)initWithString:(NSString *)aString
{
    CheckArgument(self, _cmd, aString);
    return FinishInit(self, (CFStringRef)_NSCreateCFString(aString));
}

- (instancetype)initWithFormat:(NSString *)format, ...
{
    va_list arguments;
    va_start(arguments, format);
    NSString *result = [self initWithFormat:format arguments:arguments];
    va_end(arguments);
    return result;
}

- (instancetype)initWithFormat:(NSString *)format arguments:(va_list)argList
{
    CheckArgument(self, _cmd, format);
    return FinishInit(self, _NSCreateStringWithFormat(format, NULL, argList));
}

+ (instancetype)string
{
    return [[[self alloc] init] autorelease];
}

+ (nullable instancetype)stringWithCharacters:(const unichar *)characters length:(NSUInteger)length
{
    return [[[self alloc] initWithCharacters:characters length:length] autorelease];
}

+ (nullable instancetype)stringWithUTF8String:(const char *)nullTerminatedCString
{
    return [[[self alloc] initWithUTF8String:nullTerminatedCString] autorelease];
}

+ (nullable instancetype)stringWithCString:(const char *)cString encoding:(NSStringEncoding)encoding
{
    return [[[self alloc] initWithCString:cString encoding:encoding] autorelease];
}

+ (instancetype)stringWithString:(NSString *)string
{
    return [[[self alloc] initWithString:string] autorelease];
}

+ (instancetype)stringWithFormat:(NSString *)format, ...
{
    va_list arguments;
    va_start(arguments, format);
    NSString *result = [[[self alloc] initWithFormat:format arguments:arguments] autorelease];
    va_end(arguments);
    return result;
}

+ (instancetype)localizedStringWithFormat:(NSString *)format, ...
{
    CheckArgument(self, _cmd, format);

    CFLocaleRef const locale = CFLocaleCopyCurrent();
    va_list arguments;
    va_start(arguments, format);
    CFStringRef const text = _NSCreateStringWithFormat(format, locale, arguments);
    va_end(arguments);
    CFRelease(locale);
    return [FinishInit([self alloc], text) autorelease];
}

#pragma mark Characters

- (NSUInteger)length
{
    RaiseAbstract(self, _cmd);
}

- (unichar)characterAtIndex:(NSUInteger)index
{
    (void)index;
    RaiseAbstract(self, _cmd);
}

- (void)getCharacters:(unichar *)buffer range:(NSRange)range
{
    CheckRange(self, _cmd, range, [self length]);

    unichar (*const character)(id, SEL, NSUInteger) =
        (unichar(*)(id, SEL, NSUInteger))[self methodForSelector:@selector(characterAtIndex:)];
    for (NSUInteger index = 0; index < range.length; index++)
        buffer[index] = character(self, @selector(characterAtIndex:), range.location + index);
}

- (void)getCharacters:(unichar *)buffer
{
    [self getCharacters:buffer range:NSMakeRange(0, [self length])];
}

#pragma mark Bytes

- (const char *)UTF8String
{
    return [self cStringUsingEncoding:NSUTF8StringEncoding];
}

- (nullable const char *)cStringUsingEncoding:(NSStringEncoding)encoding
{
    STRING_VIEW(view);
    CFStringRef const string = OpenView(&view, self);
    CFStringEncoding const cfEncoding = CFStringConvertNSStringEncodingToEncoding(encoding);
    CFRange const all = CFRangeMake(0, CFStringGetLength(string));
    CFIndex used = 0;

    /* A string that cannot change has its bytes as long as it lives. */
    if (string == (CFStringRef)self && !_CFStringIsMutable(string)) {
        const char *const bytes = CFStringGetCStringPtr(string, cfEncoding);

        if (bytes != NULL) {
            [[self retain] autorelease];
            return bytes;
        }
    }
    if (CFStringGetBytes(string, all, cfEncoding, 0, false, NULL, 0, &used) != all.length)
        return NULL;
    /* As many zero bytes as the widest character has. */
    CFMutableDataRef const data = CFDataCreateMutable(kCFAllocatorDefault, 0);
    if (data == NULL)
        RaiseOutOfMemory((NSUInteger)used);
    CFDataSetLength(data, used + (CFIndex)sizeof(UTF32Char));
    if (CFDataGetLength(data) != used + (CFIndex)sizeof(UTF32Char))
        RaiseOutOfMemory((NSUInteger)used);
    char *const buffer = (char *)CFDataGetMutableBytePtr(data);
    CFStringGetBytes(string, all, cfEncoding, 0, false, (UInt8 *)buffer, used, NULL);
    CFAutorelease(data);
    return buffer;
}

- (BOOL)getCString:(char *)buffer
         maxLength:(NSUInteger)maxBufferCount
          encoding:(NSStringEncoding)encoding
{
    STRING_VIEW(view);

    return CFStringGetCString(OpenView(&view, self), buffer, LengthForCF(maxBufferCount),
                              CFStringConvertNSStringEncodingToEncoding(encoding));
}

- (NSUInteger)lengthOfBytesUsingEncoding:(NSStringEncoding)enc
{
    STRING_VIEW(view);
    CFStringRef const string = OpenView(&view, self);
    CFRange const all = CFRangeMake(0, CFStringGetLength(string));
    CFIndex used = 0;

    if (CFStringGetBytes(string, all, CFStringConvertNSStringEncodingToEncoding(enc), 0, false,
                         NULL, 0, &used) != all.length)
        return 0;
    return (NSUInteger)used;
}

- (NSUInteger)maximumLengthOfBytesUsingEncoding:(NSStringEncoding)enc
{
    CFIndex const maximum = CFStringGetMaximumSizeForEncoding(
        (CFIndex)[self length], CFStringConvertNSStringEncodingToEncoding(enc));

    return maximum < 0 ? 0 : (NSUInteger)maximum;
}

- (BOOL)canBeConvertedToEncoding:(NSStringEncoding)encoding
{
    STRING_VIEW(view);
    CFStringRef const string = OpenView(&view, self);
    CFRange const all = CFRangeMake(0, CFStringGetLength(string));

    return CFStringGetBytes(string, all, CFStringConvertNSStringEncodingToEncoding(encoding), 0,
                            false, NULL, 0, NULL) == all.length;
}

- (NSStringEncoding)fastestEncoding
{
    return CFStringConvertEncodingToNSStringEncoding([self _fastestEncodingInCFStringEncoding]);
}

- (NSStringEncoding)smallestEncoding
{
    return CFStringConvertEncodingToNSStringEncoding([self _smallestEncodingInCFStringEncoding]);
}

- (BOOL)getBytes:(nullable void *)buffer
         maxLength:(NSUInteger)maxBufferCount
        usedLength:(nullable NSUInteger *)usedBufferCount
          encoding:(NSStringEncoding)encoding
           options:(NSStringEncodingConversionOptions)options
             range:(NSRange)range
    remainingRange:(nullable NSRangePointer)leftover
{
    CheckRange(self, _cmd, range, [self length]);

    STRING_VIEW(view);
    CFStringRef const string = OpenView(&view, self);
    BOOL const external = (options & NSStringEncodingConversionExternalRepresentation) != 0;
    UInt8 loss = 0;
    CFIndex used = 0;

    /* 0xFF asks for the nearest ASCII character, an e for an é. */
    if (options & NSStringEncodingConversionAllowLossy)
        loss = encoding == NSASCIIStringEncoding ? 0xFF : '?';
    CFIndex const converted = CFStringGetBytes(
        string, RangeForCF(range), CFStringConvertNSStringEncodingToEncoding(encoding), loss,
        external, (UInt8 *)buffer, LengthForCF(maxBufferCount), &used);
    if (usedBufferCount != NULL)
        *usedBufferCount = (NSUInteger)used;
    if (leftover != NULL)
        *leftover = NSMakeRange(range.location + (NSUInteger)converted,
                                range.length - (NSUInteger)converted);
    return converted > 0;
}

#pragma mark Comparing

- (NSUInteger)hash
{
    STRING_VIEW(view);

    return _CFNonObjCHash(OpenView(&view, self));
}

- (BOOL)isEqual:(nullable id)object
{
    if (object == self)
        return YES;
    if (object == nil || ![object isKindOfClass:[NSString class]])
        return NO;
    return [self isEqualToString:(NSString *)object];
}

- (BOOL)isEqualToString:(NSString *)aString
{
    if (aString == self)
        return YES;
    if (aString == nil || [self length] != [aString length])
        return NO;

    STRING_VIEW(own);
    STRING_VIEW(other);
    return _CFNonObjCEqual(OpenView(&own, self), OpenView(&other, aString));
}

static NSComparisonResult Compare(NSString *self, SEL selector, NSString *string,
                                  CFStringCompareFlags flags, NSRange range)
{
    CheckRange(self, selector, range, [self length]);
    CheckArgument(self, selector, string);

    STRING_VIEW(own);
    STRING_VIEW(other);
    return (NSComparisonResult)CFStringCompareWithOptions(
        OpenView(&own, self), OpenView(&other, string), RangeForCF(range), flags);
}

- (NSComparisonResult)compare:(NSString *)string
{
    return [self compare:string options:0];
}

- (NSComparisonResult)compare:(NSString *)string options:(NSStringCompareOptions)mask
{
    return [self compare:string options:mask range:NSMakeRange(0, [self length])];
}

- (NSComparisonResult)compare:(NSString *)string
                      options:(NSStringCompareOptions)mask
                        range:(NSRange)rangeOfReceiverToCompare
{
    return Compare(self, _cmd, string, CFFlagsFromCompareOptions(mask), rangeOfReceiverToCompare);
}

- (NSComparisonResult)caseInsensitiveCompare:(NSString *)string
{
    return [self compare:string options:NSCaseInsensitiveSearch];
}

- (NSComparisonResult)localizedCompare:(NSString *)string
{
    return Compare(self, _cmd, string, kCFCompareNonliteral | kCFCompareLocalized,
                   NSMakeRange(0, [self length]));
}

- (NSComparisonResult)localizedCaseInsensitiveCompare:(NSString *)string
{
    return Compare(self, _cmd, string,
                   kCFCompareNonliteral | kCFCompareLocalized | kCFCompareCaseInsensitive,
                   NSMakeRange(0, [self length]));
}

- (BOOL)hasPrefix:(NSString *)str
{
    CheckArgument(self, _cmd, str);
    NSUInteger const length = [str length];

    return length > 0 && length <= [self length] &&
           [self compare:str options:NSLiteralSearch range:NSMakeRange(0, length)] == NSOrderedSame;
}

- (BOOL)hasSuffix:(NSString *)str
{
    CheckArgument(self, _cmd, str);
    NSUInteger const length = [str length], own = [self length];

    return length > 0 && length <= own &&
           [self compare:str options:NSLiteralSearch
                   range:NSMakeRange(own - length, length)] == NSOrderedSame;
}

#pragma mark Normal forms

enum { FormD, FormC, FormKD, FormKC };

/* ICU's normaliser for a form, or NULL when it has none (the compatibility forms read its
   data file). */
static const UNormalizer2 *Normalizer(int form)
{
    UErrorCode status = U_ZERO_ERROR;
    const UNormalizer2 *normalizer;

    switch (form) {
    case FormD:
        normalizer = unorm2_getNFDInstance(&status);
        break;
    case FormC:
        normalizer = unorm2_getNFCInstance(&status);
        break;
    case FormKD:
        normalizer = unorm2_getNFKDInstance(&status);
        break;
    default:
        normalizer = unorm2_getNFKCInstance(&status);
        break;
    }
    return U_SUCCESS(status) ? normalizer : NULL;
}

/* Unicode's four normal forms (documented), by ICU: its data is the Unicode version the
   system has everywhere else, and its time grows with the length of the text, which
   CFStringNormalize's does not (it changes the string in place, once a character). The text
   is looked at once first; text that is in the form already, which most is, costs that look
   and a copy. Without ICU's data CoreFoundation's normaliser answers. */
static NSString *Normalized(NSString *self, int form)
{
    static const CFStringNormalizationForm forms[] = {
        kCFStringNormalizationFormD, kCFStringNormalizationFormC, kCFStringNormalizationFormKD,
        kCFStringNormalizationFormKC};
    const UNormalizer2 *const normalizer = Normalizer(form);
    NSUInteger const length = [self length];
    UErrorCode status = U_ZERO_ERROR;
    unichar stack[256];
    unichar *text = stack, *result = NULL;
    int32_t capacity, produced = 0, normal;
    CFStringRef made;

    if (length == 0)
        return [[self copy] autorelease];
    if (normalizer == NULL || length > INT32_MAX / 4) {
        CFMutableStringRef const changed = CreateMutableCopy(self);

        CFStringNormalize(changed, forms[form]);
        return Finish(changed);
    }
    if (length > sizeof(stack) / sizeof(stack[0]))
        text = AllocateCharacters(length);
    [self getCharacters:text range:NSMakeRange(0, length)];
    normal = unorm2_spanQuickCheckYes(normalizer, text, (int32_t)length, &status);
    if (U_SUCCESS(status) && normal == (int32_t)length) {
        if (text != stack)
            free(text);
        return [[self copy] autorelease];
    }
    /* Room for the text and half as much again; ICU says what it needs when that is short. */
    capacity = (int32_t)(length + length / 2 + 16);
    for (;;) {
        unichar *const grown = realloc(result, (size_t)capacity * sizeof(unichar));

        if (grown == NULL) {
            free(result);
            if (text != stack)
                free(text);
            RaiseOutOfMemory((size_t)capacity * sizeof(unichar));
        }
        result = grown;
        status = U_ZERO_ERROR;
        produced = unorm2_normalize(normalizer, text, (int32_t)length, result, capacity, &status);
        if (status != U_BUFFER_OVERFLOW_ERROR)
            break;
        capacity = produced;
    }
    if (text != stack)
        free(text);
    if (U_FAILURE(status)) {
        CFMutableStringRef const changed = CreateMutableCopy(self);

        free(result);
        CFStringNormalize(changed, forms[form]);
        return Finish(changed);
    }
    /* The string takes the buffer and frees it. */
    made = CFStringCreateWithCharactersNoCopy(kCFAllocatorDefault, result, produced,
                                              kCFAllocatorMalloc);
    if (made == NULL) {
        free(result);
        RaiseOutOfMemory((size_t)produced * sizeof(unichar));
    }
    return [Compact(made) autorelease];
}

- (NSString *)decomposedStringWithCanonicalMapping
{
    return Normalized(self, FormD);
}

- (NSString *)precomposedStringWithCanonicalMapping
{
    return Normalized(self, FormC);
}

- (NSString *)decomposedStringWithCompatibilityMapping
{
    return Normalized(self, FormKD);
}

- (NSString *)precomposedStringWithCompatibilityMapping
{
    return Normalized(self, FormKC);
}

#pragma mark Numbers

/* The start of the string as UTF-16, as much as a number can be read from: `room` when it
   fits, else memory that the caller frees. A number is never cut: only a text of more than
   NUMBER_ROOM units is copied whole. */
#define NUMBER_ROOM 96

static const uint16_t *NumberUnits(NSString *self, unichar *room, NSUInteger *length,
                                   unichar **taken)
{
    NSUInteger const count = [self length];
    unichar *units = room;

    *taken = NULL;
    *length = 0;
    if (count > NUMBER_ROOM) {
        units = count <= SIZE_MAX / sizeof(*units) ? malloc(count * sizeof(*units)) : NULL;
        if (units == NULL)
            return room;
        *taken = units;
    }
    if (count != 0)
        [self getCharacters:units range:NSMakeRange(0, count)];
    *length = count;
    return units;
}

static long long IntegerValue(NSString *self, long long least, long long most)
{
    unichar room[NUMBER_ROOM], *taken;
    NSUInteger length;
    const uint16_t *const units = NumberUnits(self, room, &length, &taken);
    long long const value = string_number_integer(units, length, least, most);

    free(taken);
    return value;
}

- (int)intValue
{
    return (int)IntegerValue(self, INT_MIN, INT_MAX);
}

- (NSInteger)integerValue
{
    return (NSInteger)IntegerValue(self, NSIntegerMin, NSIntegerMax);
}

- (long long)longLongValue
{
    return IntegerValue(self, LLONG_MIN, LLONG_MAX);
}

- (double)doubleValue
{
    unichar room[NUMBER_ROOM], *taken;
    NSUInteger length;
    const uint16_t *const units = NumberUnits(self, room, &length, &taken);
    size_t start;
    size_t const count = string_number_real_extent(units, length, &start);
    char small[NUMBER_ROOM + 1];
    char *const text = count < sizeof(small) ? small : malloc(count + 1);
    double value = 0;

    if (count != 0 && text != NULL) {
        for (size_t i = 0; i < count; i++)
            text[i] = (char)units[start + i];
        text[count] = 0;
        errno = 0;
        /* Not for the user's locale (documented). */
        value = strtod_l(text, NULL, NULL);
        /* Documented: 0 on underflow; the C library may give the smallest number instead. */
        if (errno == ERANGE && fabs(value) < 1)
            value = 0;
    }
    if (text != small)
        free(text);
    free(taken);
    return value;
}

- (float)floatValue
{
    double const value = [self doubleValue];

    /* Documented: HUGE_VAL with its sign on overflow. */
    if (value > FLT_MAX)
        return HUGE_VALF;
    if (value < -FLT_MAX)
        return -HUGE_VALF;
    return (float)value;
}

- (BOOL)boolValue
{
    unichar room[NUMBER_ROOM], *taken;
    NSUInteger length;
    const uint16_t *const units = NumberUnits(self, room, &length, &taken);
    BOOL const value = string_number_bool(units, length);

    free(taken);
    return value;
}

#pragma mark Searching

- (BOOL)containsString:(NSString *)str
{
    return [self rangeOfString:str].location != NSNotFound;
}

- (NSRange)rangeOfString:(NSString *)searchString
{
    return [self rangeOfString:searchString options:0];
}

- (NSRange)rangeOfString:(NSString *)searchString options:(NSStringCompareOptions)mask
{
    return [self rangeOfString:searchString options:mask range:NSMakeRange(0, [self length])];
}

- (NSRange)rangeOfString:(NSString *)searchString
                 options:(NSStringCompareOptions)mask
                   range:(NSRange)rangeOfReceiverToSearch
{
    CheckArgument(self, _cmd, searchString);
    CheckRange(self, _cmd, rangeOfReceiverToSearch, [self length]);
    if (rangeOfReceiverToSearch.length == 0 || [searchString length] == 0)
        return NSMakeRange(NSNotFound, 0);

    STRING_VIEW(own);
    STRING_VIEW(other);
    CFRange found;
    if (!CFStringFindWithOptions(OpenView(&own, self), OpenView(&other, searchString),
                                 RangeForCF(rangeOfReceiverToSearch),
                                 CFFlagsFromCompareOptions(mask), &found))
        return NSMakeRange(NSNotFound, 0);
    return NSMakeRange((NSUInteger)found.location, (NSUInteger)found.length);
}

- (NSRange)rangeOfComposedCharacterSequenceAtIndex:(NSUInteger)index
{
    NSUInteger const length = [self length];
    if (index >= length)
        _NSRaiseRange(self, _cmd, NSMakeRange(index, 1), length);

    STRING_VIEW(view);
    CFRange const range =
        CFStringGetRangeOfComposedCharactersAtIndex(OpenView(&view, self), (CFIndex)index);
    return NSMakeRange((NSUInteger)range.location, (NSUInteger)range.length);
}

- (NSRange)rangeOfComposedCharacterSequencesForRange:(NSRange)range
{
    CheckRange(self, _cmd, range, [self length]);
    if (range.length == 0)
        return range;

    NSRange const first = [self rangeOfComposedCharacterSequenceAtIndex:range.location];
    NSRange const last = [self rangeOfComposedCharacterSequenceAtIndex:NSMaxRange(range) - 1];
    return NSUnionRange(first, last);
}

#pragma mark Lines

- (void)getLineStart:(nullable NSUInteger *)startPtr
                 end:(nullable NSUInteger *)lineEndPtr
         contentsEnd:(nullable NSUInteger *)contentsEndPtr
            forRange:(NSRange)range
{
    CheckRange(self, _cmd, range, [self length]);

    STRING_VIEW(view);
    CFStringGetLineBounds(OpenView(&view, self), RangeForCF(range), (CFIndex *)startPtr,
                          (CFIndex *)lineEndPtr, (CFIndex *)contentsEndPtr);
}

- (void)getParagraphStart:(nullable NSUInteger *)startPtr
                      end:(nullable NSUInteger *)endPtr
              contentsEnd:(nullable NSUInteger *)contentsEndPtr
                 forRange:(NSRange)range
{
    CheckRange(self, _cmd, range, [self length]);

    STRING_VIEW(view);
    CFStringGetParagraphBounds(OpenView(&view, self), RangeForCF(range), (CFIndex *)startPtr,
                               (CFIndex *)endPtr, (CFIndex *)contentsEndPtr);
}

- (NSRange)lineRangeForRange:(NSRange)range
{
    NSUInteger start = 0;
    NSUInteger end = 0;

    CheckRange(self, _cmd, range, [self length]);
    [self getLineStart:&start end:&end contentsEnd:NULL forRange:range];
    return NSMakeRange(start, end - start);
}

#pragma mark Other strings from this one

- (NSString *)substringFromIndex:(NSUInteger)from
{
    NSUInteger const length = [self length];
    if (from > length)
        _NSRaiseRange(self, _cmd, NSMakeRange(from, 0), length);
    return [self substringWithRange:NSMakeRange(from, length - from)];
}

- (NSString *)substringToIndex:(NSUInteger)to
{
    NSUInteger const length = [self length];
    if (to > length)
        _NSRaiseRange(self, _cmd, NSMakeRange(0, to), length);
    return [self substringWithRange:NSMakeRange(0, to)];
}

- (NSString *)substringWithRange:(NSRange)range
{
    NSUInteger const length = [self length];
    CheckRange(self, _cmd, range, length);
    if (range.length == length)
        return [[self copy] autorelease];

    STRING_VIEW(view);
    CFStringRef const part =
        CFStringCreateWithSubstring(kCFAllocatorDefault, OpenView(&view, self), RangeForCF(range));
    if (part == NULL)
        RaiseOutOfMemory(range.length * sizeof(unichar));
    return [Compact(part) autorelease];
}

- (NSString *)stringByAppendingString:(NSString *)aString
{
    CheckArgument(self, _cmd, aString);

    STRING_VIEW(view);
    CFStringRef const suffix = OpenView(&view, aString);
    CFMutableStringRef const result = CreateMutableCopy(self);
    CFStringAppend(result, suffix);
    return Finish(result);
}

- (NSString *)stringByAppendingFormat:(NSString *)format, ...
{
    CheckArgument(self, _cmd, format);

    va_list arguments;
    va_start(arguments, format);
    NSString *suffix = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    NSString *result = [self stringByAppendingString:suffix];
    [suffix release];
    return result;
}

- (NSString *)stringByPaddingToLength:(NSUInteger)newLength
                           withString:(NSString *)padString
                      startingAtIndex:(NSUInteger)padIndex
{
    if (newLength <= [self length])
        return [self substringToIndex:newLength];

    NSUInteger const padLength = [padString length];
    if (padLength == 0)
        return [[self copy] autorelease];
    STRING_VIEW(view);
    CFStringRef const pad = OpenView(&view, padString);
    CFMutableStringRef const result = CreateMutableCopy(self);
    CFStringPad(result, pad, (CFIndex)newLength, (CFIndex)(padIndex % padLength));
    return Finish(result);
}

- (NSString *)stringByReplacingOccurrencesOfString:(NSString *)target
                                        withString:(NSString *)replacement
{
    return [self stringByReplacingOccurrencesOfString:target
                                           withString:replacement
                                              options:0
                                                range:NSMakeRange(0, [self length])];
}

/* The matches are those of the text as it is; CFString then builds the result once. */
static NSUInteger Replace(CFMutableStringRef string, NSString *target, NSString *replacement,
                          NSStringCompareOptions options, NSRange range)
{
    STRING_VIEW(find);
    STRING_VIEW(with);

    if ([target length] == 0)
        return 0;
    return (NSUInteger)CFStringFindAndReplace(string, OpenView(&find, target),
                                              OpenView(&with, replacement), RangeForCF(range),
                                              CFFlagsFromCompareOptions(options));
}

- (NSString *)stringByReplacingOccurrencesOfString:(NSString *)target
                                        withString:(NSString *)replacement
                                           options:(NSStringCompareOptions)options
                                             range:(NSRange)searchRange
{
    CheckArgument(self, _cmd, target);
    CheckArgument(self, _cmd, replacement);
    CheckRange(self, _cmd, searchRange, [self length]);

    CFMutableStringRef const result = CreateMutableCopy(self);
    Replace(result, target, replacement, options, searchRange);
    return Finish(result);
}

- (NSString *)stringByReplacingCharactersInRange:(NSRange)range withString:(NSString *)replacement
{
    CheckArgument(self, _cmd, replacement);
    CheckRange(self, _cmd, range, [self length]);

    STRING_VIEW(view);
    CFStringRef const insert = OpenView(&view, replacement);
    CFMutableStringRef const result = CreateMutableCopy(self);
    CFStringReplace(result, RangeForCF(range), insert);
    return Finish(result);
}

- (NSString *)description
{
    return self;
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

- (id)mutableCopyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return (id)CreateMutableCopy(self);
}

#pragma mark What CFString.c asks

/*
 * The functions of CFString send these to a string that is not a CFString (ADR-318). They answer
 * for a subclass that implements only -length and -characterAtIndex:, and for a tagged string.
 */

- (CFTypeID)_cfTypeID
{
    return CFStringGetTypeID();
}

/* Such a string has no characters in memory to point at. CoreFoundation asks for them next. */
- (const char *)_fastCStringContents:(BOOL)nullTerminated
{
    (void)nullTerminated;
    return NULL;
}

- (const unichar *)_fastCharacterContents
{
    return NULL;
}

/* NO lets CoreFoundation read the string as bytes, which it only does if all of them fit. */
- (BOOL)_encodingCantBeStoredInEightBitCFString
{
    return _CFTaggedStringGetBytes((CFStringRef)self, NULL) == 0;
}

- (CFStringRef)_createSubstringWithRange:(NSRange)range
{
    return (CFStringRef)[[self substringWithRange:range] retain];
}

- (CFStringEncoding)_fastestEncodingInCFStringEncoding
{
    STRING_VIEW(view);

    return CFStringGetFastestEncoding(OpenView(&view, self));
}

- (CFStringEncoding)_smallestEncodingInCFStringEncoding
{
    STRING_VIEW(view);

    return CFStringGetSmallestEncoding(OpenView(&view, self));
}

/* `length` does not count the zero at the end. */
- (BOOL)_getCString:(char *)buffer maxLength:(NSUInteger)length encoding:(CFStringEncoding)encoding
{
    STRING_VIEW(view);

    return CFStringGetCString(OpenView(&view, self), buffer, (CFIndex)length + 1, encoding);
}

@end

@implementation NSMutableString

- (instancetype)init
{
    return [self initWithCapacity:0];
}

/* The capacity is a hint; CFString grows the string by half each time. */
- (instancetype)initWithCapacity:(NSUInteger)capacity
{
    (void)capacity;
    if (!IsPlaceholder(self))
        return self;
    [self release];
    return (id)CFStringCreateMutable(kCFAllocatorDefault, 0);
}

+ (NSMutableString *)string
{
    return [self stringWithCapacity:0];
}

+ (NSMutableString *)stringWithCapacity:(NSUInteger)capacity
{
    return [[[self alloc] initWithCapacity:capacity] autorelease];
}

- (void)replaceCharactersInRange:(NSRange)range withString:(NSString *)aString
{
    (void)range;
    (void)aString;
    RaiseAbstract(self, _cmd);
}

- (void)appendString:(NSString *)aString
{
    CheckArgument(self, _cmd, aString);
    [self replaceCharactersInRange:NSMakeRange([self length], 0) withString:aString];
}

- (void)appendFormat:(NSString *)format, ...
{
    CheckArgument(self, _cmd, format);

    va_list arguments;
    va_start(arguments, format);
    NSString *appended = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    [self appendString:appended];
    [appended release];
}

- (void)setString:(NSString *)aString
{
    CheckArgument(self, _cmd, aString);
    [self replaceCharactersInRange:NSMakeRange(0, [self length]) withString:aString];
}

- (void)insertString:(NSString *)aString atIndex:(NSUInteger)loc
{
    NSUInteger const length = [self length];

    CheckArgument(self, _cmd, aString);
    if (loc > length)
        _NSRaiseRange(self, _cmd, NSMakeRange(loc, 0), length);
    [self replaceCharactersInRange:NSMakeRange(loc, 0) withString:aString];
}

- (void)deleteCharactersInRange:(NSRange)range
{
    CheckRange(self, _cmd, range, [self length]);
    [self replaceCharactersInRange:range withString:@""];
}

- (NSUInteger)replaceOccurrencesOfString:(NSString *)target
                              withString:(NSString *)replacement
                                 options:(NSStringCompareOptions)options
                                   range:(NSRange)searchRange
{
    NSUInteger const length = [self length];

    CheckArgument(self, _cmd, target);
    CheckArgument(self, _cmd, replacement);
    CheckRange(self, _cmd, searchRange, length);
    if (IsCFString(self) && _CFStringIsMutable((CFStringRef)self))
        return Replace((CFMutableStringRef)self, target, replacement, options, searchRange);

    /* One change of a subclass, however many matches there are. */
    CFMutableStringRef const copy = CreateMutableCopy(self);
    NSUInteger const count = Replace(copy, target, replacement, options, searchRange);
    if (count > 0) {
        NSUInteger const after = (NSUInteger)CFStringGetLength(copy);
        CFStringRef const part = CFStringCreateWithSubstring(
            kCFAllocatorDefault, copy,
            CFRangeMake((CFIndex)searchRange.location,
                        (CFIndex)(after - (length - searchRange.length))));

        [self replaceCharactersInRange:searchRange withString:(NSString *)part];
        CFRelease(part);
    }
    CFRelease(copy);
    return count;
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return Compact(_NSCreateCFString(self));
}

#pragma mark What CFString.c asks

- (void)appendCharacters:(const unichar *)characters length:(NSUInteger)length
{
    NSString *string = [[NSString alloc] initWithCharacters:characters length:length];

    if (string == nil)
        RaiseOutOfMemory(length * sizeof(unichar));
    [self appendString:string];
    [string release];
}

- (void)_cfAppendCString:(const unsigned char *)bytes length:(NSInteger)length
{
    CFStringRef const string =
        CFStringCreateWithBytes(kCFAllocatorDefault, bytes, length, kCFStringEncodingASCII, false);

    if (string == NULL)
        RaiseOutOfMemory((NSUInteger)length);
    [self appendString:(NSString *)string];
    CFRelease(string);
}

/* Does to this string what a function of CFString does to one of its own. */
static void Change(NSMutableString *self, void (^change)(CFMutableStringRef string))
{
    CFMutableStringRef const string = CreateMutableCopy(self);

    change(string);
    [self setString:(NSString *)string];
    CFRelease(string);
}

- (void)_cfCapitalize:(const void *)locale
{
    Change(self, ^(CFMutableStringRef string) {
      CFStringCapitalize(string, (CFLocaleRef)locale);
    });
}

- (void)_cfLowercase:(const void *)locale
{
    Change(self, ^(CFMutableStringRef string) {
      CFStringLowercase(string, (CFLocaleRef)locale);
    });
}

- (void)_cfUppercase:(const void *)locale
{
    Change(self, ^(CFMutableStringRef string) {
      CFStringUppercase(string, (CFLocaleRef)locale);
    });
}

- (void)_cfNormalize:(CFStringNormalizationForm)form
{
    Change(self, ^(CFMutableStringRef string) {
      CFStringNormalize(string, form);
    });
}

- (void)_cfPad:(CFStringRef)pad length:(uint32_t)length padIndex:(uint32_t)index
{
    Change(self, ^(CFMutableStringRef string) {
      CFStringPad(string, pad, length, index);
    });
}

- (void)_cfTrim:(CFStringRef)trimmed
{
    Change(self, ^(CFMutableStringRef string) {
      CFStringTrim(string, trimmed);
    });
}

- (void)_cfTrimWS
{
    Change(self, ^(CFMutableStringRef string) {
      CFStringTrimWhitespace(string);
    });
}

@end
