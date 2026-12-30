/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "foundation.h"

#include <limits.h>
#include <math.h>
#include <pthread.h>

@interface PlainDecimal : NSDecimalNumber
@end
@implementation PlainDecimal
@end

@interface SevenDecimal : NSDecimalNumber
@end
@implementation SevenDecimal
- (NSDecimal)decimalValue
{
    return (NSDecimal){._length = 1, ._mantissa = {7}};
}
@end

@interface EndlessString : NSString
@end
@implementation EndlessString
- (NSUInteger)length
{
    return NSIntegerMax / 8;
}
- (unichar)characterAtIndex:(NSUInteger)index
{
    (void)index;
    return 'x';
}
@end

@interface Recorder : NSObject <NSDecimalNumberBehaviors> {
  @public
    NSDecimalNumber *answer;
    SEL operation;
    NSCalculationError error;
    id right;
    int calls;
}
@end
@implementation Recorder
- (NSRoundingMode)roundingMode
{
    return NSRoundPlain;
}
- (short)scale
{
    return 2;
}
- (NSDecimalNumber *)exceptionDuringOperation:(SEL)selector
                                        error:(NSCalculationError)code
                                  leftOperand:(NSDecimalNumber *)leftOperand
                                 rightOperand:(NSDecimalNumber *)rightOperand
{
    (void)leftOperand;
    operation = selector;
    error = code;
    right = rightOperand;
    calls++;
    return answer;
}
@end

static NSDecimalNumber *number(NSString *text)
{
    return [NSDecimalNumber decimalNumberWithString:text];
}

static NSDecimal value_of(NSString *text)
{
    return [number(text) decimalValue];
}

static BOOL reads(NSNumber *value, NSString *text)
{
    BOOL const right = [[value description] isEqualToString:text];

    if (!right)
        printf("reads %s, expected %s\n", [[value description] UTF8String], [text UTF8String]);
    return right;
}

static BOOL is(NSDecimal value, NSString *text)
{
    return [NSDecimalString(&value, nil) isEqualToString:text];
}

static NSDecimalNumberHandler *quiet(NSRoundingMode mode, short scale)
{
    return [NSDecimalNumberHandler decimalNumberHandlerWithRoundingMode:mode
                                                                  scale:scale
                                                       raiseOnExactness:NO
                                                        raiseOnOverflow:NO
                                                       raiseOnUnderflow:NO
                                                    raiseOnDivideByZero:NO];
}

