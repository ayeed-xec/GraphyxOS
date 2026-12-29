/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define NS_INVALID_RANGE ((NSRange){NSNotFound, 0})

CFStringRef _NSCreateCFString(NSString *string)
{
    NSUInteger length = [string length];
    unichar stackBuffer[64];
    unichar *characters = stackBuffer;
    if (length > 64) {
        characters = (unichar *)malloc(length * sizeof(unichar));
        if (characters == NULL) {
            return CFStringCreateWithCharacters(kCFAllocatorDefault, NULL, 0);
        }
    }
    [string getCharacters:characters range:NSMakeRange(0, length)];
    CFStringRef result =
        CFStringCreateWithCharacters(kCFAllocatorDefault, characters, (CFIndex)length);
    if (characters != stackBuffer) {
        free(characters);
    }
    return result;
}

NSString *_NSStringCreateWithCharacters(const unichar *characters, NSUInteger length, BOOL mutable)
{
    if (!mutable && length >= 1 && length <= 7) {
        uint8_t bytes[7];
        BOOL ascii = YES;
        for (NSUInteger index = 0; index < length; index++) {
            if (characters[index] >= 0x80) {
                ascii = NO;
                break;
            }
            bytes[index] = (uint8_t)characters[index];
        }
        if (ascii) {
            CFStringRef tagged = _CFTaggedStringCreate(bytes, (CFIndex)length);
            if (tagged != NULL) {
                return (NSString *)tagged;
            }
        }
    }
    if (mutable) {
        CFMutableStringRef string = CFStringCreateMutable(kCFAllocatorDefault, 0);
        if (characters != NULL && length > 0) {
            CFStringAppendCharacters(string, characters, (CFIndex)length);
        }
        return (NSString *)string;
    }
    CFStringRef string =
        CFStringCreateWithCharacters(kCFAllocatorDefault, characters, (CFIndex)length);
    return (NSString *)string;
}

static BOOL IsStringPlaceholder(id self, BOOL *isMutable)
{
    Class const cls = object_getClass(self);
    if (cls == [NSString class]) {
        *isMutable = NO;
        return YES;
    }
    if (cls == [NSMutableString class]) {
        *isMutable = YES;
        return YES;
    }
    return NO;
}

static NSString *FinishStringInit(id self, CFStringRef result, BOOL resultIsMutable)
{
    BOOL isMutable = NO;
    if (!IsStringPlaceholder(self, &isMutable)) {
        if (result != NULL) {
            [(id)result release];
        }
        return (NSString *)self;
    }
    if (result == NULL) {
        [self release];
        return nil;
    }
    if (isMutable && !resultIsMutable) {
        CFMutableStringRef copy = CFStringCreateMutableCopy(kCFAllocatorDefault, 0, result);
        [(id)result release];
        result = copy;
        if (result == NULL) {
            [self release];
            return nil;
        }
    }
    [self release];
    return (NSString *)result;
}

static CFMutableStringRef MutableCopyOfString(NSString *string)
{
    CFStringRef copy = _NSCreateCFString(string);
    CFMutableStringRef result = CFStringCreateMutableCopy(kCFAllocatorDefault, 0, copy);
    CFRelease(copy);
    return result;
}

static void CheckRange(NSString *receiver, SEL selector, NSRange range, NSUInteger length)
{
    if (range.location == NSNotFound || range.location > length ||
        range.length > length - range.location) {
        _NSRaiseRange(receiver, selector, range, length);
    }
}

static CFStringEncoding CFEncodingFromNSStringEncoding(NSStringEncoding encoding)
{
    return CFStringConvertNSStringEncodingToEncoding(encoding);
}

static CFStringCompareFlags CFFlagsFromCompareOptions(NSStringCompareOptions options)
{
    CFStringCompareFlags flags = 0;
    if (options & NSCaseInsensitiveSearch) {
        flags |= kCFCompareCaseInsensitive;
    }
    if (!(options & NSLiteralSearch)) {
        flags |= kCFCompareNonliteral;
    }
    if (options & NSBackwardsSearch) {
        flags |= kCFCompareBackwards;
    }
    if (options & NSAnchoredSearch) {
        flags |= kCFCompareAnchored;
    }
    if (options & NSNumericSearch) {
        flags |= kCFCompareNumerically;
    }
    if (options & NSDiacriticInsensitiveSearch) {
        flags |= kCFCompareDiacriticInsensitive;
    }
    if (options & NSWidthInsensitiveSearch) {
        flags |= kCFCompareWidthInsensitive;
    }
    if (options & NSForcedOrderingSearch) {
        flags |= kCFCompareForcedOrdering;
    }
    if (options & kCFCompareLocalized) {
        flags |= kCFCompareLocalized;
    }
    return flags;
}

