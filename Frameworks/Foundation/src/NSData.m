/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The cluster of NSData (ADR-493): what +alloc gives, the classes with the bytes, and the methods
 * that make data. CoreFoundation has the public classes with their primitives.
 */

#include "FoundationPrivate.h"

#include <dispatch/dispatch.h>
#include <malloc/malloc.h>
#include <stdlib.h>
#include <string.h>

/* The public classes are CoreFoundation's; the categories below add to them. */
#pragma clang diagnostic ignored "-Wobjc-designated-initializers"
#pragma clang diagnostic ignored "-Wincompatible-pointer-types"
#pragma clang diagnostic ignored "-Wobjc-protocol-method-implementation"

/* Data up to this length has its bytes in the object. */
#define INLINE_MAX ((NSUInteger)64 * 1024)

typedef void (^Deallocator)(void *bytes, NSUInteger length);

@interface _NSZeroData : NSData
@end

@interface _NSInlineData : NSData {
  @package
    NSUInteger _length;
    uint8_t _bytes[];
}
@end

@interface NSConcreteData : NSData {
  @package
    NSUInteger _length;
    void *_bytes;
    /* What frees the bytes: nil for free(), or a block. */
    Deallocator _deallocator;
}
@end

@interface NSConcreteMutableData : NSMutableData {
  @package
    NSUInteger _length;
    NSUInteger _capacity;
    uint8_t *_bytes;
    /* From here on to the capacity no byte was ever written: calloc() made it zero. */
    NSUInteger _zeroFrom;
}
@end

@interface _NSPlaceholderData : NSMutableData
@end

#pragma mark Making data

/* No object is larger than LONG_MAX. */
static void checkLength(id receiver, SEL selector, NSUInteger length)
{
    if (length > (NSUInteger)LONG_MAX)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s %s]: absurd length: %lu, maximum size: %lu bytes",
                 object_getClassName(receiver), sel_getName(selector), (unsigned long)length,
                 (unsigned long)LONG_MAX);
}

static void raiseNoMemory(id receiver, SEL selector, NSUInteger length) __attribute__((noreturn));
static void raiseNoMemory(id receiver, SEL selector, NSUInteger length)
{
    _NSRaise(NSMallocException, @"*** -[%s %s]: no memory for %lu bytes",
             object_getClassName(receiver), sel_getName(selector), (unsigned long)length);
}

/* One for the process, which keeps the reference that it is made with. */
static NSData *zeroData(void)
{
    static dispatch_once_t once;
    static NSData *zero;

    dispatch_once(&once, ^{
      zero = class_createInstance([_NSZeroData class], 0);
    });
    return zero;
}

/* An object for bytes that are still to be written. */
static NSData *createData(id receiver, SEL selector, NSUInteger length, void **place)
{
    checkLength(receiver, selector, length);
    if (length <= INLINE_MAX) {
        _NSInlineData *const data = class_createInstance([_NSInlineData class], length);

        if (data == nil)
            raiseNoMemory(receiver, selector, length);
        data->_length = length;
        *place = data->_bytes;
        return data;
    }
    NSConcreteData *const data = class_createInstance([NSConcreteData class], 0);
    void *const bytes = data == nil ? NULL : malloc(length);
    if (bytes == NULL) {
        [data release];
        raiseNoMemory(receiver, selector, length);
    }
    data->_length = length;
    data->_bytes = bytes;
    *place = bytes;
    return data;
}

static NSData *createDataWithBytes(id receiver, SEL selector, const void *bytes, NSUInteger length)
{
    NSData *data;
    void *place;

    if (length == 0)
        return zeroData();
    data = createData(receiver, selector, length, &place);
    /* Without bytes the data is zero. */
    if (bytes != NULL)
        memcpy(place, bytes, length);
    else
        memset(place, 0, length);
    return data;
}

static NSConcreteMutableData *createMutableData(id receiver, SEL selector, NSUInteger capacity)
{
    NSConcreteMutableData *data;

    checkLength(receiver, selector, capacity);
    data = class_createInstance([NSConcreteMutableData class], 0);
    if (data == nil)
        raiseNoMemory(receiver, selector, capacity);
    if (capacity > 0) {
        data->_bytes = calloc(1, capacity);
        if (data->_bytes == NULL) {
            [data release];
            raiseNoMemory(receiver, selector, capacity);
        }
        data->_capacity = capacity;
    }
    return data;
}

