/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import <Foundation/Foundation.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t state;

static uint64_t draw(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state * 0x2545F4914F6CDD1DULL;
}

static int below(int limit)
{
    return (int)(draw() % (uint64_t)limit);
}

static NSDecimal value(void)
{
    unsigned __int128 mantissa = (unsigned __int128)draw() << 64 | draw(), ten = 1;
    int const size = below(129), range = below(4);
    NSDecimal number;
    unsigned length = 0;

    memset(&number, 0, sizeof(number));
    for (int i = below(39); i > 0; i--)
        ten *= 10;
    mantissa = size == 0 ? 0 : mantissa >> (128 - size);
    switch (below(6)) {
    case 0:
        mantissa = mantissa < ~(unsigned __int128)0 / ten ? mantissa * ten : ten;
        break;
    case 1:
        mantissa = ~(unsigned __int128)0 - (unsigned)below(50);
        break;
    case 2:
        mantissa = (unsigned)below(100);
        break;
    case 3:
        mantissa = ten + (unsigned)below(3) - 1;
        break;
    default:
        break;
    }
    for (unsigned i = 0; i < NSDecimalMaxSize; i++) {
        number._mantissa[i] = (unsigned short)(mantissa >> (16 * i));
        if (number._mantissa[i] != 0)
            length = i + 1;
    }
    if (length != 0 && below(16) == 0)
        length += (unsigned)below(9 - (int)length);
    number._length = length & 15;
    number._exponent = range == 0 ? below(256) - 128 : range == 1 ? below(40) - 20 : 0;
    number._isNegative = (unsigned)below(2) & (length != 0 || below(8) == 0);
    number._isCompact = length != 0 && below(8) == 0;
    return number;
}

static void show(const char *name, const NSDecimal *number, long extra)
{
    printf("%s %ld %c%c%de%d:", name, extra, number->_isNegative ? '-' : '+',
           number->_isCompact ? 'c' : 'n', number->_length, number->_exponent);
    for (int i = NSDecimalMaxSize - 1; i >= 0; i--)
        printf("%04x", number->_mantissa[i]);
    printf("%s\n", number->_reserved != 0 ? " reserved" : "");
}

static double real(void)
{
    union {
        uint64_t bits;
        double number;
    } any = {.bits = draw()};

    switch (below(4)) {
    case 0:
        return any.number;
    case 1:
        return (double)(draw() >> 11) * pow(10, below(60) - 40);
    case 2:
        return (double)below(1000) * pow(10, below(300) - 150);
    default:
        return (double)below(1000000) / 1000;
    }
}

static NSString *text(void)
{
    static const char letters[] = "0123456789012345678900000.,eE-+ x";
    unichar units[80];
    int const length = below(3) != 0 ? below(12) : below(60), kind = below(3);

    for (int i = 0; i < length; i++)
        units[i] = (unichar)letters[below(kind == 0 ? 10 : kind == 1 ? 25 : 33)];
    if (kind == 1 && length > 5) {
        units[below(length - 3)] = '.';
        units[length - 3] = 'e';
        units[length - 2] = below(2) != 0 ? '-' : '1';
    }
    return [NSString stringWithCharacters:units length:(NSUInteger)length];
}

