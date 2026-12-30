// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#include <float.h>
#include <limits.h>
#include <malloc/malloc.h>
#include <math.h>
#import <objc/runtime.h>
#include <pthread.h>
#include <sys/wait.h>

#include "../../probe.h"

static id nothing;

static const char *text_of(NSString *string)
{
    const char *const text = [string UTF8String];

    return text != NULL ? text : "(null)";
}

static NSString *without_addresses(NSString *text)
{
    return [text stringByReplacingOccurrencesOfString:@"0x[0-9a-f]{6,}"
                                           withString:@"0xADDRESS"
                                              options:NSRegularExpressionSearch
                                                range:NSMakeRange(0, [text length])];
}

static void attempt(const char *check, const char *name, NSString * (^body)(void))
{
    @autoreleasepool {
        @try {
            probe_note(check, "case=%s value=%s", name, text_of(without_addresses(body())));
        }
        @catch (NSException *exception) {
            probe_note(check, "case=%s raised=%s reason=%s info=%s", name,
                       text_of([exception name]), text_of(without_addresses([exception reason])),
                       [exception userInfo] != nil ? "yes" : "nil");
        }
    }
}

static void child(const char *check, const char *name, NSString * (^body)(void))
{
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        attempt(check, name, body);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "case=%s signal=%d", name, signal_of(status));
}

static NSString *with_log(NSString * (^body)(void))
{
    char text[512];
    int ends[2], saved;
    NSString *answer;
    const char *message;

    must(pipe(ends) == 0, "pipe");
    saved = dup(STDERR_FILENO);
    must(saved >= 0 && dup2(ends[1], STDERR_FILENO) >= 0, "dup2");
    close(ends[1]);
    answer = body();
    dup2(saved, STDERR_FILENO);
    close(saved);
    ssize_t const count = read(ends[0], text, sizeof(text) - 1);
    close(ends[0]);
    text[count > 0 ? count : 0] = '\0';
    text[strcspn(text, "\n")] = '\0';
    message = strstr(text, "] ");
    return [NSString stringWithFormat:@"%@ log=<%s>", answer, message != NULL ? message + 2 : text];
}

static int by_name(const void *one, const void *two)
{
    return strcmp(*(const char *const *)one, *(const char *const *)two);
}

static void list_methods(const char *kind, Class class)
{
    unsigned count = 0;
    Method *const methods = class_copyMethodList(class, &count);
    const char **const names = calloc(count + 1, sizeof(*names));

    must(names != NULL, "calloc");
    for (unsigned i = 0; i < count; i++)
        names[i] = sel_getName(method_getName(methods[i]));
    qsort(names, count, sizeof(*names), by_name);
    for (unsigned i = 0; i < count; i++) {
        if (names[i][0] != '_')
            probe_note("method", "class=%s kind=%s name=%s", class_getName(class), kind, names[i]);
    }
    free(names);
    free(methods);
}

static NSString *spell(NSDecimal value)
{
    NSMutableString *const text = [NSMutableString
        stringWithFormat:@"%s%c%de%d:", value._isNegative ? "-" : "+", value._isCompact ? 'c' : 'n',
                         value._length, value._exponent];

    for (int i = value._length < NSDecimalMaxSize ? value._length : NSDecimalMaxSize; i-- > 0;)
        [text appendFormat:@"%04x", value._mantissa[i]];
    return text;
}

static NSDecimal make(int sign, unsigned long long mantissa, int exponent)
{
    NSDecimal value;

    memset(&value, 0, sizeof(value));
    value._exponent = exponent;
    value._isNegative = sign < 0;
    while (mantissa != 0) {
        value._mantissa[value._length++] = (unsigned short)mantissa;
        mantissa >>= 16;
    }
    return value;
}

static NSDecimalNumber *decimal_from(NSString *text)
{
    return [NSDecimalNumber decimalNumberWithString:text];
}

static NSString *full(id object)
{
    if (object == nil)
        return @"nil";
    if (![object isKindOfClass:[NSDecimalNumber class]])
        return [NSString stringWithFormat:@"%s %@", object_getClassName(object), object];
    return [NSString stringWithFormat:@"%s %@ %@", object_getClassName(object), object,
                                      spell([(NSDecimalNumber *)object decimalValue])];
}

@interface PlainChild : NSDecimalNumber
@end
@implementation PlainChild
@end

@interface RootChild : NSNumber
@end
@implementation RootChild
- (const char *)objCType
{
    return "i";
}
- (void)getValue:(void *)value
{
    int const five = 5;
    memcpy(value, &five, sizeof(five));
}
- (int)intValue
{
    return 5;
}
- (long long)longLongValue
{
    return 5;
}
- (double)doubleValue
{
    return 5;
}
@end

static void describe_class(const char *name, id object)
{
    Class const class = object_getClass(object);
    const char *const path = class_getImageName(class);

    probe_note("class", "case=%s class=%s superclass=%s image=%s size=%zu allocated=%zu", name,
               class_getName(class), class_getName(class_getSuperclass(class)),
               path != NULL ? strrchr(path, '/') + 1 : "-", class_getInstanceSize(class),
               malloc_size((__bridge const void *)object));
}

static void probe_classes(void)
{
    NSDecimalNumberHandler *const handler =
        [NSDecimalNumberHandler decimalNumberHandlerWithRoundingMode:NSRoundUp
                                                               scale:2
                                                    raiseOnExactness:NO
                                                     raiseOnOverflow:NO
                                                    raiseOnUnderflow:NO
                                                 raiseOnDivideByZero:NO];
    NSDecimalNumber *const some = decimal_from(@"1.25");

    describe_class("one-word", some);
    describe_class("eight-words", [NSDecimalNumber maximumDecimalNumber]);
    describe_class("two-words", decimal_from(@"65537"));
    describe_class("zero", [NSDecimalNumber zero]);
    describe_class("one", [NSDecimalNumber one]);
    describe_class("nan", [NSDecimalNumber notANumber]);
    describe_class("alloc", [NSDecimalNumber alloc]);
    describe_class("handler", handler);
    describe_class("default-handler", [NSDecimalNumberHandler defaultDecimalNumberHandler]);
    probe_note("class", "alloc-same=%d init-same-value-same=%d",
               [NSDecimalNumber alloc] == [NSDecimalNumber alloc],
               decimal_from(@"1.25") == decimal_from(@"1.25"));
    probe_note("class", "nsdecimalnumber-superclass=%s placeholder-superclass=%s",
               class_getName(class_getSuperclass([NSDecimalNumber class])),
               class_getName(class_getSuperclass(object_getClass([NSDecimalNumber alloc]))));
    list_methods("instance", [NSDecimalNumber class]);
    list_methods("class", object_getClass([NSDecimalNumber class]));
    list_methods("instance", [NSDecimalNumberHandler class]);
    list_methods("class", object_getClass([NSDecimalNumberHandler class]));
    probe_note("protocol",
               "number copying=%d coding=%d secure=%d supports-secure=%d coder-class=%s",
               [some conformsToProtocol:@protocol(NSCopying)],
               [some conformsToProtocol:@protocol(NSCoding)],
               [some conformsToProtocol:@protocol(NSSecureCoding)],
               [NSDecimalNumber supportsSecureCoding], class_getName([some classForCoder]));
    probe_note("protocol", "handler copying=%d coding=%d secure=%d behaviors=%d coder-class=%s",
               [handler conformsToProtocol:@protocol(NSCopying)],
               [handler conformsToProtocol:@protocol(NSCoding)],
               [handler conformsToProtocol:@protocol(NSSecureCoding)],
               [handler conformsToProtocol:@protocol(NSDecimalNumberBehaviors)],
               class_getName([handler classForCoder]));
    probe_note(
        "name", "exactness=%s overflow=%s underflow=%s divide=%s",
        text_of(NSDecimalNumberExactnessException), text_of(NSDecimalNumberOverflowException),
        text_of(NSDecimalNumberUnderflowException), text_of(NSDecimalNumberDivideByZeroException));
}

