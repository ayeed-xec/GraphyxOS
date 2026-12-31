/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import <Foundation/Foundation.h>

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { SAMPLES = 21, TARGET = 2000000 };

static volatile long sink;
static NSDecimal small, large, third, seven;
static NSDecimalNumber *one, *price, *broad;
static NSUUID *uuid, *twin;
static NSAffineTransform *transform, *turn;

static int order(const void *left, const void *right)
{
    uint64_t const a = *(const uint64_t *)left, b = *(const uint64_t *)right;

    return a < b ? -1 : a > b;
}

static uint64_t spend(void (^body)(void), long times)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    uint64_t const start = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
    uint64_t end;

    for (long i = 0; i < times; i++)
        body();
    end = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
    [pool drain];
    return end - start;
}

static void measure(const char *name, void (^body)(void))
{
    uint64_t samples[SAMPLES];
    long times = 16;

    while (spend(body, times) < TARGET)
        times *= 2;
    for (int i = 0; i < SAMPLES; i++)
        samples[i] = spend(body, times);
    qsort(samples, SAMPLES, sizeof(samples[0]), order);
    printf("%s %llu\n", name, (unsigned long long)(samples[SAMPLES / 2] * 1000 / (uint64_t)times));
}

static void functions(void)
{
    measure("NSDecimalAdd", ^{
      NSDecimal result;
      sink += (long)NSDecimalAdd(&result, &small, &seven, NSRoundPlain);
    });
    measure("NSDecimalAdd-wide", ^{
      NSDecimal result;
      sink += (long)NSDecimalAdd(&result, &third, &large, NSRoundPlain);
    });
    measure("NSDecimalSubtract", ^{
      NSDecimal result;
      sink += (long)NSDecimalSubtract(&result, &small, &seven, NSRoundPlain);
    });
    measure("NSDecimalMultiply", ^{
      NSDecimal result;
      sink += (long)NSDecimalMultiply(&result, &small, &seven, NSRoundPlain);
    });
    measure("NSDecimalMultiply-wide", ^{
      NSDecimal result;
      sink += (long)NSDecimalMultiply(&result, &third, &large, NSRoundPlain);
    });
    measure("NSDecimalDivide", ^{
      NSDecimal result;
      sink += (long)NSDecimalDivide(&result, &small, &seven, NSRoundPlain);
    });
    measure("NSDecimalDivide-wide", ^{
      NSDecimal result;
      sink += (long)NSDecimalDivide(&result, &large, &third, NSRoundPlain);
    });
    measure("NSDecimalPower", ^{
      NSDecimal result;
      sink += (long)NSDecimalPower(&result, &small, 10, NSRoundPlain);
    });
    measure("NSDecimalRound", ^{
      NSDecimal result;
      NSDecimalRound(&result, &third, 2, NSRoundBankers);
      sink += result._mantissa[0];
    });
    measure("NSDecimalCompare", ^{
      sink += NSDecimalCompare(&small, &third);
    });
    measure("NSDecimalString", ^{
      sink += (long)NSDecimalString(&third, nil);
    });
}

static void numbers(void)
{
    measure("decimalNumberWithString", ^{
      sink += (long)[NSDecimalNumber decimalNumberWithString:@"1234.5678"];
    });
    measure("decimalNumberWithMantissa", ^{
      sink += (long)[NSDecimalNumber decimalNumberWithMantissa:12345 exponent:-2 isNegative:NO];
    });
    measure("numberWithDouble", ^{
      sink += (long)[NSDecimalNumber numberWithDouble:1234.5678];
    });
    measure("decimalNumberByAdding", ^{
      sink += (long)[price decimalNumberByAdding:one];
    });
    measure("decimalNumberByMultiplyingBy", ^{
      sink += (long)[price decimalNumberByMultiplyingBy:broad];
    });
    measure("decimalNumberByDividingBy", ^{
      sink += (long)[price decimalNumberByDividingBy:broad];
    });
    measure("compare", ^{
      sink += [price compare:broad];
    });
    measure("isEqual", ^{
      sink += [price isEqual:broad];
    });
    measure("hash", ^{
      sink += (long)[price hash];
    });
    measure("doubleValue", ^{
      sink += (long)[price doubleValue];
    });
    measure("longLongValue", ^{
      sink += (long)[price longLongValue];
    });
    measure("description", ^{
      sink += (long)[price description];
    });
}

static void others(void)
{
    measure("UUID", ^{
      sink += (long)[NSUUID UUID];
    });
    measure("initWithUUIDString", ^{
      NSUUID *const made =
          [[NSUUID alloc] initWithUUIDString:@"E621E1F8-C36C-495A-93FC-0C247A3E6E5F"];
      sink += (long)made;
      [made release];
    });
    measure("UUIDString", ^{
      sink += (long)[uuid UUIDString];
    });
    measure("UUID-isEqual", ^{
      sink += [uuid isEqual:twin];
    });
    measure("UUID-hash", ^{
      sink += (long)[uuid hash];
    });
    measure("transformPoint", ^{
      sink += (long)[transform transformPoint:NSMakePoint(3, 4)].x;
    });
    measure("transform", ^{
      sink += (long)[NSAffineTransform transform];
    });
    measure("appendTransform", ^{
      [transform appendTransform:turn];
    });
    measure("rotateByDegrees", ^{
      [transform rotateByDegrees:30];
    });
    measure("invert", ^{
      [turn invert];
    });
}

int main(void)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

    one = [NSDecimalNumber one];
    price = [[NSDecimalNumber alloc] initWithString:@"1234.56"];
    broad = [[NSDecimalNumber alloc] initWithString:@"-98765432109876543210.123456789"];
    small = [price decimalValue];
    seven = [[NSDecimalNumber decimalNumberWithString:@"0.7"] decimalValue];
    large = [broad decimalValue];
    NSDecimalDivide(&third, &small, &seven, NSRoundPlain);
    uuid = [[NSUUID alloc] init];
    twin = [[NSUUID alloc] initWithUUIDString:[uuid UUIDString]];
    transform = [[NSAffineTransform alloc] init];
    turn = [[NSAffineTransform alloc] init];
    [turn rotateByDegrees:30];
    functions();
    numbers();
    others();
    [pool drain];
    return 0;
}
