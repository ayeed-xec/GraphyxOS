/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "Decimal.h"
#include "FoundationPrivate.h"

#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

typedef struct decimal_value Decimal;
typedef enum decimal_error Operation(Decimal *, const Decimal *, const Decimal *);

NSExceptionName const NSDecimalNumberExactnessException = @"NSDecimalNumberExactnessException";
NSExceptionName const NSDecimalNumberOverflowException = @"NSDecimalNumberOverflowException";
NSExceptionName const NSDecimalNumberUnderflowException = @"NSDecimalNumberUnderflowException";
NSExceptionName const NSDecimalNumberDivideByZeroException =
    @"NSDecimalNumberDivideByZeroException";

@protocol KeyedLocale
- (nullable id)objectForKey:(id)key;
@end

__attribute__((visibility("hidden")))
@interface NSDecimalNumberPlaceholder : NSDecimalNumber
@end

#define SIGNED_TYPES(apply)                                                                        \
    apply(Char, char) apply(Short, short) apply(Int, int) apply(Long, long)                        \
        apply(LongLong, long long) apply(Integer, NSInteger)

#define UNSIGNED_TYPES(apply)                                                                      \
    apply(UnsignedChar, unsigned char) apply(UnsignedShort, unsigned short)                        \
        apply(UnsignedInt, unsigned int) apply(UnsignedLong, unsigned long)                        \
            apply(UnsignedLongLong, unsigned long long) apply(UnsignedInteger, NSUInteger)

enum { ZERO, ONE, LEAST, MOST, NOT_A_NUMBER, CONSTANTS };
enum { OBJECT_SIZE = 32, ROOM = 64 };

struct object {
    _Alignas(16) unsigned char bytes[OBJECT_SIZE];
};

struct rounding {
    short scale;
    NSRoundingMode mode;
};

static struct object constants[CONSTANTS], placeholder, standardHandler;
static pthread_once_t constantsOnce = PTHREAD_ONCE_INIT;
static pthread_once_t behaviorOnce = PTHREAD_ONCE_INIT;
static pthread_key_t behaviorKey;
static BOOL hasBehaviorKey;

#pragma mark Values

static NSDecimal Public(Decimal value)
{
    NSDecimal result;

    memcpy(&result, &value, sizeof(result));
    return result;
}

static Decimal Private(NSDecimal decimal)
{
    Decimal result;

    memcpy(&result, &decimal, sizeof(result));
    return result;
}

static Decimal ValueOf(NSNumber *_Nullable number)
{
    return number != nil ? Private([number decimalValue]) : (Decimal){0};
}

static NSString *SeparatorFor(id _Nullable locale)
{
    NSString *separator = nil;

    if (locale != nil && !_NSGetDecimalSeparator(locale, (CFTypeRef *)&separator)) {
        separator = [(id<KeyedLocale>)locale objectForKey:(id)kCFLocaleDecimalSeparator];
        if (separator == nil)
            separator = [(id<KeyedLocale>)locale objectForKey:@"NSDecimalSeparator"];
    }
    return [separator length] != 0 ? separator : @".";
}

static Decimal Parse(NSString *_Nullable string, id _Nullable locale)
{
    UniChar room[ROOM];
    UniChar *units = room;
    NSString *const separator = SeparatorFor(locale);
    NSUInteger const length = [string length], separator_length = [separator length];
    NSUInteger first = 0;
    Decimal value;

    if (string == nil)
        NSLog(@"NSScanner: nil string argument");
    if (length > ROOM || separator_length > ROOM - length)
        units = length < PTRDIFF_MAX / 4 && separator_length < PTRDIFF_MAX / 4
                    ? calloc(length + separator_length, sizeof(*units))
                    : NULL;
    if (units == NULL)
        _NSRaise(NSMallocException, @"*** Out of memory for a text of %lu characters",
                 (unsigned long)length);
    @try {
        [string getCharacters:units range:NSMakeRange(0, length)];
        [separator getCharacters:units + length range:NSMakeRange(0, separator_length)];
        while (first < length &&
               CFCharacterSetIsCharacterMember(
                   CFCharacterSetGetPredefined(kCFCharacterSetWhitespaceAndNewline), units[first]))
            first++;
        value = decimal_from_text(units + first, length - first, units + length, separator_length);
    }
    @finally {
        if (units != room)
            free(units);
    }
    return value;
}

