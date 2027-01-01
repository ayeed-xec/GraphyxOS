/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The NSNotificationCenter and NSNotificationQueue cases of probe foundation/notifications
   (R66), one per line. */

#import <Foundation/Foundation.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

#ifdef OURS
#include "ours.h"
void _NSRaise(NSString *name, NSString *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    NSString *const reason = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    [NSException raise:name format:@"%@", reason];
    abort();
}
#endif

static NSNotificationCenter *center;
static NSMutableArray *events;

static NSString *taken(void)
{
    NSString *const joined = [events componentsJoinedByString:@" "];
    NSMutableString *const clean = [NSMutableString string];
    NSArray *const words = [joined componentsSeparatedByString:@" "];
    for (NSString *word in words) {
        NSString *w = word;
        while ([w hasSuffix:@","])
            w = [w substringToIndex:[w length] - 1];
        if ([w length] > 0)
            [clean appendFormat:@"%@ ", w];
    }
    NSString *const result =
        [clean stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    [events removeAllObjects];
    return [result length] > 0 ? result : @"none";
}

static void event(NSString *text)
{
    [events addObject:text];
}

static NSString *with_center(NSString * (^body)(void))
{
    center = [[NSNotificationCenter alloc] init];
    NSString *const result = body();
    center = nil;
    return result;
}

static atomic_int listeners_alive;

@interface Listener : NSObject {
    NSString *_label;
    void (^_action)(NSNotification *);
}
+ (instancetype)named:(NSString *)label;
+ (instancetype)named:(NSString *)label action:(void (^)(NSNotification *))action;
- (void)got:(NSNotification *)notification;
- (void)gotNothing;
@end
@implementation Listener
+ (instancetype)named:(NSString *)label
{
    return [[self alloc] initWithLabel:label action:nil];
}
+ (instancetype)named:(NSString *)label action:(void (^)(NSNotification *))action
{
    return [[self alloc] initWithLabel:label action:action];
}
- (instancetype)initWithLabel:(NSString *)label action:(void (^)(NSNotification *))action
{
    self = [super init];
    _label = [label copy];
    _action = [action copy];
    atomic_fetch_add(&listeners_alive, 1);
    return self;
}
- (void)dealloc
{
    atomic_fetch_sub(&listeners_alive, 1);
}
- (void)got:(NSNotification *)notification
{
    event(_label);
    if (_action != nil)
        _action(notification);
}
- (void)gotNothing
{
    event(_label);
}
@end

/* Takes itself out of the center when it goes. */
@interface Leaver : Listener
@end
@implementation Leaver
- (void)dealloc
{
    [center removeObserver:self];
}
@end

/* Counts what it hears; each is called by one thread at a time. */
@interface Counter : NSObject {
  @public
    int _count;
}
- (void)count:(NSNotification *)notification;
- (void)shared:(NSNotification *)notification;
@end
@implementation Counter
- (void)count:(NSNotification *)notification
{
    (void)notification;
    _count++;
}
- (void)shared:(NSNotification *)notification
{
    (void)notification;
}
@end

/* Who is left of six registrations of one observer after a removal: the cases of the probe's
   section "remove". */
static NSString *left_after(void (^removal)(Listener *one, id object, id other))
{
    id const object = @"object";
    id const other = @"other";
    Listener *const one = [Listener named:@"one"];
    NSMutableArray *const left = [NSMutableArray array];
    NSString *const names[] = {@"N", @"N", @"N", @"M", nil, nil};
    id const objects[] = {object, other, nil, object, object, nil};
    static NSString *const labels[] = {@"N+object", @"N+other",    @"N+nil",
                                       @"M+object", @"nil+object", @"nil+nil"};
    for (int i = 0; i < 6; i++) {
        center = [[NSNotificationCenter alloc] init];
        [center addObserver:one selector:@selector(got:) name:names[i] object:objects[i]];
        removal(one, object, other);
        [center postNotificationName:names[i] != nil ? names[i] : @"N"
                              object:objects[i] != nil ? objects[i] : object];
        if (![taken() isEqualToString:@"none"])
            [left addObject:labels[i]];
    }
    center = nil;
    return [@"left=" stringByAppendingString:[left componentsJoinedByString:@","]];
}

static void *run_block(void *block)
{
    @autoreleasepool {
        ((__bridge void (^)(void))block)();
    }
    return NULL;
}

/* Three threads register, post to themselves, remove and post again, a third of their
   observers going without removal; two more post a shared name all the while. */
static NSString *concurrent(void)
{
    enum { ROUNDS = 2000 };
    NSNotificationCenter *const shared = [[NSNotificationCenter alloc] init];
    __block atomic_int missed = 0, late = 0;
    pthread_t threads[5];
    void (^blocks[5])(void);

    for (int i = 0; i < 3; i++) {
        NSString *const name = [NSString stringWithFormat:@"Own%d", i];
        blocks[i] = ^{
          for (int round = 0; round < ROUNDS; round++) {
              @autoreleasepool {
                  Counter *const one = [Counter new];
                  __block int by_block = 0;
                  id token = nil;
                  [shared addObserver:one selector:@selector(shared:) name:@"Shared" object:nil];
                  if (round % 2 == 0)
                      [shared addObserver:one selector:@selector(count:) name:name object:nil];
                  else
                      token = [shared addObserverForName:name
                                                  object:nil
                                                   queue:nil
                                              usingBlock:^(NSNotification *notification) {
                                                (void)notification;
                                                by_block++;
                                              }];
                  [shared postNotificationName:name object:nil];
                  if (one->_count + by_block != 1)
                      missed++;
                  if (token != nil)
                      [shared removeObserver:token];
                  [shared removeObserver:one name:name object:nil];
                  [shared postNotificationName:name object:nil];
                  if (one->_count + by_block != 1)
                      late++;
                  if (round % 3 != 0)
                      [shared removeObserver:one];
              }
          }
        };
    }
    for (int i = 3; i < 5; i++)
        blocks[i] = ^{
          for (int round = 0; round < ROUNDS; round++)
              [shared postNotificationName:@"Shared" object:nil];
        };
    for (int i = 0; i < 5; i++)
        pthread_create(&threads[i], NULL, run_block, (__bridge void *)blocks[i]);
    for (int i = 0; i < 5; i++)
        pthread_join(threads[i], NULL);
    return [NSString stringWithFormat:@"survived own-post-missed=%d own-post-after-removal=%d",
                                      (int)missed, (int)late];
}

static Listener *listen(NSString *label, NSString *name, id object)
{
    Listener *const listener = [Listener named:label];
    [center addObserver:listener selector:@selector(got:) name:name object:object];
    return listener;
}

static id add_block(NSString *label, id captured)
{
    return [center addObserverForName:@"N"
                               object:nil
                                queue:nil
                           usingBlock:^(NSNotification *notification) {
                             (void)notification;
                             (void)captured;
                             event(label);
                           }];
}

static void out(const char *section, const char *name, NSString *value)
{
    printf("%s case=%s value=%s\n", section, name, [value description].UTF8String);
}

static NSString *raised(void (^body)(void))
{
    @try {
        body();
        return @"no-raise";
    }
    @catch (NSException *exception) {
        return [NSString stringWithFormat:@"raised=%@ reason=%@", exception.name, exception.reason];
    }
}

/* ---- NSNotificationQueue: the queue cases of R66, side by side ---- */

static NSString *q_norm(NSString *text)
{
    NSString *const named =
        [text stringByReplacingOccurrencesOfString:NSStringFromClass([NSNotificationQueue class])
                                        withString:@"NSNotificationQueue"];
    return [named stringByReplacingOccurrencesOfString:@"0x[0-9a-f]+"
                                            withString:@"<address>"
                                               options:NSRegularExpressionSearch
                                                 range:NSMakeRange(0, [named length])];
}

static NSNotification *q_note(NSString *name, id object, NSDictionary *info)
{
    return [NSNotification notificationWithName:name object:object userInfo:info];
}

static void q_run_mode(NSString *mode)
{
    CFRunLoopRunInMode((__bridge CFStringRef)mode, 0.05, false);
}

static void q_queue_note(NSNotificationQueue *queue, NSString *name, id object, NSString *info,
                         NSPostingStyle style, NSNotificationCoalescing mask, NSArray *modes)
{
    [queue enqueueNotification:q_note(name, object, info != nil ? @{@"i" : info} : nil)
                  postingStyle:style
                  coalesceMask:mask
                      forModes:modes];
}

static NSString *q_raised_name(void (^body)(void))
{
    @try {
        body();
        return @"no-raise";
    }
    @catch (NSException *exception) {
        return [@"raised=" stringByAppendingString:exception.name];
    }
}

static int q_alive;

@interface QLiving : NSObject
@end
@implementation QLiving
- (instancetype)init
{
    self = [super init];
    q_alive++;
    return self;
}
- (void)dealloc
{
    q_alive--;
}
@end

static void probe_queue(void)
{
    static NSString *const other_mode = @"other-mode";
    NSNotificationCenter *const own = [[NSNotificationCenter alloc] init];
    NSNotificationQueue *const queue = [[NSNotificationQueue alloc] initWithNotificationCenter:own];
    NSNotificationCoalescing const both =
        NSNotificationCoalescingOnName | NSNotificationCoalescingOnSender;
    id const token = [own addObserverForName:nil
                                      object:nil
                                       queue:nil
                                  usingBlock:^(NSNotification *notification) {
                                    id const info = [[notification userInfo] objectForKey:@"i"];
                                    event([NSString stringWithFormat:@"%@%@", [notification name],
                                                                     info != nil ? info : @""]);
                                  }];
    NSTimer *const keeps_mode = [NSTimer timerWithTimeInterval:1000
                                                       repeats:NO
                                                         block:^(NSTimer *fired) {
                                                           (void)fired;
                                                         }];

    [[NSRunLoop currentRunLoop] addTimer:keeps_mode forMode:other_mode];
    {
        __block NSNotificationQueue *elsewhere = nil;
        __block BOOL stable = NO;
        dispatch_semaphore_t const done = dispatch_semaphore_create(0);
        [NSThread detachNewThreadWithBlock:^{
          elsewhere = [NSNotificationQueue defaultQueue];
          stable = elsewhere == [NSNotificationQueue defaultQueue];
          dispatch_semaphore_signal(done);
        }];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        out("queue-default", "identity",
            [NSString stringWithFormat:
                          @"same=%d other-thread-same=%d other-thread-stable=%d own-class=%d %@",
                          [NSNotificationQueue defaultQueue] == [NSNotificationQueue defaultQueue],
                          [NSNotificationQueue defaultQueue] == elsewhere, stable,
                          [queue isKindOfClass:[NSNotificationQueue class]],
                          q_norm([queue description])]);
    }
    {
        id const heard = [[NSNotificationCenter defaultCenter]
            addObserverForName:@"D"
                        object:nil
                         queue:nil
                    usingBlock:^(NSNotification *notification) {
                      (void)notification;
                      event(@"default-center");
                    }];
        [[NSNotificationQueue defaultQueue] enqueueNotification:q_note(@"D", nil, nil)
                                                   postingStyle:NSPostNow];
        [[NSNotificationQueue new] enqueueNotification:q_note(@"D", nil, nil)
                                          postingStyle:NSPostNow];
        [[NSNotificationCenter defaultCenter] removeObserver:heard];
        out("queue-default", "posts-to-default-center", taken());
    }
    {
        NSNotificationQueue *const noCenter =
            [[NSNotificationQueue alloc] initWithNotificationCenter:nil];
        out("queue-default", "nil-center", q_norm([noCenter description]));
    }
    {
        [queue enqueueNotification:q_note(@"A", nil, nil) postingStyle:NSPostNow];
        event(@"enqueued");
        out("queue-style", "now", taken());
    }
    {
        [queue enqueueNotification:q_note(@"A", nil, nil) postingStyle:NSPostASAP];
        event(@"enqueued");
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-style", "asap", taken());
    }
    {
        [queue enqueueNotification:q_note(@"A", nil, nil) postingStyle:NSPostWhenIdle];
        event(@"enqueued");
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-style", "idle", taken());
    }
    {
        q_queue_note(queue, @"I", nil, @"1", NSPostWhenIdle, 0, nil);
        q_queue_note(queue, @"A", nil, @"2", NSPostASAP, 0, nil);
        q_queue_note(queue, @"I", nil, @"3", NSPostWhenIdle, 0, nil);
        q_queue_note(queue, @"A", nil, @"4", NSPostASAP, 0, nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-style", "idle-then-asap", taken());
    }
    {
        NSTimer *const timer = [NSTimer scheduledTimerWithTimeInterval:0
                                                               repeats:NO
                                                                 block:^(NSTimer *fired) {
                                                                   (void)fired;
                                                                   event(@"timer");
                                                                 }];
        q_queue_note(queue, @"I", nil, nil, NSPostWhenIdle, 0, nil);
        q_queue_note(queue, @"A", nil, nil, NSPostASAP, 0, nil);
        [[NSRunLoop currentRunLoop] performBlock:^{
          event(@"performed");
        }];
        q_run_mode(NSDefaultRunLoopMode);
        [timer invalidate];
        out("queue-style", "against-timer-and-performer", taken());
    }
    {
        q_queue_note(queue, @"I", nil, @"1", NSPostWhenIdle, 0, nil);
        q_queue_note(queue, @"I", nil, @"2", NSPostWhenIdle, 0, nil);
        q_queue_note(queue, @"A", nil, @"3", NSPostASAP, 0, nil);
        q_queue_note(queue, @"A", nil, @"4", NSPostASAP, 0, nil);
        for (int i = 0; i < 4; i++) {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
            event(@"|");
        }
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-style", "idle-and-zero-timeout-passes", taken());
    }
    {
        __block int times = 0;
        id const again = [own addObserverForName:@"A"
                                          object:nil
                                           queue:nil
                                      usingBlock:^(NSNotification *notification) {
                                        (void)notification;
                                        if (times++ == 0)
                                            q_queue_note(queue, @"B", nil, nil, NSPostASAP, 0, nil);
                                      }];
        q_queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, nil);
        q_queue_note(queue, @"C", nil, @"2", NSPostASAP, 0, nil);
        q_run_mode(NSDefaultRunLoopMode);
        [own removeObserver:again];
        out("queue-style", "enqueued-in-observer", taken());
    }
    for (int style = 0; style < 6; style++) {
        char name[20];
        if (style >= 1 && style <= 3)
            continue;
        snprintf(name, sizeof(name), "style-%d", style);
        [queue enqueueNotification:q_note(@"A", nil, nil) postingStyle:(NSPostingStyle)style];
        event(@"enqueued");
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-style", name, taken());
    }
    out("queue-style", "nil-notification", q_raised_name(^{
          [queue enqueueNotification:nil postingStyle:NSPostASAP];
        }));
    for (int mask = 0; mask < 4; mask++) {
        char name[20];
        snprintf(name, sizeof(name), "mask-%d", mask);
        NSNotificationCoalescing const chosen = (NSNotificationCoalescing)mask;
        q_queue_note(queue, @"A", @"x", @"1", NSPostASAP, chosen, nil);
        q_queue_note(queue, @"B", @"x", @"2", NSPostASAP, chosen, nil);
        q_queue_note(queue, @"A", @"y", @"3", NSPostASAP, chosen, nil);
        q_queue_note(queue, @"A", @"x", @"4", NSPostASAP, chosen, nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", name, taken());
    }
    {
        [queue enqueueNotification:q_note(@"A", @"x", @{@"i" : @"1"}) postingStyle:NSPostASAP];
        [queue enqueueNotification:q_note(@"A", @"y", @{@"i" : @"2"}) postingStyle:NSPostASAP];
        [queue enqueueNotification:q_note(@"A", @"x", @{@"i" : @"3"}) postingStyle:NSPostASAP];
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "short-form-uses", taken());
    }
    {
        q_queue_note(queue, @"A", @"x", @"1", NSPostASAP, 0, nil);
        q_queue_note(queue, @"A", @"x", @"2", NSPostASAP, 0, nil);
        q_queue_note(queue, @"A", @"x", @"3", NSPostASAP, both, nil);
        q_queue_note(queue, @"A", @"x", @"4", NSPostASAP, 0, nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "later-mask-decides", taken());
    }
    {
        q_queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, nil);
        q_queue_note(queue, @"A", [NSMutableString stringWithString:@"x"], @"2", NSPostASAP, both,
                     nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "equal-sender-other-pointer", taken());
    }
    {
        q_queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, nil);
        q_queue_note(queue, @"A", @"x", @"2", NSPostNow, both, nil);
        event(@"enqueued");
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "now-clears-waiting", taken());
    }
    {
        q_queue_note(queue, @"A", @"x", @"1", NSPostWhenIdle, both, nil);
        q_queue_note(queue, @"A", @"x", @"2", NSPostASAP, both, nil);
        q_queue_note(queue, @"A", @"x", @"3", NSPostWhenIdle, both, nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "across-styles", taken());
    }
    {
        q_queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, nil);
        q_queue_note(queue, @"A", @"x", @"2", NSPostWhenIdle, both, nil);
        q_queue_note(queue, @"C", nil, @"3", NSPostASAP, 0, nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "asap-then-idle", taken());
    }
    {
        q_queue_note(queue, @"A", @"x", @"1", NSPostWhenIdle, both, nil);
        q_queue_note(queue, @"C", nil, @"2", NSPostASAP, 0, nil);
        q_queue_note(queue, @"A", @"x", @"3", NSPostASAP, both, nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "idle-then-asap", taken());
    }
    {
        q_queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, nil);
        q_queue_note(queue, @"C", nil, @"2", NSPostASAP, 0, nil);
        q_queue_note(queue, @"A", @"x", @"3", NSPostASAP, both, nil);
        q_queue_note(queue, @"D", nil, @"4", NSPostASAP, 0, nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "place-kept", taken());
    }
    {
        q_queue_note(queue, @"A", @"x", @"1", NSPostASAP, 0, nil);
        q_queue_note(queue, @"C", nil, @"2", NSPostASAP, 0, nil);
        q_queue_note(queue, @"A", @"x", @"3", NSPostASAP, 0, nil);
        q_queue_note(queue, @"A", @"x", @"4", NSPostASAP, both, nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "three-equal-then-one", taken());
    }
    {
        q_queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, @[ other_mode ]);
        q_queue_note(queue, @"A", @"x", @"2", NSPostASAP, both, nil);
        q_run_mode(other_mode);
        event(@"|");
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-coalesce", "across-modes", taken());
    }
    {
        q_queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[ other_mode ]);
        q_queue_note(queue, @"A", nil, @"2", NSPostWhenIdle, 0, @[ other_mode ]);
        q_queue_note(queue, @"A", nil, @"3", NSPostASAP, 0, nil);
        q_run_mode(NSDefaultRunLoopMode);
        event(@"|");
        q_run_mode(other_mode);
        out("queue-modes", "other-mode", taken());
    }
    {
        q_queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[ other_mode, NSDefaultRunLoopMode ]);
        q_run_mode(NSDefaultRunLoopMode);
        event(@"|");
        q_run_mode(other_mode);
        out("queue-modes", "two-modes-delivered-once", taken());
    }
    {
        q_queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[ NSRunLoopCommonModes ]);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-modes", "common-modes", taken());
    }
    {
        q_queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[]);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-modes", "empty-list", taken());
    }
    {
        q_queue_note(queue, @"A", nil, @"1", NSPostNow, 0, @[ other_mode ]);
        event(@"|");
        q_run_mode(other_mode);
        out("queue-modes", "now-in-other-mode", taken());
    }
    for (int mask = 0; mask < 4; mask++) {
        char name[20];
        snprintf(name, sizeof(name), "mask-%d", mask);
        q_queue_note(queue, @"A", @"x", @"1", NSPostASAP, 0, nil);
        q_queue_note(queue, @"B", @"x", @"2", NSPostWhenIdle, 0, nil);
        q_queue_note(queue, @"A", @"y", @"3", NSPostWhenIdle, 0, nil);
        q_queue_note(queue, @"A", @"x", @"4", NSPostASAP, 0, @[ other_mode ]);
        [queue dequeueNotificationsMatching:q_note(@"A", @"x", nil) coalesceMask:(NSUInteger)mask];
        q_run_mode(NSDefaultRunLoopMode);
        event(@"|");
        q_run_mode(other_mode);
        out("queue-dequeue", name, taken());
    }
    {
        @autoreleasepool {
            NSNotificationQueue *const dropped =
                [[NSNotificationQueue alloc] initWithNotificationCenter:own];
            q_queue_note(dropped, @"A", nil, @"1", NSPostASAP, 0, nil);
        }
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-lifetime", "queue-dropped-before-run", taken());
    }
    {
        int const before = q_alive;
        @autoreleasepool {
            q_queue_note(queue, @"A", [QLiving new], nil, NSPostASAP, 0, nil);
        }
        int const waiting = q_alive - before;
        @autoreleasepool {
            q_run_mode(NSDefaultRunLoopMode);
        }
        (void)taken();
        out("queue-lifetime", "object-retained-while-waiting",
            [NSString stringWithFormat:@"waiting=%d after=%d", waiting, q_alive - before]);
    }
    {
        dispatch_semaphore_t const done = dispatch_semaphore_create(0);
        [NSThread detachNewThreadWithBlock:^{
          q_queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, nil);
          dispatch_semaphore_signal(done);
        }];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        usleep(50000);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-lifetime", "enqueued-on-other-thread", taken());
        /* What the thread that ended left behind is not posted by this thread later. */
        q_queue_note(queue, @"B", nil, nil, NSPostASAP, 0, nil);
        q_run_mode(NSDefaultRunLoopMode);
        out("queue-lifetime", "after-other-thread-ended", taken());
    }
    {
        /* A thread that runs its run loop posts what it enqueued, itself. */
        __block BOOL on_enqueuer = NO;
        __block BOOL posted = NO;
        dispatch_semaphore_t const done = dispatch_semaphore_create(0);
        id const watcher = [own addObserverForName:@"W"
                                            object:nil
                                             queue:nil
                                        usingBlock:^(NSNotification *notification) {
                                          (void)notification;
                                          posted = YES;
                                          on_enqueuer = ![NSThread isMainThread];
                                        }];
        [NSThread detachNewThreadWithBlock:^{
          NSTimer *const keeps = [NSTimer timerWithTimeInterval:1000
                                                        repeats:NO
                                                          block:^(NSTimer *fired) {
                                                            (void)fired;
                                                          }];
          [[NSRunLoop currentRunLoop] addTimer:keeps forMode:NSDefaultRunLoopMode];
          q_queue_note(queue, @"W", nil, nil, NSPostASAP, 0, nil);
          q_run_mode(NSDefaultRunLoopMode);
          [keeps invalidate];
          dispatch_semaphore_signal(done);
        }];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        q_run_mode(NSDefaultRunLoopMode);
        [own removeObserver:watcher];
        (void)taken();
        out("queue-lifetime", "posted-by-enqueuing-thread",
            [NSString stringWithFormat:@"posted=%d on-enqueuer=%d", posted, on_enqueuer]);
    }
    [keeps_mode invalidate];
    {
        q_queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[ @"empty-mode" ]);
        q_run_mode(@"empty-mode");
        out("queue-modes", "mode-without-sources", taken());
    }
    [own removeObserver:token];
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    @autoreleasepool {
        events = [[NSMutableArray alloc] init];

        out("order", "same-key", with_center(^NSString * {
              for (int i = 1; i <= 5; i++)
                  listen([NSString stringWithFormat:@"%d", i], @"N", nil);
              [center postNotificationName:@"N" object:nil];
              return taken();
            }));
        out("order", "mixed-rotated-0", with_center(^NSString * {
              id const object = @"obj";
              for (int round = 0; round < 2; round++) {
                  NSString *const r = [NSString stringWithFormat:@"%d", round];
                  listen([@"both" stringByAppendingString:r], @"N", object);
                  listen([@"name" stringByAppendingString:r], @"N", nil);
                  listen([@"object" stringByAppendingString:r], nil, object);
                  listen([@"any" stringByAppendingString:r], nil, nil);
              }
              [center postNotificationName:@"N" object:object];
              return taken();
            }));
        out("order", "after-removal-and-readd", with_center(^NSString * {
              Listener *const one = listen(@"1", @"N", nil);
              Listener *const two = listen(@"2", @"N", nil);
              listen(@"3", @"N", nil);
              [center removeObserver:two];
              listen(@"4", @"N", nil);
              [center addObserver:two selector:@selector(got:) name:@"N" object:nil];
              [center removeObserver:one];
              [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              [center postNotificationName:@"N" object:nil];
              return taken();
            }));
        out("order", "blocks-and-selectors", with_center(^NSString * {
              listen(@"1", @"N", nil);
              add_block(@"2", nil);
              listen(@"3", @"N", nil);
              [center postNotificationName:@"N" object:nil];
              return taken();
            }));
        out("order", "added-twice", with_center(^NSString * {
              Listener *const one = listen(@"one", @"N", nil);
              [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              [center postNotificationName:@"N" object:nil];
              NSString *const twice = taken();
              [center removeObserver:one name:@"N" object:nil];
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"%@ after-one-removal=%@", twice, taken()];
            }));
        out("match", "nil-posted-object", with_center(^NSString * {
              id const object = @"obj";
              listen(@"both", @"N", object);
              listen(@"name", @"N", nil);
              listen(@"object", nil, object);
              listen(@"any", nil, nil);
              [center postNotificationName:@"N" object:nil];
              return taken();
            }));
        out("match", "other-object", with_center(^NSString * {
              id const object = @"obj";
              listen(@"both", @"N", object);
              listen(@"name", @"N", nil);
              listen(@"object", nil, object);
              listen(@"any", nil, nil);
              [center postNotificationName:@"N" object:@"other"];
              return taken();
            }));
        out("match", "equal-object-other-pointer", with_center(^NSString * {
              id const object = @"obj";
              listen(@"heard", @"N", object);
              [center postNotificationName:@"N" object:[NSMutableString stringWithString:object]];
              return taken();
            }));
        out("match", "equal-name-other-pointer", with_center(^NSString * {
              listen(@"heard", @"N", nil);
              [center postNotificationName:[NSMutableString stringWithString:@"N"] object:nil];
              return taken();
            }));
        out("match", "same-notification-object", with_center(^NSString * {
              __block id seen;
              __block NSDictionary *info;
              [center addObserverForName:@"N"
                                  object:nil
                                   queue:nil
                              usingBlock:^(NSNotification *notification) {
                                seen = [notification object];
                                info = [notification userInfo];
                              }];
              id const object = @"o";
              NSDictionary *const dictionary = @{@"a" : @1};
              [center postNotification:[NSNotification notificationWithName:@"N"
                                                                     object:object
                                                                   userInfo:dictionary]];
              return [NSString
                  stringWithFormat:@"same=%d info=%d", seen == object, info == dictionary];
            }));
        out("wrong", "post-nil", with_center(^NSString * {
              return raised(^{
                [center postNotification:nil];
              });
            }));
        out("wrong", "post-nil-name", with_center(^NSString * {
              listen(@"any", nil, nil);
              [center postNotificationName:nil object:nil];
              return taken();
            }));
        out("wrong", "nil-observer", with_center(^NSString * {
              [center addObserver:nil selector:@selector(got:) name:@"N" object:nil];
              [center postNotificationName:@"N" object:nil];
              return [@"done " stringByAppendingString:taken()];
            }));
        out("wrong", "NULL-selector", with_center(^NSString * {
              [center addObserver:[Listener named:@"one"] selector:(SEL)NULL name:@"N" object:nil];
              [center postNotificationName:@"N" object:nil];
              return [@"added " stringByAppendingString:taken()];
            }));
        out("wrong", "unknown-selector", with_center(^NSString * {
              [center addObserver:[Listener named:@"one"]
                         selector:@selector(missing:)
                             name:@"N"
                           object:nil];
              NSString *const thrown = raised(^{
                [center postNotificationName:@"N" object:nil];
              });
              return [@"added " stringByAppendingString:thrown];
            }));
        out("wrong", "selector-without-argument", with_center(^NSString * {
              [center addObserver:[Listener named:@"one"]
                         selector:@selector(gotNothing)
                             name:@"N"
                           object:nil];
              [center postNotificationName:@"N" object:nil];
              return taken();
            }));
        out("wrong", "nil-block", with_center(^NSString * {
              return raised(^{
                [center addObserverForName:@"N"
                                    object:nil
                                     queue:nil
                                usingBlock:(void (^)(NSNotification *))nil];
              });
            }));
        out("wrong", "remove-nil", with_center(^NSString * {
              listen(@"one", @"N", nil);
              [center removeObserver:nil];
              [center postNotificationName:@"N" object:nil];
              return taken();
            }));
        out("delivery", "observer-raises", with_center(^NSString * {
              __block int once = 0;
              Listener *const one = [Listener named:@"one"
                                             action:^(NSNotification *notification) {
                                               (void)notification;
                                               if (once++ == 0)
                                                   [NSException raise:@"Planned" format:@"by one"];
                                             }];
              [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              Listener *const two = listen(@"two", @"N", nil);
              @try {
                  [center postNotificationName:@"N" object:nil];
              }
              @catch (NSException *exception) {
                  event([@"caught-" stringByAppendingString:exception.name]);
              }
              event(@"again");
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"%@ held=%d", taken(), two != nil];
            }));
        out("delivery", "block-raises", with_center(^NSString * {
              [center addObserverForName:@"N"
                                  object:nil
                                   queue:nil
                              usingBlock:^(NSNotification *notification) {
                                (void)notification;
                                event(@"block");
                                [NSException raise:@"Planned" format:@"by block"];
                              }];
              Listener *const two = listen(@"two", @"N", nil);
              @try {
                  [center postNotificationName:@"N" object:nil];
              }
              @catch (NSException *exception) {
                  event([@"caught-" stringByAppendingString:exception.name]);
              }
              return [NSString stringWithFormat:@"%@ held=%d", taken(), two != nil];
            }));
        out("remove", "later-observer-during-post", with_center(^NSString * {
              __block __weak Listener *later;
              Listener *const two = [Listener named:@"two"];
              later = two;
              Listener *const one = [Listener named:@"one"
                                             action:^(NSNotification *notification) {
                                               (void)notification;
                                               [center removeObserver:later];
                                             }];
              [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              [center addObserver:two selector:@selector(got:) name:@"N" object:nil];
              listen(@"three", @"N", nil);
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"%@ held=%d", taken(), two != nil];
            }));
        out("remove", "later-token-during-post", with_center(^NSString * {
              __block __weak id weakToken;
              id const token = add_block(@"block", nil);
              weakToken = token;
              Listener *const one = [Listener named:@"one"
                                             action:^(NSNotification *notification) {
                                               (void)notification;
                                               [center removeObserver:weakToken];
                                             }];
              [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              [center postNotificationName:@"N" object:nil];
              return taken();
            }));
        out("remove", "self-during-post", with_center(^NSString * {
              __block __weak Listener *weak;
              Listener *const one = [Listener named:@"one"
                                             action:^(NSNotification *notification) {
                                               (void)notification;
                                               [center removeObserver:weak];
                                             }];
              weak = one;
              [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              Listener *const two = listen(@"two", @"N", nil);
              [center postNotificationName:@"N" object:nil];
              event(@"again");
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"%@ held=%d", taken(), two != nil];
            }));
        out("nested", "post-in-post", with_center(^NSString * {
              __block int depth = 0;
              Listener *const one = [Listener named:@"one"
                                             action:^(NSNotification *notification) {
                                               (void)notification;
                                               if (depth++ == 0) {
                                                   event(@"[");
                                                   [center postNotificationName:@"N" object:nil];
                                                   event(@"]");
                                               }
                                             }];
              [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              Listener *const two = listen(@"two", @"N", nil);
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"%@ held=%d", taken(), two != nil];
            }));
        out("add", "during-post", with_center(^NSString * {
              Listener *const late = [Listener named:@"late"];
              __block int added = 0;
              Listener *const one = [Listener named:@"one"
                                             action:^(NSNotification *notification) {
                                               (void)notification;
                                               if (added++ == 0)
                                                   [center addObserver:late
                                                              selector:@selector(got:)
                                                                  name:@"N"
                                                                object:nil];
                                             }];
              [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              Listener *const two = listen(@"two", @"N", nil);
              [center postNotificationName:@"N" object:nil];
              event(@"again");
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"%@ held=%d", taken(), two != nil];
            }));
        out("lifetime", "observer-not-retained", with_center(^NSString * {
              @autoreleasepool {
                  Listener *const one = listen(@"one", @"N", nil);
                  [center postNotificationName:@"N" object:nil];
                  (void)one;
              }
              NSString *const first = taken();
              int const left = atomic_load(&listeners_alive);
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"%@ alive=%d after=%@", first, left, taken()];
            }));
        out("lifetime", "freed-observer-post", with_center(^NSString * {
              Listener *const two = [Listener named:@"two"];
              @autoreleasepool {
                  Listener *const one = listen(@"one", @"N", nil);
                  (void)one;
                  [center removeObserver:two];
                  [center addObserver:two selector:@selector(got:) name:@"N" object:nil];
              }
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"%@ held=%d", taken(), two != nil];
            }));
        out("lifetime", "token-removed", with_center(^NSString * {
              __block id captured = [NSObject new];
              __weak id weakCaptured = captured;
              id token = add_block(@"block", captured);
              captured = nil;
              [center removeObserver:token];
              token = nil;
              [center postNotificationName:@"N" object:nil];
              return
                  [NSString stringWithFormat:@"captured-alive=%d %@", weakCaptured != nil, taken()];
            }));
        out("lifetime", "token-removed-still-held", with_center(^NSString * {
              __block id captured = [NSObject new];
              __weak id weakCaptured = captured;
              id const token = add_block(@"block", captured);
              captured = nil;
              [center removeObserver:token];
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"captured-alive=%d token=%d %@",
                                                weakCaptured != nil, token != nil, taken()];
            }));
        {
            static const char *const names[] = {"observer",
                                                "nil-nil",
                                                "N-nil",
                                                "nil-object",
                                                "N-object",
                                                "N-other",
                                                "nil-observer-N-object"};
            for (int which = 0; which < 7; which++)
                out("remove", names[which], left_after(^(Listener *one, id object, id other) {
                      switch (which) {
                      case 0:
                          [center removeObserver:one];
                          break;
                      case 1:
                          [center removeObserver:one name:nil object:nil];
                          break;
                      case 2:
                          [center removeObserver:one name:@"N" object:nil];
                          break;
                      case 3:
                          [center removeObserver:one name:nil object:object];
                          break;
                      case 4:
                          [center removeObserver:one name:@"N" object:object];
                          break;
                      case 5:
                          [center removeObserver:one name:@"N" object:other];
                          break;
                      default:
                          [center removeObserver:nil name:@"N" object:object];
                          break;
                      }
                    }));
        }
        out("lifetime", "observer-retained-during-call", with_center(^NSString * {
              __block Listener *one;
              __block int during = -1;
              int const before = atomic_load(&listeners_alive);
              @autoreleasepool {
                  one = [Listener named:@"one"
                                 action:^(NSNotification *notification) {
                                   (void)notification;
                                   one = nil;
                                   during = atomic_load(&listeners_alive) - before;
                                 }];
                  [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              }
              /* No pool around the post: the observer goes when the post returns. */
              [center postNotificationName:@"N" object:nil];
              (void)taken();
              return [NSString stringWithFormat:@"during=%d after=%d", during,
                                                atomic_load(&listeners_alive) - before];
            }));
        out("lifetime", "later-observer-freed-during-post", with_center(^NSString * {
              __block Listener *two;
              Listener *one;
              int const before = atomic_load(&listeners_alive);
              @autoreleasepool {
                  one = [Listener
                       named:@"one"
                      action:^(NSNotification *notification) {
                        (void)notification;
                        two = nil;
                        event([NSString
                            stringWithFormat:@"alive=%d", atomic_load(&listeners_alive) - before]);
                      }];
                  [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
                  two = listen(@"two", @"N", nil);
              }
              [center postNotificationName:@"N" object:nil];
              return [NSString
                  stringWithFormat:@"%@ after=%d", taken(), atomic_load(&listeners_alive) - before];
            }));
        out("lifetime", "removes-itself-in-dealloc", with_center(^NSString * {
              int const before = atomic_load(&listeners_alive);
              for (int i = 0; i < 10000; i++) {
                  @autoreleasepool {
                      Leaver *const each = [Leaver named:@"leaver"];
                      [center addObserver:each selector:@selector(got:) name:@"Rare" object:each];
                  }
              }
              [center postNotificationName:@"Rare" object:nil];
              return [NSString
                  stringWithFormat:@"alive=%d %@", atomic_load(&listeners_alive) - before, taken()];
            }));
        out("lifetime", "center-freed", with_center(^NSString * {
              __weak NSNotificationCenter *weak;
              id token;
              @autoreleasepool {
                  NSNotificationCenter *const mine = [NSNotificationCenter new];
                  weak = mine;
                  center = mine;
                  token = add_block(@"block", nil);
                  center = nil;
              }
              BOOL const freed_with_block = weak == nil;
              @autoreleasepool {
                  [weak removeObserver:token];
              }
              return [NSString stringWithFormat:@"center-freed=%d after-removal=%d token=%@",
                                                freed_with_block, weak == nil,
                                                [NSStringFromClass([token class])
                                                    stringByReplacingOccurrencesOfString:@"Our"
                                                                              withString:@""]];
            }));
        out("lifetime", "token-removed-by-name", with_center(^NSString * {
              id const token = add_block(@"block", nil);
              [center removeObserver:token name:@"M" object:nil];
              [center postNotificationName:@"N" object:nil];
              event(@"then");
              [center removeObserver:token name:@"N" object:nil];
              [center postNotificationName:@"N" object:nil];
              return taken();
            }));
        out("threads", "concurrent", concurrent());
        out("threads", "delivery-thread", with_center(^NSString * {
              __block pthread_t seen;
              [center addObserverForName:@"N"
                                  object:nil
                                   queue:nil
                              usingBlock:^(NSNotification *notification) {
                                (void)notification;
                                seen = pthread_self();
                              }];
              [center postNotificationName:@"N" object:nil];
              return
                  [NSString stringWithFormat:@"same=%d", pthread_equal(seen, pthread_self()) != 0];
            }));
        out("threads", "stress", with_center(^NSString * {
              int missed = 0, after = 0;
              for (int i = 0; i < 2000; i++) {
                  __block int heard = 0;
                  id token = [center addObserverForName:@"S"
                                                 object:nil
                                                  queue:nil
                                             usingBlock:^(NSNotification *n) {
                                               (void)n;
                                               heard++;
                                             }];
                  [center postNotificationName:@"S" object:nil];
                  if (heard != 1)
                      missed++;
                  [center removeObserver:token];
                  [center postNotificationName:@"S" object:nil];
                  if (heard != 1)
                      after++;
              }
              return [NSString
                  stringWithFormat:@"own-post-missed=%d own-post-after-removal=%d", missed, after];
            }));
        probe_queue();
    }
    return 0;
}