static void probe_constants(void)
{
    probe_note("constant", "zero=%s same=%d", text_of(full([NSDecimalNumber zero])),
               [NSDecimalNumber zero] == [NSDecimalNumber zero]);
    probe_note("constant", "one=%s same=%d", text_of(full([NSDecimalNumber one])),
               [NSDecimalNumber one] == [NSDecimalNumber one]);
    probe_note("constant", "minimum=%s same=%d",
               text_of(full([NSDecimalNumber minimumDecimalNumber])),
               [NSDecimalNumber minimumDecimalNumber] == [NSDecimalNumber minimumDecimalNumber]);
    probe_note("constant", "maximum=%s same=%d",
               text_of(full([NSDecimalNumber maximumDecimalNumber])),
               [NSDecimalNumber maximumDecimalNumber] == [NSDecimalNumber maximumDecimalNumber]);
    probe_note("constant", "nan=%s same=%d", text_of(full([NSDecimalNumber notANumber])),
               [NSDecimalNumber notANumber] == [NSDecimalNumber notANumber]);
    probe_note("constant", "zero-is-made-zero=%d one-is-made-one=%d nan-is-made-nan=%d",
               [NSDecimalNumber zero] == decimal_from(@"0"),
               [NSDecimalNumber one] == decimal_from(@"1"),
               [NSDecimalNumber notANumber] == decimal_from(@"x"));
    probe_note("constant", "zero-on-child-class=%s one=%s", object_getClassName([PlainChild zero]),
               object_getClassName([PlainChild one]));
}

static void mantissa(unsigned long long digits, short exponent, BOOL negative)
{
    char name[96];

    snprintf(name, sizeof(name), "%llu,%d,%d", digits, exponent, negative);
    child("with-mantissa", name, ^{
      return full([[NSDecimalNumber alloc] initWithMantissa:digits
                                                   exponent:exponent
                                                 isNegative:negative]);
    });
}

static void with_decimal(const char *name, NSDecimal value)
{
    child("with-decimal", name, ^{
      return [NSString stringWithFormat:@"%@ from %@",
                                        full([[NSDecimalNumber alloc] initWithDecimal:value]),
                                        spell(value)];
    });
}

static void probe_making(void)
{
    NSDecimal flagged = make(1, 100, 0), padded = make(1, 5, 0), empty_nan = make(1, 0, 0);

    flagged._isCompact = 1;
    padded._length = 4;
    empty_nan._isNegative = 1;
    mantissa(0, 0, NO);
    mantissa(0, 0, YES);
    mantissa(0, 5, NO);
    mantissa(5, 0, NO);
    mantissa(5, 0, YES);
    mantissa(100, 0, NO);
    mantissa(100, -2, YES);
    mantissa(65536, 3, NO);
    mantissa(ULLONG_MAX, 0, NO);
    mantissa(1, 127, NO);
    mantissa(1, 128, NO);
    mantissa(10, 127, NO);
    mantissa(100, 128, NO);
    mantissa(1, 200, NO);
    mantissa(1, 256, NO);
    mantissa(1, SHRT_MAX, NO);
    mantissa(1, -128, NO);
    mantissa(10, -129, NO);
    mantissa(1, -129, NO);
    mantissa(1, -200, NO);
    mantissa(1, SHRT_MIN, NO);
    with_decimal("100", make(1, 100, 0));
    with_decimal("100-flagged", flagged);
    with_decimal("5-with-zero-words", padded);
    with_decimal("0e5", make(1, 0, 5));
    with_decimal("nan", empty_nan);
    with_decimal("-1.50", make(-1, 150, -2));
    child("with-integer", "init", ^{
      return full([[NSDecimalNumber alloc] init]);
    });
}

static void parse(NSString *text)
{
    child("parse", [[NSString stringWithFormat:@"<%@>", text] UTF8String], ^{
      return full([[NSDecimalNumber alloc] initWithString:text]);
    });
}

static void parse_with(const char *name, NSString *text, id locale)
{
    child("parse-locale", [[NSString stringWithFormat:@"%s<%@>", name, text] UTF8String], ^{
      return full([[NSDecimalNumber alloc] initWithString:text locale:locale]);
    });
}