static Decimal FromReal(double value, int digits)
{
    char text[48];
    const char *next = text;
    uint64_t mantissa = 0;

    if (value == -INFINITY)
        value = 0;
    if (!isfinite(value))
        return (Decimal){.negative = 1};
    snprintf(text, sizeof(text), "%.*e", digits - 1, fabs(value));
    for (; *next != 'e'; next++) {
        if (*next >= '0' && *next <= '9')
            mantissa = mantissa * 10 + (uint64_t)(*next - '0');
    }
    return decimal_from_digits(mantissa, atoi(next + 1) - (digits - 1), value < 0);
}

static int SignedFrom(double value)
{
    if (isnan(value))
        return 0;
    return value <= INT_MIN ? INT_MIN : value >= INT_MAX ? INT_MAX : (int)value;
}

static unsigned UnsignedFrom(double value)
{
    if (!(value > 0))
        return 0;
    return value >= UINT_MAX ? UINT_MAX : (unsigned)value;
}

#pragma mark Behaviors

static void MakeBehaviorKey(void)
{
    hasBehaviorKey = pthread_key_create(&behaviorKey, (void (*)(void *))CFRelease) == 0;
}

static struct rounding RoundingOf(id<NSDecimalNumberBehaviors> _Nullable behavior)
{
    struct rounding rounding = {0, NSRoundPlain};

    if (behavior != nil) {
        rounding.scale = [behavior scale];
        rounding.mode = [behavior roundingMode];
    }
    return rounding;
}

#pragma mark Numbers

static void MakeConstants(void);

static NSDecimalNumber *Constant(unsigned which)
{
    pthread_once(&constantsOnce, MakeConstants);
    return (NSDecimalNumber *)(void *)&constants[which];
}

@implementation NSDecimalNumber

static void MakeConstants(void)
{
    static Decimal const values[CONSTANTS] = {
        [ZERO] = {0},
        [ONE] = {.length = 1, .mantissa = {1}},
        [LEAST] = {.exponent = 127,
                   .length = 8,
                   .negative = 1,
                   .compact = 1,
                   .mantissa = {65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535}},
        [MOST] = {.exponent = 127,
                  .length = 8,
                  .compact = 1,
                  .mantissa = {65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535}},
        [NOT_A_NUMBER] = {.negative = 1},
    };

    for (unsigned i = 0; i < CONSTANTS; i++) {
        NSDecimalNumber *const number =
            objc_constructInstance([NSDecimalNumber class], &constants[i]);

        number->_decimal = Public(values[i]);
    }
    objc_constructInstance([NSDecimalNumberPlaceholder class], &placeholder);
}

static NSDecimalNumber *Create(Decimal value)
{
    NSDecimalNumber *const number =
        _NSCreateInstance([NSDecimalNumber class], @selector(allocWithZone:));

    decimal_compact(&value);
    number->_decimal = Public(value);
    return number;
}

static NSDecimalNumber *CreateFromText(NSString *_Nullable string, id _Nullable locale)
{
    Decimal const value = Parse(string, locale);

    return decimal_is_nan(&value) ? [Constant(NOT_A_NUMBER) retain] : Create(value);
}

static NSDecimalNumber *CreateSigned(long long value)
{
    unsigned long long const size =
        value < 0 ? -(unsigned long long)value : (unsigned long long)value;

    return Create(decimal_from_integer(size, 0, value < 0));
}

static NSDecimalNumber *CreateUnsigned(unsigned long long value)
{
    return Create(decimal_from_integer(value, 0, false));
}

