/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include "TypeEncoding.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * A value is its type and its bytes. A subclass says what it holds with -objCType and either
 * -getValue: or -getValue:size:; NSValue makes the rest of them.
 */

/* The value and the text of its type are in the same block, behind the object. */
@interface NSConcreteValue : NSValue {
    size_t _size;
    const char *_type;
}
+ (nullable NSConcreteValue *)valueOfSize:(size_t)size typeLength:(size_t)length;
- (void)setBytes:(const void *)bytes type:(const char *)type length:(size_t)length;
@end

#pragma mark Type encodings

const char *NSGetSizeAndAlignment(const char *typePtr, NSUInteger *sizep, NSUInteger *alignp)
{
    struct type_layout layout;
    const char *error = NULL;
    const char *next;

    if (typePtr == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** NSGetSizeAndAlignment(): nil argument");
    next = type_encoding_read(typePtr, &layout, &error);
    if (next == NULL)
        _NSRaise(NSInvalidArgumentException,
                 @"*** NSGetSizeAndAlignment(): unsupported type encoding '%s': %s", typePtr,
                 error);
    if (sizep != NULL)
        *sizep = layout.size;
    if (alignp != NULL)
        *alignp = layout.alignment;
    return next;
}

/* The size of a value whose type is the whole of the text. */
static size_t SizeOfType(const char *type)
{
    NSUInteger size;

    if (*NSGetSizeAndAlignment(type, &size, NULL) != '\0')
        _NSRaise(NSInvalidArgumentException, @"*** The type encoding '%s' is more than one type",
                 type);
    return size;
}

#pragma mark Reading any value

static void CheckSize(NSValue *value, size_t expected, NSUInteger size)
{
    if (size != expected)
        _NSRaise(NSInvalidArgumentException,
                 @"Cannot get value with size %lu. The type encoded as %s is expected to be %lu "
                 @"bytes",
                 (unsigned long)size, [value objCType], (unsigned long)expected);
}

static BOOL Overrides(NSValue *value, SEL selector)
{
    return class_getMethodImplementation(object_getClass(value), selector) !=
           class_getMethodImplementation([NSValue class], selector);
}

__attribute__((noreturn)) static void RaiseAbstract(NSValue *value, SEL selector)
{
    _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: method only defined for abstract class",
             object_getClassName(value), sel_getName(selector));
}

/* The bytes of a value, in the room given if they fit. The caller frees any other. */
enum { ROOM = 64 };

static unsigned char *CopyBytes(NSValue *value, size_t size, unsigned char room[ROOM])
{
    unsigned char *const bytes = size <= ROOM ? room : malloc(size);

    if (bytes == NULL)
        _NSRaise(NSMallocException, @"*** Out of memory for a value of %lu bytes",
                 (unsigned long)size);
    [value getValue:bytes size:size];
    return bytes;
}

@implementation NSValue

#pragma mark Making values