static void probe_parse(void)
{
    static NSString *const texts[] = {
        @"0",
        @"-0",
        @"+0",
        @"1",
        @"+1",
        @"-1",
        @"--1",
        @"+-1",
        @"- 1",
        @"1.5",
        @"1.50",
        @"100",
        @"100.00",
        @"000123",
        @"0.000",
        @".5",
        @"-.5",
        @"5.",
        @".",
        @"-",
        @"+",
        @"",
        @" ",
        @" 1",
        @"  \t1",
        @"\t1",
        @"\n1",
        @"\u00a01",
        @"1 ",
        @"1 2",
        @"1x",
        @"x1",
        @"1.2.3",
        @"1,5",
        @"1,000",
        @"1_000",
        @"1e5",
        @"1E5",
        @"1e+5",
        @"1e-5",
        @"1e",
        @"1e+",
        @"1e-",
        @"1ex",
        @"1 e5",
        @"1e 5",
        @"1e5.5",
        @"1d5",
        @"e5",
        @".e5",
        @"5.e2",
        @"0e5",
        @"0x10",
        @"nan",
        @"NaN",
        @"inf",
        @"$1",
        @"\u0661\u0662",
        @"\uff11",
        @"\u22121",
        @"1e127",
        @"1e128",
        @"10e127",
        @"1e200",
        @"1e255",
        @"1e256",
        @"1e257",
        @"1e99999",
        @"1e99999999999999999999",
        @"1e-99999999999999999999",
        @"1e-128",
        @"1e-129",
        @"10e-129",
        @"1e-200",
        @"1.5e-128",
        @"0.1e128",
        @"0e999",
        @"99999999999999999999999999999999999999",
        @"340282366920938463463374607431768211455",
        @"340282366920938463463374607431768211456",
        @"340282366920938463463374607431768211459",
        @"3402823669209384634633746074317682114559",
        @"999999999999999999999999999999999999999",
        @"999999999999999999999999999999999999995",
        @"9999999999999999999999999999999999999994",
        @"1.00000000000000000000000000000000000000000000000001",
        @"0.123456789012345678901234567890123456789012345",
        @"0.66666666666666666666666666666666666666666666",
        @"100000000000000000000000000000000000000000000000000",
        @"0.00000000000000000000000000000000000000000000000001",
        @"000000000000000000000000000000000000000000000000001",
        @"123456789012345678901234567890123456789012345.678",
        @"3402823669209384634633746074317682114550e126",
        @"3402823669209384634633746074317682114550e127",
    };
    NSString *const text = @"1.234,5";

    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++)
        parse(texts[i]);
    parse([@"0." stringByPaddingToLength:131 withString:@"0" startingAtIndex:0]);
    parse([[@"0." stringByPaddingToLength:129 withString:@"0"
                          startingAtIndex:0] stringByAppendingString:@"1"]);
    parse([[@"0." stringByPaddingToLength:130 withString:@"0"
                          startingAtIndex:0] stringByAppendingString:@"1"]);
    parse([@"1" stringByPaddingToLength:128 withString:@"0" startingAtIndex:0]);
    parse([@"1" stringByPaddingToLength:129 withString:@"0" startingAtIndex:0]);
    parse([@"9" stringByPaddingToLength:300 withString:@"9" startingAtIndex:0]);
    child("parse", "nil", ^{
      return with_log(^{
        return full([[NSDecimalNumber alloc] initWithString:nothing]);
      });
    });
    child("parse", "class-method-nil", ^{
      return with_log(^{
        return full([NSDecimalNumber decimalNumberWithString:nothing]);
      });
    });
    child("parse", "nul-inside", ^{
      return full(decimal_from([NSString stringWithFormat:@"12%C3", (unichar)0]));
    });
    child("parse", "not-a-string", ^{
      return full(decimal_from((NSString *)(id) @5));
    });
    parse_with("nil", @"1.5", nil);
    parse_with("nil", @"1,5", nil);
    parse_with("dictionary-comma", @"1,5", @{NSLocaleDecimalSeparator : @","});
    parse_with("dictionary-comma", @"1.5", @{NSLocaleDecimalSeparator : @","});
    parse_with("dictionary-long", @"1::5", @{NSLocaleDecimalSeparator : @"::"});
    parse_with("dictionary-long", @"1:5", @{NSLocaleDecimalSeparator : @"::"});
    parse_with("dictionary-empty", @"1.5", @{});
    parse_with("dictionary-empty-separator", @"1.5", @{NSLocaleDecimalSeparator : @""});
    parse_with("dictionary-grouping", @"1.234,5",
               @{NSLocaleDecimalSeparator : @",", NSLocaleGroupingSeparator : @"."});
    parse_with("de_DE", @"1,5", [NSLocale localeWithLocaleIdentifier:@"de_DE"]);
    parse_with("de_DE", @"1.5", [NSLocale localeWithLocaleIdentifier:@"de_DE"]);
    parse_with("de_DE", text, [NSLocale localeWithLocaleIdentifier:@"de_DE"]);
    parse_with("ar_EG", @"1\u066b5", [NSLocale localeWithLocaleIdentifier:@"ar_EG"]);
    parse_with("en_US_POSIX", @"1.5", [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"]);
    parse_with("a-string", @"1.5", @"de_DE");
}

static void probe_texts(void)
{
    static NSString *const texts[] = {@"0",       @"-1.5",       @"100",   @"1e10",    @"1e38",
                                      @"1e39",    @"1e-10",      @"1e127", @"-1e-128", @"0.1",
                                      @"1234567", @"123456.789", @"x"};
    NSDecimalNumber *const value = decimal_from(@"-1234567.5");

    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        NSDecimalNumber *const number = decimal_from(texts[i]);

        probe_note("text", "case=%s description=%s string=%s nil-locale=%s", text_of(texts[i]),
                   text_of([number description]), text_of([number stringValue]),
                   text_of([number descriptionWithLocale:nil]));
    }
    probe_note("text", "debug=%s format=%s", text_of(without_addresses([value debugDescription])),
               text_of([NSString stringWithFormat:@"%@", value]));
    attempt("text-locale", "dictionary-comma", ^{
      return [value descriptionWithLocale:@{NSLocaleDecimalSeparator : @","}];
    });
    attempt("text-locale", "de_DE", ^{
      return [value descriptionWithLocale:[NSLocale localeWithLocaleIdentifier:@"de_DE"]];
    });
    attempt("text-locale", "ar_EG", ^{
      return [value descriptionWithLocale:[NSLocale localeWithLocaleIdentifier:@"ar_EG"]];
    });
    attempt("text-locale", "localized-string", ^{
      return
          [[NSString alloc] initWithFormat:@"%@"
                                    locale:[NSLocale localeWithLocaleIdentifier:@"de_DE"], value];
    });
}

static void probe_conversions(void)
{
    static NSString *const texts[] = {
        @"0",
        @"1",
        @"-1",
        @"0.1",
        @"0.5",
        @"0.9",
        @"-0.9",
        @"1.5",
        @"-1.5",
        @"2.5",
        @"127",
        @"128",
        @"-128",
        @"-129",
        @"255",
        @"256",
        @"300.7",
        @"-300.7",
        @"32768",
        @"65536",
        @"2147483647",
        @"2147483648",
        @"-2147483648",
        @"-2147483649",
        @"4294967295",
        @"4294967296",
        @"4294967301",
        @"9007199254740993",
        @"9223372036854775807",
        @"9223372036854775808",
        @"-9223372036854775808",
        @"-9223372036854775809",
        @"18446744073709551615",
        @"18446744073709551616",
        @"18446744073709551621",
        @"9223372036854775807.9",
        @"18446744073709551615.9",
        @"92233720368547758079e-1",
        @"0.333333333333333333333333333333333333333",
        @"1.00000000000000000000000000000000000001",
        @"123456789012345678901234567890",
        @"-123456789012345678901234567890",
        @"1e19",
        @"1e20",
        @"5e18",
        @"1e22",
        @"1e23",
        @"1.1",
        @"3.14159265358979323846",
        @"1e39",
        @"1e100",
        @"1e127",
        @"1e-5",
        @"1e-7",
        @"1e-40",
        @"1e-46",
        @"1e-128",
        @"-1e-128",
        @"340282366920938463463374607431768211455e127",
        @"x",
    };

    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        NSString *const text = texts[i];

        child("convert", [text UTF8String], ^{
          NSDecimalNumber *const value = decimal_from(text);
          signed char volatile const tiny = [value charValue];
          unsigned char volatile const byte = [value unsignedCharValue];
          short volatile const small = [value shortValue];
          unsigned short volatile const pair = [value unsignedShortValue];
          return [NSString
              stringWithFormat:@"char=%d uchar=%u short=%d ushort=%u int=%d uint=%u long=%ld "
                               @"ulong=%lu longlong=%lld ulonglong=%llu integer=%ld uinteger=%lu "
                               @"bool=%d float=%a (%.9g) double=%a (%.17g)",
                               tiny, byte, small, pair, [value intValue], [value unsignedIntValue],
                               [value longValue], [value unsignedLongValue], [value longLongValue],
                               [value unsignedLongLongValue], (long)[value integerValue],
                               (unsigned long)[value unsignedIntegerValue], [value boolValue],
                               (double)[value floatValue], (double)[value floatValue],
                               [value doubleValue], [value doubleValue]];
        });
    }
    probe_note("convert-type", "decimal=%s zero=%s nan=%s", [decimal_from(@"5") objCType],
               [[NSDecimalNumber zero] objCType], [[NSDecimalNumber notANumber] objCType]);
    child("convert-type", "getValue", ^{
      double value = 0;
      [decimal_from(@"2.5") getValue:&value size:sizeof(value)];
      return [NSString stringWithFormat:@"%a", value];
    });
    child("convert-type", "getValue-wrong-size", ^{
      float value = 0;
      [decimal_from(@"2.5") getValue:&value size:sizeof(value)];
      return [NSString stringWithFormat:@"%a", (double)value];
    });
}

