/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>

/*
 * A number is a tagged pointer, a CFNumber or a CFBoolean. CoreFoundation says what is in it,
 * and how two numbers compare; the methods here do the same for an object of a subclass, which
 * says what it holds with -objCType and -getValue:.
 */

static NSNumber *CreateInteger(CFNumberType type, int64_t value)
{
    NSNumber *const tagged = (NSNumber *)_CFTaggedNumberCreate(type, value);

    /* The low bytes of `value` are the number in each shorter type. */
    return tagged != nil ? tagged : (NSNumber *)CFNumberCreate(kCFAllocatorDefault, type, &value);
}

/* CFNumber has no unsigned types: a value has the next longer signed one, up to 128 bits. */
static NSNumber *CreateUnsigned(uint64_t value)
{
    _CFNumberContents const contents = {.type = kCFNumberSInt128Type, .integer = value};

    if (value <= INT64_MAX)
        return CreateInteger(kCFNumberSInt64Type, (int64_t)value);
    return (NSNumber *)_CFNumberCreateWithContents(&contents);
}

static NSNumber *CreateReal(CFNumberType type, const void *value)
{
    return (NSNumber *)CFNumberCreate(kCFAllocatorDefault, type, value);
}

static NSNumber *CreateBool(BOOL value)
{
    return (NSNumber *)CFRetain(value ? kCFBooleanTrue : kCFBooleanFalse);
}

/* +alloc of NSNumber gives an object that `number` replaces. A subclass has storage of its own,
   which NSNumber cannot put a value into. */
static NSNumber *FinishInit(NSNumber *self, SEL selector, NSNumber *number)
{
    if (object_getClass(self) != [NSNumber class]) {
        [number release];
        _NSRaiseNotConcrete(self, selector);
    }
    [self release];
    return number;
}

static double RealFrom(NSNumber *self)
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    return _CFNumberContentsAreReal(&contents) ? contents.real : (double)contents.integer;
}

/* An integer loses its high bits, as in C. C does not define the conversion of a real that the
   type cannot hold: this one goes to the nearest limit on both architectures. */
static int64_t IntegerFrom(NSNumber *self, int64_t least, int64_t most)
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    if (!_CFNumberContentsAreReal(&contents))
        return (int64_t)contents.integer;
    if (isnan(contents.real))
        return 0;
    if (contents.real <= (double)least)
        return least;
    if (contents.real >= (double)most)
        return most;
    return (int64_t)contents.real;
}

/* A negative real wraps around as an integer does. */
static uint64_t UnsignedFrom(NSNumber *self)
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    if (_CFNumberContentsAreReal(&contents) && contents.real >= 0x1p63)
        return contents.real >= 0x1p64 ? UINT64_MAX : (uint64_t)contents.real;
    return (uint64_t)IntegerFrom(self, INT64_MIN, INT64_MAX);
}

@implementation NSNumber

- (instancetype)initWithBool:(BOOL)value
{
    return FinishInit(self, _cmd, CreateBool(value));
}

- (instancetype)initWithChar:(char)value
{
    return FinishInit(self, _cmd, CreateInteger(kCFNumberSInt8Type, value));
}

- (instancetype)initWithUnsignedChar:(unsigned char)value
{
    return FinishInit(self, _cmd, CreateInteger(kCFNumberSInt16Type, value));
}

- (instancetype)initWithShort:(short)value
{
    return FinishInit(self, _cmd, CreateInteger(kCFNumberSInt16Type, value));
}

- (instancetype)initWithUnsignedShort:(unsigned short)value
{
    return FinishInit(self, _cmd, CreateInteger(kCFNumberSInt32Type, value));
}

- (instancetype)initWithInt:(int)value
{
    return FinishInit(self, _cmd, CreateInteger(kCFNumberSInt32Type, value));
}

- (instancetype)initWithUnsignedInt:(unsigned int)value
{
    return FinishInit(self, _cmd, CreateInteger(kCFNumberSInt64Type, value));
}

- (instancetype)initWithLong:(long)value
{
    return FinishInit(self, _cmd, CreateInteger(kCFNumberSInt64Type, value));
}

- (instancetype)initWithUnsignedLong:(unsigned long)value
{
    return FinishInit(self, _cmd, CreateUnsigned(value));
}

- (instancetype)initWithLongLong:(long long)value
{
    return FinishInit(self, _cmd, CreateInteger(kCFNumberSInt64Type, value));
}

- (instancetype)initWithUnsignedLongLong:(unsigned long long)value
{
    return FinishInit(self, _cmd, CreateUnsigned(value));
}

- (instancetype)initWithFloat:(float)value
{
    return FinishInit(self, _cmd, CreateReal(kCFNumberFloat32Type, &value));
}

- (instancetype)initWithDouble:(double)value
{
    return FinishInit(self, _cmd, CreateReal(kCFNumberFloat64Type, &value));
}

- (instancetype)initWithInteger:(NSInteger)value
{
    return FinishInit(self, _cmd, CreateInteger(kCFNumberSInt64Type, value));
}

- (instancetype)initWithUnsignedInteger:(NSUInteger)value
{
    return FinishInit(self, _cmd, CreateUnsigned(value));
}

/* A subclass that has an initializer of its own gets the value there. */
#define MAKE(initializer, number)                                                                  \
    [(self == [NSNumber class] ? (number) : [[self alloc] initializer]) autorelease]

+ (NSNumber *)numberWithBool:(BOOL)value
{
    return MAKE(initWithBool : value, CreateBool(value));
}