@implementation NSString

- (instancetype)init
{
    BOOL isMutable = NO;
    if (!IsStringPlaceholder(self, &isMutable)) {
        return self;
    }
    CFStringRef result = isMutable ? CFStringCreateMutable(kCFAllocatorDefault, 0)
                                   : CFStringCreateWithCharacters(kCFAllocatorDefault, NULL, 0);
    return FinishStringInit(self, result, isMutable);
}

- (instancetype)initWithCharacters:(const unichar *)characters length:(NSUInteger)length
{
    if (characters == NULL && length > 0) {
        [self release];
        return nil;
    }
    BOOL isMutable = object_getClass(self) == [NSMutableString class];
    CFStringRef result = (CFStringRef)_NSStringCreateWithCharacters(characters, length, isMutable);
    return FinishStringInit(self, result, isMutable);
}

- (instancetype)initWithCharactersNoCopy:(unichar *)characters
                                  length:(NSUInteger)length
                            freeWhenDone:(BOOL)freeBuffer
{
    NSString *string = [self initWithCharacters:characters length:length];
    if (freeBuffer) {
        free(characters);
    }
    return string;
}

- (nullable instancetype)initWithUTF8String:(const char *)nullTerminatedCString
{
    if (nullTerminatedCString == NULL) {
        [self release];
        return nil;
    }
    return [self initWithCString:nullTerminatedCString encoding:NSUTF8StringEncoding];
}

- (nullable instancetype)initWithCString:(const char *)nullTerminatedCString
                                encoding:(NSStringEncoding)encoding
{
    if (nullTerminatedCString == NULL) {
        [self release];
        return nil;
    }
    CFStringRef result = CFStringCreateWithCString(kCFAllocatorDefault, nullTerminatedCString,
                                                   CFEncodingFromNSStringEncoding(encoding));
    return FinishStringInit(self, result, NO);
}

- (nullable instancetype)initWithBytes:(const void *)bytes
                                length:(NSUInteger)len
                              encoding:(NSStringEncoding)encoding
{
    if (bytes == NULL && len > 0) {
        [self release];
        return nil;
    }
    CFStringRef result =
        CFStringCreateWithBytes(kCFAllocatorDefault, (const UInt8 *)bytes, (CFIndex)len,
                                CFEncodingFromNSStringEncoding(encoding), false);
    return FinishStringInit(self, result, NO);
}

- (nullable instancetype)initWithBytesNoCopy:(void *)bytes
                                      length:(NSUInteger)len
                                    encoding:(NSStringEncoding)encoding
                                freeWhenDone:(BOOL)freeBuffer
{
    NSString *string = [self initWithBytes:bytes length:len encoding:encoding];
    if (freeBuffer) {
        free(bytes);
    }
    return string;
}

- (instancetype)initWithString:(NSString *)aString
{
    if (aString == nil) {
        [self release];
        return nil;
    }
    NSUInteger length = [aString length];
    unichar stackBuffer[64];
    unichar *characters = stackBuffer;
    if (length > 64) {
        characters = (unichar *)malloc(length * sizeof(unichar));
        if (characters == NULL) {
            [self release];
            return nil;
        }
    }
    [aString getCharacters:characters range:NSMakeRange(0, length)];
    NSString *result = [self initWithCharacters:characters length:length];
    if (characters != stackBuffer) {
        free(characters);
    }
    return result;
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
    if (format == nil) {
        [self release];
        return nil;
    }
    CFStringRef cfFormat = _NSCreateCFString(format);
    CFStringRef result =
        CFStringCreateWithFormatAndArguments(kCFAllocatorDefault, NULL, cfFormat, argList);
    CFRelease(cfFormat);
    return FinishStringInit(self, result, NO);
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
    va_list arguments;
    va_start(arguments, format);
    NSString *result = [[[self alloc] initWithFormat:format arguments:arguments] autorelease];
    va_end(arguments);
    return result;
}