static void relate(const char *name, id one, id two)
{
    child("relate", name, ^{
      return [NSString stringWithFormat:@"equal=%d,%d number=%d,%d compare=%ld,%ld cfequal=%d,%d "
                                        @"cfcompare=%ld,%ld same-hash=%d",
                                        [one isEqual:two], [two isEqual:one],
                                        [one isEqualToNumber:two], [two isEqualToNumber:one],
                                        (long)[(NSNumber *)one compare:two],
                                        (long)[(NSNumber *)two compare:one],
                                        CFEqual((__bridge CFTypeRef)one, (__bridge CFTypeRef)two),
                                        CFEqual((__bridge CFTypeRef)two, (__bridge CFTypeRef)one),
                                        (long)CFNumberCompare((__bridge CFNumberRef)one,
                                                              (__bridge CFNumberRef)two, NULL),
                                        (long)CFNumberCompare((__bridge CFNumberRef)two,
                                                              (__bridge CFNumberRef)one, NULL),
                                        [one hash] == [two hash]];
    });
}

static void probe_relations(void)
{
    static NSString *const hashed[] = {@"0",
                                       @"1",
                                       @"-1",
                                       @"2",
                                       @"100",
                                       @"1.25",
                                       @"0.5",
                                       @"0.1",
                                       @"-0.1",
                                       @"1e10",
                                       @"1e19",
                                       @"1e20",
                                       @"1e30",
                                       @"1e-128",
                                       @"1e127",
                                       @"9007199254740993",
                                       @"9223372036854775807",
                                       @"9223372036854775808",
                                       @"18446744073709551615",
                                       @"-1e30",
                                       @"x"};
    NSDecimalNumber *const nan = [NSDecimalNumber notANumber];
    NSDecimalNumber *const one = [NSDecimalNumber one];

    for (size_t i = 0; i < sizeof(hashed) / sizeof(hashed[0]); i++) {
        NSDecimalNumber *const value = decimal_from(hashed[i]);

        probe_note("hash",
                   "case=%s hash=%016lx cfhash=%016lx double-hash=%016lx longlong-hash=%016lx",
                   text_of(hashed[i]), (unsigned long)[value hash],
                   (unsigned long)CFHash((__bridge CFTypeRef)value),
                   (unsigned long)[[NSNumber numberWithDouble:[value doubleValue]] hash],
                   (unsigned long)[[NSNumber numberWithLongLong:[value longLongValue]] hash]);
    }
    relate("1-int1", one, [NSNumber numberWithInt:1]);
    relate("1-double1", one, [NSNumber numberWithDouble:1]);
    relate("1-true", one, [NSNumber numberWithBool:YES]);
    relate("1-made-1", one, decimal_from(@"1.00"));
    relate("2.5-double2.5", decimal_from(@"2.5"), [NSNumber numberWithDouble:2.5]);
    relate("0.1-double0.1", decimal_from(@"0.1"), [NSNumber numberWithDouble:0.1]);
    relate("0.1-float0.1", decimal_from(@"0.1"), [NSNumber numberWithFloat:0.1F]);
    relate("0.3-double0.3", decimal_from(@"0.3"), [NSNumber numberWithDouble:0.3]);
    relate("0.3-double0.1+0.2", decimal_from(@"0.3"), [NSNumber numberWithDouble:0.1 + 0.2]);
    relate("2^53+1-longlong", decimal_from(@"9007199254740993"),
           [NSNumber numberWithLongLong:9007199254740993LL]);
    relate("2^53+1-longlong2^53", decimal_from(@"9007199254740993"),
           [NSNumber numberWithLongLong:9007199254740992LL]);
    relate("2^53+1-double2^53", decimal_from(@"9007199254740993"),
           [NSNumber numberWithDouble:0x1p53]);
    relate("2^64-1-ulonglong", decimal_from(@"18446744073709551615"),
           [NSNumber numberWithUnsignedLongLong:ULLONG_MAX]);
    relate("2^64-ulonglong2^64-1", decimal_from(@"18446744073709551616"),
           [NSNumber numberWithUnsignedLongLong:ULLONG_MAX]);
    relate("38-digits-apart", decimal_from(@"1.0000000000000000000000000000000000001"), one);
    relate("38-digits-double1", decimal_from(@"1.0000000000000000000000000000000000001"),
           [NSNumber numberWithDouble:1]);
    relate("5-int7", decimal_from(@"5"), [NSNumber numberWithInt:7]);
    relate("-5-int-5", decimal_from(@"-5"), [NSNumber numberWithInt:-5]);
    relate("nan-nan", nan, nan);
    relate("nan-made-nan", nan, decimal_from(@"x"));
    relate("nan-1", nan, one);
    relate("nan-minus1", nan, decimal_from(@"-1"));
    relate("nan-int1", nan, [NSNumber numberWithInt:1]);
    relate("nan-int0", nan, [NSNumber numberWithInt:0]);
    relate("nan-double-nan", nan, [NSNumber numberWithDouble:NAN]);
    relate("1-double-nan", one, [NSNumber numberWithDouble:NAN]);
    relate("0-double-nan", [NSDecimalNumber zero], [NSNumber numberWithDouble:NAN]);
    relate("maximum-infinity", [NSDecimalNumber maximumDecimalNumber],
           [NSNumber numberWithDouble:INFINITY]);
    relate("1-double1e300", one, [NSNumber numberWithDouble:1e300]);
    relate("0-double-minus0", [NSDecimalNumber zero], [NSNumber numberWithDouble:-0.0]);
    relate("0-false", [NSDecimalNumber zero], [NSNumber numberWithBool:NO]);
    child("relate", "with-string", ^{
      return [NSString stringWithFormat:@"%d", [one isEqual:@"1"]];
    });
    child("relate", "equal-nil", ^{
      return [NSString stringWithFormat:@"%d", [one isEqual:nothing]];
    });
    child("relate", "equal-to-number-nil", ^{
      return [NSString stringWithFormat:@"%d", [one isEqualToNumber:nothing]];
    });
    child("relate", "compare-nil", ^{
      return [NSString stringWithFormat:@"%ld", (long)[one compare:nothing]];
    });
    child("relate", "zero-compare-nil", ^{
      return [NSString stringWithFormat:@"%ld", (long)[[NSDecimalNumber zero] compare:nothing]];
    });
    child("relate", "nan-compare-nil", ^{
      return [NSString stringWithFormat:@"%ld", (long)[nan compare:nothing]];
    });
    child("relate", "number-child", ^{
      RootChild *const five = [[RootChild alloc] init];
      return [NSString stringWithFormat:@"compare=%ld equal=%d",
                                        (long)[decimal_from(@"5") compare:five],
                                        [decimal_from(@"5") isEqual:five]];
    });
}

