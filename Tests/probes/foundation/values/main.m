// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <stdio.h>
#include <string.h>

#include "../../probe.h"

// Fixed values only: no clock, no host name, no user locale. Every line the probe
// prints depends only on the macOS version and the constant inputs below.

static void print_desc(const char *check, id object)
{
    probe_note(check, "class=%s description=%s", object_getClassName(object),
               [[object description] UTF8String]);
}

static void report_exception(const char *check, NSException *exception)
{
    const char *name = [[exception name] UTF8String];
    const char *reason = [[exception reason] UTF8String];
    probe_note(check, "outcome=raised name=%s reason=%s", name ? name : "-", reason ? reason : "-");
}

static void probe_hash(void)
{
    NSArray *items = @[
        @"hello", @"", [NSNumber numberWithInt:42], [NSNumber numberWithInt:-1],
        [NSNumber numberWithDouble:2.5], [NSNumber numberWithBool:YES],
        [NSNumber numberWithLongLong:1234567890123LL], [NSArray arrayWithObjects:@1, @2, nil],
        [NSDictionary dictionaryWithObject:@1 forKey:@"k"], [NSSet setWithObject:@"x"],
        [NSNull null], [NSDate dateWithTimeIntervalSinceReferenceDate:0],
        [NSIndexPath indexPathWithIndex:2], [NSValue valueWithRange:NSMakeRange(2, 3)],
        [NSDecimalNumber decimalNumberWithString:@"1.25"]
    ];
    for (NSUInteger i = 0; i < [items count]; i++) {
        id object = [items objectAtIndex:i];
        probe_note("hash", "index=%lu class=%s hash=%lu", (unsigned long)i,
                   object_getClassName(object), (unsigned long)[object hash]);
    }
}

static void probe_desc(void)
{
    print_desc("desc", @"hello");
    print_desc("desc", @"");
    print_desc("desc", @"caf\u00e9");
    print_desc("desc", [NSNumber numberWithInt:42]);
    print_desc("desc", [NSNumber numberWithDouble:2.5]);
    print_desc("desc", [NSNumber numberWithBool:YES]);
    print_desc("desc", [NSNumber numberWithBool:NO]);
    print_desc("desc", [NSArray arrayWithObjects:@"a", @1, nil]);
    print_desc("desc", [NSDictionary dictionaryWithObject:@[ @1, @"b" ] forKey:@"k"]);
    print_desc("desc", [NSSet setWithObject:@"x"]);
    print_desc("desc", [NSNull null]);
    print_desc("desc", [NSDate dateWithTimeIntervalSinceReferenceDate:0]);
    print_desc("desc", [NSIndexPath indexPathWithIndex:2]);
    print_desc("desc", [NSIndexPath indexPathWithIndexes:(NSUInteger[]){1, 4} length:2]);
    print_desc("desc", [NSValue valueWithRange:NSMakeRange(2, 3)]);
    print_desc("desc", [NSValue valueWithPoint:NSMakePoint(1.5, -2.25)]);
    print_desc("desc", [NSValue valueWithSize:NSMakeSize(3.0, 4.5)]);
    print_desc("desc", [NSValue valueWithRect:NSMakeRect(1.0, 2.0, 3.0, 4.0)]);
    print_desc("desc", [NSDecimalNumber decimalNumberWithString:@"1.25"]);
    print_desc("desc", [NSDecimalNumber notANumber]);
}