@implementation NSData (NSDataCreation)

+ (id)allocWithZone:(NSZone *)zone
{
    static dispatch_once_t once;
    static id placeholder, mutablePlaceholder;

    if (self != [NSData class] && self != [NSMutableData class])
        return [super allocWithZone:zone];
    dispatch_once(&once, ^{
      placeholder = class_createInstance([_NSPlaceholderData class], 0);
      mutablePlaceholder = class_createInstance([_NSPlaceholderData class], sizeof(id));
    });
    return self == [NSData class] ? placeholder : mutablePlaceholder;
}

+ (instancetype)data
{
    return [[[self alloc] init] autorelease];
}

+ (instancetype)dataWithBytes:(nullable const void *)bytes length:(NSUInteger)length
{
    return [[[self alloc] initWithBytes:bytes length:length] autorelease];
}

+ (instancetype)dataWithBytesNoCopy:(void *)bytes length:(NSUInteger)length
{
    return [[[self alloc] initWithBytesNoCopy:bytes length:length freeWhenDone:YES] autorelease];
}

+ (instancetype)dataWithBytesNoCopy:(void *)bytes length:(NSUInteger)length freeWhenDone:(BOOL)b
{
    return [[[self alloc] initWithBytesNoCopy:bytes length:length freeWhenDone:b] autorelease];
}

+ (instancetype)dataWithData:(NSData *)data
{
    return [[[self alloc] initWithData:data] autorelease];
}

/* A subclass of a program's own has its own storage and its own way to fill it. */
- (instancetype)initWithBytes:(nullable const void *)bytes length:(NSUInteger)length
{
    (void)bytes;
    (void)length;
    _NSRaiseNotConcrete(self, _cmd);
}

- (instancetype)initWithBytesNoCopy:(void *)bytes length:(NSUInteger)length
{
    return [self initWithBytesNoCopy:bytes length:length freeWhenDone:YES];
}

- (instancetype)initWithBytesNoCopy:(void *)bytes length:(NSUInteger)length freeWhenDone:(BOOL)b
{
    @try {
        self = [self initWithBytes:bytes length:length];
    }
    @finally {
        if (b)
            free(bytes);
    }
    return self;
}

- (instancetype)initWithBytesNoCopy:(void *)bytes
                             length:(NSUInteger)length
                        deallocator:(nullable void (^)(void *bytes, NSUInteger length))deallocator
{
    @try {
        self = [self initWithBytes:bytes length:length];
    }
    @finally {
        if (deallocator != NULL)
            deallocator(bytes, length);
    }
    return self;
}

- (instancetype)initWithData:(NSData *)data
{
    return [self initWithBytes:[data bytes] length:[data length]];
}

@end

@implementation NSMutableData (NSMutableDataCreation)

+ (nullable instancetype)dataWithCapacity:(NSUInteger)capacity
{
    return [[[self alloc] initWithCapacity:capacity] autorelease];
}

+ (nullable instancetype)dataWithLength:(NSUInteger)length
{
    return [[[self alloc] initWithLength:length] autorelease];
}

- (nullable instancetype)initWithCapacity:(NSUInteger)capacity
{
    checkLength(self, _cmd, capacity);
    /* Not self: a subclass may have an -init that calls this. */
    return [super init];
}

- (nullable instancetype)initWithLength:(NSUInteger)length
{
    self = [self initWithCapacity:length];
    [self setLength:length];
    return self;
}

- (instancetype)initWithBytes:(nullable const void *)bytes length:(NSUInteger)length
{
    self = [self initWithLength:length];
    if (self != nil && bytes != NULL && length > 0)
        memcpy([self mutableBytes], bytes, length);
    return self;
}

@end

@implementation _NSPlaceholderData