static void bridge(NSString *text)
{
    child("bridge", [text UTF8String], ^{
      CFNumberRef const cf = (__bridge CFNumberRef)decimal_from(text);
      long long wide = 77;
      int narrow = 77;
      double real = 77;
      float single = 77;
      signed char tiny = 77;
      Boolean const got_wide = CFNumberGetValue(cf, kCFNumberSInt64Type, &wide);
      Boolean const got_narrow = CFNumberGetValue(cf, kCFNumberSInt32Type, &narrow);
      Boolean const got_real = CFNumberGetValue(cf, kCFNumberFloat64Type, &real);
      Boolean const got_single = CFNumberGetValue(cf, kCFNumberFloat32Type, &single);
      Boolean const got_tiny = CFNumberGetValue(cf, kCFNumberSInt8Type, &tiny);
      NSString *const description = CFBridgingRelease(CFCopyDescription(cf));
      return [NSString
          stringWithFormat:@"is-cfnumber=%d type=%ld size=%ld is-float=%d s64=%d,%lld s32=%d,%d "
                           @"f64=%d,%a f32=%d,%a s8=%d,%d description=<%@>",
                           CFGetTypeID(cf) == CFNumberGetTypeID(), (long)CFNumberGetType(cf),
                           (long)CFNumberGetByteSize(cf), CFNumberIsFloatType(cf), got_wide, wide,
                           got_narrow, narrow, got_real, real, got_single, (double)single, got_tiny,
                           tiny, description];
    });
}

static NSDecimalNumberHandler *handler(NSRoundingMode mode, short scale, BOOL exact, BOOL over,
                                       BOOL under, BOOL zero)
{
    return [NSDecimalNumberHandler decimalNumberHandlerWithRoundingMode:mode
                                                                  scale:scale
                                                       raiseOnExactness:exact
                                                        raiseOnOverflow:over
                                                       raiseOnUnderflow:under
                                                    raiseOnDivideByZero:zero];
}

static NSDecimalNumber *operate(size_t operation, NSDecimalNumber *left, NSDecimalNumber *right,
                                id<NSDecimalNumberBehaviors> behavior)
{
    switch (operation) {
    case 0:
        return [left decimalNumberByAdding:right withBehavior:behavior];
    case 1:
        return [left decimalNumberBySubtracting:right withBehavior:behavior];
    case 2:
        return [left decimalNumberByMultiplyingBy:right withBehavior:behavior];
    case 3:
        return [left decimalNumberByDividingBy:right withBehavior:behavior];
    case 4:
        return [left decimalNumberByRaisingToPower:[right unsignedIntegerValue]
                                      withBehavior:behavior];
    case 5:
        return [left decimalNumberByMultiplyingByPowerOf10:[right shortValue]
                                              withBehavior:behavior];
    default:
        return [left decimalNumberByRoundingAccordingToBehavior:behavior];
    }
}

static NSDecimalNumber *operate_plainly(size_t operation, NSDecimalNumber *left,
                                        NSDecimalNumber *right)
{
    switch (operation) {
    case 0:
        return [left decimalNumberByAdding:right];
    case 1:
        return [left decimalNumberBySubtracting:right];
    case 2:
        return [left decimalNumberByMultiplyingBy:right];
    case 3:
        return [left decimalNumberByDividingBy:right];
    case 4:
        return [left decimalNumberByRaisingToPower:[right unsignedIntegerValue]];
    default:
        return [left decimalNumberByMultiplyingByPowerOf10:[right shortValue]];
    }
}

static const char *const operation_names[] = {"add",   "subtract",    "multiply", "divide",
                                              "power", "power-of-10", "round"};

@interface Recorder : NSObject <NSDecimalNumberBehaviors>
@property NSRoundingMode mode;
@property short places;
@property NSDecimalNumber *answer;
@property NSMutableString *log;
@end
@implementation Recorder
- (NSRoundingMode)roundingMode
{
    [[self log] appendString:@" mode"];
    return [self mode];
}
- (short)scale
{
    [[self log] appendString:@" scale"];
    return [self places];
}
- (NSDecimalNumber *)exceptionDuringOperation:(SEL)operation
                                        error:(NSCalculationError)error
                                  leftOperand:(NSDecimalNumber *)left
                                 rightOperand:(NSDecimalNumber *)right
{
    [[self log] appendFormat:@" exception(%s,%lu,%s %@,%s %@)",
                             operation != NULL ? sel_getName(operation) : "NULL",
                             (unsigned long)error, left != nil ? object_getClassName(left) : "nil",
                             left, right != nil ? object_getClassName(right) : "nil", right];
    return [self answer];
}
@end

static const struct {
    const char *name;
    size_t operation;
    __unsafe_unretained NSString *left, *right;
} work[] = {
    {"add", 0, @"1.005", @"2.005"},
    {"add-same-digits", 0, @"1.25", @"2.25"},
    {"add-lossy", 0, @"1e60", @"1"},
    {"add-overflow", 0, @"340282366920938463463374607431768211455e127",
     @"340282366920938463463374607431768211455e127"},
    {"add-nan", 0, @"x", @"1"},
    {"subtract", 1, @"5", @"7.555"},
    {"subtract-lossy", 1, @"1e60", @"1"},
    {"multiply", 2, @"1.15", @"1.5"},
    {"multiply-exact", 2, @"3", @"4"},
    {"multiply-long", 2, @"1.1234567890123456789012345", @"1.1234567890123456789012345"},
    {"multiply-overflow", 2, @"1e100", @"1e100"},
    {"multiply-underflow", 2, @"1e-100", @"1e-100"},
    {"multiply-nan", 2, @"1", @"x"},
    {"divide", 3, @"1", @"3"},
    {"divide-exact", 3, @"1", @"4"},
    {"divide-by-zero", 3, @"1", @"0"},
    {"divide-zero-by-zero", 3, @"0", @"0"},
    {"divide-overflow", 3, @"1e100", @"1e-100"},
    {"divide-underflow", 3, @"1e-100", @"1e100"},
    {"divide-nan", 3, @"x", @"0"},
    {"power", 4, @"1.1", @"3"},
    {"power-0", 4, @"5", @"0"},
    {"power-overflow", 4, @"10", @"200"},
    {"power-nan", 4, @"x", @"2"},
    {"power-of-10", 5, @"1.555", @"1"},
    {"power-of-10-overflow", 5, @"1", @"200"},
    {"power-of-10-underflow", 5, @"1", @"-200"},
    {"round", 6, @"2.345", @"0"},
    {"round-nothing", 6, @"2.3", @"0"},
    {"round-nan", 6, @"x", @"0"},
    {"round-to-zero", 6, @"0.001", @"0"},
};

