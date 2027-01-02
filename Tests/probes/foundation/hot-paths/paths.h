// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The paths of Foundation's runtime services that a program runs most: posting a
// notification, key-value coding, an invocation and a forwarded message. One source, built
// on a Mac by the probe beside it and for GRAPHYX by the foundation image program, so the
// two sets of numbers are of the same work. It is written to build with and without ARC.

#ifndef HOT_PATHS_H
#define HOT_PATHS_H

#import <Foundation/Foundation.h>
#include <stdio.h>
#include <time.h>

@interface PathModel : NSObject {
    long _count;
}
@property(nonatomic, strong) NSString *name;
@property(nonatomic, strong) PathModel *next;
@property(nonatomic) long count;
@property(nonatomic) long seen;
- (long)sumOf:(long)a and:(long)b;
- (void)note:(NSNotification *)notification;
@end

@implementation PathModel
@synthesize count = _count;

- (long)sumOf:(long)a and:(long)b
{
    return a + b;
}

- (void)note:(NSNotification *)notification
{
    (void)notification;
    _seen++;
}

@end

// Has no -sumOf:and:, and passes it on in the way `full` says.
@interface PathRelay : NSObject
@property(nonatomic, strong) PathModel *model;
@property(nonatomic) BOOL full;
@end

@implementation PathRelay

- (id)forwardingTargetForSelector:(SEL)selector
{
    (void)selector;
    return _full ? nil : _model;
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    return [_model methodSignatureForSelector:selector];
}

- (void)forwardInvocation:(NSInvocation *)invocation
{
    [invocation invokeWithTarget:_model];
}

@end

static long path_sink;

static void path_time(const char *name, long rounds, void (^body)(long rounds))
{
    struct timespec start, end;
    double nanoseconds;

    body(rounds / 10 > 0 ? rounds / 10 : 1);
    clock_gettime(CLOCK_MONOTONIC, &start);
    body(rounds);
    clock_gettime(CLOCK_MONOTONIC, &end);
    nanoseconds = (double)(end.tv_sec - start.tv_sec) * 1e9 + (double)(end.tv_nsec - start.tv_nsec);
    printf("hot-path name=%s rounds=%ld ns-per-round=%.1f\n", name, rounds,
           nanoseconds / (double)rounds);
    fflush(stdout);
}

// `rounds` is the count for the cheapest path; the dearer ones run a part of it.
static void hot_paths(long rounds)
{
    @autoreleasepool {
        NSNotificationCenter *const center = [[NSNotificationCenter alloc] init];
        PathModel *const model = [[PathModel alloc] init];
        PathModel *const inner = [[PathModel alloc] init];
        PathRelay *const relay = [[PathRelay alloc] init];
        NSMutableArray *const others = [NSMutableArray array];
        NSNumber *const seven = [NSNumber numberWithLong:7];
        NSMethodSignature *const signature = [model methodSignatureForSelector:@selector(sumOf:
                                                                                           and:)];

        model.name = @"outer";
        model.next = inner;
        inner.name = @"inner";
        relay.model = model;

        path_time("post-unobserved", rounds, ^(long n) {
          for (long i = 0; i < n; i++)
              [center postNotificationName:@"PathNobody" object:nil];
        });
        [center addObserver:model selector:@selector(note:) name:@"PathOne" object:nil];
        path_time("post-one-observer", rounds, ^(long n) {
          for (long i = 0; i < n; i++)
              [center postNotificationName:@"PathOne" object:nil];
        });
        for (int i = 0; i < 1000; i++) {
            PathModel *const other = [[PathModel alloc] init];
            [others addObject:other];
            [center addObserver:other
                       selector:@selector(note:)
                           name:[NSString stringWithFormat:@"PathOther%d", i]
                         object:nil];
        }
        path_time("post-one-of-1001-observers", rounds, ^(long n) {
          for (long i = 0; i < n; i++)
              [center postNotificationName:@"PathOne" object:nil];
        });
        path_time("add-remove-observer", rounds / 4, ^(long n) {
          for (long i = 0; i < n; i++) {
              [center addObserver:inner selector:@selector(note:) name:@"PathTwo" object:nil];
              [center removeObserver:inner name:@"PathTwo" object:nil];
          }
        });

        path_time("kvc-get-object", rounds, ^(long n) {
          for (long i = 0; i < n; i++)
              path_sink += (long)[[model valueForKey:@"name"] length];
        });
        path_time("kvc-get-long", rounds, ^(long n) {
          for (long i = 0; i < n; i++) {
              @autoreleasepool {
                  path_sink += [[model valueForKey:@"count"] longValue];
              }
          }
        });
        path_time("kvc-set-object", rounds, ^(long n) {
          for (long i = 0; i < n; i++)
              [model setValue:@"again" forKey:@"name"];
        });
        path_time("kvc-set-long", rounds, ^(long n) {
          for (long i = 0; i < n; i++)
              [model setValue:seven forKey:@"count"];
        });
        path_time("kvc-get-key-path", rounds / 2, ^(long n) {
          for (long i = 0; i < n; i++)
              path_sink += (long)[[model valueForKeyPath:@"next.name"] length];
        });

        path_time("signature-for-types", rounds, ^(long n) {
          for (long i = 0; i < n; i++)
              path_sink += (long)[[NSMethodSignature signatureWithObjCTypes:"q32@0:8q16q24"]
                  numberOfArguments];
        });
        {
            NSInvocation *const invocation = [NSInvocation invocationWithMethodSignature:signature];
            long a = 1, b = 2;
            invocation.target = model;
            invocation.selector = @selector(sumOf:and:);
            [invocation setArgument:&a atIndex:2];
            [invocation setArgument:&b atIndex:3];
            path_time("invocation-invoke", rounds, ^(long n) {
              for (long i = 0; i < n; i++)
                  [invocation invoke];
            });
        }
        path_time("invocation-make-and-invoke", rounds / 4, ^(long n) {
          for (long i = 0; i < n; i++) {
              @autoreleasepool {
                  NSInvocation *const invocation =
                      [NSInvocation invocationWithMethodSignature:signature];
                  long a = i, b = 2, sum = 0;
                  invocation.selector = @selector(sumOf:and:);
                  [invocation setArgument:&a atIndex:2];
                  [invocation setArgument:&b atIndex:3];
                  [invocation invokeWithTarget:model];
                  [invocation getReturnValue:&sum];
                  path_sink += sum;
              }
          }
        });
        relay.full = NO;
        path_time("forward-to-target", rounds, ^(long n) {
          for (long i = 0; i < n; i++)
              path_sink += [(PathModel *)(id)relay sumOf:i and:1];
        });
        relay.full = YES;
        path_time("forward-invocation", rounds / 4, ^(long n) {
          for (long i = 0; i < n; i++) {
              @autoreleasepool {
                  path_sink += [(PathModel *)(id)relay sumOf:i and:1];
              }
          }
        });
        printf("hot-path name=end seen=%ld sink=%ld\n", model.seen, path_sink);
    }
}

#endif