- (NSUInteger)length
{
    [NSException raise:NSInvalidArgumentException
                format:@"*** -[%s length]: method only defined for abstract class",
                       object_getClassName(self)];
    return 0;
}

- (unichar)characterAtIndex:(NSUInteger)index
{
    [NSException raise:NSInvalidArgumentException
                format:@"*** -[%s characterAtIndex:]: method only defined for abstract class",
                       object_getClassName(self)];
    return 0;
}

- (void)getCharacters:(unichar *)buffer range:(NSRange)range
{
    NSUInteger length = [self length];
    CheckRange(self, _cmd, range, length);
    for (NSUInteger index = 0; index < range.length; index++) {
        buffer[index] = [self characterAtIndex:range.location + index];
    }
}

- (void)getCharacters:(unichar *)buffer
{
    [self getCharacters:buffer range:NSMakeRange(0, [self length])];
}

/*
 * CoreFoundation asks an NSString subclass this when it has to choose between its 8-bit and
 * Unicode paths. A subclass has no known byte storage, so it takes the Unicode path, which
 * reads the characters through -getCharacters:range:.
 */
- (BOOL)_encodingCantBeStoredInEightBitCFString
{
    return YES;
}

- (const char *)UTF8String
{
    return [self cStringUsingEncoding:NSUTF8StringEncoding];
}

- (nullable const char *)cStringUsingEncoding:(NSStringEncoding)encoding
{
    CFStringRef cfString = _NSCreateCFString(self);
    CFStringEncoding cfEncoding = CFEncodingFromNSStringEncoding(encoding);
    CFIndex maximum =
        CFStringGetMaximumSizeForEncoding(CFStringGetLength(cfString), cfEncoding) + 1;
    CFMutableDataRef data = CFDataCreateMutable(kCFAllocatorDefault, maximum);
    CFDataSetLength(data, maximum);
    char *buffer = (char *)CFDataGetMutableBytePtr(data);
    Boolean converted = CFStringGetCString(cfString, buffer, maximum, cfEncoding);
    CFRelease(cfString);
    if (!converted) {
        CFRelease(data);
        return NULL;
    }
    CFDataSetLength(data, (CFIndex)strlen(buffer) + 1);
    CFAutorelease(data);
    return buffer;
}

- (BOOL)getCString:(char *)buffer
         maxLength:(NSUInteger)maxBufferCount
          encoding:(NSStringEncoding)encoding
{
    CFStringRef cfString = _NSCreateCFString(self);
    Boolean converted = CFStringGetCString(cfString, buffer, (CFIndex)maxBufferCount,
                                           CFEncodingFromNSStringEncoding(encoding));
    CFRelease(cfString);
    return converted ? YES : NO;
}

- (NSUInteger)lengthOfBytesUsingEncoding:(NSStringEncoding)enc
{
    CFStringRef cfString = _NSCreateCFString(self);
    CFIndex used = 0;
    Boolean converted =
        CFStringGetBytes(cfString, CFRangeMake(0, CFStringGetLength(cfString)),
                         CFEncodingFromNSStringEncoding(enc), 0, false, NULL, 0, &used);
    CFRelease(cfString);
    return converted ? (NSUInteger)used : 0;
}

- (NSUInteger)maximumLengthOfBytesUsingEncoding:(NSStringEncoding)enc
{
    CFStringRef cfString = _NSCreateCFString(self);
    CFIndex maximum = CFStringGetMaximumSizeForEncoding(CFStringGetLength(cfString),
                                                        CFEncodingFromNSStringEncoding(enc));
    CFRelease(cfString);
    return maximum < 0 ? 0 : (NSUInteger)maximum;
}

- (BOOL)canBeConvertedToEncoding:(NSStringEncoding)encoding
{
    CFStringRef cfString = _NSCreateCFString(self);
    CFStringEncoding cfEncoding = CFEncodingFromNSStringEncoding(encoding);
    CFIndex used = 0;
    Boolean converted = CFStringGetBytes(cfString, CFRangeMake(0, CFStringGetLength(cfString)),
                                         cfEncoding, 0, false, NULL, 0, &used);
    if (!converted) {
        CFDataRef external =
            CFStringCreateExternalRepresentation(kCFAllocatorDefault, cfString, cfEncoding, 0);
        converted = external != NULL;
        if (external != NULL) {
            CFRelease(external);
        }
    }
    CFRelease(cfString);
    return converted ? YES : NO;
}