static void probe_arithmetic(void)
{
    NSDecimalNumber *const other = decimal_from(@"42");

    for (size_t i = 0; i < sizeof(work) / sizeof(work[0]); i++) {
        size_t const operation = work[i].operation;
        NSDecimalNumber *const left = decimal_from(work[i].left), *const right =
                                                                      decimal_from(work[i].right);

        if (operation < 6) {
            child("arithmetic", work[i].name, ^{
              return full(operate_plainly(operation, left, right));
            });
        }
        child("arithmetic-nil-behavior", work[i].name, ^{
          return full(operate(operation, left, right, nil));
        });
        child("arithmetic-raise-all", work[i].name, ^{
          return full(operate(operation, left, right,
                              handler(NSRoundPlain, NSDecimalNoScale, YES, YES, YES, YES)));
        });
        child("arithmetic-raise-all-scale-2", work[i].name, ^{
          return full(
              operate(operation, left, right, handler(NSRoundPlain, 2, YES, YES, YES, YES)));
        });
        child("arithmetic-raise-none", work[i].name, ^{
          return full(operate(operation, left, right, handler(NSRoundUp, 2, NO, NO, NO, NO)));
        });
        child("arithmetic-recorded", work[i].name, ^{
          Recorder *const recorder = [[Recorder alloc] init];
          [recorder setMode:NSRoundDown];
          [recorder setPlaces:2];
          [recorder setLog:[NSMutableString string]];
          NSDecimalNumber *const nil_answer = operate(operation, left, right, recorder);
          NSString *const first = [[recorder log] copy];
          [recorder setAnswer:other];
          [recorder setLog:[NSMutableString string]];
          NSDecimalNumber *const answer = operate(operation, left, right, recorder);
          return [NSString stringWithFormat:@"%@ log=[%@ ] then=%@", full(nil_answer), first,
                                            answer == other ? @"the-answer" : full(answer)];
        });
        child("arithmetic-recorded-no-scale", work[i].name, ^{
          Recorder *const recorder = [[Recorder alloc] init];
          [recorder setPlaces:NSDecimalNoScale];
          [recorder setLog:[NSMutableString string]];
          NSDecimalNumber *const result = operate(operation, left, right, recorder);
          return [NSString stringWithFormat:@"%@ log=[%@ ]", full(result), [recorder log]];
        });
    }
    for (size_t i = 0; i < 4; i++) {
        child("arithmetic-nil-operand", operation_names[i], ^{
          return full(operate_plainly(i, [NSDecimalNumber one], nothing));
        });
        child("arithmetic-number-operand", operation_names[i], ^{
          return full(operate_plainly(i, [NSDecimalNumber one],
                                      (NSDecimalNumber *)[NSNumber numberWithDouble:0.1]));
        });
    }
    child("arithmetic-identity", "round-without-change", ^{
      NSDecimalNumber *const value = decimal_from(@"2.3");
      return [NSString
          stringWithFormat:@"%d", [value decimalNumberByRoundingAccordingToBehavior:nil] == value];
    });
    child("arithmetic-identity", "add-zero", ^{
      NSDecimalNumber *const value = decimal_from(@"2.3");
      return [NSString
          stringWithFormat:@"%d", [value decimalNumberByAdding:[NSDecimalNumber zero]] == value];
    });
    child("arithmetic-behavior", "not-a-behavior", ^{
      return full([[NSDecimalNumber one] decimalNumberByAdding:[NSDecimalNumber one]
                                                  withBehavior:(id)[[NSObject alloc] init]]);
    });
}

static NSString *settings(id<NSDecimalNumberBehaviors> behavior)
{
    return [NSString stringWithFormat:@"%s mode=%lu scale=%d", object_getClassName(behavior),
                                      (unsigned long)[behavior roundingMode], [behavior scale]];
}

static void *read_default(void *seen)
{
    @autoreleasepool {
        *(BOOL *)seen = (id)[NSDecimalNumber defaultBehavior] ==
                        (id)[NSDecimalNumberHandler defaultDecimalNumberHandler];
    }
    return NULL;
}