static void functions(void)
{
    NSDecimal const six = value_of(@"6"), quarter = value_of(@"-0.25"), zero = value_of(@"0");
    NSDecimal const least = value_of(@"1e-128"), most = value_of(@"1e127");
    NSDecimal const nan = value_of(@"x");
    NSDecimal result, other;

    CHECK(sizeof(NSDecimal) == 20 && _Alignof(NSDecimal) == 4);
    CHECK(strcmp(@encode(NSDecimal), "{?=b8b4b1b1b18[8S]}") == 0);
    CHECK(NSDecimalMaxSize == 8 && NSDecimalNoScale == 32767);

    CHECK(NSDecimalAdd(&result, &six, &quarter, NSRoundPlain) == NSCalculationNoError);
    CHECK(is(result, @"5.75"));
    CHECK(NSDecimalSubtract(&result, &six, &quarter, NSRoundPlain) == NSCalculationNoError);
    CHECK(is(result, @"6.25"));
    CHECK(NSDecimalMultiply(&result, &six, &quarter, NSRoundPlain) == NSCalculationNoError);
    CHECK(is(result, @"-1.5"));
    CHECK(NSDecimalDivide(&result, &six, &quarter, NSRoundPlain) == NSCalculationNoError);
    CHECK(is(result, @"-24"));
    CHECK(NSDecimalPower(&result, &quarter, 3, NSRoundPlain) == NSCalculationNoError);
    CHECK(is(result, @"-0.015625"));
    CHECK(NSDecimalMultiplyByPowerOf10(&result, &quarter, 3, NSRoundPlain) == NSCalculationNoError);
    CHECK(is(result, @"-250"));

    CHECK(NSDecimalAdd(&result, &most, &least, NSRoundPlain) == NSCalculationLossOfPrecision);
    CHECK(NSDecimalCompare(&result, &most) == NSOrderedSame);
    CHECK(NSDecimalMultiply(&result, &most, &most, NSRoundPlain) == NSCalculationOverflow);
    CHECK(NSDecimalIsNotANumber(&result));
    CHECK(NSDecimalMultiply(&result, &least, &least, NSRoundPlain) == NSCalculationUnderflow);
    CHECK(NSDecimalIsNotANumber(&result));
    CHECK(NSDecimalPower(&result, &least, 2, NSRoundPlain) == NSCalculationUnderflow);
    CHECK(NSDecimalIsNotANumber(&result));
    CHECK(NSDecimalDivide(&result, &least, &most, NSRoundPlain) == NSCalculationUnderflow);
    CHECK(NSDecimalDivide(&result, &six, &zero, NSRoundPlain) == NSCalculationDivideByZero);
    CHECK(NSDecimalIsNotANumber(&result));
    CHECK(NSDecimalAdd(&result, &nan, &six, NSRoundPlain) == NSCalculationOverflow);
    CHECK(NSDecimalMultiplyByPowerOf10(&result, &most, 1, NSRoundPlain) == NSCalculationOverflow);
    CHECK(NSDecimalMultiplyByPowerOf10(&result, &least, -1, NSRoundPlain) ==
          NSCalculationUnderflow);
    CHECK(survives(^{
      NSDecimal value = value_of(@"2");

      NSDecimalPower(&value, &value, (NSUInteger)1 << 63, NSRoundPlain);
      value = value_of(@"2.5");
      NSDecimalRound(&value, &value, NSIntegerMin, NSRoundPlain);
    }));

    CHECK(NSDecimalCompare(&nan, &quarter) == NSOrderedAscending);
    CHECK(NSDecimalCompare(&nan, &nan) == NSOrderedSame);
    CHECK(NSDecimalCompare(&six, &quarter) == NSOrderedDescending);

    result = six;
    NSDecimalAdd(&result, &result, &result, NSRoundPlain);
    CHECK(is(result, @"12"));

    result = most;
    other = quarter;
    CHECK(NSDecimalNormalize(&result, &other, NSRoundPlain) == NSCalculationLossOfPrecision);
    result = six;
    CHECK(NSDecimalNormalize(&result, &other, NSRoundPlain) == NSCalculationNoError);

    result = (NSDecimal){._exponent = -2, ._length = 1, ._mantissa = {150}};
    CHECK(is(result, @"1.50"));
    NSDecimalCompact(&result);
    CHECK(is(result, @"1.5") && result._exponent == -1 && result._isCompact);
    memset(&other, 0xFF, sizeof(other));
    NSDecimalCopy(&other, &result);
    CHECK(other._reserved == 0 && other._mantissa[0] == 15 && is(other, @"1.5"));
}

