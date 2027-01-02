// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R250: the numbers NSString reads from its start (intValue, integerValue, longLongValue,
// floatValue, doubleValue, boolValue) where the documentation leaves room: which characters
// are skipped as white space, signs, digits that are not ASCII, texts the C library would
// read (hexadecimal, inf, nan), the ends of each width and underflow.

#import <Foundation/Foundation.h>

#include "../../probe.h"

int main(void)
{
    @autoreleasepool {
        NSString *const texts[] = {@"",
                                   @"12",
                                   @" 12",
                                   @"\t12",
                                   @"\n12",
                                   @"\r\n12",
                                   @"\u00a012",
                                   @"\u300012",
                                   @"\u200b12",
                                   @"+12",
                                   @"-12",
                                   @"--12",
                                   @"+-12",
                                   @"- 12",
                                   @"12abc",
                                   @"abc12",
                                   @"12.9",
                                   @"-12.9",
                                   @"1e3",
                                   @"1E3",
                                   @"1e",
                                   @"1e+",
                                   @".5",
                                   @"5.",
                                   @".",
                                   @"-.5",
                                   @"0x10",
                                   @"0X1p4",
                                   @"inf",
                                   @"-inf",
                                   @"infinity",
                                   @"nan",
                                   @"NaN",
                                   @"1,5",
                                   @"1 000",
                                   @"\u0663",
                                   @"\uff11\uff12",
                                   @"2147483647",
                                   @"2147483648",
                                   @"-2147483648",
                                   @"-2147483649",
                                   @"9223372036854775807",
                                   @"9223372036854775808",
                                   @"-9223372036854775808",
                                   @"-9223372036854775809",
                                   @"99999999999999999999999999999999",
                                   @"1e38",
                                   @"1e39",
                                   @"-1e39",
                                   @"1e308",
                                   @"1e309",
                                   @"-1e309",
                                   @"1e-320",
                                   @"1e-400",
                                   @"4.9e-324",
                                   @"0.1",
                                   @"Y",
                                   @"y",
                                   @"YES",
                                   @"yes",
                                   @"T",
                                   @"t",
                                   @"true",
                                   @"N",
                                   @"no",
                                   @"false",
                                   @"0",
                                   @"00",
                                   @"01",
                                   @"-1",
                                   @"+1",
                                   @"-Y",
                                   @"+t",
                                   @"0Y",
                                   @"00t",
                                   @" \tY",
                                   @"\nY",
                                   @"9",
                                   @"1x",
                                   @"x1",
                                   @"0.5",
                                   @".5Y",
                                   @"--1",
                                   @"on"};

        for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
            NSString *const text = texts[i];
            NSMutableString *const units = [NSMutableString string];

            for (NSUInteger at = 0; at < [text length]; at++)
                [units appendFormat:@"%s%04x", at == 0 ? "" : ".", [text characterAtIndex:at]];
            probe_note("values",
                       "units=%s int=%d integer=%ld longlong=%lld float=%a double=%a bool=%d",
                       [units UTF8String], [text intValue], (long)[text integerValue],
                       [text longLongValue], (double)[text floatValue], [text doubleValue],
                       (int)[text boolValue]);
        }
    }
    return 0;
}