- (NSStringEncoding)fastestEncoding
{
    return NSUnicodeStringEncoding;
}

- (NSStringEncoding)smallestEncoding
{
    return [self canBeConvertedToEncoding:NSASCIIStringEncoding] ? NSASCIIStringEncoding
                                                                 : NSUnicodeStringEncoding;
}

- (BOOL)getBytes:(nullable void *)buffer
         maxLength:(NSUInteger)maxBufferCount
        usedLength:(nullable NSUInteger *)usedBufferCount
          encoding:(NSStringEncoding)encoding
           options:(NSStringEncodingConversionOptions)options
             range:(NSRange)range
    remainingRange:(nullable NSRangePointer)leftover
{
    NSUInteger length = [self length];
    CheckRange(self, _cmd, range, length);
    CFStringRef cfString = _NSCreateCFString(self);
    CFStringEncoding cfEncoding = CFEncodingFromNSStringEncoding(encoding);
    UInt8 lossByte = (options & NSStringEncodingConversionAllowLossy) ? '?' : 0;
    Boolean external = (options & NSStringEncodingConversionExternalRepresentation) ? true : false;
    CFIndex low = 0;
    CFIndex high = (CFIndex)range.length;
    while (low < high) {
        CFIndex middle = low + (high - low + 1) / 2;
        CFIndex needed = 0;
        Boolean fits = CFStringGetBytes(cfString, CFRangeMake((CFIndex)range.location, middle),
                                        cfEncoding, lossByte, external, NULL, 0, &needed);
        if (fits && (buffer == NULL || needed <= (CFIndex)maxBufferCount)) {
            low = middle;
        }
        else {
            high = middle - 1;
        }
    }
    CFIndex used = 0;
    Boolean converted = true;
    if (low > 0 || buffer != NULL) {
        converted =
            CFStringGetBytes(cfString, CFRangeMake((CFIndex)range.location, low), cfEncoding,
                             lossByte, external, (UInt8 *)buffer, (CFIndex)maxBufferCount, &used);
    }
    if (!converted) {
        CFRelease(cfString);
        return NO;
    }
    if (usedBufferCount != NULL) {
        *usedBufferCount = (NSUInteger)used;
    }
    if (leftover != NULL) {
        leftover->location = range.location + (NSUInteger)low;
        leftover->length = range.length - (NSUInteger)low;
    }
    CFRelease(cfString);
    return YES;
}

- (NSUInteger)hash
{
    CFStringRef cfString = _NSCreateCFString(self);
    CFHashCode hash = _CFNonObjCHash(cfString);
    CFRelease(cfString);
    return (NSUInteger)hash;
}

- (BOOL)isEqual:(nullable id)object
{
    if (object == self) {
        return YES;
    }
    if (object == nil || ![object isKindOfClass:[NSString class]]) {
        return NO;
    }
    return [self isEqualToString:(NSString *)object];
}

- (BOOL)isEqualToString:(NSString *)aString
{
    if (aString == self) {
        return YES;
    }
    if (aString == nil) {
        return NO;
    }
    NSUInteger length = [self length];
    if (length != [aString length]) {
        return NO;
    }
    CFStringRef first = _NSCreateCFString(self);
    CFStringRef second = _NSCreateCFString(aString);
    Boolean equal = _CFNonObjCEqual(first, second);
    CFRelease(first);
    CFRelease(second);
    return equal ? YES : NO;
}

- (NSComparisonResult)compare:(NSString *)string
{
    return [self compare:string options:0 range:NSMakeRange(0, [self length])];
}

- (NSComparisonResult)compare:(NSString *)string options:(NSStringCompareOptions)mask
{
    return [self compare:string options:mask range:NSMakeRange(0, [self length])];
}

- (NSComparisonResult)compare:(NSString *)string
                      options:(NSStringCompareOptions)mask
                        range:(NSRange)rangeOfReceiverToCompare
{
    return [self compare:string options:mask range:rangeOfReceiverToCompare locale:nil];
}