static void rounding(void)
{
    static const struct {
        const char *text;
        int scale;
        const char *results[4];
    } cases[] = {
        {"2.5", 0, {"3", "2", "3", "2"}},
        {"-2.5", 0, {"-3", "-3", "-2", "-2"}},
        {"3.5", 0, {"4", "3", "4", "4"}},
        {"12.345", 1, {"12.3", "12.3", "12.4", "12.3"}},
        {"12.345", -1, {"10", "10", "20", "10"}},
        {"0.001", 2, {"0", "0", "0.01", "0"}},
        {"-0.001", 2, {"0", "-0.01", "0", "0"}},
        {"50", -2, {"100", "0", "100", "0"}},
        {"1.25", NSDecimalNoScale, {"1.25", "1.25", "1.25", "1.25"}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        NSDecimalNumber *const value = number([NSString stringWithUTF8String:cases[i].text]);

        for (NSRoundingMode mode = NSRoundPlain; mode <= NSRoundBankers; mode++) {
            NSString *const expected = [NSString stringWithUTF8String:cases[i].results[mode]];
            NSDecimal rounded = [value decimalValue];

            NSDecimalRound(&rounded, &rounded, cases[i].scale, mode);
            CHECK(is(rounded, expected));
            CHECK(reads(
                [value
                    decimalNumberByRoundingAccordingToBehavior:quiet(mode, (short)cases[i].scale)],
                expected));
        }
    }
    {
        NSDecimalNumber *const value = number(@"2.5");
        NSDecimalNumberHandler *const none = [NSDecimalNumberHandler defaultDecimalNumberHandler];

        CHECK(reads([value decimalNumberByRoundingAccordingToBehavior:nil], @"3"));
        CHECK([value decimalNumberByRoundingAccordingToBehavior:none] == value);
    }
}

static void parsing(void)
{
    static const char *const cases[][2] = {
        {"", "NaN"},
        {"x1", "NaN"},
        {"-", "0"},
        {"--1", "0"},
        {" \t\n12", "12"},
        {"+12", "12"},
        {"-0", "0"},
        {"1x", "1"},
        {"1,5", "1"},
        {"0x10", "0"},
        {".5", "0.5"},
        {"5.", "5"},
        {"1.5e3", "1500"},
        {"1.5E-3", "0.0015"},
        {"1e", "1"},
        {"e5", "0"},
        {"10e-129", "NaN"},
        {"1e128", "NaN"},
        {"0e999", "NaN"},
        {"1.50", "1.5"},
        {"340282366920938463463374607431768211455", "340282366920938463463374607431768211455"},
        {"340282366920938463463374607431768211456", "340282366920938463463374607431768211450"},
    };
    unichar long_text[300];
    NSString *key = (NSString *)kCFLocaleDecimalSeparator;
    void const *keys[1] = {key}, *values[1] = {@","};
    CFDictionaryRef const comma =
        CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                           &kCFTypeDictionaryValueCallBacks);

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        CHECK(reads(number([NSString stringWithUTF8String:cases[i][0]]),
                    [NSString stringWithUTF8String:cases[i][1]]));
    CHECK(reads(number(nil), @"NaN"));
    CHECK(raises(NSMallocException, ^{
      number([[[EndlessString alloc] init] autorelease]);
    }));

    for (size_t i = 0; i < 300; i++)
        long_text[i] = i == 200 ? '.' : '0';
    long_text[299] = '7';
    long_text[199] = '4';
    CHECK(reads(number([NSString stringWithCharacters:long_text length:300]), @"4"));

    CHECK(reads([NSDecimalNumber decimalNumberWithString:@"1,5" locale:(id)comma], @"1.5"));
    CHECK(reads([NSDecimalNumber decimalNumberWithString:@"1.5" locale:(id)comma], @"1"));
    CHECK([[number(@"-1.5") descriptionWithLocale:(id)comma] isEqualToString:@"-1,5"]);
    CFRelease(comma);
    CHECK(raises(NSInvalidArgumentException, ^{
      [NSDecimalNumber decimalNumberWithString:@"1.5" locale:@"en"];
    }));
}

