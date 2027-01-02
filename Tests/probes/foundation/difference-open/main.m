// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R244: what R200 left open about NSOrderedCollectionDifference: a plain -init, changes
// that do not fit together, whether -hash is used, the time for two arrays with nothing
// in common, and applying a difference that does not fit the receiver.

#import <Foundation/Foundation.h>
#include <mach/mach_time.h>
#include <objc/message.h>
#include <objc/runtime.h>

#include "../../probe.h"

static const char *text_of(NSString *string)
{
    const char *const text = string != nil ? [string UTF8String] : NULL;

    return text != NULL ? text : "(null)";
}

// Each case runs in its own process: a crash or a hang in one is a result and the
// others still print.
static void child(const char *check, const char *name, void (^body)(void))
{
    int status = 0;

    fflush(stdout);
    alarm(30);
    pid_t const process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        @try {
            @autoreleasepool {
                body();
            }
        }
        @catch (NSException *exception) {
            probe_note(check, "case=%s raised=%s reason=<%s>", name, text_of([exception name]),
                       text_of([exception reason]));
        }
        fflush(stdout);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "case=%s signal=%d", name, signal_of(status));
}

static int hash_calls;
static int equal_calls;

@interface Odd : NSObject {
  @public
    int value;
    int hash_value;
}
@end

@implementation Odd
- (BOOL)isEqual:(id)other
{
    equal_calls++;
    return [other isKindOfClass:[Odd class]] && ((Odd *)other)->value == value;
}

- (NSUInteger)hash
{
    hash_calls++;
    return (NSUInteger)hash_value;
}
@end

static Odd *odd(int value, int hash_value)
{
    Odd *const object = [Odd new];

    object->value = value;
    object->hash_value = hash_value;
    return object;
}

static void made(const char *name, id (^body)(void))
{
    child("init", name, ^{
      probe_note("init", "case=%s value=<%s>", name, text_of([body() description]));
    });
}

// -init is sent without the compiler seeing it, because the SDK may mark it unavailable.
// The types say what an init method does with its receiver and its result.
typedef id (*init_function)(id __attribute__((ns_consumed)), SEL)
    __attribute__((ns_returns_retained));

static NSOrderedCollectionChange *insert(id object, NSUInteger index)
{
    return [NSOrderedCollectionChange changeWithObject:object
                                                  type:NSCollectionChangeInsert
                                                 index:index];
}

static NSOrderedCollectionChange *removal(id object, NSUInteger index)
{
    return [NSOrderedCollectionChange changeWithObject:object
                                                  type:NSCollectionChangeRemove
                                                 index:index];
}