- (NSComparisonResult)compare:(NSString *)string
                      options:(NSStringCompareOptions)mask
                        range:(NSRange)rangeOfReceiverToCompare
                       locale:(nullable id)locale
{
    NSUInteger length = [self length];
    (void)locale;
    CheckRange(self, _cmd, rangeOfReceiverToCompare, length);
    if (string == nil) {
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s compare:options:range:locale:]: nil argument",
                 object_getClassName(self));
    }
    CFStringRef first = _NSCreateCFString(self);
    CFStringRef second = _NSCreateCFString(string);
    CFComparisonResult result =
        CFStringCompareWithOptionsAndLocale(first, second,
                                            CFRangeMake((CFIndex)rangeOfReceiverToCompare.location,
                                                        (CFIndex)rangeOfReceiverToCompare.length),
                                            CFFlagsFromCompareOptions(mask), NULL);
    CFRelease(first);
    CFRelease(second);
    if (result == kCFCompareLessThan) {
        return NSOrderedAscending;
    }
    if (result == kCFCompareGreaterThan) {
        return NSOrderedDescending;
    }
    return NSOrderedSame;
}

- (NSComparisonResult)caseInsensitiveCompare:(NSString *)string
{
    return [self compare:string options:NSCaseInsensitiveSearch];
}

- (NSComparisonResult)localizedCompare:(NSString *)string
{
    return [self compare:string options:kCFCompareLocalized];
}

- (NSComparisonResult)localizedCaseInsensitiveCompare:(NSString *)string
{
    return [self compare:string
                 options:NSCaseInsensitiveSearch | kCFCompareLocalized
                   range:NSMakeRange(0, [self length])];
}

- (BOOL)hasPrefix:(NSString *)str
{
    if (str == nil) {
        return NO;
    }
    NSUInteger length = [str length];
    if (length == 0) {
        return YES;
    }
    if (length > [self length]) {
        return NO;
    }
    return [self compare:str
                 options:NSLiteralSearch | NSAnchoredSearch
                   range:NSMakeRange(0, length)] == NSOrderedSame;
}

- (BOOL)hasSuffix:(NSString *)str
{
    if (str == nil) {
        return NO;
    }
    NSUInteger length = [str length];
    NSUInteger ownLength = [self length];
    if (length == 0) {
        return YES;
    }
    if (length > ownLength) {
        return NO;
    }
    return [self compare:str
                 options:NSLiteralSearch | NSAnchoredSearch | NSBackwardsSearch
                   range:NSMakeRange(ownLength - length, length)] == NSOrderedSame;
}

- (BOOL)containsString:(NSString *)str
{
    return [self rangeOfString:str].location != NSNotFound;
}

- (NSRange)rangeOfString:(NSString *)searchString
{
    return [self rangeOfString:searchString options:0 range:NSMakeRange(0, [self length])];
}

- (NSRange)rangeOfString:(NSString *)searchString options:(NSStringCompareOptions)mask
{
    return [self rangeOfString:searchString options:mask range:NSMakeRange(0, [self length])];
}

- (NSRange)rangeOfString:(NSString *)searchString
                 options:(NSStringCompareOptions)mask
                   range:(NSRange)rangeOfReceiverToSearch
{
    return [self rangeOfString:searchString options:mask range:rangeOfReceiverToSearch locale:nil];
}

- (NSRange)rangeOfString:(NSString *)searchString
                 options:(NSStringCompareOptions)mask
                   range:(NSRange)rangeOfReceiverToSearch
                  locale:(nullable id)locale
{
    NSUInteger length = [self length];
    (void)locale;
    CheckRange(self, _cmd, rangeOfReceiverToSearch, length);
    if (searchString == nil) {
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s rangeOfString:options:range:locale:]: nil argument",
                 object_getClassName(self));
    }
    NSUInteger searchLength = [searchString length];
    if (searchLength == 0) {
        NSUInteger location = (mask & NSBackwardsSearch) ? rangeOfReceiverToSearch.location +
                                                               rangeOfReceiverToSearch.length
                                                         : rangeOfReceiverToSearch.location;
        return NSMakeRange(location, 0);
    }
    CFStringRef first = _NSCreateCFString(self);
    CFStringRef second = _NSCreateCFString(searchString);
    CFRange found = CFRangeMake(0, 0);
    Boolean ok =
        CFStringFindWithOptionsAndLocale(first, second,
                                         CFRangeMake((CFIndex)rangeOfReceiverToSearch.location,
                                                     (CFIndex)rangeOfReceiverToSearch.length),
                                         CFFlagsFromCompareOptions(mask), NULL, &found);
    CFRelease(first);
    CFRelease(second);
    if (!ok) {
        return NSMakeRange(NSNotFound, 0);
    }
    return NSMakeRange((NSUInteger)found.location, (NSUInteger)found.length);
}

