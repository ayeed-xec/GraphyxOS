/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Foundation.framework F1a as a program uses it: strings, numbers, values, errors, exceptions,
 * null, autorelease pools, assertions and the CoreFoundation bridge in both directions.
 * The answers are those measured on macOS 26.5 (Tests/probes/results, 2026-12-29).
 */

#include <CoreFoundation/CoreFoundation.h>
#include <Foundation/Foundation.h>
#include <objc/runtime.h>
#include <string.h>

#include "check.h"

/* Implements only the two primitives of the NSString cluster. */
@interface ProbeString : NSString {
    const unichar *_characters;
    NSUInteger _length;
}
- (instancetype)initWithCharacters:(const unichar *)characters length:(NSUInteger)length;
@end

@implementation ProbeString

- (instancetype)initWithCharacters:(const unichar *)characters length:(NSUInteger)length
{
    if ((self = [super init]) == nil) {
        return nil;
    }
    _characters = characters;
    _length = length;
    return self;
}

- (NSUInteger)length
{
    return _length;
}

- (unichar)characterAtIndex:(NSUInteger)index
{
    if (index >= _length) {
        [NSException raise:NSRangeException format:@"index out of bounds"];
    }
    return _characters[index];
}

@end

static BOOL raises(NSString *name, void (^body)(void))
{
    @try {
        body();
    }
    @catch (NSException *exception) {
        return [[exception name] isEqualToString:name];
    }
    return NO;
}

int main(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    NSString *text = [NSString stringWithFormat:@"%@-%d-%.1f", @"value", 42, 2.5];
    CHECK([text isEqualToString:@"value-42-2.5"]);
    CHECK([text length] == 12);
    CHECK([text characterAtIndex:0] == 'v');
    CHECK([[text substringWithRange:NSMakeRange(0, 5)] isEqualToString:@"value"]);
    CHECK([text rangeOfString:@"42"].location == 6);
    CHECK([text hasPrefix:@"value"]);
    CHECK([text hasSuffix:@"2.5"]);
    CHECK([@"hello" hash] == 17891280220473ULL);
    CHECK([@"" hash] == 0);

    unichar composed[] = {'e', 0x0301};
    NSString *combined = [NSString stringWithCharacters:composed length:2];
    CHECK([combined length] == 2);
    CHECK(![combined isEqualToString:@"é"]);

    NSMutableString *mutable = [[NSMutableString alloc] initWithString:@"abc"];
    [mutable appendString:@"def"];
    CHECK([mutable isEqualToString:@"abcdef"]);
    CHECK([[mutable copy] isEqualToString:@"abcdef"]);
    [mutable deleteCharactersInRange:NSMakeRange(1, 2)];
    CHECK([mutable isEqualToString:@"adef"]);
    CHECK(raises(NSRangeException, ^{
      (void)[mutable substringWithRange:NSMakeRange(4, 2)];
    }));
    [mutable release];

    unichar hello[] = {'h', 'e', 'l', 'l', 'o'};
    ProbeString *probe = [[ProbeString alloc] initWithCharacters:hello length:5];
    CHECK([probe isEqualToString:@"hello"]);
    CHECK([[probe description] length] == 5);
    CFStringRef cfProbe = CFStringCreateCopy(kCFAllocatorDefault, (CFStringRef)probe);
    CHECK(cfProbe != NULL && CFStringGetLength(cfProbe) == 5);
    CHECK(cfProbe != NULL && CFStringGetCharacterAtIndex(cfProbe, 1) == 'e');
    if (cfProbe != NULL) {
        CFRelease(cfProbe);
    }
    NSString *fromProbe = (NSString *)CFStringCreateWithFormat(kCFAllocatorDefault, NULL,
                                                               CFSTR("[%@]"), (CFStringRef)probe);
    CHECK([fromProbe isEqualToString:@"[hello]"]);
    [fromProbe release];
    [probe release];

    NSNumber *fortyTwo = [NSNumber numberWithInt:42];
    CHECK([fortyTwo intValue] == 42);
    CHECK([fortyTwo isKindOfClass:[NSNumber class]]);
    CHECK([fortyTwo isKindOfClass:[NSValue class]]);
    CHECK([@"abc" isKindOfClass:[NSString class]]);
    CHECK([fortyTwo hash] == 111486301962ULL);
    CHECK([[fortyTwo stringValue] isEqualToString:@"42"]);
    NSNumber *big = @9223372036854775807LL;
    CHECK(strcmp([big objCType], "q") == 0);
    CHECK([big longLongValue] == 9223372036854775807LL);
    NSNumber *constantDouble = @2.5;
    CHECK([constantDouble doubleValue] == 2.5);

    NSRange range = NSMakeRange(2, 3);
    NSValue *value = [NSValue valueWithRange:range];
    CHECK([[value description] isEqualToString:@"NSRange: {2, 3}"]);
    CHECK([value rangeValue].location == 2 && [value rangeValue].length == 3);
    CHECK(NSStringFromRange(range) != nil);

    NSError *error = [NSError errorWithDomain:NSCocoaErrorDomain code:4 userInfo:nil];
    CHECK([error code] == 4);
    CHECK([[error domain] isEqualToString:NSCocoaErrorDomain]);
    CHECK([[error localizedDescription] length] > 0);

    CHECK([NSNull null] == [NSNull null]);
    CHECK([[NSNull null] isKindOfClass:[NSNull class]]);

    CHECK(raises(NSInvalidArgumentException, ^{
      [NSException raise:NSInvalidArgumentException format:@"bad %d", 1];
    }));
    CHECK(raises(NSRangeException, ^{
      (void)[@"abc" characterAtIndex:3];
    }));

    /* Deterministic fuzz of UTF-8 decoding and integer format conversion. */
    uint32_t seed = 0x12345678u;
    static const char *const tokens[] = {"abc ", "%%", "%d", "%5d", "%-3d", "%+d", "-", " "};
    for (int iteration = 0; iteration < 512; iteration++) {
        unsigned char bytes[32];
        seed = seed * 1664525u + 1013904223u;
        NSUInteger length = (NSUInteger)((seed >> 8) % (sizeof(bytes) + 1));
        for (NSUInteger index = 0; index < length; index++) {
            seed = seed * 1664525u + 1013904223u;
            bytes[index] = (unsigned char)(seed >> 24);
        }
        NSString *decoded = [[[NSString alloc] initWithBytes:bytes
                                                      length:length
                                                    encoding:NSUTF8StringEncoding] autorelease];
        if (decoded != nil) {
            CHECK([decoded length] <= length);
        }
        NSMutableString *format = [NSMutableString string];
        int conversions = 0;
        for (int part = 0; part < 4; part++) {
            seed = seed * 1664525u + 1013904223u;
            const char *token = tokens[(seed >> 16) % 8];
            if (token[1] != '%' && token[0] == '%') {
                if (conversions == 4) {
                    continue;
                }
                conversions++;
            }
            [format appendString:[NSString stringWithUTF8String:token]];
        }
        NSString *formatted = [NSString stringWithFormat:format, 7, 0, -3, 42];
        CHECK([formatted isKindOfClass:[NSString class]]);
    }

    [pool drain];

    printf("foundation: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
