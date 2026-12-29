/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

@interface NSConcreteValue : NSValue {
    NSUInteger _size;
    char *_type;
    void *_value;
}
@end

@implementation NSValue

- (instancetype)initWithBytes:(const void *)value objCType:(const char *)type
{
    if (type == NULL || (value == NULL && type[0] != '\0')) {
        [self release];
        return nil;
    }
    if (object_getClass(self) != [NSValue class]) {
        return self;
    }
    NSValue *result = [[NSConcreteValue alloc] initWithBytes:value objCType:type];
    [self release];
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

+ (NSValue *)valueWithPoint:(NSPoint)aPoint
{
    return [self valueWithBytes:&aPoint objCType:@encode(NSPoint)];
}

+ (NSValue *)valueWithSize:(NSSize)size
{
    return [self valueWithBytes:&size objCType:@encode(NSSize)];
}

+ (NSValue *)valueWithRect:(NSRect)rect
{
    return [self valueWithBytes:&rect objCType:@encode(NSRect)];
}

+ (NSValue *)valueWithRange:(NSRange)range
{
    return [self valueWithBytes:&range objCType:@encode(NSRange)];
}

+ (NSValue *)valueWithNonretainedObject:(nullable id)anObject
{
    const void *pointer = (const void *)anObject;
    return [self valueWithBytes:&pointer objCType:@encode(void *)];
}

+ (NSValue *)valueWithPointer:(nullable const void *)pointer
{
    return [self valueWithBytes:&pointer objCType:@encode(void *)];
}

- (void)getValue:(void *)value
{
    [self getValue:value size:0];
}

- (void)getValue:(void *)value size:(NSUInteger)size
{
    (void)value;
    (void)size;
    [NSException raise:NSInvalidArgumentException
                format:@"*** -[%s getValue:]: method only defined for abstract class",
                       object_getClassName(self)];
}

- (const char *)objCType
{
    [NSException raise:NSInvalidArgumentException
                format:@"*** -[%s objCType]: method only defined for abstract class",
                       object_getClassName(self)];
    return NULL;
}

- (NSPoint)pointValue
{
    NSPoint point = NSZeroPoint;
    [self getValue:&point size:sizeof(point)];
    return point;
}

- (NSSize)sizeValue
{
    NSSize size = NSZeroSize;
    [self getValue:&size size:sizeof(size)];
    return size;
}

- (NSRect)rectValue
{
    NSRect rect = NSZeroRect;
    [self getValue:&rect size:sizeof(rect)];
    return rect;
}

- (NSRange)rangeValue
{
    NSRange range = NSMakeRangeZero;
    [self getValue:&range size:sizeof(range)];
    return range;
}

- (nullable id)nonretainedObjectValue
{
    const void *pointer = NULL;
    [self getValue:&pointer size:sizeof(pointer)];
    return (id)pointer;
}

- (nullable void *)pointerValue
{
    const void *pointer = NULL;
    [self getValue:&pointer size:sizeof(pointer)];
    return (void *)pointer;
}

- (BOOL)isEqualToValue:(NSValue *)value
{
    if (value == self) {
        return YES;
    }
    if (value == nil) {
        return NO;
    }
    const char *type = [self objCType];
    if (strcmp(type, [value objCType]) != 0) {
        return NO;
    }
    return [self isEqual:value];
}

- (NSUInteger)hash
{
    return (NSUInteger)self;
}

- (NSString *)description
{
    return [NSString stringWithFormat:@"NSValue: %p", self];
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

@implementation NSConcreteValue

- (instancetype)initWithBytes:(const void *)value objCType:(const char *)type
{
    self = [super init];
    if (self == nil) {
        return nil;
    }
    _type = strdup(type);
    NSUInteger size = 0;
    const char *encoded = type;
    while (*encoded != '\0') {
        switch (*encoded++) {
        case 'c':
        case 'C':
        case 'B':
            size += 1;
            break;
        case 's':
        case 'S':
            size += 2;
            break;
        case 'i':
        case 'I':
        case 'f':
            size += 4;
            break;
        case 'l':
        case 'L':
        case 'q':
        case 'Q':
        case 'd':
        case '*':
        case '@':
        case '#':
        case ':':
        case '^':
            size += 8;
            if (*encoded == '^') {
                encoded++;
            }
            break;
        case '{': {
            const char *components = strchr(encoded, '=');
            if (components != NULL) {
                encoded = components + 1;
            }
            break;
        }
        case '=':
        case '}':
            break;
        default:
            break;
        }
    }
    if (size == 0 && value != NULL) {
        size = sizeof(void *);
    }
    _size = size;
    if (size > 0) {
        _value = malloc(size);
        if (value != NULL) {
            memcpy(_value, value, size);
        }
        else {
            memset(_value, 0, size);
        }
    }
    return self;
}

- (void)dealloc
{
    free(_type);
    free(_value);
    [super dealloc];
}

- (const char *)objCType
{
    return _type;
}

- (void)getValue:(void *)value
{
    if (value != NULL && _value != NULL) {
        memcpy(value, _value, _size);
    }
}

- (void)getValue:(void *)value size:(NSUInteger)size
{
    if (value == NULL || _value == NULL) {
        return;
    }
    NSUInteger count = size < _size ? size : _size;
    memcpy(value, _value, count);
}

- (BOOL)isEqual:(nullable id)object
{
    if (object == self) {
        return YES;
    }
    if (object == nil || ![object isKindOfClass:[NSValue class]]) {
        return NO;
    }
    NSValue *other = (NSValue *)object;
    if (strcmp(_type, [other objCType]) != 0) {
        return NO;
    }
    unsigned char buffer[64];
    unsigned char *bytes = _size <= sizeof(buffer) ? buffer : (unsigned char *)malloc(_size);
    [other getValue:bytes size:_size];
    BOOL equal = memcmp(_value, bytes, _size) == 0;
    if (bytes != buffer) {
        free(bytes);
    }
    return equal;
}

- (NSUInteger)hash
{
    NSUInteger hash = 1469598103934665603ULL;
    for (NSUInteger index = 0; index < _size; index++) {
        hash ^= ((const unsigned char *)_value)[index];
        hash *= 1099511628211ULL;
    }
    for (const char *cursor = _type; *cursor != '\0'; cursor++) {
        hash ^= (unsigned char)*cursor;
        hash *= 1099511628211ULL;
    }
    return hash;
}

- (NSString *)description
{
    if (strcmp(_type, @encode(NSRange)) == 0) {
        NSRange range;
        [self getValue:&range];
        return [NSString stringWithFormat:@"NSRange: {%lu, %lu}", (unsigned long)range.location,
                                          (unsigned long)range.length];
    }
    if (strcmp(_type, @encode(NSPoint)) == 0) {
        NSPoint point;
        [self getValue:&point];
        return [NSString stringWithFormat:@"NSPoint: {%g, %g}", point.x, point.y];
    }
    if (strcmp(_type, @encode(NSSize)) == 0) {
        NSSize size;
        [self getValue:&size];
        return [NSString stringWithFormat:@"NSSize: {%g, %g}", size.width, size.height];
    }
    if (strcmp(_type, @encode(NSRect)) == 0) {
        NSRect rect;
        [self getValue:&rect];
        return [NSString stringWithFormat:@"NSRect: {{%g, %g}, {%g, %g}}", rect.origin.x,
                                          rect.origin.y, rect.size.width, rect.size.height];
    }
    return [NSString stringWithFormat:@"NSValue(%s)", _type];
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

NSString *NSStringFromRange(NSRange range)
{
    return [NSString
        stringWithFormat:@"{%lu, %lu}", (unsigned long)range.location, (unsigned long)range.length];
}

NSRange NSRangeFromString(NSString *string)
{
    NSRange range = NSMakeRange(NSNotFound, 0);
    if (string == nil) {
        return range;
    }
    const char *utf8 = [string UTF8String];
    if (utf8 == NULL) {
        return range;
    }
    char *end = NULL;
    unsigned long location = strtoul(utf8, &end, 10);
    if (end == utf8) {
        return range;
    }
    while (*end == ' ' || *end == ',' || *end == '{' || *end == '\t') {
        end++;
    }
    char *secondEnd = NULL;
    unsigned long length = strtoul(end, &secondEnd, 10);
    if (secondEnd == end) {
        length = 0;
    }
    range.location = (NSUInteger)location;
    range.length = (NSUInteger)length;
    return range;
}