static void functions(void)
{
    NSDecimal const x = value();
    NSDecimal y = value(), result, first = x, second;
    NSRoundingMode const mode = (NSRoundingMode)below(4);
    int const scale = below(3) != 0 ? below(80) - 40 : below(600) - 300;
    int const power = below(3) != 0 ? below(12) : below(300), tens = below(300) - 150;
    NSUInteger const turned = below(4) == 0 ? (NSUInteger)-power : (NSUInteger)power;
    BOOL const small = x._exponent * power < -128;
    long error;

    if (below(8) == 0)
        y._exponent = x._exponent;
    second = y;
    show("x", &x, 0);
    show("y", &y, 0);
    memset(&result, 0xAA, sizeof(result));
    error = (long)NSDecimalAdd(&result, &x, &y, mode);
    show("sum", &result, error);
    error = (long)NSDecimalSubtract(&result, &x, &y, mode);
    show("difference", &result, error);
    error = (long)NSDecimalDivide(&result, &x, &y, mode);
    show("quotient", &result, error);
    error = (long)NSDecimalMultiplyByPowerOf10(&result, &x, (short)tens, mode);
    show("scaled", &result, error);
    NSDecimalRound(&result, &x, scale, mode);
    show("rounded", &result, scale);
    memset(&result, 0xAA, sizeof(result));
    NSDecimalCopy(&result, &x);
    show("copy", &result, 0);
    result = x;
    NSDecimalCompact(&result);
    show("compact", &result, (long)NSDecimalCompare(&x, &y));
    error = (long)NSDecimalNormalize(&first, &second, mode);
    show("normal", &first, error);
    show("normal", &second, error);
    error = (long)NSDecimalMultiply(&result, &x, &y, mode);
    show(x._exponent + y._exponent < -128 ? "below-product" : "product", &result, error);
    error = (long)NSDecimalPower(&result, &x, turned, mode);
    show(small ? "below-power" : "power", &result, error);
    printf("string %s\n", [NSDecimalString(&x, nil) UTF8String]);
}

static void objects(void)
{
    NSDecimalNumber *const number = [NSDecimalNumber decimalNumberWithDecimal:value()];
    NSDecimalNumber *const other = [NSDecimalNumber decimalNumberWithDecimal:value()];
    double const from = real();
    long long const integer = (long long)(draw() >> below(64));
    NSString *const written = text();
    NSDecimal result;

    printf("number %a %lld %llu %lx %ld %d\n", [number doubleValue], [number longLongValue],
           [number unsignedLongLongValue], isnan([number doubleValue]) ? 0 : [number hash],
           (long)[number compare:other], [number isEqual:other]);
    result = [[NSDecimalNumber numberWithDouble:from] decimalValue];
    show("double", &result, 0);
    result = [[NSNumber numberWithDouble:from] decimalValue];
    show("digits", &result, 16);
    result = [[NSNumber numberWithFloat:(float)from] decimalValue];
    show("digits", &result, 7);
    result = [[NSNumber numberWithLongLong:integer] decimalValue];
    show("integer", &result, 0);
    result = [[NSDecimalNumber decimalNumberWithMantissa:(unsigned long long)integer
                                                exponent:(short)draw()
                                              isNegative:below(2) != 0] decimalValue];
    show("mantissa", &result, 0);
    result = [[NSDecimalNumber decimalNumberWithString:written] decimalValue];
    printf("text <%s>\n", [written UTF8String]);
    show("parsed", &result, 0);
}

static void transforms(void)
{
    NSAffineTransform *const one = [NSAffineTransform transform];
    NSAffineTransform *const other = [NSAffineTransform transform];
    NSAffineTransformStruct numbers;
    NSPoint point;

    [one rotateByDegrees:(double)below(100000) / 7];
    [one translateXBy:(double)below(1000) / 3 yBy:(double)below(1000) / 11];
    [other scaleXBy:(double)below(1000) / 13 yBy:(double)(1 + below(1000)) / 17];
    [other rotateByRadians:(double)below(1000) / 19];
    [one appendTransform:other];
    [other prependTransform:one];
    @try {
        [one invert];
    }
    @catch (NSException *exception) {
        printf("%s\n", [[exception reason] UTF8String]);
    }
    point = [other transformPoint:NSMakePoint((double)below(1000) / 23, -5)];
    numbers = [one transformStruct];
    printf("transform %a %a %a %a %a %a %a %a\n", numbers.m11, numbers.m12, numbers.m21,
           numbers.m22, numbers.tX, numbers.tY, point.x, point.y);
}

int main(int count, char **arguments)
{
    long const rounds = count > 1 ? atol(arguments[1]) : 1000;

    state = (count > 2 ? strtoull(arguments[2], NULL, 10) : 1) * 0x9E3779B97F4A7C15ULL | 1;
    for (long i = 0; i < rounds; i++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

        functions();
        objects();
        transforms();
        [pool drain];
    }
    return 0;
}