- (instancetype)initWithBytes:(const void *)value objCType:(const char *)type
{
    size_t size, length;
    NSConcreteValue *result;

    if (object_getClass(self) != [NSValue class])
        _NSRaiseNotConcrete(self, _cmd);
    [self release];
    if (type == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** -[NSValue %s]: nil type", sel_getName(_cmd));
    size = SizeOfType(type);
    if (value == NULL && size > 0)
        _NSRaise(NSInvalidArgumentException, @"*** -[NSValue %s]: nil value", sel_getName(_cmd));
    length = strlen(type) + 1;
    if (size > (size_t)PTRDIFF_MAX - length - 64 ||
        (result = [NSConcreteValue valueOfSize:size typeLength:length]) == nil)
        _NSRaise(NSMallocException, @"*** Out of memory for a value of %lu bytes",
                 (unsigned long)size);
    [result setBytes:value type:type length:length];
    return result;
}

+ (NSValue *)valueWithBytes:(const void *)value objCType:(const char *)type
{
    return [[[self alloc] initWithBytes:value objCType:type] autorelease];
}

+ (NSValue *)value:(const void *)value withObjCType:(const char *)type
{
    return [self valueWithBytes:value objCType:type];
}

+ (NSValue *)valueWithPoint:(NSPoint)point
{
    return [self valueWithBytes:&point objCType:@encode(NSPoint)];
}

+ (NSValue *)valueWithSize:(NSSize)size
{
    return [self valueWithBytes:&size objCType:@encode(NSSize)];
}

+ (NSValue *)valueWithRect:(NSRect)rect
{
    return [self valueWithBytes:&rect objCType:@encode(NSRect)];
}

+ (NSValue *)valueWithEdgeInsets:(NSEdgeInsets)insets
{
    return [self valueWithBytes:&insets objCType:@encode(NSEdgeInsets)];
}

+ (NSValue *)valueWithRange:(NSRange)range
{
    return [self valueWithBytes:&range objCType:@encode(NSRange)];
}

+ (NSValue *)valueWithNonretainedObject:(nullable id)anObject
{
    return [self valueWithPointer:(const void *)anObject];
}

+ (NSValue *)valueWithPointer:(nullable const void *)pointer
{
    return [self valueWithBytes:&pointer objCType:@encode(void *)];
}

#pragma mark Reading

- (const char *)objCType
{
    RaiseAbstract(self, _cmd);
}

- (void)getValue:(void *)value
{
    if (!Overrides(self, @selector(getValue:size:)))
        RaiseAbstract(self, _cmd);
    [self getValue:value size:SizeOfType([self objCType])];
}

- (void)getValue:(void *)value size:(NSUInteger)size
{
    if (!Overrides(self, @selector(getValue:)))
        RaiseAbstract(self, _cmd);
    CheckSize(self, SizeOfType([self objCType]), size);
    [self getValue:value];
}

- (NSPoint)pointValue
{
    NSPoint point;

    [self getValue:&point size:sizeof(point)];
    return point;
}

- (NSSize)sizeValue
{
    NSSize size;

    [self getValue:&size size:sizeof(size)];
    return size;
}

- (NSRect)rectValue
{
    NSRect rect;

    [self getValue:&rect size:sizeof(rect)];
    return rect;
}

- (NSEdgeInsets)edgeInsetsValue
{
    NSEdgeInsets insets;

    [self getValue:&insets size:sizeof(insets)];
    return insets;
}

- (NSRange)rangeValue
{
    NSRange range;

    [self getValue:&range size:sizeof(range)];
    return range;
}

- (nullable id)nonretainedObjectValue
{
    return (id)[self pointerValue];
}

- (nullable void *)pointerValue
{
    void *pointer;

    [self getValue:&pointer size:sizeof(pointer)];
    return pointer;
}

#pragma mark Comparing

/* A number is equal to numbers only, and says so itself. */
- (BOOL)isEqual:(nullable id)object
{
    return object == self ||
           (object != nil && [object isKindOfClass:[NSValue class]] &&
            ![object isKindOfClass:[NSNumber class]] && [self isEqualToValue:(NSValue *)object]);
}

- (BOOL)isEqualToValue:(NSValue *)value
{
    unsigned char room[ROOM], other_room[ROOM];
    unsigned char *bytes, *others;
    const char *type;
    size_t size;
    BOOL equal;

    if (value == self)
        return YES;
    if (value == nil || strcmp(type = [self objCType], [value objCType]) != 0)
        return NO;
    size = SizeOfType(type);
    bytes = CopyBytes(self, size, room);
    others = CopyBytes(value, size, other_room);
    equal = memcmp(bytes, others, size) == 0;
    if (others != other_room)
        free(others);
    if (bytes != room)
        free(bytes);
    return equal;
}

/* FNV-1a, whose constants are public. */
- (NSUInteger)hash
{
    unsigned char room[ROOM];
    size_t const size = SizeOfType([self objCType]);
    unsigned char *const bytes = CopyBytes(self, size, room);
    uint64_t hash = 14695981039346656037ULL;

    for (size_t i = 0; i < size; i++)
        hash = (hash ^ bytes[i]) * 1099511628211ULL;
    if (bytes != room)
        free(bytes);
    return hash;
}

- (NSString *)description
{
    const char *const type = [self objCType];
    unsigned char room[ROOM];
    unsigned char *bytes;
    NSMutableString *text;
    size_t size;

    if (strcmp(type, @encode(NSRange)) == 0)
        return [NSString stringWithFormat:@"NSRange: %@", NSStringFromRange([self rangeValue])];
    if (strcmp(type, @encode(NSPoint)) == 0) {
        NSPoint const point = [self pointValue];

        return [NSString stringWithFormat:@"NSPoint: {%g, %g}", point.x, point.y];
    }
    if (strcmp(type, @encode(NSSize)) == 0) {
        NSSize const extent = [self sizeValue];

        return [NSString stringWithFormat:@"NSSize: {%g, %g}", extent.width, extent.height];
    }
    if (strcmp(type, @encode(NSRect)) == 0) {
        NSRect const rect = [self rectValue];

        return [NSString stringWithFormat:@"NSRect: {{%g, %g}, {%g, %g}}", rect.origin.x,
                                          rect.origin.y, rect.size.width, rect.size.height];
    }
    size = SizeOfType(type);
    bytes = CopyBytes(self, size, room);
    text = [NSMutableString stringWithFormat:@"{length = %lu, bytes = 0x", (unsigned long)size];
    for (size_t i = 0; i < size; i++) {
        /* The middle of a long value says little: the first 16 bytes, and the last 8. */
        if (size > 24 && i == 16) {
            [text appendString:@" ... "];
            i = size - 8;
        }
        [text appendFormat:@"%02x", bytes[i]];
    }
    [text appendString:@"}"];
    if (bytes != room)
        free(bytes);
    return text;
}

/* A value does not change. */
- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

@implementation NSConcreteValue

/* The strictest alignment that an encoding has; calloc keeps it. */
enum { VALUE_ALIGNMENT = 16 };

static size_t ValueOffset(void)
{
    return (class_getInstanceSize([NSConcreteValue class]) + VALUE_ALIGNMENT - 1) &
           ~(size_t)(VALUE_ALIGNMENT - 1);
}

static unsigned char *Bytes(NSConcreteValue *value)
{
    return (unsigned char *)value + ValueOffset();
}

+ (NSConcreteValue *)valueOfSize:(size_t)size typeLength:(size_t)length
{
    return class_createInstance(self, ValueOffset() + size + length - class_getInstanceSize(self));
}

- (void)setBytes:(const void *)bytes type:(const char *)type length:(size_t)length
{
    _size = SizeOfType(type);
    if (_size > 0)
        memcpy(Bytes(self), bytes, _size);
    _type = memcpy(Bytes(self) + _size, type, length);
}

- (const char *)objCType
{
    return _type;
}

- (void)getValue:(void *)value
{
    if (_size > 0)
        memcpy(value, Bytes(self), _size);
}

- (void)getValue:(void *)value size:(NSUInteger)size
{
    CheckSize(self, _size, size);
    [self getValue:value];
}

@end

#pragma mark Ranges

NSRange NSUnionRange(NSRange range1, NSRange range2)
{
    NSUInteger const start = range1.location < range2.location ? range1.location : range2.location;
    NSUInteger const end1 = NSMaxRange(range1), end2 = NSMaxRange(range2);

    return NSMakeRange(start, (end1 > end2 ? end1 : end2) - start);
}

/* {0, 0} if they have nothing in common. */
NSRange NSIntersectionRange(NSRange range1, NSRange range2)
{
    NSUInteger const start = range1.location > range2.location ? range1.location : range2.location;
    NSUInteger const end1 = NSMaxRange(range1), end2 = NSMaxRange(range2);
    NSUInteger const end = end1 < end2 ? end1 : end2;

    return end > start ? NSMakeRange(start, end - start) : NSMakeRange(0, 0);
}

NSString *NSStringFromRange(NSRange range)
{
    return [NSString
        stringWithFormat:@"{%lu, %lu}", (unsigned long)range.location, (unsigned long)range.length];
}

/* Documented: the first two integers in the text, 0 for one that is not there. */
NSRange NSRangeFromString(NSString *string)
{
    NSUInteger const length = [string length];
    NSUInteger numbers[2] = {0, 0};
    NSUInteger at = 0;

    for (int i = 0; i < 2; i++) {
        unichar unit = 0;

        while (at < length && ((unit = [string characterAtIndex:at]) < '0' || unit > '9'))
            at++;
        for (; at < length && (unit = [string characterAtIndex:at]) >= '0' && unit <= '9'; at++) {
            NSUInteger const digit = unit - '0';

            /* A number that does not fit stays at the largest one. */
            numbers[i] =
                numbers[i] > (NSUIntegerMax - digit) / 10 ? NSUIntegerMax : numbers[i] * 10 + digit;
        }
    }
    return NSMakeRange(numbers[0], numbers[1]);
}