static void probe_behaviors(void)
{
    NSDecimalNumberHandler *const standard = [NSDecimalNumberHandler defaultDecimalNumberHandler];
    NSDecimalNumberHandler *const two = handler(NSRoundUp, 2, NO, YES, NO, YES);
    NSDecimalNumberHandler *const two_again = handler(NSRoundUp, 2, NO, YES, NO, YES);
    static const char *const errors[] = {"none", "precision", "underflow", "overflow", "zero", "5"};
    static const short scales[] = {0, 127, 128, -128, SHRT_MAX, SHRT_MIN, -1};

    probe_note("default", "handler=%s same=%d behavior=%s behavior-is-handler=%d",
               text_of(settings(standard)),
               standard == [NSDecimalNumberHandler defaultDecimalNumberHandler],
               text_of(settings([NSDecimalNumber defaultBehavior])),
               (id)[NSDecimalNumber defaultBehavior] == (id)standard);
    child("default", "set-to-own", ^{
      BOOL other_thread_has_standard = NO;
      pthread_t thread;
      NSDecimalNumber *const third =
          [[NSDecimalNumber one] decimalNumberByDividingBy:decimal_from(@"3")];

      [NSDecimalNumber setDefaultBehavior:two];
      must(pthread_create(&thread, NULL, read_default, &other_thread_has_standard) == 0, "pthread");
      pthread_join(thread, NULL);
      return [NSString
          stringWithFormat:@"before=%@ after=%@ nil-behavior=%@ round-nil=%@ is-set=%d "
                           @"default-handler-same=%d other-thread-has-standard=%d",
                           third,
                           [[NSDecimalNumber one] decimalNumberByDividingBy:decimal_from(@"3")],
                           [[NSDecimalNumber one] decimalNumberByDividingBy:decimal_from(@"3")
                                                               withBehavior:nil],
                           [third decimalNumberByRoundingAccordingToBehavior:nil],
                           (id)[NSDecimalNumber defaultBehavior] == (id)two,
                           [NSDecimalNumberHandler defaultDecimalNumberHandler] == standard,
                           other_thread_has_standard];
    });
    child("default", "set-to-nil", ^{
      [NSDecimalNumber setDefaultBehavior:two];
      [NSDecimalNumber setDefaultBehavior:nothing];
      return
          [NSString stringWithFormat:@"%d", (id)[NSDecimalNumber defaultBehavior] == (id)standard];
    });
    child("default", "set-is-retained", ^{
      __weak id seen;
      @autoreleasepool {
          Recorder *const recorder = [[Recorder alloc] init];
          seen = recorder;
          [NSDecimalNumber setDefaultBehavior:recorder];
      }
      return [NSString stringWithFormat:@"%d", seen != nil];
    });
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        NSDecimalNumber *const one = [NSDecimalNumber one];
        SEL const selector = @selector(decimalNumberByAdding:);

        child("handler-error", errors[i], ^{
          return full([handler(NSRoundPlain, 0, YES, YES, YES, YES)
              exceptionDuringOperation:selector
                                 error:i
                           leftOperand:one
                          rightOperand:one]);
        });
        child("handler-error-default", errors[i], ^{
          return full([standard exceptionDuringOperation:selector
                                                   error:i
                                             leftOperand:one
                                            rightOperand:one]);
        });
        child("handler-error-ignored", errors[i], ^{
          return full([handler(NSRoundPlain, 0, NO, NO, NO, NO) exceptionDuringOperation:selector
                                                                                   error:i
                                                                             leftOperand:one
                                                                            rightOperand:one]);
        });
    }
    for (size_t i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
        probe_note("handler-setting", "scale=%d gives=%s", scales[i],
                   text_of(settings(handler(NSRoundBankers, scales[i], NO, NO, NO, NO))));
    }
    probe_note("handler-setting", "mode=7 gives=%s",
               text_of(settings(handler((NSRoundingMode)7, 0, NO, NO, NO, NO))));
    probe_note("handler-setting", "mode=9 gives=%s",
               text_of(settings(handler((NSRoundingMode)9, 0, NO, NO, NO, NO))));
    child("handler-setting", "init", ^{
      return settings([[NSDecimalNumberHandler alloc] init]);
    });
    child("handler-setting", "init-raises", ^{
      return full([[[NSDecimalNumberHandler alloc] init]
          exceptionDuringOperation:@selector(decimalNumberByAdding:)
                             error:NSCalculationOverflow
                       leftOperand:[NSDecimalNumber one]
                      rightOperand:[NSDecimalNumber one]]);
    });
    probe_note("handler-object", "same-settings-equal=%d itself=%d hash-same=%d description=%s",
               [two isEqual:two_again], [two isEqual:two], [two hash] == [two_again hash],
               text_of(without_addresses([two description])));
    child("handler-object", "copy", ^{
      return [NSString stringWithFormat:@"%d", [two copy] == two];
    });
}

static NSString *number_decimal(NSNumber *number)
{
    return spell([number decimalValue]);
}