static void making(void)
{
    NSDecimal const value = value_of(@"-12.5");

    CHECK(reads([[[NSDecimalNumber alloc] init] autorelease], @"NaN"));
    CHECK(reads([[[NSDecimalNumber alloc] initWithDecimal:value] autorelease], @"-12.5"));
    CHECK(reads([[[NSDecimalNumber alloc] initWithString:@"7"] autorelease], @"7"));
    CHECK(reads([[[NSDecimalNumber alloc] initWithInt:-7] autorelease], @"-7"));
    CHECK(reads([[[NSDecimalNumber alloc] initWithMantissa:125 exponent:-1
                                                isNegative:YES] autorelease],
                @"-12.5"));
    CHECK(reads([NSDecimalNumber decimalNumberWithMantissa:0 exponent:0 isNegative:YES], @"NaN"));
    CHECK(reads([NSDecimalNumber numberWithLongLong:LLONG_MIN], @"-9223372036854775808"));
    CHECK(reads([NSDecimalNumber numberWithUnsignedLongLong:ULLONG_MAX], @"18446744073709551615"));
    CHECK(reads([NSDecimalNumber numberWithBool:YES], @"1"));
    CHECK(reads([NSDecimalNumber numberWithDouble:1.0 / 3], @"0.333333333333333248"));
    CHECK(reads([NSDecimalNumber numberWithDouble:NAN], @"NaN"));

    CHECK([NSDecimalNumber zero] == [NSDecimalNumber zero]);
    CHECK(number(@"x") == [NSDecimalNumber notANumber]);
    CHECK(reads([NSDecimalNumber one], @"1") && reads([NSDecimalNumber zero], @"0"));
    CHECK([[[NSDecimalNumber maximumDecimalNumber] stringValue] length] == 166);
    CHECK([[NSDecimalNumber minimumDecimalNumber] compare:number(@"-1e127")] == NSOrderedAscending);
    CHECK([[NSDecimalNumber one] isKindOfClass:[NSNumber class]]);

    CHECK(is([[NSNumber numberWithDouble:1.0 / 3] decimalValue], @"0.3333333333333333"));
    CHECK(is([[NSNumber numberWithFloat:16777216] decimalValue], @"16777220"));
    CHECK(is([[NSNumber numberWithLongLong:LLONG_MIN] decimalValue], @"-9223372036854775808"));
    CHECK(is([[NSNumber numberWithUnsignedLongLong:ULLONG_MAX] decimalValue],
             @"18446744073709551615"));
    CHECK(is([[NSNumber numberWithDouble:INFINITY] decimalValue], @"NaN") &&
          is([[NSNumber numberWithDouble:-INFINITY] decimalValue], @"0"));
    CHECK([[NSDecimalNumber decimalNumberWithMantissa:0 exponent:5 isNegative:YES] decimalValue]
              ._exponent == 5);
    CHECK(is([@YES decimalValue], @"1"));
}

static void reading(void)
{
    NSDecimalNumber *const value = number(@"-3.75"), *const nan = [NSDecimalNumber notANumber];
    NSDecimalNumber *const large = number(@"5e18");
    double real = 0;

    CHECK(strcmp([value objCType], "d") == 0);
    [value getValue:&real];
    CHECK(real == -3.75 && [value doubleValue] == -3.75 && [value floatValue] == -3.75f);
    CHECK([value intValue] == -3 && [value longLongValue] == -3 && [value integerValue] == -3);
    CHECK([value charValue] == -3 && [value shortValue] == -3 && [value boolValue] == YES);
    CHECK([value unsignedIntValue] == 0);
    CHECK([value unsignedLongLongValue] == (unsigned long long)-3);
    CHECK([large intValue] == INT_MAX && [large charValue] == -1);
    CHECK([large unsignedIntValue] == UINT_MAX && [large longLongValue] == 5000000000000000000);
    CHECK([number(@"0.5") boolValue] == YES && [number(@"256") boolValue] == YES);
    CHECK([[NSDecimalNumber zero] boolValue] == NO);
    CHECK(isnan([nan doubleValue]) && [nan intValue] == 0 && [nan boolValue] == YES);
    CHECK([nan longLongValue] == 9 && [nan unsignedLongLongValue] == 9);
    CHECK([number(@"1e23") doubleValue] == 9.9999999999999992e22);
    CHECK([number(@"9223372036854775807.9") longLongValue] == 0);
}

static void comparing(void)
{
    NSDecimalNumber *const near = number(@"1.0000000000000000000000000000000000001");
    NSDecimalNumber *const one = [NSDecimalNumber one], *const nan = [NSDecimalNumber notANumber];
    float real = 0;

    CHECK([near compare:one] == NSOrderedDescending && ![near isEqual:one]);
    CHECK([one compare:near] == NSOrderedAscending);
    CHECK([number(@"1.50") isEqual:number(@"1.5")]);
    CHECK([nan isEqual:nan] && [nan compare:number(@"-1e127")] == NSOrderedAscending);
    CHECK([one isEqual:@1] && [@1 isEqual:one] && [one hash] == [@1 hash]);
    CHECK([number(@"0.1") isEqualToNumber:@0.1] && [number(@"0.1") hash] == [@0.1 hash]);
    CHECK([[NSDecimalNumber notANumber] isEqual:@(NAN)] && [@(NAN) isEqual:number(@"x")]);
    CHECK([[NSDecimalNumber notANumber] hash] == [@(NAN) hash]);
    CHECK([@2 compare:one] == NSOrderedDescending && [one compare:@2] == NSOrderedAscending);
    CHECK(![one isEqual:nil] && ![one isEqual:@"1"]);
    CHECK([one compare:(NSNumber *)nil] == NSOrderedDescending);
    CHECK([[one copy] autorelease] == one);

    CHECK(CFGetTypeID((CFTypeRef)one) == CFNumberGetTypeID());
    CHECK(CFNumberGetType((CFNumberRef)one) == kCFNumberDoubleType);
    CHECK(CFNumberIsFloatType((CFNumberRef)one));
    CHECK(CFNumberGetValue((CFNumberRef)number(@"2.5"), kCFNumberFloatType, &real) && real == 2.5f);
    CHECK(CFEqual((CFTypeRef)one, (CFTypeRef) @1.0));
    CHECK(CFNumberCompare((CFNumberRef)one, (CFNumberRef) @2.0, NULL) == kCFCompareLessThan);
}

