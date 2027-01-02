// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R245: what R66 left open about NSNotificationCenter and NSNotificationQueue: the block
// token, whether a post by name goes through -postNotification:, observers that refuse
// weak references or register while they are deallocated, and a queue whose observer
// enqueues again, raises, or whose thread or owner goes away.

#import <Foundation/Foundation.h>
#include <objc/message.h>
#include <objc/runtime.h>

#include "../../probe.h"

static const char *text_of(NSString *string)
{
    const char *const text = string != nil ? [string UTF8String] : NULL;

    return text != NULL ? text : "(null)";
}

// Each check runs in its own process: a crash or a hang in one is a result and the
// others still print. The parent never runs a run loop or starts a thread.
static void section(const char *check, NSString * (^body)(void))
{
    int status = 0;

    fflush(stdout);
    alarm(30);
    pid_t const process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        @autoreleasepool {
            NSString *text;
            @try {
                text = body();
            }
            @catch (NSException *exception) {
                text = [NSString stringWithFormat:@"raised=%@ reason=<%@>", [exception name],
                                                  [exception reason]];
            }
            probe_note(check, "value=%s", text_of(text));
        }
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "signal=%d", signal_of(status));
}

static int alive;

@interface Living : NSObject
@end

@implementation Living
- (instancetype)init
{
    self = [super init];
    alive++;
    return self;
}

- (void)dealloc
{
    alive--;
}
@end

static NSMutableArray *events;

@interface Watching : NSNotificationCenter
@end

@implementation Watching
- (void)postNotification:(NSNotification *)notification
{
    [events addObject:[@"postNotification:" stringByAppendingString:notification.name]];
    [super postNotification:notification];
}
@end

@interface Hearer : NSObject
- (void)got:(NSNotification *)notification;
@end

@implementation Hearer
- (void)got:(NSNotification *)notification
{
    [events addObject:[@"got-" stringByAppendingString:notification.name]];
}
@end

static NSNotificationCenter *dealloc_center;

@interface InDealloc : Hearer
@end

@implementation InDealloc
- (void)dealloc
{
    [dealloc_center addObserver:self selector:@selector(got:) name:@"D" object:nil];
    [dealloc_center removeObserver:self];
}
@end

@interface Unweak : Hearer
@end

@implementation Unweak
- (BOOL)allowsWeakReference
{
    return NO;
}

- (BOOL)retainWeakReference
{
    return NO;
}
@end

// A class refuses weak references only when it also has its own -retain and -release,
// which a file built with ARC may not define. This class gets them at run time.
@interface UnweakOwnCount : Unweak
@end

@implementation UnweakOwnCount
@end

static void *retain_through_super(void *object, SEL name)
{
    struct objc_super super = {(__bridge id)object, [Unweak class]};

    return ((void *(*)(struct objc_super *, SEL))objc_msgSendSuper)(&super, name);
}