static void probe_equal(void)
{
    NSArray *immutable = @[ @"a", @1 ];
    NSArray *copy = [immutable copy];
    NSMutableArray *mutable = [NSMutableArray arrayWithArray:immutable];
    NSMutableArray *mutableCopy = [mutable copy];
    probe_note("equal", "number-int-vs-double=%d",
               [@1 isEqual:[NSNumber numberWithDouble:1.0]] ? 1 : 0);
    probe_note("equal", "number-bool-vs-int=%d",
               [[NSNumber numberWithBool:YES] isEqual:@1] ? 1 : 0);
    probe_note("equal", "number-char-type=%s", [@((char)1) objCType]);
    probe_note("equal", "number-uchar-type=%s", [@((unsigned char)1) objCType]);
    probe_note("equal", "number-short-type=%s", [@((short)1) objCType]);
    probe_note("equal", "number-int-type=%s", [@1 objCType]);
    probe_note("equal", "number-long-type=%s", [@((long)1) objCType]);
    probe_note("equal", "number-ll-type=%s", [@((long long)1) objCType]);
    probe_note("equal", "number-bool-type=%s", [@YES objCType]);
    probe_note("equal", "number-float-type=%s", [@((float)1.5) objCType]);
    probe_note("equal", "number-double-type=%s", [@2.5 objCType]);
    NSString *literal = @"a";
    NSString *literalCopy = [literal copy];
    probe_note("equal", "string-copy-same=%d", literalCopy == literal ? 1 : 0);
    probe_note("equal", "array-copy-same=%d", copy == immutable ? 1 : 0);
    probe_note("equal", "array-mutable-copy-same=%d", mutableCopy == mutable ? 1 : 0);
    probe_note("equal", "array-equal=%d", [copy isEqual:immutable] ? 1 : 0);
    probe_note("equal", "array-copy-class=%s", object_getClassName(copy));
    probe_note("equal", "array-mutable-copy-class=%s", object_getClassName(mutableCopy));
    probe_note("equal", "dict-equal-order=%d",
               [@{@"a" : @1,
                  @"b" : @2} isEqual:@{
                   @"b" : @2,
                   @"a" : @1
               }]
                   ? 1
                   : 0);
    probe_note("equal", "set-equal-order=%d",
               [[NSSet setWithObjects:@1, @2, nil] isEqual:[NSSet setWithObjects:@2, @1, nil]] ? 1
                                                                                               : 0);
    probe_note("equal", "decimal-vs-number=%d",
               [[NSDecimalNumber decimalNumberWithString:@"1.0"] isEqual:[NSNumber numberWithInt:1]]
                   ? 1
                   : 0);
    probe_note("equal", "cmp-numeral=%ld", (long)[@"10" compare:@"9" options:NSNumericSearch]);
    probe_note("equal", "case-insensitive=%ld",
               (long)[@"ABC" compare:@"abc" options:NSCaseInsensitiveSearch]);
}