static void calculating(void)
{
    NSDecimalNumber *const six = number(@"6"), *const four = number(@"4");
    NSDecimalNumber *const zero = [NSDecimalNumber zero], *const most = number(@"1e127");
    NSDecimalNumber *const least = number(@"1e-128");
    Recorder *const recorder = [[[Recorder alloc] init] autorelease];

    CHECK(reads([six decimalNumberByAdding:four], @"10"));
    CHECK(reads([six decimalNumberBySubtracting:four], @"2"));
    CHECK(reads([six decimalNumberByMultiplyingBy:four], @"24"));
    CHECK(reads([six decimalNumberByDividingBy:four], @"1.5"));
    CHECK(reads([six decimalNumberByRaisingToPower:4], @"1296"));
    CHECK(reads([six decimalNumberByRaisingToPower:0], @"1"));
    CHECK(reads([six decimalNumberByMultiplyingByPowerOf10:-2], @"0.06"));
    CHECK(reads([six decimalNumberByAdding:(NSDecimalNumber *)nil], @"6"));
    CHECK(reads([six decimalNumberByAdding:(NSDecimalNumber *)@0.5], @"6.5"));
    CHECK(reads([six decimalNumberByDividingBy:four withBehavior:nil], @"2"));
    CHECK(reads([six decimalNumberByDividingBy:four withBehavior:quiet(NSRoundDown, 0)], @"1"));

    CHECK(raises(NSDecimalNumberDivideByZeroException, ^{
      [six decimalNumberByDividingBy:zero];
    }));
    CHECK(raises(NSDecimalNumberOverflowException, ^{
      [most decimalNumberByMultiplyingBy:most];
    }));
    CHECK(raises(NSDecimalNumberUnderflowException, ^{
      [least decimalNumberByMultiplyingBy:least];
    }));
    CHECK(raises(NSDecimalNumberOverflowException, ^{
      [[NSDecimalNumber notANumber] decimalNumberByAdding:six];
    }));
    CHECK(raises(NSDecimalNumberExactnessException, ^{
      [most decimalNumberByAdding:least
                     withBehavior:[NSDecimalNumberHandler
                                      decimalNumberHandlerWithRoundingMode:NSRoundPlain
                                                                     scale:NSDecimalNoScale
                                                          raiseOnExactness:YES
                                                           raiseOnOverflow:NO
                                                          raiseOnUnderflow:NO
                                                       raiseOnDivideByZero:NO]];
    }));
    CHECK(reads([six decimalNumberByDividingBy:zero withBehavior:quiet(NSRoundPlain, 0)], @"NaN"));

    CHECK(reads([six decimalNumberByDividingBy:zero withBehavior:recorder], @"NaN"));
    CHECK(recorder->calls == 1 && recorder->error == NSCalculationDivideByZero);
    CHECK(recorder->operation == @selector(decimalNumberByDividingBy:withBehavior:));
    CHECK(recorder->right == zero);
    recorder->answer = number(@"1.239");
    CHECK(reads([most decimalNumberByRaisingToPower:9 withBehavior:recorder], @"1.24"));
    CHECK(recorder->error == NSCalculationOverflow && recorder->right == nil);
    CHECK(reads([six decimalNumberByDividingBy:number(@"7") withBehavior:recorder], @"0.86"));
    CHECK(recorder->calls == 2);
}