static NSDecimalNumber *Finish(SEL selector, Decimal value, enum decimal_error error,
                               NSDecimalNumber *left, NSDecimalNumber *_Nullable right,
                               id<NSDecimalNumberBehaviors> _Nullable behavior,
                               struct rounding rounding)
{
    if (error != DECIMAL_OK && behavior != nil) {
        NSDecimalNumber *const answer =
            [behavior exceptionDuringOperation:selector
                                         error:(NSCalculationError)error
                                   leftOperand:left
                                  rightOperand:(NSDecimalNumber *_Nonnull)right];

        if (answer != nil)
            value = ValueOf(answer);
    }
    decimal_round(&value, &value, rounding.scale, (enum decimal_rounding)rounding.mode);
    return [Create(value) autorelease];
}

static NSDecimalNumber *Calculate(SEL selector, Operation *operation, NSDecimalNumber *left,
                                  NSDecimalNumber *right,
                                  id<NSDecimalNumberBehaviors> _Nullable behavior)
{
    struct rounding const rounding = RoundingOf(behavior);
    Decimal const first = ValueOf(left), second = ValueOf(right);
    Decimal result;
    enum decimal_error const error = operation(&result, &first, &second);

    return Finish(selector, result, error, left, right, behavior, rounding);
}

#pragma mark Making numbers

+ (id)allocWithZone:(nullable NSZone *)zone
{
    (void)zone;
    if (self != [NSDecimalNumber class])
        return _NSCreateInstance(self, _cmd);
    pthread_once(&constantsOnce, MakeConstants);
    return (id)(void *)&placeholder;
}

- (instancetype)initWithMantissa:(unsigned long long)mantissa
                        exponent:(short)exponent
                      isNegative:(BOOL)flag
{
    (void)mantissa, (void)exponent, (void)flag;
    _NSRaise(NSInvalidArgumentException,
             @"Did you forget to nest alloc and initWithMantissa:exponent:isNegative ?");
}

- (instancetype)initWithDecimal:(NSDecimal)dcm
{
    (void)dcm;
    _NSRaise(NSInvalidArgumentException, @"Did you forget to nest alloc and initWithDecimal: ?");
}

- (instancetype)initWithString:(nullable NSString *)numberValue
{
    (void)numberValue;
    _NSRaise(NSInvalidArgumentException, @"Did you forget to nest alloc and initWithString: ?");
}

- (instancetype)initWithString:(nullable NSString *)numberValue locale:(nullable id)locale
{
    (void)numberValue, (void)locale;
    _NSRaise(NSInvalidArgumentException,
             @"Did you forget to nest alloc and initWithString:locale: ?");
}

+ (NSDecimalNumber *)decimalNumberWithMantissa:(unsigned long long)mantissa
                                      exponent:(short)exponent
                                    isNegative:(BOOL)flag
{
    return [Create(decimal_from_integer(mantissa, exponent, flag)) autorelease];
}

+ (NSDecimalNumber *)decimalNumberWithDecimal:(NSDecimal)dcm
{
    return [Create(Private(dcm)) autorelease];
}

+ (NSDecimalNumber *)decimalNumberWithString:(nullable NSString *)numberValue
{
    return [CreateFromText(numberValue, nil) autorelease];
}

+ (NSDecimalNumber *)decimalNumberWithString:(nullable NSString *)numberValue
                                      locale:(nullable id)locale
{
    return [CreateFromText(numberValue, locale) autorelease];
}

#define MAKE_SIGNED(name, type)                                                                    \
    +(NSNumber *)numberWith##name : (type)value                                                    \
    {                                                                                              \
        return [CreateSigned(value) autorelease];                                                  \
    }
#define MAKE_UNSIGNED(name, type)                                                                  \
    +(NSNumber *)numberWith##name : (type)value                                                    \
    {                                                                                              \
        return [CreateUnsigned(value) autorelease];                                                \
    }

SIGNED_TYPES(MAKE_SIGNED)
UNSIGNED_TYPES(MAKE_UNSIGNED)