#define NUMBER_DECIMAL(Name, value)                                                                \
    child("number-decimal", #Name "(" #value ")", ^{                                               \
      return number_decimal([NSNumber numberWith##Name:value]);                                    \
    })

static uint64_t state = 0x9e3779b97f4a7c15ULL;

static uint64_t next_random(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static void probe_number_decimals(void)
{
    static const double doubles[] = {
        0.0,
        -0.0,
        1,
        -1,
        0.5,
        0.25,
        0.1,
        0.2,
        0.3,
        0.7,
        1.1,
        1.0 / 3,
        2.0 / 3,
        -1.0 / 3,
        1e-5,
        1e-7,
        1.5e-7,
        1e10,
        1e15,
        1e16,
        1e17,
        1e18,
        1e19,
        1e20,
        1e21,
        1e22,
        1e23,
        1e30,
        1e37,
        1e38,
        1e39,
        1e100,
        1e126,
        1e127,
        1e128,
        1e143,
        1e144,
        1e145,
        1e146,
        1e147,
        1e148,
        1e165,
        1e166,
        1e167,
        1e200,
        -1e200,
        1e-100,
        1e-108,
        1e-109,
        1e-110,
        1e-111,
        1e-112,
        1e-126,
        1e-127,
        1e-128,
        1e-129,
        1e-130,
        1e-144,
        1e-145,
        1e-146,
        1e-200,
        -1e-200,
        NAN,
        INFINITY,
        -INFINITY,
        DBL_MIN,
        DBL_MAX,
        -DBL_MAX,
        0x1p-1074,
        0x1p53,
        0x1p53 + 2,
        0x1p62,
        0x1p63,
        0x1p64,
        0x1p65,
        123456789.123456789,
        3.141592653589793,
        2.718281828459045,
        1234.5678,
        100,
        1000,
        1234567890123456789.0,
        0.30000000000000004,
        9.95,
        1e-3,
        4.35,
        1.005,
        999999999999999.9,
        0.1 + 0.7,
    };
    static const float floats[] = {0.1F, 0.5F, 1.0F / 3, 1e10F, 1e-10F, 16777216.0F, 3.4e38F, NAN};

    NUMBER_DECIMAL(Bool, YES);
    NUMBER_DECIMAL(Bool, NO);
    NUMBER_DECIMAL(Char, 0);
    NUMBER_DECIMAL(Char, CHAR_MIN);
    NUMBER_DECIMAL(Char, 100);
    NUMBER_DECIMAL(UnsignedChar, 255);
    NUMBER_DECIMAL(Short, SHRT_MIN);
    NUMBER_DECIMAL(UnsignedShort, 65535);
    NUMBER_DECIMAL(Int, INT_MIN);
    NUMBER_DECIMAL(Int, 1000);
    NUMBER_DECIMAL(UnsignedInt, UINT_MAX);
    NUMBER_DECIMAL(Long, LONG_MIN);
    NUMBER_DECIMAL(LongLong, 0);
    NUMBER_DECIMAL(LongLong, 1000000000000000000LL);
    NUMBER_DECIMAL(LongLong, LLONG_MAX);
    NUMBER_DECIMAL(LongLong, LLONG_MIN);
    NUMBER_DECIMAL(UnsignedLongLong, 9223372036854775808ULL);
    NUMBER_DECIMAL(UnsignedLongLong, 10000000000000000000ULL);
    NUMBER_DECIMAL(UnsignedLongLong, ULLONG_MAX);
    for (size_t i = 0; i < sizeof(doubles) / sizeof(doubles[0]); i++) {
        double const value = doubles[i];
        char name[64];

        snprintf(name, sizeof(name), "double(%a,%.17g)", value, value);
        child("number-decimal", name, ^{
          return
              [NSString stringWithFormat:@"%@ class-method=%@",
                                         number_decimal([NSNumber numberWithDouble:value]),
                                         number_decimal([NSDecimalNumber numberWithDouble:value])];
        });
    }
    for (size_t i = 0; i < sizeof(floats) / sizeof(floats[0]); i++) {
        float const value = floats[i];
        char name[64];

        snprintf(name, sizeof(name), "float(%a,%.9g)", (double)value, (double)value);
        child("number-decimal", name, ^{
          return number_decimal([NSNumber numberWithFloat:value]);
        });
    }
    for (int i = 0; i < 60; i++) {
        uint64_t const bits = next_random();
        int const exponent = (int)(next_random() % 240) - 120;
        double const value = ldexp((double)(bits >> 11), exponent - 53);
        char name[64];

        snprintf(name, sizeof(name), "random(%a,%.17g)", value, value);
        child("number-decimal", name, ^{
          return
              [NSString stringWithFormat:@"%@ class-method=%@",
                                         number_decimal([NSNumber numberWithDouble:value]),
                                         number_decimal([NSDecimalNumber numberWithDouble:value])];
        });
    }
    child("number-decimal", "decimal-number(1.50)", ^{
      return number_decimal(decimal_from(@"1.50"));
    });
    child("number-decimal", "decimal-number(nan)", ^{
      return number_decimal([NSDecimalNumber notANumber]);
    });
    child("number-decimal", "number-child", ^{
      return number_decimal([[RootChild alloc] init]);
    });
}

static void probe_class_methods(void)
{
    child("class-method", "Bool", ^{
      return full([NSDecimalNumber numberWithBool:YES]);
    });
    child("class-method", "Char", ^{
      return full([NSDecimalNumber numberWithChar:-5]);
    });
    child("class-method", "UnsignedChar", ^{
      return full([NSDecimalNumber numberWithUnsignedChar:200]);
    });
    child("class-method", "Short", ^{
      return full([NSDecimalNumber numberWithShort:-300]);
    });
    child("class-method", "UnsignedShort", ^{
      return full([NSDecimalNumber numberWithUnsignedShort:65535]);
    });
    child("class-method", "Int", ^{
      return full([NSDecimalNumber numberWithInt:-100]);
    });
    child("class-method", "Int-minimum", ^{
      return full([NSDecimalNumber numberWithInt:INT_MIN]);
    });
    child("class-method", "UnsignedInt", ^{
      return full([NSDecimalNumber numberWithUnsignedInt:UINT_MAX]);
    });
    child("class-method", "Long", ^{
      return full([NSDecimalNumber numberWithLong:LONG_MIN]);
    });
    child("class-method", "UnsignedLong", ^{
      return full([NSDecimalNumber numberWithUnsignedLong:ULONG_MAX]);
    });
    child("class-method", "LongLong", ^{
      return full([NSDecimalNumber numberWithLongLong:LLONG_MIN]);
    });
    child("class-method", "UnsignedLongLong", ^{
      return full([NSDecimalNumber numberWithUnsignedLongLong:ULLONG_MAX]);
    });
    child("class-method", "Integer", ^{
      return full([NSDecimalNumber numberWithInteger:NSIntegerMin]);
    });
    child("class-method", "UnsignedInteger", ^{
      return full([NSDecimalNumber numberWithUnsignedInteger:NSUIntegerMax]);
    });
    child("class-method", "Float", ^{
      return full([NSDecimalNumber numberWithFloat:0.1F]);
    });
    child("class-method", "Double", ^{
      return full([NSDecimalNumber numberWithDouble:0.1]);
    });
    child("class-method", "Double-nan", ^{
      return full([NSDecimalNumber numberWithDouble:NAN]);
    });
    child("class-method", "Double-1e200", ^{
      return full([NSDecimalNumber numberWithDouble:1e200]);
    });
    child("instance-method", "initWithInt", ^{
      return full([[NSDecimalNumber alloc] initWithInt:-100]);
    });
    child("instance-method", "initWithDouble", ^{
      return full([[NSDecimalNumber alloc] initWithDouble:0.1]);
    });
    child("instance-method", "initWithBool", ^{
      return full([[NSDecimalNumber alloc] initWithBool:YES]);
    });
    child("instance-method", "initWithUnsignedLongLong", ^{
      return full([[NSDecimalNumber alloc] initWithUnsignedLongLong:ULLONG_MAX]);
    });
    child("instance-method", "initWithBytes", ^{
      double const half = 0.5;
      return full([[NSDecimalNumber alloc] initWithBytes:&half objCType:"d"]);
    });
    child("class-method", "valueWithBytes", ^{
      double const half = 0.5;
      return full([NSDecimalNumber valueWithBytes:&half objCType:"d"]);
    });
}

static void probe_subclasses(void)
{
    child("copy", "same", ^{
      NSDecimalNumber *const value = decimal_from(@"1.25");
      return [NSString stringWithFormat:@"%d", [value copy] == value];
    });
    child("copy", "child-same", ^{
      PlainChild *const value = [[PlainChild alloc] init];
      return [NSString stringWithFormat:@"%d %@", [value copy] == value, full([value copy])];
    });
    child("subclass", "alloc", ^{
      return [NSString stringWithFormat:@"%s size=%zu", object_getClassName([PlainChild alloc]),
                                        class_getInstanceSize([PlainChild class])];
    });
    child("subclass", "init", ^{
      return full([[PlainChild alloc] init]);
    });
    child("subclass", "initWithString", ^{
      return full([[PlainChild alloc] initWithString:@"1.25"]);
    });
    child("subclass", "initWithDecimal", ^{
      return full([[PlainChild alloc] initWithDecimal:make(1, 125, -2)]);
    });
    child("subclass", "initWithMantissa", ^{
      return full([[PlainChild alloc] initWithMantissa:125 exponent:-2 isNegative:NO]);
    });
    child("subclass", "decimalNumberWithString", ^{
      return full([PlainChild decimalNumberWithString:@"1.25"]);
    });
    child("subclass", "decimalNumberWithDecimal", ^{
      return full([PlainChild decimalNumberWithDecimal:make(1, 125, -2)]);
    });
    child("subclass", "numberWithInt", ^{
      return full([PlainChild numberWithInt:5]);
    });
    child("subclass", "add", ^{
      PlainChild *const value = [[PlainChild alloc] init];
      return full([value decimalNumberByAdding:[NSDecimalNumber one]]);
    });
    child("subclass", "add-to", ^{
      PlainChild *const value = [[PlainChild alloc] init];
      return full([[NSDecimalNumber one] decimalNumberByAdding:value]);
    });
}

static void allow_classes_to_initialize_after_fork(char **argv)
{
    static const char *const setting = "OBJC_DISABLE_INITIALIZE_FORK_SAFETY";

    if (getenv(setting) != NULL)
        return;
    must(setenv(setting, "YES", 1) == 0, "setenv");
    execv(argv[0], argv);
    must(0, "execv");
}

int main(int argc, char **argv)
{
    allow_classes_to_initialize_after_fork(argv);
    probe_enter(argc, argv);
    @autoreleasepool {
        probe_classes();
        probe_constants();
        probe_making();
        probe_parse();
        probe_texts();
        probe_conversions();
        probe_relations();
        bridge(@"0");
        bridge(@"5");
        bridge(@"-2.5");
        bridge(@"0.1");
        bridge(@"300");
        bridge(@"9007199254740993");
        bridge(@"9223372036854775807");
        bridge(@"1e30");
        bridge(@"x");
        probe_arithmetic();
        probe_behaviors();
        probe_number_decimals();
        probe_class_methods();
        probe_subclasses();
    }
    return 0;
}