static void round_mode(const char *name, NSRoundingMode mode)
{
    const char *inputs[] = {"1.235", "1.225", "2.5", "-1.235", "-2.5", "1.2345"};
    for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
        NSDecimal value = [[NSDecimalNumber
            decimalNumberWithString:[NSString stringWithUTF8String:inputs[i]]] decimalValue];
        NSDecimal rounded;
        NSDecimalRound(&rounded, &value, 2, mode);
        probe_note("round", "mode=%s input=%s places=2 result=%s", name, inputs[i],
                   [NSDecimalString(&rounded, [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"])
                       UTF8String]);
    }
    NSDecimal value = [[NSDecimalNumber decimalNumberWithString:@"15"] decimalValue];
    NSDecimal rounded;
    NSDecimalRound(&rounded, &value, -1, mode);
    probe_note("round", "mode=%s input=15 places=-1 result=%s", name,
               [NSDecimalString(&rounded, [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"])
                   UTF8String]);
}

static void probe_round(void)
{
    round_mode("plain", NSRoundPlain);
    round_mode("down", NSRoundDown);
    round_mode("up", NSRoundUp);
    round_mode("bankers", NSRoundBankers);

    NSDecimalNumberHandler *plain =
        [NSDecimalNumberHandler decimalNumberHandlerWithRoundingMode:NSRoundPlain
                                                               scale:2
                                                    raiseOnExactness:NO
                                                     raiseOnOverflow:NO
                                                    raiseOnUnderflow:NO
                                                 raiseOnDivideByZero:NO];
    NSDecimalNumber *sum = [[NSDecimalNumber decimalNumberWithString:@"1.005"]
        decimalNumberByAdding:[NSDecimalNumber decimalNumberWithString:@"2.005"]
                 withBehavior:plain];
    NSDecimalNumber *quotient = [[NSDecimalNumber decimalNumberWithString:@"1"]
        decimalNumberByDividingBy:[NSDecimalNumber decimalNumberWithString:@"3"]
                     withBehavior:plain];
    probe_note("round", "add-result=%s", [[sum description] UTF8String]);
    probe_note("round", "divide-result=%s", [[quotient description] UTF8String]);
    probe_note("round", "nan-description=%s",
               [[[NSDecimalNumber notANumber] description] UTF8String]);
    probe_note("round", "nan-compare=%ld",
               (long)[[NSDecimalNumber notANumber] compare:[NSDecimalNumber one]]);
    NSDecimalNumber *zero = [NSDecimalNumber one];
    @try {
        zero = [zero decimalNumberByDividingBy:[NSDecimalNumber zero]];
        probe_note("round", "divide-zero=%s", [[zero description] UTF8String]);
    }
    @catch (NSException *exception) {
        const char *name = [[exception name] UTF8String];
        const char *reason = [[exception reason] UTF8String];
        probe_note("round", "divide-zero outcome=raised name=%s reason=%s", name ? name : "-",
                   reason ? reason : "-");
    }
}

static void probe_locale(void)
{
    const char *ids[] = {"en_US", "en_US_POSIX", "fr_FR", "de_DE", "ja_JP", "ar_EG"};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        NSLocale *locale =
            [NSLocale localeWithLocaleIdentifier:[NSString stringWithUTF8String:ids[i]]];
        probe_note("locale", "id=%s identifier=%s decimal=%s grouping=%s currency=%s", ids[i],
                   [[locale localeIdentifier] UTF8String],
                   [[locale objectForKey:NSLocaleDecimalSeparator] UTF8String],
                   [[locale objectForKey:NSLocaleGroupingSeparator] UTF8String],
                   [[locale objectForKey:NSLocaleCurrencySymbol] UTF8String]);
        probe_note("locale", "id=%s language=%s country=%s", ids[i],
                   [[locale objectForKey:NSLocaleLanguageCode] UTF8String],
                   [[locale objectForKey:NSLocaleCountryCode] UTF8String]);
    }
    NSLocale *posix = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    probe_note("locale", "posix-first-day=%ld",
               (long)[[posix objectForKey:NSLocaleCalendar] firstWeekday]);
    probe_note("locale", "posix-weekdays=%s",
               [[[[posix objectForKey:NSLocaleCalendar] weekdaySymbols] description] UTF8String]);
}

static void probe_format(void)
{
    NSNumber *number = [NSNumber numberWithDouble:1234567.891];
    const char *locale_ids[] = {"en_US", "en_US_POSIX", "fr_FR", "de_DE"};
    for (size_t i = 0; i < sizeof(locale_ids) / sizeof(locale_ids[0]); i++) {
        NSLocale *locale =
            [NSLocale localeWithLocaleIdentifier:[NSString stringWithUTF8String:locale_ids[i]]];
        NSNumberFormatter *formatter = [[NSNumberFormatter alloc] init];
        [formatter setLocale:locale];
        [formatter setNumberStyle:NSNumberFormatterDecimalStyle];
        [formatter setMinimumFractionDigits:2];
        [formatter setMaximumFractionDigits:2];
        probe_note("format", "kind=decimal locale=%s value=%s", locale_ids[i],
                   [[formatter stringFromNumber:number] UTF8String]);
        [formatter setNumberStyle:NSNumberFormatterCurrencyStyle];
        probe_note("format", "kind=currency locale=%s value=%s", locale_ids[i],
                   [[formatter stringFromNumber:number] UTF8String]);
        [formatter setNumberStyle:NSNumberFormatterPercentStyle];
        probe_note("format", "kind=percent locale=%s value=%s", locale_ids[i],
                   [[formatter stringFromNumber:[NSNumber numberWithDouble:0.25]] UTF8String]);
        [formatter setNumberStyle:NSNumberFormatterScientificStyle];
        probe_note("format", "kind=scientific locale=%s value=%s", locale_ids[i],
                   [[formatter stringFromNumber:number] UTF8String]);
        [formatter setNumberStyle:NSNumberFormatterSpellOutStyle];
        probe_note("format", "kind=spellout locale=%s value=%s", locale_ids[i],
                   [[formatter stringFromNumber:[NSNumber numberWithInt:42]] UTF8String]);
    }
    NSNumberFormatter *parser = [[NSNumberFormatter alloc] init];
    [parser setLocale:[NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"]];
    [parser setNumberStyle:NSNumberFormatterDecimalStyle];
    probe_note("format", "parse-en=%s",
               [[[parser numberFromString:@"1,234.5"] description] UTF8String]);
    [parser setLocale:[NSLocale localeWithLocaleIdentifier:@"fr_FR"]];
    probe_note("format", "parse-fr=%s",
               [[[parser numberFromString:@"1 234,5"] description] UTF8String]);
    NSByteCountFormatter *bytes = [[NSByteCountFormatter alloc] init];
    [bytes setCountStyle:NSByteCountFormatterCountStyleDecimal];
    [bytes setAllowedUnits:NSByteCountFormatterUseKB];
    probe_note("format", "bytecount=%s", [[bytes stringFromByteCount:1500] UTF8String]);
}

static void probe_date(void)
{
    NSDate *reference = [NSDate dateWithTimeIntervalSinceReferenceDate:0];
    NSDate *fixed = [NSDate dateWithTimeIntervalSince1970:1000000000];
    NSTimeZone *utc = [NSTimeZone timeZoneWithAbbreviation:@"UTC"];
    probe_note("date", "reference-since-1970=%.0f", [reference timeIntervalSince1970]);
    probe_note("date", "reference-description=%s", [[reference description] UTF8String]);

    NSDateFormatter *formatter = [[NSDateFormatter alloc] init];
    [formatter setLocale:[NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"]];
    [formatter setTimeZone:utc];
    [formatter setDateFormat:@"yyyy-MM-dd'T'HH:mm:ssZ"];
    probe_note("date", "formatter-iso=%s", [[formatter stringFromDate:fixed] UTF8String]);
    [formatter setDateFormat:@"EEEE MMMM d, yyyy"];
    probe_note("date", "formatter-long=%s", [[formatter stringFromDate:fixed] UTF8String]);
    [formatter setLocale:[NSLocale localeWithLocaleIdentifier:@"fr_FR"]];
    probe_note("date", "formatter-fr=%s", [[formatter stringFromDate:fixed] UTF8String]);
    [formatter setLocale:[NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"]];
    [formatter setDateFormat:@"yyyy-MM-dd'T'HH:mm:ssZ"];
    probe_note("date", "parse-iso=%s",
               [[[formatter dateFromString:@"2001-01-01T00:00:00+0000"] description] UTF8String]);

    NSISO8601DateFormatter *iso = [[NSISO8601DateFormatter alloc] init];
    probe_note("date", "iso8601=%s", [[iso stringFromDate:reference] UTF8String]);
    NSCalendar *calendar = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
    [calendar setTimeZone:utc];
    NSDateComponents *components =
        [calendar components:(NSCalendarUnitYear | NSCalendarUnitMonth | NSCalendarUnitDay |
                              NSCalendarUnitHour | NSCalendarUnitWeekday)
                    fromDate:fixed];
    probe_note("date", "components=%ld-%02ld-%02ldT%02ld weekday=%ld", (long)[components year],
               (long)[components month], (long)[components day], (long)[components hour],
               (long)[components weekday]);
    probe_note("date", "earlier=%d", [reference compare:fixed] == NSOrderedAscending ? 1 : 0);
}

#define RUN_SECTION(check, function)                                                               \
    do {                                                                                           \
        @try {                                                                                     \
            function();                                                                            \
        }                                                                                          \
        @catch (NSException * exception) {                                                         \
            report_exception(check, exception);                                                    \
        }                                                                                          \
    } while (0)

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        RUN_SECTION("hash", probe_hash);
        RUN_SECTION("desc", probe_desc);
        RUN_SECTION("equal", probe_equal);
        RUN_SECTION("round", probe_round);
        RUN_SECTION("locale", probe_locale);
        RUN_SECTION("format", probe_format);
        RUN_SECTION("date", probe_date);
    }
    return 0;
}