static void *read_behavior(void *result)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

    *(BOOL *)result = [(id)[NSDecimalNumber defaultBehavior]
        isEqual:[NSDecimalNumberHandler defaultDecimalNumberHandler]];
    [NSDecimalNumber setDefaultBehavior:quiet(NSRoundDown, 1)];
    [pool drain];
    return NULL;
}

static void behaviors(void)
{
    NSDecimalNumberHandler *const standard = [NSDecimalNumberHandler defaultDecimalNumberHandler];
    NSDecimalNumberHandler *const whole = quiet(NSRoundUp, 0);
    BOOL other = NO;
    pthread_t thread;

    CHECK([standard scale] == NSDecimalNoScale && [standard roundingMode] == NSRoundPlain);
    CHECK((id)[NSDecimalNumber defaultBehavior] == standard);
    CHECK([whole scale] == 0 && [whole roundingMode] == NSRoundUp);
    [NSDecimalNumber setDefaultBehavior:whole];
    CHECK((id)[NSDecimalNumber defaultBehavior] == whole);
    CHECK(reads([[NSDecimalNumber one] decimalNumberByDividingBy:number(@"3")], @"1"));
    CHECK(pthread_create(&thread, NULL, read_behavior, &other) == 0);
    CHECK(pthread_join(thread, NULL) == 0 && other);
    CHECK((id)[NSDecimalNumber defaultBehavior] == whole);
    [NSDecimalNumber setDefaultBehavior:standard];
    CHECK(raises(NSInvalidArgumentException, ^{
      [NSDecimalNumber setDefaultBehavior:(id)nil];
    }));
    CHECK([standard exceptionDuringOperation:@selector(self)
                                       error:NSCalculationNoError
                                 leftOperand:[NSDecimalNumber one]
                                rightOperand:[NSDecimalNumber one]] == nil);
}

static void subclasses(void)
{
    PlainDecimal *const plain = [[[PlainDecimal alloc] init] autorelease];
    SevenDecimal *const seven = [[[SevenDecimal alloc] init] autorelease];

    CHECK(reads(seven, @"7") && [seven isEqual:number(@"7")]);
    CHECK([seven doubleValue] == 0 && [seven longLongValue] == 0 && [seven hash] == 0);
    CHECK(reads([seven decimalNumberByAdding:[NSDecimalNumber one]], @"8"));
    CHECK(object_getClass(plain) == [PlainDecimal class] && reads(plain, @"0"));
    CHECK(object_getClass([PlainDecimal decimalNumberWithString:@"5"]) != [PlainDecimal class]);
    CHECK(reads([PlainDecimal decimalNumberWithString:@"5"], @"5"));
    CHECK([plain isEqual:[NSDecimalNumber zero]] && [[NSDecimalNumber zero] isEqual:plain]);
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[PlainDecimal alloc] initWithString:@"5"];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[PlainDecimal alloc] initWithDecimal:value_of(@"5")];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[PlainDecimal alloc] initWithMantissa:5 exponent:0 isNegative:NO];
    }));
}

enum { THREADS = 8, STEPS = 2000 };

static void *sum_up(void *result)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    NSDecimalNumber *sum = [NSDecimalNumber zero];
    NSDecimalNumber *const step = number(@"0.1");

    for (int i = 0; i < STEPS; i++)
        sum = [sum decimalNumberByAdding:step];
    *(BOOL *)result = [sum isEqual:number(@"200")] && number(@"x") == [NSDecimalNumber notANumber];
    [pool drain];
    return NULL;
}

static void threads(void)
{
    pthread_t running[THREADS];
    BOOL right[THREADS] = {NO};

    for (int i = 0; i < THREADS; i++)
        CHECK(pthread_create(&running[i], NULL, sum_up, &right[i]) == 0);
    for (int i = 0; i < THREADS; i++)
        CHECK(pthread_join(running[i], NULL) == 0 && right[i]);
}

struct tally decimal_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    threads();
    functions();
    rounding();
    parsing();
    making();
    reading();
    comparing();
    calculating();
    behaviors();
    subclasses();
    [pool drain];
    return (struct tally){checks, failures};
}