+ (NSNumber *)numberWithChar:(char)value
{
    return MAKE(initWithChar : value, CreateInteger(kCFNumberSInt8Type, value));
}

+ (NSNumber *)numberWithUnsignedChar:(unsigned char)value
{
    return MAKE(initWithUnsignedChar : value, CreateInteger(kCFNumberSInt16Type, value));
}

+ (NSNumber *)numberWithShort:(short)value
{
    return MAKE(initWithShort : value, CreateInteger(kCFNumberSInt16Type, value));
}

+ (NSNumber *)numberWithUnsignedShort:(unsigned short)value
{
    return MAKE(initWithUnsignedShort : value, CreateInteger(kCFNumberSInt32Type, value));
}

+ (NSNumber *)numberWithInt:(int)value
{
    return MAKE(initWithInt : value, CreateInteger(kCFNumberSInt32Type, value));
}

+ (NSNumber *)numberWithUnsignedInt:(unsigned int)value
{
    return MAKE(initWithUnsignedInt : value, CreateInteger(kCFNumberSInt64Type, value));
}

+ (NSNumber *)numberWithLong:(long)value
{
    return MAKE(initWithLong : value, CreateInteger(kCFNumberSInt64Type, value));
}

+ (NSNumber *)numberWithUnsignedLong:(unsigned long)value
{
    return MAKE(initWithUnsignedLong : value, CreateUnsigned(value));
}

+ (NSNumber *)numberWithLongLong:(long long)value
{
    return MAKE(initWithLongLong : value, CreateInteger(kCFNumberSInt64Type, value));
}

+ (NSNumber *)numberWithUnsignedLongLong:(unsigned long long)value
{
    return MAKE(initWithUnsignedLongLong : value, CreateUnsigned(value));
}

+ (NSNumber *)numberWithFloat:(float)value
{
    return MAKE(initWithFloat : value, CreateReal(kCFNumberFloat32Type, &value));
}

+ (NSNumber *)numberWithDouble:(double)value
{
    return MAKE(initWithDouble : value, CreateReal(kCFNumberFloat64Type, &value));
}

+ (NSNumber *)numberWithInteger:(NSInteger)value
{
    return MAKE(initWithInteger : value, CreateInteger(kCFNumberSInt64Type, value));
}

+ (NSNumber *)numberWithUnsignedInteger:(NSUInteger)value
{
    return MAKE(initWithUnsignedInteger : value, CreateUnsigned(value));
}

- (char)charValue
{
    return (char)IntegerFrom(self, INT_MIN, INT_MAX);
}

- (unsigned char)unsignedCharValue
{
    return (unsigned char)UnsignedFrom(self);
}

- (short)shortValue
{
    return (short)IntegerFrom(self, INT_MIN, INT_MAX);
}

- (unsigned short)unsignedShortValue
{
    return (unsigned short)UnsignedFrom(self);
}

- (int)intValue
{
    return (int)IntegerFrom(self, INT_MIN, INT_MAX);
}

- (unsigned int)unsignedIntValue
{
    return (unsigned int)UnsignedFrom(self);
}

- (long)longValue
{
    return (long)IntegerFrom(self, INT64_MIN, INT64_MAX);
}

- (unsigned long)unsignedLongValue
{
    return (unsigned long)UnsignedFrom(self);
}

- (long long)longLongValue
{
    return (long long)IntegerFrom(self, INT64_MIN, INT64_MAX);
}

- (unsigned long long)unsignedLongLongValue
{
    return (unsigned long long)UnsignedFrom(self);
}

- (float)floatValue
{
    return (float)RealFrom(self);
}

- (double)doubleValue
{
    return RealFrom(self);
}

- (NSInteger)integerValue
{
    return (NSInteger)IntegerFrom(self, INT64_MIN, INT64_MAX);
}

- (NSUInteger)unsignedIntegerValue
{
    return (NSUInteger)UnsignedFrom(self);
}

- (BOOL)boolValue
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    return _CFNumberContentsAreReal(&contents) ? contents.real != 0 : contents.integer != 0;
}

- (NSString *)stringValue
{
    return [self descriptionWithLocale:nil];
}

- (NSString *)description
{
    return [self descriptionWithLocale:nil];
}

- (NSString *)descriptionWithLocale:(nullable id)locale
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    return (NSString *)CFAutorelease(_CFNumberContentsCopyText(&contents, (CFDictionaryRef)locale));
}

- (NSComparisonResult)compare:(NSNumber *)otherNumber
{
    _CFNumberContents mine, theirs;

    if (otherNumber == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: nil argument",
                 object_getClassName(self), sel_getName(_cmd));
    _CFNumberGetContents(self, &mine);
    _CFNumberGetContents(otherNumber, &theirs);
    return (NSComparisonResult)_CFNumberContentsCompare(&mine, &theirs);
}

- (BOOL)isEqualToNumber:(NSNumber *)number
{
    return number == self || (number != nil && [self compare:number] == NSOrderedSame);
}

- (BOOL)isEqual:(nullable id)object
{
    return object == self || ([object isKindOfClass:[NSNumber class]] &&
                              [self compare:(NSNumber *)object] == NSOrderedSame);
}

- (NSUInteger)hash
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    return _CFNumberContentsHash(&contents);
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

#pragma mark What CFNumber.c asks

- (CFTypeID)_cfTypeID
{
    return CFNumberGetTypeID();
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

- (CFComparisonResult)_reverseCompare:(NSNumber *)otherNumber
{
    return (CFComparisonResult) - [self compare:otherNumber];
}

@end