- (NSRange)rangeOfComposedCharacterSequenceAtIndex:(NSUInteger)index
{
    NSUInteger length = [self length];
    if (index >= length) {
        _NSRaiseRange(self, _cmd, NSMakeRange(index, 1), length);
    }
    CFStringRef cfString = _NSCreateCFString(self);
    CFRange range = CFStringGetRangeOfComposedCharactersAtIndex(cfString, (CFIndex)index);
    CFRelease(cfString);
    return NSMakeRange((NSUInteger)range.location, (NSUInteger)range.length);
}

- (NSRange)rangeOfComposedCharacterSequencesForRange:(NSRange)range
{
    NSUInteger length = [self length];
    CheckRange(self, _cmd, range, length);
    if (range.length == 0) {
        return range;
    }
    NSRange first = [self rangeOfComposedCharacterSequenceAtIndex:range.location];
    NSRange last = [self rangeOfComposedCharacterSequenceAtIndex:range.location + range.length - 1];
    return NSMakeRange(first.location, last.location + last.length - first.location);
}

static BOOL IsLineBreak(unichar character)
{
    return character == '\n' || character == '\r' || character == 0x2028 || character == 0x2029;
}

- (void)getLineStart:(nullable NSUInteger *)startPtr
                 end:(nullable NSUInteger *)lineEndPtr
         contentsEnd:(nullable NSUInteger *)contentsEndPtr
            forRange:(NSRange)range
{
    NSUInteger length = [self length];
    CheckRange(self, _cmd, range, length);
    NSUInteger start = range.location;
    while (start > 0) {
        unichar previous = [self characterAtIndex:start - 1];
        if (IsLineBreak(previous)) {
            break;
        }
        start--;
    }
    NSUInteger contentsEnd = start;
    while (contentsEnd < length) {
        unichar current = [self characterAtIndex:contentsEnd];
        if (IsLineBreak(current)) {
            break;
        }
        contentsEnd++;
    }
    NSUInteger end = contentsEnd;
    if (end < length) {
        unichar current = [self characterAtIndex:end];
        end++;
        if (current == '\r' && end < length && [self characterAtIndex:end] == '\n') {
            end++;
        }
    }
    if (startPtr != NULL) {
        *startPtr = start;
    }
    if (lineEndPtr != NULL) {
        *lineEndPtr = end;
    }
    if (contentsEndPtr != NULL) {
        *contentsEndPtr = contentsEnd;
    }
}

- (void)getParagraphStart:(nullable NSUInteger *)startPtr
                      end:(nullable NSUInteger *)endPtr
              contentsEnd:(nullable NSUInteger *)contentsEndPtr
                 forRange:(NSRange)range
{
    [self getLineStart:startPtr end:endPtr contentsEnd:contentsEndPtr forRange:range];
}

- (NSRange)lineRangeForRange:(NSRange)range
{
    NSUInteger start = 0;
    NSUInteger end = 0;
    [self getLineStart:&start end:&end contentsEnd:NULL forRange:range];
    return NSMakeRange(start, end - start);
}

- (NSString *)substringFromIndex:(NSUInteger)from
{
    NSUInteger length = [self length];
    if (from > length) {
        _NSRaiseRange(self, _cmd, NSMakeRange(from, 0), length);
    }
    return [self substringWithRange:NSMakeRange(from, length - from)];
}

- (NSString *)substringToIndex:(NSUInteger)to
{
    NSUInteger length = [self length];
    if (to > length) {
        _NSRaiseRange(self, _cmd, NSMakeRange(0, to), length);
    }
    return [self substringWithRange:NSMakeRange(0, to)];
}

- (NSString *)substringWithRange:(NSRange)range
{
    NSUInteger length = [self length];
    CheckRange(self, _cmd, range, length);
    unichar stackBuffer[64];
    unichar *characters = stackBuffer;
    if (range.length > 64) {
        characters = (unichar *)malloc(range.length * sizeof(unichar));
        if (characters == NULL) {
            _NSRaise(NSMallocException, @"*** -[%s substringWithRange:]: out of memory",
                     object_getClassName(self));
        }
    }
    [self getCharacters:characters range:range];
    NSString *result = [_NSStringCreateWithCharacters(characters, range.length, NO) autorelease];
    if (characters != stackBuffer) {
        free(characters);
    }
    return result;
}

