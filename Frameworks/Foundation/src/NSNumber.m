/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static BOOL TaggedRange(long long value)
{
    return value >= -((long long)1 << 39) && value <= (((long long)1 << 39) - 1);
}

static NSNumber *NumberFromSInt64(long long value, CFNumberType type)
{
    if (TaggedRange(value)) {
        NSNumber *tagged = (NSNumber *)_CFTaggedNumberCreate((int64_t)value);
        if (tagged != nil) {
            return [tagged retain];
        }
    }
    return (NSNumber *)CFNumberCreate(kCFAllocatorDefault, type, &value);
}

static NSNumber *NumberFromDouble(double value, CFNumberType type)
{
    return (NSNumber *)CFNumberCreate(kCFAllocatorDefault, type, &value);
}

static long long NumberToSInt64(NSNumber *number)
{
    const char *type = [number objCType];
    switch (type[0]) {
    case 'c': {
        char value = 0;
        [number getValue:&value];
        return value;
    }
    case 'C': {
        unsigned char value = 0;
        [number getValue:&value];
        return value;
    }
    case 's': {
        short value = 0;
        [number getValue:&value];
        return value;
    }
    case 'S': {
        unsigned short value = 0;
        [number getValue:&value];
        return value;
    }
    case 'i': {
        int value = 0;
        [number getValue:&value];
        return value;
    }
    case 'I': {
        unsigned int value = 0;
        [number getValue:&value];
        return value;
    }
    case 'l': {
        long value = 0;
        [number getValue:&value];
        return value;
    }
    case 'L': {
        unsigned long value = 0;
        [number getValue:&value];
        return (long long)value;
    }
    case 'f': {
        float value = 0;
        [number getValue:&value];
        return (long long)value;
    }
    case 'd': {
        double value = 0;
        [number getValue:&value];
        return (long long)value;
    }
    case 'B': {
        bool value = false;
        [number getValue:&value];
        return value ? 1 : 0;
    }
    case 'q':
    case 'Q': {
        long long value = 0;
        [number getValue:&value];
        return value;
    }
    default: {
        long long value = 0;
        [number getValue:&value];
        return value;
    }
    }
}

static double NumberToDouble(NSNumber *number)
{
    const char *type = [number objCType];
    if (type[0] == 'd') {
        double value = 0;
        [number getValue:&value];
        return value;
    }
    if (type[0] == 'f') {
        float value = 0;
        [number getValue:&value];
        return value;
    }
    return (double)NumberToSInt64(number);
}

static BOOL NumberIsFloating(NSNumber *number)
{
    const char *type = [number objCType];
    return type[0] == 'f' || type[0] == 'd';
}

@implementation NSNumber

- (instancetype)initWithBool:(BOOL)value
{
    [self release];
    return (NSNumber *)CFRetain(value ? kCFBooleanTrue : kCFBooleanFalse);
}

- (instancetype)initWithChar:(char)value
{
    [self release];
    long long extended = value;
    if (TaggedRange(extended)) {
        NSNumber *tagged = (NSNumber *)_CFTaggedNumberCreate((int64_t)extended);
        if (tagged != nil) {
            return [tagged retain];
        }
    }
    return (NSNumber *)CFNumberCreate(kCFAllocatorDefault, kCFNumberCharType, &value);
}

- (instancetype)initWithUnsignedChar:(unsigned char)value
{
    [self release];
    return (NSNumber *)CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt16Type, &value);
}

- (instancetype)initWithShort:(short)value
{
    [self release];
    return NumberFromSInt64((long long)value, kCFNumberShortType);
}

- (instancetype)initWithUnsignedShort:(unsigned short)value
{
    [self release];
    unsigned long long extended = value;
    if (TaggedRange((long long)extended)) {
        NSNumber *tagged = (NSNumber *)_CFTaggedNumberCreate((int64_t)extended);
        if (tagged != nil) {
            return [tagged retain];
        }
    }
    return (NSNumber *)CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value);
}

- (instancetype)initWithInt:(int)value
{
    [self release];
    return NumberFromSInt64((long long)value, kCFNumberIntType);
}

- (instancetype)initWithUnsignedInt:(unsigned int)value
{
    [self release];
    unsigned long long extended = value;
    if (TaggedRange((long long)extended)) {
        NSNumber *tagged = (NSNumber *)_CFTaggedNumberCreate((int64_t)extended);
        if (tagged != nil) {
            return [tagged retain];
        }
    }
    return (NSNumber *)CFNumberCreate(kCFAllocatorDefault, kCFNumberLongLongType, &extended);
}

- (instancetype)initWithLong:(long)value
{
    [self release];
    return NumberFromSInt64((long long)value, kCFNumberLongType);
}