static void apply_case(const char *name, NSArray * (^changes)(void))
{
    child("apply", name, ^{
      NSOrderedCollectionDifference *difference = nil;
      @try {
          difference = [[NSOrderedCollectionDifference alloc] initWithChanges:changes()];
      }
      @catch (NSException *exception) {
          probe_note("apply", "case=%s on=init raised=%s reason=<%s>", name,
                     text_of([exception name]), text_of([exception reason]));
          return;
      }
      NSArray *const base = @[ @"p", @"q" ];
      @try {
          probe_note("apply", "case=%s on=array value=<%s>", name,
                     text_of([[base arrayByApplyingDifference:difference] description]));
      }
      @catch (NSException *exception) {
          probe_note("apply", "case=%s on=array raised=%s reason=<%s>", name,
                     text_of([exception name]), text_of([exception reason]));
      }
      NSMutableArray *const mutable = [base mutableCopy];
      @try {
          [mutable applyDifference:difference];
          probe_note("apply", "case=%s on=mutable value=<%s>", name,
                     text_of([mutable description]));
      }
      @catch (NSException *exception) {
          probe_note("apply", "case=%s on=mutable raised=%s reason=<%s> now=<%s>", name,
                     text_of([exception name]), text_of([exception reason]),
                     text_of([mutable description]));
      }
      NSOrderedSet *const set = [NSOrderedSet orderedSetWithArray:base];
      @try {
          probe_note("apply", "case=%s on=set value=<%s>", name,
                     text_of([[set orderedSetByApplyingDifference:difference] description]));
      }
      @catch (NSException *exception) {
          probe_note("apply", "case=%s on=set raised=%s reason=<%s>", name,
                     text_of([exception name]), text_of([exception reason]));
      }
      NSMutableOrderedSet *const mutable_set = [set mutableCopy];
      @try {
          [mutable_set applyDifference:difference];
          probe_note("apply", "case=%s on=mutable-set value=<%s>", name,
                     text_of([mutable_set description]));
      }
      @catch (NSException *exception) {
          probe_note("apply", "case=%s on=mutable-set raised=%s reason=<%s> now=<%s>", name,
                     text_of([exception name]), text_of([exception reason]),
                     text_of([mutable_set description]));
      }
    });
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    made("init", ^id {
      return ((init_function)objc_msgSend)([NSOrderedCollectionDifference alloc],
                                           sel_registerName("init"));
    });
    made("stray", ^id {
      NSArray *const stray = @[ @"x" ];
      return [[NSOrderedCollectionDifference alloc] initWithChanges:stray];
    });
    made("two-insertions-at-0", ^id {
      return [[NSOrderedCollectionDifference alloc]
          initWithChanges:@[ insert(@"a", 0), insert(@"b", 0) ]];
    });
    made("two-removals-at-0", ^id {
      return [[NSOrderedCollectionDifference alloc]
          initWithChanges:@[ removal(@"a", 0), removal(@"b", 0) ]];
    });
    made("move-without-partner", ^id {
      NSOrderedCollectionChange *const move =
          [NSOrderedCollectionChange changeWithObject:@"a"
                                                 type:NSCollectionChangeInsert
                                                index:0
                                      associatedIndex:3];
      return [[NSOrderedCollectionDifference alloc] initWithChanges:@[ move ]];
    });
    made("bad-type", ^id {
      return [NSOrderedCollectionChange changeWithObject:@"a"
                                                    type:(NSCollectionChangeType)7
                                                   index:0];
    });

    child("hash", "unequal-hashes", ^{
      NSArray *const a = @[ odd(1, 1), odd(2, 2), odd(3, 3) ];
      NSArray *const b = @[ odd(1, 10), odd(2, 2), odd(4, 4) ];
      NSOrderedCollectionDifference *const difference = [a differenceFromArray:b];
      probe_note("hash",
                 "case=unequal-hashes removals=%lu insertions=%lu hash-calls=%d "
                 "equal-calls=%d",
                 (unsigned long)difference.removals.count,
                 (unsigned long)difference.insertions.count, hash_calls, equal_calls);
    });

    for (int n = 12500; n <= 100000; n *= 2) {
        char name[32];

        snprintf(name, sizeof name, "all-different-%d", n);
        const char *const label = name;
        child("time", name, ^{
          NSMutableArray *const x = [NSMutableArray array];
          NSMutableArray *const y = [NSMutableArray array];
          for (int i = 0; i < n; i++) {
              [x addObject:@(i)];
              [y addObject:@(n + i)];
          }
          mach_timebase_info_data_t base;
          mach_timebase_info(&base);
          uint64_t const start = mach_absolute_time();
          NSOrderedCollectionDifference *const big = [x differenceFromArray:y];
          uint64_t const spent = mach_absolute_time() - start;
          probe_note("time", "case=%s ms=%llu changes=%lu", label,
                     (unsigned long long)(spent * base.numer / base.denom / 1000000),
                     (unsigned long)(big.removals.count + big.insertions.count));
        });
    }

    apply_case("remove-past-end", ^{
      return @[ removal(@"z", 5) ];
    });
    apply_case("remove-past-end-after-valid", ^{
      return @[ removal(@"q", 1), removal(@"z", 2) ];
    });
    apply_case("insert-past-end", ^{
      return @[ insert(@"z", 5) ];
    });
    apply_case("insert-at-end", ^{
      return @[ insert(@"z", 2) ];
    });
    apply_case("insert-nil-object", ^{
      return @[ insert(nil, 0) ];
    });
    apply_case("remove-nil-object", ^{
      return @[ removal(nil, 0) ];
    });
    apply_case("remove-wrong-object", ^{
      return @[ removal(@"other", 0) ];
    });
    apply_case("insert-member", ^{
      return @[ insert(@"p", 2) ];
    });
    apply_case("insert-member-then-new", ^{
      return @[ insert(@"p", 1), insert(@"z", 3) ];
    });
    apply_case("two-removals-at-1", ^{
      return @[ removal(@"q", 1), removal(@"q", 1) ];
    });
    apply_case("two-insertions-at-1", ^{
      return @[ insert(@"y", 1), insert(@"z", 1) ];
    });
    return 0;
}
