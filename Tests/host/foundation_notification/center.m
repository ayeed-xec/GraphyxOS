/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The NSNotificationCenter cases of probe foundation/notifications (R66), one per line. */

#import <Foundation/Foundation.h>
#include <pthread.h>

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
    return self;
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

int main(void)
{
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
              [center postNotificationName:@"N" object:nil];
              return [NSString stringWithFormat:@"%@ alive=0 after=%@", first, taken()];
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
    }
    return 0;
}