- (instancetype)initWithUnsignedLong:(unsigned long)value
{
    [self release];
    unsigned long long extended = value;
    if (TaggedRange((long long)extended)) {
        NSNumber *tagged = (NSNumber *)_CFTaggedNumberCreate((int64_t)extended);
        if (tagged != nil) {
            return [tagged retain];
        }
    }
    return (NSNumber *)CFNumberCreate(kCFAllocatorDefault, kCFNumberLongType, &value);
}

- (instancetype)initWithLongLong:(long long)value
{
    [self release];
    return NumberFromSInt64(value, kCFNumberLongLongType);
}

- (instancetype)initWithUnsignedLongLong:(unsigned long long)value
{
    [self release];
    if (value <= (unsigned long long)LLONG_MAX && TaggedRange((long long)value)) {
        NSNumber *tagged = (NSNumber *)_CFTaggedNumberCreate((int64_t)value);
        if (tagged != nil) {
            return [tagged retain];
        }
    }
    return (NSNumber *)CFNumberCreate(kCFAllocatorDefault, kCFNumberLongLongType, &value);
}

- (instancetype)initWithFloat:(float)value
{
    [self release];
    return NumberFromDouble((double)value, kCFNumberFloatType);
}

- (instancetype)initWithDouble:(double)value
{
    [self release];
    return NumberFromDouble(value, kCFNumberDoubleType);
}

- (instancetype)initWithInteger:(NSInteger)value
{
    [self release];
    return NumberFromSInt64((long long)value, kCFNumberLongLongType);
}

- (instancetype)initWithUnsignedInteger:(NSUInteger)value
{
    [self release];
    return [self initWithUnsignedLongLong:(unsigned long long)value];
}

+ (NSNumber *)numberWithBool:(BOOL)value
{
    return [[[self alloc] initWithBool:value] autorelease];
}

+ (NSNumber *)numberWithChar:(char)value
{
    return [[[self alloc] initWithChar:value] autorelease];
}

+ (NSNumber *)numberWithUnsignedChar:(unsigned char)value
{
    return [[[self alloc] initWithUnsignedChar:value] autorelease];
}

+ (NSNumber *)numberWithShort:(short)value
{
    return [[[self alloc] initWithShort:value] autorelease];
}

+ (NSNumber *)numberWithUnsignedShort:(unsigned short)value
{
    return [[[self alloc] initWithUnsignedShort:value] autorelease];
}

+ (NSNumber *)numberWithInt:(int)value
{
    return [[[self alloc] initWithInt:value] autorelease];
}

+ (NSNumber *)numberWithUnsignedInt:(unsigned int)value
{
    return [[[self alloc] initWithUnsignedInt:value] autorelease];
}

+ (NSNumber *)numberWithLong:(long)value
{
    return [[[self alloc] initWithLong:value] autorelease];
}

+ (NSNumber *)numberWithUnsignedLong:(unsigned long)value
{
    return [[[self alloc] initWithUnsignedLong:value] autorelease];
}

+ (NSNumber *)numberWithLongLong:(long long)value
{
    return [[[self alloc] initWithLongLong:value] autorelease];
}

+ (NSNumber *)numberWithUnsignedLongLong:(unsigned long long)value
{
    return [[[self alloc] initWithUnsignedLongLong:value] autorelease];
}

+ (NSNumber *)numberWithFloat:(float)value
{
    return [[[self alloc] initWithFloat:value] autorelease];
}

+ (NSNumber *)numberWithDouble:(double)value
{
    return [[[self alloc] initWithDouble:value] autorelease];
}

+ (NSNumber *)numberWithInteger:(NSInteger)value
{
    return [[[self alloc] initWithInteger:value] autorelease];
}

+ (NSNumber *)numberWithUnsignedInteger:(NSUInteger)value
{
    return [[[self alloc] initWithUnsignedInteger:value] autorelease];
}

- (const char *)objCType
{
    [NSException raise:NSInvalidArgumentException
                format:@"*** -[%s objCType]: method only defined for abstract class",
                       object_getClassName(self)];
    return NULL;
}

- (void)getValue:(void *)value
{
    (void)value;
    [NSException raise:NSInvalidArgumentException
                format:@"*** -[%s getValue:]: method only defined for abstract class",
                       object_getClassName(self)];
}

- (char)charValue
{
    return (char)NumberToSInt64(self);
}

- (unsigned char)unsignedCharValue
{
    return (unsigned char)NumberToSInt64(self);
}

- (short)shortValue
{
    return (short)NumberToSInt64(self);
}

- (unsigned short)unsignedShortValue
{
    return (unsigned short)NumberToSInt64(self);
}

- (int)intValue
{
    return (int)NumberToSInt64(self);
}

- (unsigned int)unsignedIntValue
{
    return (unsigned int)NumberToSInt64(self);
}

- (long)longValue
{
    return (long)NumberToSInt64(self);
}

- (unsigned long)unsignedLongValue
{
    return (unsigned long)NumberToSInt64(self);
}

- (long long)longLongValue
{
    return NumberToSInt64(self);
}

