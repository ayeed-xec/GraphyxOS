/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import <Foundation/Foundation.h>

#include <malloc/malloc.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

enum { REPEATS = 1000, SLACK = 100 };

static int checks, failed;

static void expect(BOOL right, const char *what, long at)
{
    checks++;
    if (right)
        return;
    failed++;
    printf("%s, allocation %ld: failed\n", what, at);
}

@interface OtherUUID : NSUUID
@end
@implementation OtherUUID
@end

@interface OtherNumber : NSDecimalNumber
@end
@implementation OtherNumber
@end

@interface RaisingText : NSString
@end
@implementation RaisingText
- (NSUInteger)length
{
    return 300;
}
- (unichar)characterAtIndex:(NSUInteger)index
{
    if (index == 299)
        [NSException raise:NSGenericException format:@"no character"];
    return '1';
}
@end

static size_t blocks(void)
{
    malloc_statistics_t statistics;

    malloc_zone_statistics(NULL, &statistics);
    return statistics.blocks_in_use;
}

static NSString *attempt(long left, void (^body)(void))
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    NSString *name = nil;

    allocationFailed = NO;
    allocationsLeft = left;
    @try {
        body();
    }
    @catch (NSException *exception) {
        name = [[exception name] retain];
    }
    allocationsLeft = -1;
    [pool drain];
    return [name autorelease];
}

static size_t growth(long left, void (^body)(void))
{
    size_t before, after;

    for (int i = 0; i < 10; i++)
        attempt(left, body);
    before = blocks();
    for (int i = 0; i < REPEATS; i++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

        attempt(left, body);
        [pool drain];
    }
    after = blocks();
    return after > before ? after - before : 0;
}

static void expect_no_leak(const char *what, long left, void (^body)(void))
{
#if !__has_feature(address_sanitizer)
    static size_t raising = SIZE_MAX;
    size_t grown;

    if (raising == SIZE_MAX) {
        raising = growth(-1, ^{
          [NSException raise:NSMallocException format:@"nothing"];
        });
        printf("raising alone: %zu blocks in %d times\n", raising, REPEATS);
    }
    grown = growth(left, body);
    if (grown >= raising + SLACK)
        printf("%s: %zu blocks in %d times\n", what, grown, REPEATS);
    expect(grown < raising + SLACK, "leak", left);
#else
    (void)what, (void)left, (void)body;
#endif
}

static void exhaust(const char *what, long allocations, void (^body)(void))
{
    long at = 0;

    while (true) {
        NSString *const name = attempt(at, body);

        if (!allocationFailed) {
            expect(name == nil, what, at);
            break;
        }
        expect([name isEqualToString:NSMallocException], what, at);
        expect_no_leak(what, at, body);
        at++;
    }
    expect_no_leak(what, -1, body);
    expect(at == allocations, "number of allocations", at);
    printf("%s: %ld allocations\n", what, at);
}

static int without_keys(void)
{
    NSDecimalNumberHandler *const handler = [NSDecimalNumberHandler defaultDecimalNumberHandler];
    pthread_key_t key;
    long keys = 0;
    NSString *name;

    while (pthread_key_create(&key, NULL) == 0)
        keys++;
    expect(keys > 0, "keys", keys);
    expect([NSDecimalNumber defaultBehavior] == handler, "behavior without a key", 0);
    name = attempt(-1, ^{
      [NSDecimalNumber setDefaultBehavior:handler];
    });
    expect([name isEqualToString:NSMallocException], "setting without a key", 0);
    pthread_key_delete(key);
    expect([NSDecimalNumber defaultBehavior] == handler, "behavior with a late key", 0);
    expect([[[NSDecimalNumber one] decimalNumberByAdding:[NSDecimalNumber one]] intValue] == 2,
           "adding without a key", 0);
    fflush(stdout);
    return failed != 0;
}