+ (NSNumber *)numberWithBool:(BOOL)value
{
    return [CreateUnsigned(value != 0) autorelease];
}

+ (NSNumber *)numberWithFloat:(float)value
{
    return [Create(decimal_from_double(value)) autorelease];
}

+ (NSNumber *)numberWithDouble:(double)value
{
    return [Create(decimal_from_double(value)) autorelease];
}

+ (NSDecimalNumber *)zero
{
    return Constant(ZERO);
}

+ (NSDecimalNumber *)one
{
    return Constant(ONE);
}

+ (NSDecimalNumber *)minimumDecimalNumber
{
    return Constant(LEAST);
}

+ (NSDecimalNumber *)maximumDecimalNumber
{
    return Constant(MOST);
}

+ (NSDecimalNumber *)notANumber
{
    return Constant(NOT_A_NUMBER);
}

#pragma mark Calculating

+ (id<NSDecimalNumberBehaviors>)defaultBehavior
{
    id behavior = nil;

    pthread_once(&behaviorOnce, MakeBehaviorKey);
    if (hasBehaviorKey)
        behavior = (id)pthread_getspecific(behaviorKey);
    return behavior != nil ? [[behavior retain] autorelease]
                           : [NSDecimalNumberHandler defaultDecimalNumberHandler];
}