- (unsigned long long)unsignedLongLongValue
{
    return (unsigned long long)NumberToSInt64(self);
}

- (float)floatValue
{
    return (float)NumberToDouble(self);
}

- (double)doubleValue
{
    return NumberToDouble(self);
}

- (BOOL)boolValue
{
    if (NumberIsFloating(self)) {
        return NumberToDouble(self) != 0.0;
    }
    return NumberToSInt64(self) != 0;
}

- (NSInteger)integerValue
{
    return (NSInteger)NumberToSInt64(self);
}

- (NSUInteger)unsignedIntegerValue
{
    return (NSUInteger)NumberToSInt64(self);
}

- (NSString *)stringValue
{
    return [self description];
}

- (NSComparisonResult)compare:(NSNumber *)otherNumber
{
    if (otherNumber == nil) {
        [NSException raise:NSInvalidArgumentException
                    format:@"*** -[%s compare:]: nil argument", object_getClassName(self)];
    }
    if (NumberIsFloating(self) || NumberIsFloating(otherNumber)) {
        double first = NumberToDouble(self);
        double second = NumberToDouble(otherNumber);
        if (isnan(first) || isnan(second)) {
            return NSOrderedAscending;
        }
        if (first < second) {
            return NSOrderedAscending;
        }
        if (first > second) {
            return NSOrderedDescending;
        }
        return NSOrderedSame;
    }
    long long first = NumberToSInt64(self);
    long long second = NumberToSInt64(otherNumber);
    if (first < second) {
        return NSOrderedAscending;
    }
    if (first > second) {
        return NSOrderedDescending;
    }
    return NSOrderedSame;
}

- (BOOL)isEqualToNumber:(NSNumber *)number
{
    if (number == self) {
        return YES;
    }
    if (number == nil) {
        return NO;
    }
    if (NumberIsFloating(self) || NumberIsFloating(number)) {
        return NumberToDouble(self) == NumberToDouble(number);
    }
    if ([self unsignedLongLongValue] > (unsigned long long)LLONG_MAX ||
        [number unsignedLongLongValue] > (unsigned long long)LLONG_MAX) {
        if (self.objCType[0] == 'Q' || number.objCType[0] == 'Q') {
            return [self unsignedLongLongValue] == [number unsignedLongLongValue];
        }
    }
    return NumberToSInt64(self) == NumberToSInt64(number);
}

- (NSUInteger)hash
{
    CFNumberRef number;
    if (NumberIsFloating(self)) {
        double value = NumberToDouble(self);
        number = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &value);
    }
    else {
        long long value = NumberToSInt64(self);
        number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &value);
    }
    CFHashCode hash = _CFNonObjCHash(number);
    CFRelease(number);
    return (NSUInteger)hash;
}

- (BOOL)isEqual:(nullable id)object
{
    if (object == self) {
        return YES;
    }
    if (object == nil || ![object isKindOfClass:[NSNumber class]]) {
        return NO;
    }
    return [self isEqualToNumber:(NSNumber *)object];
}

- (NSString *)description
{
    char buffer[64];
    if (NumberIsFloating(self)) {
        snprintf(buffer, sizeof(buffer), "%.15g", NumberToDouble(self));
    }
    else {
        snprintf(buffer, sizeof(buffer), "%lld", NumberToSInt64(self));
    }
    return [NSString stringWithUTF8String:buffer];
}

- (NSString *)descriptionWithLocale:(nullable id)locale
{
    (void)locale;
    return [self description];
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

@implementation NSConstantIntegerNumber

- (const char *)objCType
{
    return _encoding;
}

- (void)getValue:(void *)value
{
    switch (_encoding[0]) {
    case 'c':
        *(char *)value = (char)_value;
        break;
    case 'C':
        *(unsigned char *)value = (unsigned char)_value;
        break;
    case 's':
        *(short *)value = (short)_value;
        break;
    case 'S':
        *(unsigned short *)value = (unsigned short)_value;
        break;
    case 'i':
        *(int *)value = (int)_value;
        break;
    case 'I':
        *(unsigned int *)value = (unsigned int)_value;
        break;
    case 'l':
        *(long *)value = (long)_value;
        break;
    case 'L':
        *(unsigned long *)value = (unsigned long)_value;
        break;
    case 'q':
        *(long long *)value = _value;
        break;
    case 'Q':
        *(unsigned long long *)value = (unsigned long long)_value;
        break;
    case 'B':
        *(bool *)value = _value != 0;
        break;
    default:
        *(long long *)value = _value;
        break;
    }
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

@implementation NSConstantFloatNumber

- (const char *)objCType
{
    return "f";
}

- (void)getValue:(void *)value
{
    *(float *)value = _value;
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

@implementation NSConstantDoubleNumber

- (const char *)objCType
{
    return "d";
}

- (void)getValue:(void *)value
{
    *(double *)value = _value;
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end