- (NSString *)stringByAppendingString:(NSString *)aString
{
    if (aString == nil) {
        _NSRaise(NSInvalidArgumentException, @"*** -[%s stringByAppendingString:]: nil argument",
                 object_getClassName(self));
    }
    CFMutableStringRef result = MutableCopyOfString(self);
    CFStringRef suffix = _NSCreateCFString(aString);
    CFStringAppend(result, suffix);
    CFRelease(suffix);
    return (NSString *)CFAutorelease(result);
}

- (NSString *)stringByAppendingFormat:(NSString *)format, ...
{
    if (format == nil) {
        _NSRaise(NSInvalidArgumentException, @"*** -[%s stringByAppendingFormat:]: nil argument",
                 object_getClassName(self));
    }
    va_list arguments;
    va_start(arguments, format);
    CFStringRef cfFormat = _NSCreateCFString(format);
    CFStringRef appended =
        CFStringCreateWithFormatAndArguments(kCFAllocatorDefault, NULL, cfFormat, arguments);
    CFRelease(cfFormat);
    va_end(arguments);
    CFMutableStringRef result = MutableCopyOfString(self);
    CFStringAppend(result, appended);
    CFRelease(appended);
    return (NSString *)CFAutorelease(result);
}

- (NSString *)stringByPaddingToLength:(NSUInteger)newLength
                           withString:(NSString *)padString
                      startingAtIndex:(NSUInteger)padIndex
{
    NSUInteger length = [self length];
    if (newLength <= length) {
        return [self substringToIndex:newLength];
    }
    NSUInteger padLength = [padString length];
    if (padLength == 0) {
        return self;
    }
    CFMutableStringRef result = MutableCopyOfString(self);
    NSUInteger needed = newLength - length;
    NSUInteger index = padIndex;
    while (needed > 0) {
        unichar character = [padString characterAtIndex:index % padLength];
        CFStringAppendCharacters(result, &character, 1);
        index++;
        needed--;
    }
    return (NSString *)CFAutorelease(result);
}

- (NSString *)stringByReplacingOccurrencesOfString:(NSString *)target
                                        withString:(NSString *)replacement
{
    return [self stringByReplacingOccurrencesOfString:target
                                           withString:replacement
                                              options:0
                                                range:NSMakeRange(0, [self length])];
}

- (NSString *)stringByReplacingOccurrencesOfString:(NSString *)target
                                        withString:(NSString *)replacement
                                           options:(NSStringCompareOptions)options
                                             range:(NSRange)searchRange
{
    NSUInteger length = [self length];
    CheckRange(self, _cmd, searchRange, length);
    if (target == nil || replacement == nil) {
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s stringByReplacingOccurrencesOfString:]: nil argument",
                 object_getClassName(self));
    }
    NSUInteger targetLength = [target length];
    if (targetLength == 0) {
        return [[self copy] autorelease];
    }
    NSMutableString *result = [[[NSMutableString alloc] initWithString:self] autorelease];
    [result replaceOccurrencesOfString:target
                            withString:replacement
                               options:options
                                 range:searchRange];
    return result;
}

- (NSString *)stringByReplacingCharactersInRange:(NSRange)range withString:(NSString *)replacement
{
    NSUInteger length = [self length];
    CheckRange(self, _cmd, range, length);
    if (replacement == nil) {
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s stringByReplacingCharactersInRange:withString:]: nil argument",
                 object_getClassName(self));
    }
    CFMutableStringRef result = MutableCopyOfString(self);
    CFStringRef insert = _NSCreateCFString(replacement);
    CFStringReplace(result, CFRangeMake((CFIndex)range.location, (CFIndex)range.length), insert);
    CFRelease(insert);
    return (NSString *)CFAutorelease(result);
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
    CFMutableStringRef result = MutableCopyOfString(self);
    return (id)result;
}

@end

@implementation NSMutableString

- (instancetype)init
{
    return [self initWithCapacity:0];
}

- (instancetype)initWithCapacity:(NSUInteger)capacity
{
    if (object_getClass(self) != [NSMutableString class]) {
        return self;
    }
    [self release];
    CFMutableStringRef string = CFStringCreateMutable(kCFAllocatorDefault, (CFIndex)capacity);
    return (id)string;
}