+ (void)setDefaultBehavior:(id<NSDecimalNumberBehaviors>)behavior
{
    id old;

    if (behavior == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[__NSDictionaryM setObject:forKey:]: object cannot be nil (key: "
                 @"NSDecimalNumberBehaviors)");
    pthread_once(&behaviorOnce, MakeBehaviorKey);
    if (!hasBehaviorKey)
        _NSRaise(NSMallocException, @"*** Out of memory for the behavior of a thread");
    old = (id)pthread_getspecific(behaviorKey);
    [(id)behavior retain];
    if (pthread_setspecific(behaviorKey, behavior) != 0) {
        [(id)behavior release];
        _NSRaise(NSMallocException, @"*** Out of memory for the behavior of a thread");
    }
    [old release];
}

- (NSDecimalNumber *)decimalNumberByAdding:(NSDecimalNumber *)decimalNumber
{
    return [self decimalNumberByAdding:decimalNumber
                          withBehavior:[NSDecimalNumber defaultBehavior]];
}

- (NSDecimalNumber *)decimalNumberByAdding:(NSDecimalNumber *)decimalNumber
                              withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior
{
    return Calculate(_cmd, decimal_add, self, decimalNumber, behavior);
}

- (NSDecimalNumber *)decimalNumberBySubtracting:(NSDecimalNumber *)decimalNumber
{
    return [self decimalNumberBySubtracting:decimalNumber
                               withBehavior:[NSDecimalNumber defaultBehavior]];
}

- (NSDecimalNumber *)decimalNumberBySubtracting:(NSDecimalNumber *)decimalNumber
                                   withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior
{
    return Calculate(_cmd, decimal_subtract, self, decimalNumber, behavior);
}

- (NSDecimalNumber *)decimalNumberByMultiplyingBy:(NSDecimalNumber *)decimalNumber
{
    return [self decimalNumberByMultiplyingBy:decimalNumber
                                 withBehavior:[NSDecimalNumber defaultBehavior]];
}

- (NSDecimalNumber *)decimalNumberByMultiplyingBy:(NSDecimalNumber *)decimalNumber
                                     withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior
{
    return Calculate(_cmd, decimal_multiply, self, decimalNumber, behavior);
}

- (NSDecimalNumber *)decimalNumberByDividingBy:(NSDecimalNumber *)decimalNumber
{
    return [self decimalNumberByDividingBy:decimalNumber
                              withBehavior:[NSDecimalNumber defaultBehavior]];
}

- (NSDecimalNumber *)decimalNumberByDividingBy:(NSDecimalNumber *)decimalNumber
                                  withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior
{
    return Calculate(_cmd, decimal_divide, self, decimalNumber, behavior);
}

- (NSDecimalNumber *)decimalNumberByRaisingToPower:(NSUInteger)power
{
    return [self decimalNumberByRaisingToPower:power
                                  withBehavior:[NSDecimalNumber defaultBehavior]];
}

- (NSDecimalNumber *)decimalNumberByRaisingToPower:(NSUInteger)power
                                      withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior
{
    struct rounding const rounding = RoundingOf(behavior);
    Decimal value = ValueOf(self);
    enum decimal_error const error = decimal_power(&value, &value, power);

    return Finish(_cmd, value, error, self, nil, behavior, rounding);
}

- (NSDecimalNumber *)decimalNumberByMultiplyingByPowerOf10:(short)power
{
    return [self decimalNumberByMultiplyingByPowerOf10:power
                                          withBehavior:[NSDecimalNumber defaultBehavior]];
}

- (NSDecimalNumber *)decimalNumberByMultiplyingByPowerOf10:(short)power
                                              withBehavior:
                                                  (nullable id<NSDecimalNumberBehaviors>)behavior
{
    struct rounding const rounding = RoundingOf(behavior);
    Decimal value = ValueOf(self);
    enum decimal_error const error = decimal_scale(&value, &value, power);

    return Finish(_cmd, value, error, self, nil, behavior, rounding);
}

- (NSDecimalNumber *)decimalNumberByRoundingAccordingToBehavior:
    (nullable id<NSDecimalNumberBehaviors>)behavior
{
    struct rounding rounding = {[behavior scale], NSRoundPlain};

    if (rounding.scale == NSDecimalNoScale)
        return [[self retain] autorelease];
    rounding.mode = [behavior roundingMode];
    return Finish(_cmd, ValueOf(self), DECIMAL_OK, self, nil, behavior, rounding);
}

#pragma mark Reading

- (NSDecimal)decimalValue
{
    return _decimal;
}

- (const char *)objCType
{
    return @encode(double);
}

- (void)getValue:(void *)value
{
    double const number = [self doubleValue];

    memcpy(value, &number, sizeof(number));
}

- (double)doubleValue
{
    return decimal_to_double((const Decimal *)&_decimal);
}

- (float)floatValue
{
    return (float)[self doubleValue];
}

- (BOOL)boolValue
{
    return [self doubleValue] != 0;
}

- (char)charValue
{
    return (char)SignedFrom([self doubleValue]);
}

- (short)shortValue
{
    return (short)SignedFrom([self doubleValue]);
}

- (int)intValue
{
    return SignedFrom([self doubleValue]);
}

- (unsigned char)unsignedCharValue
{
    return (unsigned char)SignedFrom([self doubleValue]);
}

- (unsigned short)unsignedShortValue
{
    return (unsigned short)SignedFrom([self doubleValue]);
}

- (unsigned int)unsignedIntValue
{
    return UnsignedFrom([self doubleValue]);
}

- (long long)longLongValue
{
    return decimal_to_int64((const Decimal *)&_decimal);
}

- (long)longValue
{
    return (long)[self longLongValue];
}

- (NSInteger)integerValue
{
    return (NSInteger)[self longLongValue];
}

- (unsigned long long)unsignedLongLongValue
{
    return decimal_to_uint64((const Decimal *)&_decimal);
}

- (unsigned long)unsignedLongValue
{
    return (unsigned long)[self unsignedLongLongValue];
}

- (NSUInteger)unsignedIntegerValue
{
    return (NSUInteger)[self unsignedLongLongValue];
}

- (NSString *)descriptionWithLocale:(nullable id)locale
{
    NSDecimal const value = [self decimalValue];

    return NSDecimalString(&value, locale);
}

#pragma mark Comparing

- (NSComparisonResult)compare:(NSNumber *)decimalNumber
{
    Decimal mine, theirs;

    if (decimalNumber == nil)
        return NSOrderedDescending;
    if (![decimalNumber isKindOfClass:[NSDecimalNumber class]])
        return [super compare:decimalNumber];
    mine = ValueOf(self);
    theirs = ValueOf(decimalNumber);
    return (NSComparisonResult)decimal_compare(&mine, &theirs);
}

- (NSUInteger)hash
{
    _CFNumberContents const contents = {.type = kCFNumberFloat64Type, .real = [self doubleValue]};

    return _CFNumberContentsHash(&contents);
}

#pragma mark What CFNumber.c asks

- (CFNumberType)_cfNumberType
{
    return kCFNumberDoubleType;
}

- (Boolean)_getValue:(void *)value forType:(CFNumberType)type
{
    union {
        char c;
        short s;
        int i;
        long long q;
        float f;
        double d;
    } number;
    size_t size;

    switch (type) {
    case kCFNumberSInt8Type:
    case kCFNumberCharType:
        number.c = [self charValue];
        size = sizeof(number.c);
        break;
    case kCFNumberSInt16Type:
    case kCFNumberShortType:
        number.s = [self shortValue];
        size = sizeof(number.s);
        break;
    case kCFNumberSInt32Type:
    case kCFNumberIntType:
        number.i = [self intValue];
        size = sizeof(number.i);
        break;
    case kCFNumberSInt64Type:
    case kCFNumberLongType:
    case kCFNumberLongLongType:
    case kCFNumberCFIndexType:
    case kCFNumberNSIntegerType:
        number.q = [self longLongValue];
        size = sizeof(number.q);
        break;
    case kCFNumberFloat32Type:
    case kCFNumberFloatType:
        number.f = [self floatValue];
        size = sizeof(number.f);
        break;
    case kCFNumberFloat64Type:
    case kCFNumberDoubleType:
    case kCFNumberCGFloatType:
        number.d = [self doubleValue];
        size = sizeof(number.d);
        break;
    default:
        return false;
    }
    if (value != NULL)
        memcpy(value, &number, size);
    return true;
}

@end

@implementation NSDecimalNumberPlaceholder

- (instancetype)init
{
    return (id)[[NSDecimalNumber notANumber] retain];
}

- (instancetype)initWithMantissa:(unsigned long long)mantissa
                        exponent:(short)exponent
                      isNegative:(BOOL)flag
{
    return (id)Create(decimal_from_integer(mantissa, exponent, flag));
}

- (instancetype)initWithDecimal:(NSDecimal)dcm
{
    return (id)Create(Private(dcm));
}

- (instancetype)initWithString:(nullable NSString *)numberValue
{
    return (id)CreateFromText(numberValue, nil);
}

- (instancetype)initWithString:(nullable NSString *)numberValue locale:(nullable id)locale
{
    return (id)CreateFromText(numberValue, locale);
}

#define INIT_SIGNED(name, type)                                                                    \
    -(instancetype)initWith##name : (type)value                                                    \
    {                                                                                              \
        return (id)CreateSigned(value);                                                            \
    }
#define INIT_UNSIGNED(name, type)                                                                  \
    -(instancetype)initWith##name : (type)value                                                    \
    {                                                                                              \
        return (id)CreateUnsigned(value);                                                          \
    }

SIGNED_TYPES(INIT_SIGNED)
UNSIGNED_TYPES(INIT_UNSIGNED)

- (instancetype)initWithBool:(BOOL)value
{
    return (id)CreateUnsigned(value != 0);
}

- (instancetype)initWithFloat:(float)value
{
    return (id)Create(decimal_from_double(value));
}

- (instancetype)initWithDouble:(double)value
{
    return (id)Create(decimal_from_double(value));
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

@end

@implementation NSDecimalNumberHandler

+ (id)allocWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return _NSCreateInstance(self, _cmd);
}

static pthread_once_t handlerOnce = PTHREAD_ONCE_INIT;

static void MakeStandardHandler(void)
{
    NSDecimalNumberHandler *const handler =
        objc_constructInstance([NSDecimalNumberHandler class], &standardHandler);

    handler->_scale = NSDecimalNoScale;
    handler->_roundingMode = NSRoundPlain;
    handler->_raiseOnOverflow = YES;
    handler->_raiseOnUnderflow = YES;
    handler->_raiseOnDivideByZero = YES;
}

+ (NSDecimalNumberHandler *)defaultDecimalNumberHandler
{
    pthread_once(&handlerOnce, MakeStandardHandler);
    return (NSDecimalNumberHandler *)(void *)&standardHandler;
}

- (instancetype)initWithRoundingMode:(NSRoundingMode)roundingMode
                               scale:(short)scale
                    raiseOnExactness:(BOOL)exact
                     raiseOnOverflow:(BOOL)overflow
                    raiseOnUnderflow:(BOOL)underflow
                 raiseOnDivideByZero:(BOOL)divideByZero
{
    self = [super init];
    if (self != nil) {
        _scale = scale;
        _roundingMode = roundingMode & 7;
        _raiseOnExactness = exact != 0;
        _raiseOnOverflow = overflow != 0;
        _raiseOnUnderflow = underflow != 0;
        _raiseOnDivideByZero = divideByZero != 0;
    }
    return self;
}

- (instancetype)init
{
    return [self initWithRoundingMode:NSRoundPlain
                                scale:0
                     raiseOnExactness:NO
                      raiseOnOverflow:NO
                     raiseOnUnderflow:NO
                  raiseOnDivideByZero:NO];
}

+ (instancetype)decimalNumberHandlerWithRoundingMode:(NSRoundingMode)roundingMode
                                               scale:(short)scale
                                    raiseOnExactness:(BOOL)exact
                                     raiseOnOverflow:(BOOL)overflow
                                    raiseOnUnderflow:(BOOL)underflow
                                 raiseOnDivideByZero:(BOOL)divideByZero
{
    return [[[self alloc] initWithRoundingMode:roundingMode
                                         scale:scale
                              raiseOnExactness:exact
                               raiseOnOverflow:overflow
                              raiseOnUnderflow:underflow
                           raiseOnDivideByZero:divideByZero] autorelease];
}

- (NSRoundingMode)roundingMode
{
    return (NSRoundingMode)_roundingMode;
}

- (short)scale
{
    return _scale;
}

- (nullable NSDecimalNumber *)exceptionDuringOperation:(SEL)operation
                                                 error:(NSCalculationError)error
                                           leftOperand:(NSDecimalNumber *)leftOperand
                                          rightOperand:(nullable NSDecimalNumber *)rightOperand
{
    (void)operation, (void)leftOperand, (void)rightOperand;
    if (error == NSCalculationLossOfPrecision && _raiseOnExactness)
        _NSRaise(NSDecimalNumberExactnessException, @"NSDecimalNumber exactness exception");
    if (error == NSCalculationUnderflow && _raiseOnUnderflow)
        _NSRaise(NSDecimalNumberUnderflowException, @"NSDecimalNumber underflow exception");
    if (error == NSCalculationOverflow && _raiseOnOverflow)
        _NSRaise(NSDecimalNumberOverflowException, @"NSDecimalNumber overflow exception");
    if (error == NSCalculationDivideByZero && _raiseOnDivideByZero)
        _NSRaise(NSDecimalNumberDivideByZeroException, @"NSDecimalNumber divide by zero exception");
    return nil;
}

@end

@implementation NSNumber (NSDecimalNumberExtensions)

- (NSDecimal)decimalValue
{
    _CFNumberContents contents;

    _CFNumberGetContents(self, &contents);
    if (_CFNumberContentsAreReal(&contents))
        return Public(FromReal(contents.real, contents.type == kCFNumberFloat32Type ? 7 : 16));
    return Public(decimal_from_integer(
        (uint64_t)(contents.integer < 0 ? -contents.integer : contents.integer), 0,
        contents.integer < 0));
}

@end

@implementation NSString (NSDecimalNumberExtensions)

- (NSDecimal)decimalValue
{
    return Public(Parse(self, nil));
}

@end