/* The two objects differ in their size only. */
static BOOL makesMutable(id self)
{
    return self != [NSData allocWithZone:NULL];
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

- (instancetype)init
{
    return makesMutable(self) ? createMutableData(self, _cmd, 0) : zeroData();
}

- (nullable instancetype)initWithCapacity:(NSUInteger)capacity
{
    NSUInteger const most = 1 << 20;

    /* A capacity is only a hint, so a large one is not taken at its word. */
    checkLength(self, _cmd, capacity);
    if (!makesMutable(self))
        return zeroData();
    return createMutableData(self, _cmd, capacity < most ? capacity : most);
}

- (nullable instancetype)initWithLength:(NSUInteger)length
{
    NSConcreteMutableData *data;

    if (!makesMutable(self))
        return createDataWithBytes(self, _cmd, NULL, length);
    data = createMutableData(self, _cmd, length);
    data->_length = length;
    data->_zeroFrom = length;
    return data;
}

- (instancetype)initWithBytes:(nullable const void *)bytes length:(NSUInteger)length
{
    NSConcreteMutableData *data;

    if (!makesMutable(self))
        return createDataWithBytes(self, _cmd, bytes, length);
    data = createMutableData(self, _cmd, length);
    if (bytes != NULL && length > 0)
        memcpy(data->_bytes, bytes, length);
    data->_length = length;
    data->_zeroFrom = length;
    return data;
}

/* The data takes the bytes over, so whatever frees them runs once, also if there is an error. */
static id createNoCopy(id self, SEL selector, void *bytes, NSUInteger length, Deallocator done)
{
    NSConcreteData *data = nil;

    if (length > (NSUInteger)LONG_MAX) {
        if (done != nil)
            done(bytes, length);
        else
            free(bytes);
        checkLength(self, selector, length);
    }
    if (makesMutable(self) || length == 0) {
        @try {
            data = [self initWithBytes:bytes length:length];
        }
        @finally {
            if (done != nil)
                done(bytes, length);
            else
                free(bytes);
        }
        return data;
    }
    data = class_createInstance([NSConcreteData class], 0);
    if (data == nil) {
        if (done != nil)
            done(bytes, length);
        else
            free(bytes);
        raiseNoMemory(self, selector, sizeof(void *));
    }
    data->_deallocator = [done copy];
    if (done != nil && data->_deallocator == nil) {
        [data release];
        done(bytes, length);
        raiseNoMemory(self, selector, sizeof(void *));
    }
    data->_bytes = bytes;
    data->_length = length;
    return data;
}

- (instancetype)initWithBytesNoCopy:(void *)bytes length:(NSUInteger)length freeWhenDone:(BOOL)b
{
    return createNoCopy(
        self, _cmd, bytes, length, b ? nil : ^(void *unused, NSUInteger unusedLength) {
          (void)unused;
          (void)unusedLength;
        });
}

- (instancetype)initWithBytesNoCopy:(void *)bytes
                             length:(NSUInteger)length
                        deallocator:(nullable void (^)(void *bytes, NSUInteger length))deallocator
{
    /* Without a block nobody frees the bytes. */
    if (deallocator == nil)
        return [self initWithBytesNoCopy:bytes length:length freeWhenDone:NO];
    return createNoCopy(self, _cmd, bytes, length, deallocator);
}

- (instancetype)initWithData:(NSData *)data
{
    if (data == nil)
        return [self init];
    return makesMutable(self) ? [data mutableCopy] : [data copy];
}

@end

#pragma mark Data that cannot change

@implementation _NSZeroData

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

- (NSUInteger)length
{
    return 0;
}

- (const void *)bytes
{
    return NULL;
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return self;
}

@end

@implementation _NSInlineData

- (NSUInteger)length
{
    return _length;
}

- (const void *)bytes
{
    return _bytes;
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

@implementation NSConcreteData

- (void)dealloc
{
    if (_deallocator != nil) {
        _deallocator(_bytes, _length);
        [_deallocator release];
    }
    else {
        free(_bytes);
    }
    [super dealloc];
}

- (NSUInteger)length
{
    return _length;
}

- (const void *)bytes
{
    return _bytes;
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

#pragma mark Data that can change

@implementation NSConcreteMutableData

- (void)dealloc
{
    free(_bytes);
    [super dealloc];
}

- (NSUInteger)length
{
    return _length;
}

- (const void *)bytes
{
    return _bytes;
}

- (void *)mutableBytes
{
    return _bytes;
}

/* Room for `length` bytes, or an exception and no change. */
static void reserve(NSConcreteMutableData *self, SEL selector, NSUInteger length)
{
    NSUInteger capacity = self->_capacity + self->_capacity / 2;
    uint8_t *bytes;

    if (length <= self->_capacity)
        return;
    checkLength(self, selector, length);
    if (capacity < length)
        capacity = length;
    capacity = malloc_good_size(capacity);
    if (self->_length == 0) {
        bytes = calloc(1, capacity);
        if (bytes == NULL)
            raiseNoMemory(self, selector, length);
        free(self->_bytes);
        self->_zeroFrom = 0;
    }
    else {
        bytes = realloc(self->_bytes, capacity);
        if (bytes == NULL)
            raiseNoMemory(self, selector, length);
        self->_zeroFrom = capacity;
    }
    self->_bytes = bytes;
    self->_capacity = capacity;
}

- (void)setLength:(NSUInteger)length
{
    NSUInteger const before = _length;

    reserve(self, _cmd, length);
    if (length > before) {
        NSUInteger const dirty = length < _zeroFrom ? length : _zeroFrom;

        if (dirty > before)
            memset(_bytes + before, 0, dirty - before);
    }
    if (length > _zeroFrom)
        _zeroFrom = length;
    _length = length;
}

- (void)increaseLengthBy:(NSUInteger)extra
{
    checkLength(self, _cmd, extra);
    [self setLength:_length + extra];
}

- (void)appendBytes:(const void *)bytes length:(NSUInteger)length
{
    uintptr_t const start = (uintptr_t)bytes, own = (uintptr_t)_bytes;
    BOOL const inside = _bytes != NULL && start >= own && start - own < _capacity;

    if (length == 0)
        return;
    if (bytes == NULL) {
        [self increaseLengthBy:length];
        return;
    }
    checkLength(self, _cmd, length);
    reserve(self, _cmd, _length + length);
    /* The bytes can be the data's own, which have moved then. */
    memmove(_bytes + _length, inside ? _bytes + (start - own) : (const uint8_t *)bytes, length);
    _length += length;
    if (_length > _zeroFrom)
        _zeroFrom = _length;
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return createDataWithBytes(self, _cmd, _bytes, _length);
}

@end

#pragma mark Parts of data

@implementation NSData (NSDataParts)

static void checkRange(NSData *self, SEL selector, NSRange range, NSUInteger length)
{
    if (range.location > length || range.length > length - range.location)
        _NSRaise(NSRangeException, @"*** -[%s %s]: range {%lu, %lu} exceeds data length %lu",
                 object_getClassName(self), sel_getName(selector), (unsigned long)range.location,
                 (unsigned long)range.length, (unsigned long)length);
}

- (NSData *)subdataWithRange:(NSRange)range
{
    NSUInteger const length = [self length];

    checkRange(self, _cmd, range, length);
    if (range.length == length)
        return [[self copy] autorelease];
    return [NSData dataWithBytes:(const uint8_t *)[self bytes] + range.location
                          length:range.length];
}

- (NSRange)rangeOfData:(NSData *)dataToFind
               options:(NSDataSearchOptions)mask
                 range:(NSRange)searchRange
{
    CFOptionFlags const options =
        ((mask & NSDataSearchBackwards) != 0 ? kCFDataSearchBackwards : 0) |
        ((mask & NSDataSearchAnchored) != 0 ? kCFDataSearchAnchored : 0);
    CFRange found;

    if (dataToFind == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: nil argument",
                 object_getClassName(self), sel_getName(_cmd));
    checkRange(self, _cmd, searchRange, [self length]);
    if ([dataToFind length] == 0 || [dataToFind length] > searchRange.length)
        return NSMakeRange(NSNotFound, 0);
    found = CFDataFind((CFDataRef)self, (CFDataRef)dataToFind,
                       CFRangeMake((CFIndex)searchRange.location, (CFIndex)searchRange.length),
                       options);
    return found.location == kCFNotFound
               ? NSMakeRange(NSNotFound, 0)
               : NSMakeRange((NSUInteger)found.location, (NSUInteger)found.length);
}

/* Every class here has its bytes in one piece. */
- (void)enumerateByteRangesUsingBlock:(void(NS_NOESCAPE ^)(const void *bytes, NSRange byteRange,
                                                           BOOL *stop))block
{
    NSUInteger const length = [self length];
    BOOL stop = NO;

    if (length > 0)
        block([self bytes], NSMakeRange(0, length), &stop);
}

@end

#pragma mark Base64 (RFC 4648)

static char const alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* The characters of a line, 0 for one line, and what ends each line but the last. */
static NSUInteger lineLength(NSDataBase64EncodingOptions options)
{
    if ((options & NSDataBase64Encoding64CharacterLineLength) != 0)
        return 64;
    return (options & NSDataBase64Encoding76CharacterLineLength) != 0 ? 76 : 0;
}

static NSUInteger lineEnd(NSDataBase64EncodingOptions options, char end[2])
{
    BOOL const cr = (options & NSDataBase64EncodingEndLineWithCarriageReturn) != 0;
    BOOL const lf = (options & NSDataBase64EncodingEndLineWithLineFeed) != 0;
    NSUInteger count = 0;

    /* Neither is both, which is documented. */
    if (cr || !lf)
        end[count++] = '\r';
    if (lf || !cr)
        end[count++] = '\n';
    return count;
}

/* The text of the bytes in a block of malloc(). */
static uint8_t *encode(NSData *self, SEL selector, NSDataBase64EncodingOptions options,
                       NSUInteger *encodedLength)
{
    NSUInteger const length = [self length], line = lineLength(options);
    uint8_t const *bytes = [self bytes];
    char end[2];
    NSUInteger const endLength = lineEnd(options, end);
    NSUInteger const groups = length / 3 + (length % 3 != 0);
    unsigned __int128 all = (unsigned __int128)groups * 4;
    uint8_t *text, *out;
    NSUInteger column = 0;

    if (line > 0 && groups > 0)
        all += (all - 1) / line * endLength;
    if (all > (unsigned __int128)LONG_MAX - 1)
        raiseNoMemory(self, selector, length);
    text = out = malloc((size_t)all + 1);
    if (text == NULL)
        raiseNoMemory(self, selector, (NSUInteger)all);
    for (NSUInteger i = 0; i < length; i += 3) {
        NSUInteger const rest = length - i;
        uint32_t const three = (uint32_t)bytes[i] << 16 |
                               (rest > 1 ? (uint32_t)bytes[i + 1] << 8 : 0) |
                               (rest > 2 ? (uint32_t)bytes[i + 2] : 0);

        if (line > 0 && column == line) {
            memcpy(out, end, endLength);
            out += endLength;
            column = 0;
        }
        *out++ = (uint8_t)alphabet[three >> 18];
        *out++ = (uint8_t)alphabet[three >> 12 & 63];
        *out++ = rest > 1 ? (uint8_t)alphabet[three >> 6 & 63] : '=';
        *out++ = rest > 2 ? (uint8_t)alphabet[three & 63] : '=';
        column += 4;
    }
    *encodedLength = (NSUInteger)(out - text);
    return text;
}

/* 0 to 63, 64 for the padding and 65 for anything else. */
static unsigned valueOf(uint8_t character)
{
    if (character >= 'A' && character <= 'Z')
        return character - 'A';
    if (character >= 'a' && character <= 'z')
        return character - 'a' + 26u;
    if (character >= '0' && character <= '9')
        return character - '0' + 52u;
    if (character == '+')
        return 62;
    if (character == '/')
        return 63;
    return character == '=' ? 64 : 65;
}

/* The bytes of a text in a block of malloc(), or false: groups of four characters, and padding
   only at the end of the last. */
static BOOL decode(id receiver, SEL selector, uint8_t const *text, NSUInteger length,
                   BOOL ignoreUnknown, uint8_t **decoded, NSUInteger *decodedLength)
{
    uint8_t *const bytes = malloc(length / 4 * 3 + 3);
    uint8_t *out = bytes;
    uint32_t group = 0;
    unsigned characters = 0, padding = 0;

    if (bytes == NULL)
        raiseNoMemory(receiver, selector, length);
    for (NSUInteger i = 0; i < length; i++) {
        unsigned const value = valueOf(text[i]);

        if (value == 65 && ignoreUnknown)
            continue;
        if (value == 65 || (padding > 0 && value != 64) || (value == 64 && characters < 2)) {
            free(bytes);
            return NO;
        }
        if (value == 64)
            padding++;
        group = group << 6 | (value & 63);
        if (++characters < 4)
            continue;
        *out++ = (uint8_t)(group >> 16);
        if (padding < 2)
            *out++ = (uint8_t)(group >> 8);
        if (padding < 1)
            *out++ = (uint8_t)group;
        characters = 0;
        group = 0;
    }
    if (characters != 0) {
        free(bytes);
        return NO;
    }
    *decoded = bytes;
    *decodedLength = (NSUInteger)(out - bytes);
    return YES;
}

@implementation NSData (NSDataBase64Encoding)

- (NSString *)base64EncodedStringWithOptions:(NSDataBase64EncodingOptions)options
{
    NSUInteger length = 0;
    uint8_t *const text = encode(self, _cmd, options, &length);
    CFStringRef const string =
        CFStringCreateWithBytesNoCopy(kCFAllocatorDefault, text, (CFIndex)length,
                                      kCFStringEncodingASCII, false, kCFAllocatorMalloc);

    if (string == NULL) {
        free(text);
        raiseNoMemory(self, _cmd, length);
    }
    return [(NSString *)string autorelease];
}

- (NSData *)base64EncodedDataWithOptions:(NSDataBase64EncodingOptions)options
{
    NSUInteger length = 0;
    uint8_t *const text = encode(self, _cmd, options, &length);

    return [NSData dataWithBytesNoCopy:text length:length];
}

static id initDecoded(id self, SEL selector, uint8_t const *text, NSUInteger length,
                      NSDataBase64DecodingOptions options)
{
    BOOL const ignore = (options & NSDataBase64DecodingIgnoreUnknownCharacters) != 0;
    uint8_t *bytes;
    NSUInteger count;

    if (!decode(self, selector, text, length, ignore, &bytes, &count)) {
        [self release];
        return nil;
    }
    return [self initWithBytesNoCopy:bytes length:count freeWhenDone:YES];
}

- (nullable instancetype)initWithBase64EncodedData:(NSData *)base64Data
                                           options:(NSDataBase64DecodingOptions)options
{
    if (base64Data == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: nil data argument",
                 object_getClassName(self), sel_getName(_cmd));
    return initDecoded(self, _cmd, [base64Data bytes], [base64Data length], options);
}

- (nullable instancetype)initWithBase64EncodedString:(NSString *)base64String
                                             options:(NSDataBase64DecodingOptions)options
{
    CFStringRef string;
    CFDataRef text;
    id data;

    if (base64String == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: nil string argument",
                 object_getClassName(self), sel_getName(_cmd));
    string = _NSCreateCFString(base64String);
    /* A character that is not ASCII becomes one that Base64 does not have either. */
    text = CFStringCreateExternalRepresentation(kCFAllocatorDefault, string, kCFStringEncodingASCII,
                                                '?');
    CFRelease(string);
    if (text == NULL)
        raiseNoMemory(self, _cmd, [base64String length]);
    @try {
        data = initDecoded(self, _cmd, CFDataGetBytePtr(text), (NSUInteger)CFDataGetLength(text),
                           options);
    }
    @finally {
        CFRelease(text);
    }
    return data;
}

/* The older two: whatever is no Base64 character is left out. */

- (nullable id)initWithBase64Encoding:(NSString *)base64String
{
    return [self initWithBase64EncodedString:base64String
                                     options:NSDataBase64DecodingIgnoreUnknownCharacters];
}

- (NSString *)base64Encoding
{
    return [self base64EncodedStringWithOptions:0];
}

@end