- (instancetype)initWithString:(NSString *)aString
{
    if (aString == nil) {
        [self release];
        return nil;
    }
    if (object_getClass(self) != [NSMutableString class]) {
        return self;
    }
    [self release];
    return (id)MutableCopyOfString(aString);
}

- (instancetype)initWithFormat:(NSString *)format arguments:(va_list)argList
{
    NSString *immutable = [[NSString alloc] initWithFormat:format arguments:argList];
    NSMutableString *result = [self initWithString:immutable];
    [immutable release];
    return result;
}

+ (NSMutableString *)string
{
    return [[[self alloc] initWithCapacity:0] autorelease];
}

+ (NSMutableString *)stringWithCapacity:(NSUInteger)capacity
{
    return [[[self alloc] initWithCapacity:capacity] autorelease];
}

- (void)appendString:(NSString *)aString
{
    if (aString == nil) {
        _NSRaise(NSInvalidArgumentException, @"*** -[%s appendString:]: nil argument",
                 object_getClassName(self));
    }
    [self replaceCharactersInRange:NSMakeRange([self length], 0) withString:aString];
}

- (void)appendFormat:(NSString *)format, ...
{
    if (format == nil) {
        _NSRaise(NSInvalidArgumentException, @"*** -[%s appendFormat:]: nil argument",
                 object_getClassName(self));
    }
    va_list arguments;
    va_start(arguments, format);
    NSString *appended = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    [self appendString:appended];
    [appended release];
}

- (void)setString:(NSString *)aString
{
    if (aString == nil) {
        _NSRaise(NSInvalidArgumentException, @"*** -[%s setString:]: nil argument",
                 object_getClassName(self));
    }
    [self replaceCharactersInRange:NSMakeRange(0, [self length]) withString:aString];
}

- (void)replaceCharactersInRange:(NSRange)range withString:(NSString *)aString
{
    (void)range;
    (void)aString;
    [NSException raise:NSInvalidArgumentException
                format:@"*** -[%s replaceCharactersInRange:withString:]: method only defined for "
                       @"abstract class",
                       object_getClassName(self)];
}

- (void)insertString:(NSString *)aString atIndex:(NSUInteger)loc
{
    if (aString == nil) {
        _NSRaise(NSInvalidArgumentException, @"*** -[%s insertString:atIndex:]: nil argument",
                 object_getClassName(self));
    }
    NSUInteger length = [self length];
    if (loc > length) {
        _NSRaiseRange(self, _cmd, NSMakeRange(loc, 0), length);
    }
    [self replaceCharactersInRange:NSMakeRange(loc, 0) withString:aString];
}

- (void)deleteCharactersInRange:(NSRange)range
{
    NSUInteger length = [self length];
    CheckRange(self, _cmd, range, length);
    [self replaceCharactersInRange:range withString:@""];
}

- (NSUInteger)replaceOccurrencesOfString:(NSString *)target
                              withString:(NSString *)replacement
                                 options:(NSStringCompareOptions)options
                                   range:(NSRange)searchRange
{
    NSUInteger length = [self length];
    CheckRange(self, _cmd, searchRange, length);
    if (target == nil || replacement == nil) {
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s replaceOccurrencesOfString:withString:options:range:]: nil argument",
                 object_getClassName(self));
    }
    NSUInteger targetLength = [target length];
    NSUInteger replacementLength = [replacement length];
    if (targetLength == 0) {
        return 0;
    }
    NSUInteger count = 0;
    NSUInteger location = searchRange.location;
    NSUInteger remaining = searchRange.length;
    while (remaining >= targetLength) {
        NSRange found = [self rangeOfString:target
                                    options:options
                                      range:NSMakeRange(location, remaining)];
        if (found.location == NSNotFound) {
            break;
        }
        [self replaceCharactersInRange:found withString:replacement];
        count++;
        NSUInteger after = found.location + replacementLength;
        NSUInteger consumed = (found.location - searchRange.location) + targetLength;
        if (consumed >= remaining) {
            remaining = 0;
        }
        else {
            remaining = searchRange.length + (replacementLength - targetLength) * count -
                        (after - searchRange.location);
        }
        location = after;
        if (remaining > [self length] - location) {
            remaining = [self length] - location;
        }
    }
    return count;
}

@end