static void release_through_super(void *object, SEL name)
{
    struct objc_super super = {(__bridge id)object, [Unweak class]};

    ((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&super, name);
}

static void add_own_count(void)
{
    must(class_addMethod([UnweakOwnCount class], sel_registerName("retain"),
                         (IMP)retain_through_super, "@@:"),
         "add retain");
    must(class_addMethod([UnweakOwnCount class], sel_registerName("release"),
                         (IMP)release_through_super, "Vv@:"),
         "add release");
}

@interface SubQueue : NSNotificationQueue
@end

@implementation SubQueue
@end

static int queues_gone;

@interface CountedQueue : NSNotificationQueue
@end

@implementation CountedQueue
- (void)dealloc
{
    queues_gone++;
}
@end

static NSString *joined(void)
{
    NSString *const text = [events componentsJoinedByString:@" "];

    [events removeAllObjects];
    return text.length ? text : @"none";
}

static void keep_default_mode(void)
{
    [[NSRunLoop currentRunLoop] addTimer:[NSTimer timerWithTimeInterval:1000
                                                                repeats:NO
                                                                  block:^(__unused NSTimer *timer){
                                                                  }]
                                 forMode:NSDefaultRunLoopMode];
}

static NSString *unweak(Hearer *observer)
{
    NSNotificationCenter *const center = [NSNotificationCenter new];

    [center addObserver:observer selector:@selector(got:) name:@"U" object:nil];
    [center postNotificationName:@"U" object:nil];
    [center removeObserver:observer];
    [center postNotificationName:@"U" object:nil];
    return joined();
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    events = [NSMutableArray array];

    section("token-protocol", ^{
      id const token = [[NSNotificationCenter new] addObserverForName:@"N"
                                                               object:nil
                                                                queue:nil
                                                           usingBlock:^(__unused NSNotification *n){
                                                           }];
      return [NSString
          stringWithFormat:@"class=%s superclass=%s conforms=%d responds-hash=%d is-nsobject=%d",
                           object_getClassName(token),
                           class_getName(class_getSuperclass(object_getClass(token))),
                           (int)[token conformsToProtocol:@protocol(NSObject)],
                           (int)[token respondsToSelector:@selector(hash)],
                           (int)[token isKindOfClass:[NSObject class]]];
    });
    section("post-name-funnel", ^{
      Watching *const center = [Watching new];
      [center postNotificationName:@"Unheard" object:nil userInfo:nil];
      NSString *const unheard = joined();
      Hearer *const hearer = [Hearer new];
      [center addObserver:hearer selector:@selector(got:) name:@"Heard" object:nil];
      [center postNotificationName:@"Heard" object:nil userInfo:nil];
      NSString *const with_info = joined();
      [center postNotificationName:@"Heard" object:nil];
      return [NSString stringWithFormat:@"unheard=[%@] heard=[%@] two-argument-form=[%@]", unheard,
                                        with_info, joined()];
    });
    section("unweak-observer", ^{
      return unweak([Unweak new]);
    });
    section("unweak-observer-own-count", ^{
      add_own_count();
      return unweak([UnweakOwnCount new]);
    });
    section("add-in-dealloc", ^{
      dealloc_center = [NSNotificationCenter new];
      @autoreleasepool {
          (void)[InDealloc new];
      }
      [dealloc_center postNotificationName:@"D" object:nil];
      return [@"survived " stringByAppendingString:joined()];
    });
    section("queue-reenqueue-forever", ^{
      NSNotificationCenter *const center = [NSNotificationCenter new];
      NSNotificationQueue *const queue =
          [[NSNotificationQueue alloc] initWithNotificationCenter:center];
      __block int posts = 0;
      __block int posts_at_timer = -1;
      __block int passes = 0;
      __block int passes_at_timer = -1;
      CFRunLoopObserverRef const counter = CFRunLoopObserverCreateWithHandler(
          NULL, kCFRunLoopBeforeTimers, true, 0,
          ^(__unused CFRunLoopObserverRef observer, __unused CFRunLoopActivity activity) {
            passes++;
          });
      CFRunLoopAddObserver(CFRunLoopGetCurrent(), counter, kCFRunLoopDefaultMode);
      id const token =
          [center addObserverForName:@"R"
                              object:nil
                               queue:nil
                          usingBlock:^(__unused NSNotification *n) {
                            if (++posts < 1000)
                                [queue enqueueNotification:[NSNotification notificationWithName:@"R"
                                                                                         object:nil]
                                              postingStyle:NSPostASAP
                                              coalesceMask:0
                                                  forModes:nil];
                          }];
      [NSTimer scheduledTimerWithTimeInterval:0
                                      repeats:NO
                                        block:^(__unused NSTimer *timer) {
                                          posts_at_timer = posts;
                                          passes_at_timer = passes;
                                        }];
      [queue enqueueNotification:[NSNotification notificationWithName:@"R" object:nil]
                    postingStyle:NSPostASAP];
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.5, false);
      (void)token;
      return [NSString stringWithFormat:@"posts=%d posts-at-timer=%d passes=%d passes-at-timer=%d",
                                        posts, posts_at_timer, passes, passes_at_timer];
    });
    section("queue-exception", ^{
      NSNotificationCenter *const center = [NSNotificationCenter new];
      NSNotificationQueue *const queue =
          [[NSNotificationQueue alloc] initWithNotificationCenter:center];
      id const token = [center addObserverForName:nil
                                           object:nil
                                            queue:nil
                                       usingBlock:^(NSNotification *n) {
                                         [events addObject:n.name];
                                         if ([n.name isEqualToString:@"X"])
                                             [NSException raise:@"Planned" format:@"by observer"];
                                       }];
      keep_default_mode();
      [queue enqueueNotification:[NSNotification notificationWithName:@"X" object:nil]
                    postingStyle:NSPostASAP];
      [queue enqueueNotification:[NSNotification notificationWithName:@"Y" object:nil]
                    postingStyle:NSPostASAP];
      @try {
          CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
          [events addObject:@"run-returned"];
      }
      @catch (NSException *exception) {
          [events addObject:[@"left-run-loop-" stringByAppendingString:exception.name]];
      }
      [events addObject:@"|"];
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
      [events addObject:@"|"];
      [queue enqueueNotification:[NSNotification notificationWithName:@"Z" object:nil]
                    postingStyle:NSPostASAP];
      CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
      (void)token;
      return joined();
    });
    section("queue-thread-exit", ^{
      NSNotificationQueue *const shared =
          [[NSNotificationQueue alloc] initWithNotificationCenter:[NSNotificationCenter new]];
      for (int own_queue = 0; own_queue < 2; own_queue++) {
          NSThread *const thread = [[NSThread alloc] initWithBlock:^{
            NSNotificationQueue *const queue =
                own_queue ? [NSNotificationQueue defaultQueue] : shared;
            [queue enqueueNotification:[NSNotification notificationWithName:@"T"
                                                                     object:[Living new]]
                          postingStyle:NSPostASAP];
          }];
          [thread start];
          while (![thread isFinished])
              usleep(1000);
          usleep(100000);
          [events addObject:[NSString stringWithFormat:@"%s-alive-after-exit=%d",
                                                       own_queue ? "default-queue" : "shared-queue",
                                                       alive]];
      }
      return joined();
    });
    section("queue-released-after-post", ^{
      keep_default_mode();
      @autoreleasepool {
          CountedQueue *const queue =
              [[CountedQueue alloc] initWithNotificationCenter:[NSNotificationCenter new]];
          [queue enqueueNotification:[NSNotification notificationWithName:@"Q" object:nil]
                        postingStyle:NSPostASAP];
      }
      [events addObject:[NSString stringWithFormat:@"before-run=%d", queues_gone]];
      for (int pass = 1; pass <= 3; pass++) {
          @autoreleasepool {
              CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
          }
          [events addObject:[NSString stringWithFormat:@"after-run-%d=%d", pass, queues_gone]];
      }
      return joined();
    });
    section("default-queue-subclass", ^{
      __block NSString *text = nil;
      NSThread *const thread = [[NSThread alloc] initWithBlock:^{
        id const first = [SubQueue defaultQueue];
        text =
            [NSString stringWithFormat:@"sub-first=%s same-as-base=%d", object_getClassName(first),
                                       (int)(first == [NSNotificationQueue defaultQueue])];
      }];
      [thread start];
      while (![thread isFinished])
          usleep(1000);
      return text;
    });
    return 0;
}