static void behaviors(void)
{
    NSDecimalNumberHandler *const first =
        [[NSDecimalNumberHandler alloc] initWithRoundingMode:NSRoundDown
                                                       scale:1
                                            raiseOnExactness:NO
                                             raiseOnOverflow:NO
                                            raiseOnUnderflow:NO
                                         raiseOnDivideByZero:NO];
    NSDecimalNumberHandler *const second =
        [[NSDecimalNumberHandler alloc] initWithRoundingMode:NSRoundUp
                                                       scale:2
                                            raiseOnExactness:NO
                                             raiseOnOverflow:NO
                                            raiseOnUnderflow:NO
                                         raiseOnDivideByZero:NO];
    NSUInteger count;

    [NSDecimalNumber setDefaultBehavior:first];
    count = [second retainCount];
    expect([attempt(0,
                    ^{
                      [NSDecimalNumber setDefaultBehavior:second];
                    }) isEqualToString:NSMallocException],
           "pthread_setspecific", 0);
    expect([NSDecimalNumber defaultBehavior] == first, "the behavior stays", 0);
    expect([second retainCount] == count, "the refused behavior is released", 0);
    exhaust("setDefaultBehavior", 1, ^{
      [NSDecimalNumber setDefaultBehavior:first];
    });
    [first release];
    [second release];
}

int main(void)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    NSString *const digits = [@"" stringByPaddingToLength:300 withString:@"1" startingAtIndex:0];
    NSDictionary *const comma = @{NSLocaleDecimalSeparator : @","};
    NSDictionary *const broad = @{NSLocaleDecimalSeparator : digits};
    RaisingText *const raising = [[RaisingText alloc] init];
    NSDictionary *const hostile = @{NSLocaleDecimalSeparator : raising};
    NSUUID *uuid;
    NSAffineTransform *transform;
    NSDecimalNumber *number;
    int status = -1;
    pid_t child;

    fflush(stdout);
    child = fork();
    if (child == 0)
        _exit(without_keys());
    expect(child > 0 && waitpid(child, &status, 0) == child && status == 0, "without keys", 0);

    behaviors();
    uuid = [NSUUID UUID];
    transform = [NSAffineTransform transform];
    number = [NSDecimalNumber decimalNumberWithString:@"-1.5"];
    exhaust("UUID", 1, ^{
      [NSUUID UUID];
    });
    exhaust("UUID from text", 1, ^{
      [[[NSUUID alloc] initWithUUIDString:@"E621E1F8-C36C-495A-93FC-0C247A3E6E5F"] release];
    });
    exhaust("UUID of a subclass", 1, ^{
      [[[OtherUUID alloc] init] release];
    });
    exhaust("UUIDString", 1, ^{
      [uuid UUIDString];
    });
    exhaust("short text", 1, ^{
      [NSDecimalNumber decimalNumberWithString:@"1.5"];
    });
    exhaust("long text", 2, ^{
      [NSDecimalNumber decimalNumberWithString:[digits substringToIndex:100] locale:comma];
    });
    exhaust("text of NaN", 0, ^{
      [NSDecimalNumber decimalNumberWithString:@"x"];
    });
    exhaust("double", 1, ^{
      [NSDecimalNumber numberWithDouble:0.1];
    });
    exhaust("sum", 1, ^{
      [number decimalNumberByAdding:number];
    });
    exhaust("number of a subclass", 1, ^{
      [[OtherNumber alloc] release];
    });
    exhaust("description", 1, ^{
      [number description];
    });
    exhaust("description with a comma", 1, ^{
      [number descriptionWithLocale:comma];
    });
    exhaust("description with a long separator", 2, ^{
      [number descriptionWithLocale:broad];
    });
    exhaust("handler", 1, ^{
      [NSDecimalNumberHandler decimalNumberHandlerWithRoundingMode:NSRoundPlain
                                                             scale:0
                                                  raiseOnExactness:NO
                                                   raiseOnOverflow:NO
                                                  raiseOnUnderflow:NO
                                               raiseOnDivideByZero:NO];
    });
    exhaust("transform", 1, ^{
      [NSAffineTransform transform];
    });
    exhaust("copy of a transform", 1, ^{
      [[transform copy] release];
    });
    expect([attempt(-1,
                    ^{
                      [NSDecimalNumber decimalNumberWithString:raising];
                    }) isEqualToString:NSGenericException],
           "a text that raises", 0);
    expect_no_leak("a text that raises", -1, ^{
      [NSDecimalNumber decimalNumberWithString:raising];
    });
    expect_no_leak("a separator that raises", -1, ^{
      [number descriptionWithLocale:hostile];
    });
    printf("memory: %d checks, %d failed\n", checks, failed);
    [raising release];
    [pool drain];
    return failed != 0;
}
