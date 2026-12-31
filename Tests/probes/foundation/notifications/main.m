// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <pthread.h>
#include <stdatomic.h>

#include "../f2.h"

static NSMutableArray *events;
static int alive;

static void event(NSString *text)
{
    @synchronized(events) {
        [events addObject:text];
    }
}

static NSString *events_taken(void)
{
    @synchronized(events) {
        NSString *const text = [events componentsJoinedByString:@" "];

        [events removeAllObjects];
        return [text length] != 0 ? text : @"none";
    }
}

static NSNotification *note(NSString *name, id object, NSDictionary *info)
{
    return [NSNotification notificationWithName:name object:object userInfo:info];
}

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

@interface Listener : Living
@property(copy) NSString *label;
@property(copy) void (^action)(NSNotification *);
+ (instancetype)named:(NSString *)label;
+ (instancetype)named:(NSString *)label action:(void (^)(NSNotification *))action;
- (void)got:(NSNotification *)notification;
@end
@implementation Listener
+ (instancetype)named:(NSString *)label
{
    return [self named:label action:nil];
}
+ (instancetype)named:(NSString *)label action:(void (^)(NSNotification *))action
{
    Listener *const listener = [self new];

    listener.label = label;
    listener.action = action;
    return listener;
}
- (void)got:(NSNotification *)notification
{
    event(self.label);
    if (self.action != nil)
        self.action(notification);
}
- (void)gotNothing
{
    event([self.label stringByAppendingString:@"-no-argument"]);
}
+ (void)got:(NSNotification *)notification
{
    (void)notification;
    event(@"class");
}
@end

@interface Mine : NSNotification
@end
@implementation Mine
- (NSNotificationName)name
{
    return @"Mine";
}
- (id)object
{
    return @"mine-object";
}
- (NSDictionary *)userInfo
{
    return @{@"k" : @1};
}
@end

@interface Empty : NSNotification
@end
@implementation Empty
@end

@interface Relay : NSProxy
@property(strong) id inner;
@end
@implementation Relay
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    return [self.inner methodSignatureForSelector:selector];
}
- (void)forwardInvocation:(NSInvocation *)invocation
{
    [invocation invokeWithTarget:self.inner];
}
@end

static void probe_notification(void)
{
    child("notification", "class", ^{
      return [NSString stringWithFormat:@"%s alloc=%s", kind(note(@"N", nil, nil)),
                                        kind([NSNotification alloc])];
    });
    child("notification", "init", ^{
      return shown([[NSNotification alloc] init]);
    });
    child("notification", "subclass-init", ^{
      return [[[Mine alloc] init] name];
    });
    child("notification", "nil-name-class-method", ^{
      return shown([NSNotification notificationWithName:nothing object:nil]);
    });
    child("notification", "nil-name-init", ^{
      return shown([[NSNotification alloc] initWithName:nothing object:nil userInfo:nil]);
    });
    child("notification", "name-not-copied", ^{
      NSMutableString *const name = [NSMutableString stringWithString:@"N"];
      NSNotification *const one = note(name, nil, nil);
      [name appendString:@"X"];
      return [NSString stringWithFormat:@"name=%@ same=%d", [one name], [one name] == name];
    });
    child("notification", "userInfo-copied", ^{
      NSMutableDictionary *const info = [NSMutableDictionary dictionaryWithObject:@1 forKey:@"a"];
      NSNotification *const one = note(@"N", nil, info);
      info[@"b"] = @2;
      return [NSString stringWithFormat:@"count=%lu same=%d", (unsigned long)[[one userInfo] count],
                                        [one userInfo] == info];
    });
    child("notification", "object-retained", ^{
      NSNotification *one;
      int during;
      @autoreleasepool {
          one = note(@"N", [Living new], nil);
      }
      during = alive;
      return [NSString stringWithFormat:@"alive=%d object=%s", during, kind([one object])];
    });
    child("notification", "equality", ^{
      NSMutableString *const equal_object = [NSMutableString stringWithString:@"o"];
      NSNotification *const one = note(@"N", @"o", @{@"a" : @1});
      return [NSString
          stringWithFormat:@"same-parts=%d other-name=%d equal-object=%d other-object=%d "
                           @"other-info=%d nil-info=%d empty-against-nil=%d nil-objects=%d "
                           @"string=%d nil=%d",
                           [one isEqual:note(
                                            @"N", @"o",
                                            @{@"a" : @1})],
                           [one isEqual:note(
                                            @"M", @"o",
                                            @{@"a" : @1})],
                           [one isEqual:note(
                                            @"N", equal_object,
                                            @{@"a" : @1})],
                           [one isEqual:note(
                                            @"N", @"p",
                                            @{@"a" : @1})],
                           [one isEqual:note(
                                            @"N", @"o",
                                            @{@"a" : @2})],
                           [one isEqual:note(@"N", @"o", nil)],
                           [note(@"N", nil, @{}) isEqual:note(@"N", nil, nil)],
                           [note(@"N", nil, nil) isEqual:note(@"N", nil, nil)], [one isEqual:@"N"],
                           [one isEqual:nothing]];
    });
    child("notification", "hash", ^{
      NSNotification *const one = note(@"N", @"o", @{@"a" : @1});
      return [NSString stringWithFormat:@"same-parts=%d other-info=%d other-object=%d name-hash=%d",
                                        [one hash] == [note(
                                                          @"N", @"o",
                                                          @{@"a" : @1}) hash],
                                        [one hash] == [note(@"N", @"o", nil) hash],
                                        [one hash] == [note(
                                                          @"N", @"p",
                                                          @{@"a" : @1}) hash],
                                        [one hash] == [@"N" hash]];
    });
    child("notification", "copy", ^{
      NSNotification *const one = note(@"N", @"o", nil);
      Mine *const mine = [Mine alloc];
      id const copy_of_mine = [mine copy];
      return [NSString stringWithFormat:@"same=%d subclass=%s subclass-same=%d", [one copy] == one,
                                        kind(copy_of_mine), copy_of_mine == mine];
    });
    child("notification", "description-name-only", ^{
      return [note(@"N", nil, nil) description];
    });
    child("notification", "description-object", ^{
      return [note(@"N", @"o", nil) description];
    });
    child("notification", "description-all", ^{
      return [note(@"N", @"o", @{@"a" : @1}) description];
    });
    child("notification", "description-empty-info", ^{
      return [note(@"N", nil, @{}) description];
    });
    child("notification", "description-subclass", ^{
      return [[Mine alloc] description];
    });
    child("notification", "debugDescription", ^{
      return [note(@"N", @"o", nil) debugDescription];
    });
    child("notification", "subclass-equal", ^{
      Mine *const mine = [Mine alloc];
      NSNotification *const same = note(@"Mine", @"mine-object", @{@"k" : @1});
      return [NSString stringWithFormat:@"mine-first=%d concrete-first=%d hash=%d",
                                        [mine isEqual:same], [same isEqual:mine],
                                        [mine hash] == [same hash]];
    });
    child("notification", "subclass-designated-init", ^{
      Empty *const empty = [[Empty alloc] initWithName:@"E" object:@"o" userInfo:nil];
      return [NSString stringWithFormat:@"%s", kind(empty)];
    });
    child("notification", "subclass-class-method", ^{
      return [NSString stringWithFormat:@"%s", kind([Empty notificationWithName:@"E" object:nil])];
    });
    child("notification", "abstract-name", ^{
      return [[Empty alloc] name];
    });
    child("notification", "abstract-object", ^{
      return shown([[Empty alloc] object]);
    });
    child("notification", "abstract-userInfo", ^{
      return shown([[Empty alloc] userInfo]);
    });
    child("notification", "post-subclass", ^{
      NSNotificationCenter *const center = [NSNotificationCenter new];
      Listener *const listener = [Listener named:@"heard"
                                          action:^(NSNotification *notification) {
                                            event(NSStringFromClass([notification class]));
                                          }];
      [center addObserver:listener selector:@selector(got:) name:@"Mine" object:@"mine-object"];
      [center postNotification:[Mine alloc]];
      return events_taken();
    });
}

static NSNotificationCenter *center;

static Listener *listen(NSString *label, NSString *name, id object)
{
    Listener *const listener = [Listener named:label];

    [center addObserver:listener selector:@selector(got:) name:name object:object];
    return listener;
}

static void with_center(const char *check, const char *name, NSString * (^body)(void))
{
    child(check, name, ^{
      center = [NSNotificationCenter new];
      return body();
    });
}

static void probe_order(void)
{
    static id const object = @"object";

    child("center", "default", ^{
      return [NSString
          stringWithFormat:@"same=%d class=%s new-is-default=%d",
                           [NSNotificationCenter defaultCenter] ==
                               [NSNotificationCenter defaultCenter],
                           kind([NSNotificationCenter defaultCenter]),
                           [NSNotificationCenter new] == [NSNotificationCenter defaultCenter]];
    });
    with_center("center", "description-empty", ^{
      return [center description];
    });
    with_center("center", "debugDescription-one", ^{
      Listener *const one = listen(@"one", @"N", object);
      NSString *const text = [center debugDescription];
      (void)[one label];
      return text;
    });
    with_center("order", "same-key", ^{
      NSArray *const all = @[
          listen(@"1", @"N", object), listen(@"2", @"N", object), listen(@"3", @"N", object),
          listen(@"4", @"N", object), listen(@"5", @"N", object)
      ];
      [center postNotificationName:@"N" object:object];
      return [NSString stringWithFormat:@"%@ of %lu", events_taken(), (unsigned long)[all count]];
    });
    for (int turn = 0; turn < 4; turn++) {
        char name[40];
        snprintf(name, sizeof(name), "mixed-rotated-%d", turn);
        with_center("order", name, ^{
          NSMutableArray *const all = [NSMutableArray array];
          for (int i = 0; i < 8; i++) {
              switch ((i + turn) % 4) {
              case 0:
                  [all addObject:listen([NSString stringWithFormat:@"both%d", i], @"N", object)];
                  break;
              case 1:
                  [all addObject:listen([NSString stringWithFormat:@"name%d", i], @"N", nil)];
                  break;
              case 2:
                  [all addObject:listen([NSString stringWithFormat:@"object%d", i], nil, object)];
                  break;
              default:
                  [all addObject:listen([NSString stringWithFormat:@"any%d", i], nil, nil)];
                  break;
              }
          }
          [center postNotificationName:@"N" object:object];
          return events_taken();
        });
    }
    with_center("order", "after-removal-and-readd", ^{
      Listener *const one = listen(@"1", @"N", nil);
      Listener *const two = listen(@"2", @"N", nil);
      Listener *const three = listen(@"3", @"N", nil);
      [center removeObserver:two];
      Listener *const four = listen(@"4", @"N", nil);
      [center addObserver:two selector:@selector(got:) name:@"N" object:nil];
      [center removeObserver:one];
      [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), three != four];
    });
    with_center("order", "blocks-and-selectors", ^{
      Listener *const one = listen(@"selector1", @"N", nil);
      id const token = [center addObserverForName:@"N"
                                           object:nil
                                            queue:nil
                                       usingBlock:^(NSNotification *notification) {
                                         (void)notification;
                                         event(@"block2");
                                       }];
      Listener *const three = listen(@"selector3", @"N", nil);
      [center postNotificationName:@"N" object:nil];
      return [NSString
          stringWithFormat:@"%@ token=%s held=%d", events_taken(), kind(token), one != three];
    });
    with_center("match", "added-twice", ^{
      Listener *const one = listen(@"one", @"N", nil);
      [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      NSString *const both = events_taken();
      [center removeObserver:one name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"%@ after-one-removal=%@", both, events_taken()];
    });
    with_center("match", "nil-posted-object", ^{
      NSArray *const all = @[
          listen(@"both", @"N", object), listen(@"name", @"N", nil), listen(@"object", nil, object),
          listen(@"any", nil, nil)
      ];
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"%@ of %lu", events_taken(), (unsigned long)[all count]];
    });
    with_center("match", "other-object", ^{
      NSArray *const all = @[
          listen(@"both", @"N", object), listen(@"name", @"N", nil), listen(@"object", nil, object),
          listen(@"any", nil, nil)
      ];
      [center postNotificationName:@"N" object:@"else"];
      return [NSString stringWithFormat:@"%@ of %lu", events_taken(), (unsigned long)[all count]];
    });
    with_center("match", "equal-object-other-pointer", ^{
      Listener *const one = listen(@"heard", @"N", object);
      [center postNotificationName:@"N" object:[NSMutableString stringWithString:object]];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), one != nil];
    });
    with_center("match", "equal-name-other-pointer", ^{
      Listener *const one = listen(@"heard", @"Name", nil);
      [center postNotificationName:[NSMutableString stringWithString:@"Name"] object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), one != nil];
    });
    with_center("match", "name-case", ^{
      Listener *const one = listen(@"heard", @"Name", nil);
      [center postNotificationName:@"name" object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), one != nil];
    });
    with_center("match", "same-notification-object", ^{
      NSNotification *const sent = note(@"N", nil, @{@"a" : @1});
      Listener *const one = [Listener named:@"heard"
                                     action:^(NSNotification *notification) {
                                       event(notification == sent ? @"same" : @"other");
                                     }];
      [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
      [center postNotification:sent];
      return events_taken();
    });
    with_center("match", "class-and-default-separate", ^{
      Listener *const one = listen(@"heard", @"N", nil);
      [[NSNotificationCenter defaultCenter] postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), one != nil];
    });
}

static void probe_wrong(void)
{
    with_center("wrong", "post-nil", ^{
      [center postNotification:nothing];
      return @"done";
    });
    with_center("wrong", "post-nil-name", ^{
      Listener *const one = listen(@"any", nil, nil);
      [center postNotificationName:nothing object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), one != nil];
    });
    with_center("wrong", "nil-observer", ^{
      [center addObserver:nothing selector:@selector(got:) name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      return @"done";
    });
    with_center("wrong", "NULL-selector", ^{
      SEL volatile none = NULL;
      Listener *const one = [Listener named:@"one"];
      [center addObserver:one selector:none name:@"N" object:nil];
      event(@"added");
      [center postNotificationName:@"N" object:nil];
      return events_taken();
    });
    with_center("wrong", "unknown-selector", ^{
      Listener *const one = [Listener named:@"one"];
      [center addObserver:one selector:NSSelectorFromString(@"missing:") name:@"N" object:nil];
      event(@"added");
      @try {
          [center postNotificationName:@"N" object:nil];
      }
      @catch (NSException *exception) {
          event([exception reason]);
      }
      return events_taken();
    });
    with_center("wrong", "selector-without-argument", ^{
      Listener *const one = [Listener named:@"one"];
      [center addObserver:one selector:@selector(gotNothing) name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      return events_taken();
    });
    with_center("wrong", "class-as-observer", ^{
      [center addObserver:[Listener class] selector:@selector(got:) name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      return events_taken();
    });
    with_center("wrong", "proxy-as-observer", ^{
      Relay *const relay = [Relay alloc];
      relay.inner = [Listener named:@"inner"];
      [center addObserver:relay selector:@selector(got:) name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      [center removeObserver:relay];
      [center postNotificationName:@"N" object:nil];
      return events_taken();
    });
    with_center("wrong", "nil-block", ^{
      id const token = [center addObserverForName:@"N" object:nil queue:nil usingBlock:nothing];
      event([NSString stringWithFormat:@"token=%s", kind(token)]);
      [center postNotificationName:@"N" object:nil];
      return events_taken();
    });
    with_center("wrong", "remove-nil", ^{
      Listener *const one = listen(@"one", @"N", nil);
      [center removeObserver:nothing];
      [center removeObserver:nothing name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), one != nil];
    });
    with_center("wrong", "remove-stranger", ^{
      [center removeObserver:[Listener named:@"stranger"]];
      [center removeObserver:[Listener named:@"stranger"] name:@"N" object:nil];
      return @"done";
    });
    with_center("wrong", "observer-raises", ^{
      Listener *const one = [Listener named:@"one"
                                     action:^(NSNotification *notification) {
                                       (void)notification;
                                       [NSException raise:@"Planned" format:@"by one"];
                                     }];
      [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
      Listener *const two = listen(@"two", @"N", nil);
      @try {
          [center postNotificationName:@"N" object:nil];
      }
      @catch (NSException *exception) {
          event([@"caught-" stringByAppendingString:[exception name]]);
      }
      one.action = nil;
      event(@"again");
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), two != nil];
    });
    with_center("wrong", "block-raises", ^{
      id const token = [center addObserverForName:@"N"
                                           object:nil
                                            queue:nil
                                       usingBlock:^(NSNotification *notification) {
                                         (void)notification;
                                         [NSException raise:@"Planned" format:@"by a block"];
                                       }];
      Listener *const two = listen(@"two", @"N", nil);
      @try {
          [center postNotificationName:@"N" object:nil];
      }
      @catch (NSException *exception) {
          event([@"caught-" stringByAppendingString:[exception name]]);
      }
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), two != nil && token != nil];
    });
}

static void removal(const char *name, void (^remove)(Listener *one, id object, id other))
{
    with_center("remove", name, ^{
      id const object = @"object";
      id const other = @"other";
      Listener *const one = [Listener named:@"one"];
      NSMutableArray *const left = [NSMutableArray array];
      NSString *const names[] = {@"N", @"N", @"N", @"M", nil, nil};
      id const objects[] = {object, other, nil, object, object, nil};
      static NSString *const labels[] = {@"N+object", @"N+other",    @"N+nil",
                                         @"M+object", @"nil+object", @"nil+nil"};
      for (int i = 0; i < 6; i++) {
          center = [NSNotificationCenter new];
          [center addObserver:one selector:@selector(got:) name:names[i] object:objects[i]];
          remove(one, object, other);
          [center postNotificationName:names[i] != nil ? names[i] : @"N"
                                object:objects[i] != nil ? objects[i] : object];
          if (![events_taken() isEqualToString:@"none"])
              [left addObject:labels[i]];
      }
      return [@"left=" stringByAppendingString:[left componentsJoinedByString:@","]];
    });
}

static void probe_removal(void)
{
    removal("observer", ^(Listener *one, id object, id other) {
      (void)object;
      (void)other;
      [center removeObserver:one];
    });
    removal("nil-nil", ^(Listener *one, id object, id other) {
      (void)object;
      (void)other;
      [center removeObserver:one name:nil object:nil];
    });
    removal("N-nil", ^(Listener *one, id object, id other) {
      (void)object;
      (void)other;
      [center removeObserver:one name:@"N" object:nil];
    });
    removal("nil-object", ^(Listener *one, id object, id other) {
      (void)other;
      [center removeObserver:one name:nil object:object];
    });
    removal("N-object", ^(Listener *one, id object, id other) {
      (void)other;
      [center removeObserver:one name:@"N" object:object];
    });
    removal("N-other", ^(Listener *one, id object, id other) {
      (void)object;
      [center removeObserver:one name:@"N" object:other];
    });
    removal("nil-observer-N-object", ^(Listener *one, id object, id other) {
      (void)one;
      (void)other;
      [center removeObserver:nothing name:@"N" object:object];
    });
    with_center("remove", "later-observer-during-post", ^{
      Listener *const two = [Listener named:@"two"];
      Listener *const one = [Listener named:@"one"
                                     action:^(NSNotification *notification) {
                                       (void)notification;
                                       [center removeObserver:two];
                                     }];
      [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
      [center addObserver:two selector:@selector(got:) name:@"N" object:nil];
      Listener *const three = listen(@"three", @"N", nil);
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), three != nil];
    });
    with_center("remove", "later-token-during-post", ^{
      __block id token = nil;
      Listener *const one = [Listener named:@"one"
                                     action:^(NSNotification *notification) {
                                       (void)notification;
                                       [center removeObserver:token];
                                     }];
      [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
      token = [center addObserverForName:@"N"
                                  object:nil
                                   queue:nil
                              usingBlock:^(NSNotification *notification) {
                                (void)notification;
                                event(@"block");
                              }];
      [center postNotificationName:@"N" object:nil];
      return events_taken();
    });
    with_center("remove", "self-during-post", ^{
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
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), two != nil];
    });
    with_center("add", "during-post", ^{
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
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), two != nil];
    });
    with_center("nested", "post-in-post", ^{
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
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), two != nil];
    });
}

static id add_block(NSString *label, id captured)
{
    return [center addObserverForName:@"N"
                               object:nil
                                queue:nil
                           usingBlock:^(NSNotification *notification) {
                             (void)notification;
                             (void)[captured hash];
                             event(label);
                           }];
}

static void probe_lifetime(void)
{
    with_center("lifetime", "observer-not-retained", ^{
      @autoreleasepool {
          Listener *const one = listen(@"one", @"N", nil);
          (void)[one hash];
      }
      return [NSString stringWithFormat:@"alive=%d", alive];
    });
    with_center("lifetime", "freed-observer-post", ^{
      @autoreleasepool {
          Listener *const one = listen(@"one", @"N", nil);
          (void)[one hash];
      }
      Listener *const two = listen(@"two", @"N", nil);
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), two != nil];
    });
    with_center("lifetime", "object-not-retained", ^{
      Listener *one;
      int left;
      @autoreleasepool {
          Living *const object = [Living new];
          one = listen(@"one", @"N", object);
      }
      left = alive;
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"alive=%d (listener only is 1) %@ held=%d", left,
                                        events_taken(), one != nil];
    });
    with_center("lifetime", "token-dropped", ^{
      int left;
      @autoreleasepool {
          id token = add_block(@"block", [Living new]);
          (void)[token hash];
          token = nil;
      }
      left = alive;
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"captured-alive=%d %@", left, events_taken()];
    });
    with_center("lifetime", "token-removed", ^{
      int after_removal;
      @autoreleasepool {
          id token = add_block(@"block", [Living new]);
          [center removeObserver:token];
          token = nil;
      }
      after_removal = alive;
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"captured-alive=%d %@", after_removal, events_taken()];
    });
    with_center("lifetime", "token-removed-still-held", ^{
      id token;
      int after_removal;
      @autoreleasepool {
          token = add_block(@"block", [Living new]);
          [center removeObserver:token];
      }
      after_removal = alive;
      return [NSString stringWithFormat:@"captured-alive=%d token=%s", after_removal, kind(token)];
    });
    with_center("lifetime", "token-removed-by-name", ^{
      id const token = add_block(@"block", nil);
      [center removeObserver:token name:@"M" object:nil];
      [center postNotificationName:@"N" object:nil];
      event(@"then");
      [center removeObserver:token name:@"N" object:nil];
      [center postNotificationName:@"N" object:nil];
      return events_taken();
    });
    with_center("lifetime", "token-removed-twice", ^{
      id const token = add_block(@"block", nil);
      [center removeObserver:token];
      [center removeObserver:token];
      return @"done";
    });
    with_center("lifetime", "center-freed", ^{
      int left;
      __weak NSNotificationCenter *weak;
      @autoreleasepool {
          NSNotificationCenter *const mine = [NSNotificationCenter new];
          weak = mine;
          center = mine;
          id const token = add_block(@"block", [Living new]);
          (void)[token hash];
          center = nil;
      }
      left = alive;
      return [NSString stringWithFormat:@"center-freed=%d captured-alive=%d", weak == nil, left];
    });
    for (int with_observer = 0; with_observer < 2; with_observer++) {
        with_center("lifetime", with_observer ? "center-freed-selector" : "center-freed-unused", ^{
          __weak NSNotificationCenter *weak;
          Listener *const one = [Listener named:@"one"];
          @autoreleasepool {
              center = [NSNotificationCenter new];
              weak = center;
              if (with_observer)
                  [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
              center = nil;
          }
          return [NSString stringWithFormat:@"center-freed=%d held=%d", weak == nil, one != nil];
        });
    }
    with_center("lifetime", "observer-retained-during-call", ^{
      __block Listener *one;
      __block int during = -1;
      @autoreleasepool {
          one = [Listener named:@"one"
                         action:^(NSNotification *notification) {
                           (void)notification;
                           one = nil;
                           during = alive;
                         }];
          [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
      }
      @autoreleasepool {
          [center postNotificationName:@"N" object:nil];
      }
      return [NSString stringWithFormat:@"during=%d after=%d", during, alive];
    });
    with_center("lifetime", "later-observer-freed-during-post", ^{
      __block Listener *two;
      Listener *one;
      @autoreleasepool {
          one = [Listener named:@"one"
                         action:^(NSNotification *notification) {
                           (void)notification;
                           two = nil;
                           event([NSString stringWithFormat:@"alive=%d", alive]);
                         }];
          [center addObserver:one selector:@selector(got:) name:@"N" object:nil];
          two = listen(@"two", @"N", nil);
      }
      [center postNotificationName:@"N" object:nil];
      return [NSString stringWithFormat:@"%@ held=%d", events_taken(), one != nil];
    });
}

static NSThread *block_thread;

static id queued(NSOperationQueue *queue)
{
    return
        [[NSNotificationCenter defaultCenter] addObserverForName:@"Q"
                                                          object:nil
                                                           queue:queue
                                                      usingBlock:^(NSNotification *notification) {
                                                        (void)notification;
                                                        usleep(100000);
                                                        block_thread = [NSThread currentThread];
                                                        event(@"block");
                                                      }];
}

static void probe_queues(void)
{
    NSNotificationCenter *const shared = [NSNotificationCenter defaultCenter];

    attempt("queue", "other-queue", ^{
      NSOperationQueue *const queue = [NSOperationQueue new];
      id const token = queued(queue);
      [shared postNotificationName:@"Q" object:nil];
      event(@"post-returned");
      [queue waitUntilAllOperationsAreFinished];
      [shared removeObserver:token];
      return [NSString stringWithFormat:@"%@ on-poster=%d", events_taken(),
                                        block_thread == [NSThread currentThread]];
    });
    attempt("queue", "main-queue-from-main", ^{
      id const token = queued([NSOperationQueue mainQueue]);
      [shared postNotificationName:@"Q" object:nil];
      event(@"post-returned");
      [shared removeObserver:token];
      return [NSString
          stringWithFormat:@"%@ on-main=%d", events_taken(), block_thread == [NSThread mainThread]];
    });
    attempt("queue", "same-serial-queue", ^{
      __block NSThread *thread = nil;
      __block NSThread *poster = nil;
      NSOperationQueue *const queue = [NSOperationQueue new];
      [queue setMaxConcurrentOperationCount:1];
      id const token = [shared addObserverForName:@"Q"
                                           object:nil
                                            queue:queue
                                       usingBlock:^(NSNotification *notification) {
                                         (void)notification;
                                         thread = [NSThread currentThread];
                                         event(@"block");
                                       }];
      [queue addOperationWithBlock:^{
        poster = [NSThread currentThread];
        [shared postNotificationName:@"Q" object:nil];
        event(@"post-returned");
      }];
      [queue waitUntilAllOperationsAreFinished];
      [shared removeObserver:token];
      return [NSString stringWithFormat:@"%@ on-poster=%d", events_taken(), thread == poster];
    });
    attempt("queue", "main-queue-from-other-thread", ^{
      __block NSThread *thread = nil;
      __block atomic_int finished = 0;
      id const token = [shared addObserverForName:@"Q"
                                           object:nil
                                            queue:[NSOperationQueue mainQueue]
                                       usingBlock:^(NSNotification *notification) {
                                         (void)notification;
                                         thread = [NSThread currentThread];
                                         event(@"block");
                                       }];
      [NSThread detachNewThreadWithBlock:^{
        [shared postNotificationName:@"Q" object:nil];
        event(@"post-returned");
        finished = 1;
      }];
      usleep(200000);
      event(finished ? @"returned-without-main-loop" : @"poster-waits-for-main-loop");
      for (int i = 0; i < 100 && !finished; i++)
          [[NSRunLoop mainRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
      [shared removeObserver:token];
      return [NSString
          stringWithFormat:@"%@ on-main=%d", events_taken(), thread == [NSThread mainThread]];
    });
    attempt("queue", "suspended-queue-removed-meanwhile", ^{
      NSOperationQueue *const queue = [NSOperationQueue new];
      __block atomic_int ran = 0;
      __block atomic_int returned = 0;
      [queue setSuspended:YES];
      id const token = [shared addObserverForName:@"Q"
                                           object:nil
                                            queue:queue
                                       usingBlock:^(NSNotification *notification) {
                                         (void)notification;
                                         ran = 1;
                                       }];
      [NSThread detachNewThreadWithBlock:^{
        [shared postNotificationName:@"Q" object:nil];
        returned = 1;
      }];
      usleep(200000);
      int const returned_before = returned;
      [shared removeObserver:token];
      [queue setSuspended:NO];
      [queue waitUntilAllOperationsAreFinished];
      usleep(200000);
      return [NSString stringWithFormat:@"returned-before=%d ran-after-removal=%d returned=%d",
                                        returned_before, (int)ran, (int)returned];
    });
}

static dispatch_semaphore_t entered;
static dispatch_semaphore_t leave;

static void probe_threads(void)
{
    NSNotificationCenter *const own = [NSNotificationCenter new];

    entered = dispatch_semaphore_create(0);
    leave = dispatch_semaphore_create(0);
    attempt("threads", "delivery-thread", ^{
      __block NSThread *thread = nil;
      __block NSThread *poster = nil;
      dispatch_semaphore_t const done = dispatch_semaphore_create(0);
      Listener *const one = [Listener named:@"one"
                                     action:^(NSNotification *notification) {
                                       (void)notification;
                                       thread = [NSThread currentThread];
                                     }];
      [own addObserver:one selector:@selector(got:) name:@"N" object:nil];
      [NSThread detachNewThreadWithBlock:^{
        poster = [NSThread currentThread];
        [own postNotificationName:@"N" object:nil];
        dispatch_semaphore_signal(done);
      }];
      dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
      [own removeObserver:one];
      (void)events_taken();
      return [NSString stringWithFormat:@"on-poster=%d", thread == poster];
    });
    for (int which = 0; which < 3; which++) {
        static const char *const names[] = {"remove-running", "remove-waiting", "free-waiting"};
        attempt("threads", names[which], ^{
          dispatch_semaphore_t const done = dispatch_semaphore_create(0);
          __block BOOL timed_out = NO;
          __block Listener *two;
          Listener *const one = [Listener
               named:@"one"
              action:^(NSNotification *notification) {
                (void)notification;
                dispatch_semaphore_signal(entered);
                timed_out =
                    dispatch_semaphore_wait(
                        leave, dispatch_time(DISPATCH_TIME_NOW, 2 * (int64_t)NSEC_PER_SEC)) != 0;
                event(@"one-ends");
              }];
          @autoreleasepool {
              two = [Listener named:@"two"];
              [own addObserver:one selector:@selector(got:) name:@"N" object:nil];
              [own addObserver:two selector:@selector(got:) name:@"N" object:nil];
          }
          [NSThread detachNewThreadWithBlock:^{
            [own postNotificationName:@"N" object:nil];
            dispatch_semaphore_signal(done);
          }];
          dispatch_semaphore_wait(entered, DISPATCH_TIME_FOREVER);
          if (which == 0)
              [own removeObserver:one];
          if (which == 1)
              [own removeObserver:two];
          if (which == 2)
              @autoreleasepool {
                  two = nil;
              }
          event(@"removed");
          dispatch_semaphore_signal(leave);
          dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
          if (timed_out)
              dispatch_semaphore_wait(leave, DISPATCH_TIME_NOW);
          [own removeObserver:one];
          [own removeObserver:two];
          return [NSString stringWithFormat:@"%@ removal-waited=%d", events_taken(), timed_out];
        });
    }
    attempt("threads", "add-while-running", ^{
      dispatch_semaphore_t const done = dispatch_semaphore_create(0);
      Listener *const late = [Listener named:@"late"];
      Listener *const one = [Listener
           named:@"one"
          action:^(NSNotification *notification) {
            (void)notification;
            dispatch_semaphore_signal(entered);
            dispatch_semaphore_wait(leave,
                                    dispatch_time(DISPATCH_TIME_NOW, 2 * (int64_t)NSEC_PER_SEC));
          }];
      [own addObserver:one selector:@selector(got:) name:@"N" object:nil];
      [NSThread detachNewThreadWithBlock:^{
        [own postNotificationName:@"N" object:nil];
        dispatch_semaphore_signal(done);
      }];
      dispatch_semaphore_wait(entered, DISPATCH_TIME_FOREVER);
      [own addObserver:late selector:@selector(got:) name:@"N" object:nil];
      event(@"added");
      dispatch_semaphore_signal(leave);
      dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
      [own removeObserver:one];
      [own removeObserver:late];
      return events_taken();
    });
}

static NSString *stress(void)
{
    NSNotificationCenter *const own = [NSNotificationCenter new];
    __block atomic_int stop = 0;
    __block atomic_int heard = 0;
    __block atomic_int own_missed = 0;
    __block atomic_int own_late = 0;
    dispatch_group_t const group = dispatch_group_create();

    for (int i = 0; i < 6; i++) {
        dispatch_group_enter(group);
        [NSThread detachNewThreadWithBlock:^{
          while (!stop) {
              @autoreleasepool {
                  __block int mine = 0;
                  NSString *const name = [NSString stringWithFormat:@"thread%d", i];
                  id const token = [own addObserverForName:name
                                                    object:nil
                                                     queue:nil
                                                usingBlock:^(NSNotification *notification) {
                                                  (void)notification;
                                                  mine++;
                                                  heard++;
                                                }];
                  Listener *const freed = [Listener named:@"freed"];
                  [own addObserver:freed selector:@selector(got:) name:@"shared" object:nil];
                  [own postNotificationName:name object:nil];
                  if (mine != 1)
                      own_missed++;
                  [own removeObserver:token];
                  [own postNotificationName:name object:nil];
                  if (mine != 1)
                      own_late++;
                  [own postNotificationName:@"shared" object:nil];
              }
          }
          dispatch_group_leave(group);
        }];
    }
    usleep(1000000);
    stop = 1;
    dispatch_group_wait(group, DISPATCH_TIME_FOREVER);
    return [NSString
        stringWithFormat:@"survived heard-some=%d own-post-missed=%d own-post-after-removal=%d",
                         heard > 0, (int)own_missed, (int)own_late];
}

static void run_mode(NSString *mode)
{
    CFRunLoopRunInMode((__bridge CFStringRef)mode, 0.05, false);
}

static void queue_note(NSNotificationQueue *queue, NSString *name, id object, NSString *info,
                       NSPostingStyle style, NSNotificationCoalescing mask, NSArray *modes)
{
    [queue enqueueNotification:note(name, object, info != nil ? @{@"i" : info} : nil)
                  postingStyle:style
                  coalesceMask:mask
                      forModes:modes];
}

static void probe_notification_queue(void)
{
    static NSString *const other_mode = @"other-mode";
    NSNotificationCenter *const own = [NSNotificationCenter new];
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
    attempt("queue-default", "identity", ^{
      __block NSNotificationQueue *elsewhere = nil;
      __block BOOL stable = NO;
      dispatch_semaphore_t const done = dispatch_semaphore_create(0);
      [NSThread detachNewThreadWithBlock:^{
        elsewhere = [NSNotificationQueue defaultQueue];
        stable = elsewhere == [NSNotificationQueue defaultQueue];
        dispatch_semaphore_signal(done);
      }];
      dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
      return [NSString
          stringWithFormat:@"same=%d other-thread-same=%d other-thread-stable=%d class=%s",
                           [NSNotificationQueue defaultQueue] == [NSNotificationQueue defaultQueue],
                           [NSNotificationQueue defaultQueue] == elsewhere, stable, kind(queue)];
    });
    attempt("queue-default", "posts-to-default-center", ^{
      id const heard =
          [[NSNotificationCenter defaultCenter] addObserverForName:@"D"
                                                            object:nil
                                                             queue:nil
                                                        usingBlock:^(NSNotification *notification) {
                                                          (void)notification;
                                                          event(@"default-center");
                                                        }];
      [[NSNotificationQueue defaultQueue] enqueueNotification:note(@"D", nil, nil)
                                                 postingStyle:NSPostNow];
      [[NSNotificationQueue new] enqueueNotification:note(@"D", nil, nil) postingStyle:NSPostNow];
      [[NSNotificationCenter defaultCenter] removeObserver:heard];
      return events_taken();
    });
    attempt("queue-default", "nil-center", ^{
      return shown([[NSNotificationQueue alloc] initWithNotificationCenter:nothing]);
    });
    attempt("queue-style", "now", ^{
      [queue enqueueNotification:note(@"A", nil, nil) postingStyle:NSPostNow];
      event(@"enqueued");
      return events_taken();
    });
    attempt("queue-style", "asap", ^{
      [queue enqueueNotification:note(@"A", nil, nil) postingStyle:NSPostASAP];
      event(@"enqueued");
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-style", "idle", ^{
      [queue enqueueNotification:note(@"A", nil, nil) postingStyle:NSPostWhenIdle];
      event(@"enqueued");
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-style", "idle-then-asap", ^{
      queue_note(queue, @"I", nil, @"1", NSPostWhenIdle, 0, nil);
      queue_note(queue, @"A", nil, @"2", NSPostASAP, 0, nil);
      queue_note(queue, @"I", nil, @"3", NSPostWhenIdle, 0, nil);
      queue_note(queue, @"A", nil, @"4", NSPostASAP, 0, nil);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-style", "against-timer-and-performer", ^{
      NSTimer *const timer = [NSTimer scheduledTimerWithTimeInterval:0
                                                             repeats:NO
                                                               block:^(NSTimer *fired) {
                                                                 (void)fired;
                                                                 event(@"timer");
                                                               }];
      queue_note(queue, @"I", nil, nil, NSPostWhenIdle, 0, nil);
      queue_note(queue, @"A", nil, nil, NSPostASAP, 0, nil);
      [[NSRunLoop currentRunLoop] performBlock:^{
        event(@"performed");
      }];
      run_mode(NSDefaultRunLoopMode);
      [timer invalidate];
      return events_taken();
    });
    attempt("queue-style", "idle-and-zero-timeout-passes", ^{
      queue_note(queue, @"I", nil, @"1", NSPostWhenIdle, 0, nil);
      queue_note(queue, @"I", nil, @"2", NSPostWhenIdle, 0, nil);
      queue_note(queue, @"A", nil, @"3", NSPostASAP, 0, nil);
      queue_note(queue, @"A", nil, @"4", NSPostASAP, 0, nil);
      for (int i = 0; i < 4; i++) {
          CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
          event(@"|");
      }
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-style", "enqueued-in-observer", ^{
      __block int times = 0;
      id const again = [own addObserverForName:@"A"
                                        object:nil
                                         queue:nil
                                    usingBlock:^(NSNotification *notification) {
                                      (void)notification;
                                      if (times++ == 0)
                                          queue_note(queue, @"B", nil, nil, NSPostASAP, 0, nil);
                                    }];
      queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, nil);
      queue_note(queue, @"C", nil, @"2", NSPostASAP, 0, nil);
      run_mode(NSDefaultRunLoopMode);
      [own removeObserver:again];
      return events_taken();
    });
    for (int style = 0; style < 6; style++) {
        char name[20];
        if (style >= 1 && style <= 3)
            continue;
        snprintf(name, sizeof(name), "style-%d", style);
        attempt("queue-style", name, ^{
          [queue enqueueNotification:note(@"A", nil, nil) postingStyle:(NSPostingStyle)style];
          event(@"enqueued");
          run_mode(NSDefaultRunLoopMode);
          return events_taken();
        });
    }
    attempt("queue-style", "nil-notification", ^{
      [queue enqueueNotification:nothing postingStyle:NSPostASAP];
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    for (int mask = 0; mask < 4; mask++) {
        char name[20];
        snprintf(name, sizeof(name), "mask-%d", mask);
        attempt("queue-coalesce", name, ^{
          NSNotificationCoalescing const chosen = (NSNotificationCoalescing)mask;
          queue_note(queue, @"A", @"x", @"1", NSPostASAP, chosen, nil);
          queue_note(queue, @"B", @"x", @"2", NSPostASAP, chosen, nil);
          queue_note(queue, @"A", @"y", @"3", NSPostASAP, chosen, nil);
          queue_note(queue, @"A", @"x", @"4", NSPostASAP, chosen, nil);
          run_mode(NSDefaultRunLoopMode);
          return events_taken();
        });
    }
    attempt("queue-coalesce", "short-form-uses", ^{
      [queue enqueueNotification:note(@"A", @"x", @{@"i" : @"1"}) postingStyle:NSPostASAP];
      [queue enqueueNotification:note(@"A", @"y", @{@"i" : @"2"}) postingStyle:NSPostASAP];
      [queue enqueueNotification:note(@"A", @"x", @{@"i" : @"3"}) postingStyle:NSPostASAP];
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-coalesce", "later-mask-decides", ^{
      queue_note(queue, @"A", @"x", @"1", NSPostASAP, 0, nil);
      queue_note(queue, @"A", @"x", @"2", NSPostASAP, 0, nil);
      queue_note(queue, @"A", @"x", @"3", NSPostASAP, both, nil);
      queue_note(queue, @"A", @"x", @"4", NSPostASAP, 0, nil);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-coalesce", "equal-sender-other-pointer", ^{
      queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, nil);
      queue_note(queue, @"A", [NSMutableString stringWithString:@"x"], @"2", NSPostASAP, both, nil);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-coalesce", "now-clears-waiting", ^{
      queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, nil);
      queue_note(queue, @"A", @"x", @"2", NSPostNow, both, nil);
      event(@"enqueued");
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-coalesce", "across-styles", ^{
      queue_note(queue, @"A", @"x", @"1", NSPostWhenIdle, both, nil);
      queue_note(queue, @"A", @"x", @"2", NSPostASAP, both, nil);
      queue_note(queue, @"A", @"x", @"3", NSPostWhenIdle, both, nil);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-coalesce", "asap-then-idle", ^{
      queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, nil);
      queue_note(queue, @"A", @"x", @"2", NSPostWhenIdle, both, nil);
      queue_note(queue, @"C", nil, @"3", NSPostASAP, 0, nil);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-coalesce", "idle-then-asap", ^{
      queue_note(queue, @"A", @"x", @"1", NSPostWhenIdle, both, nil);
      queue_note(queue, @"C", nil, @"2", NSPostASAP, 0, nil);
      queue_note(queue, @"A", @"x", @"3", NSPostASAP, both, nil);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-coalesce", "place-kept", ^{
      queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, nil);
      queue_note(queue, @"C", nil, @"2", NSPostASAP, 0, nil);
      queue_note(queue, @"A", @"x", @"3", NSPostASAP, both, nil);
      queue_note(queue, @"D", nil, @"4", NSPostASAP, 0, nil);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-coalesce", "three-equal-then-one", ^{
      queue_note(queue, @"A", @"x", @"1", NSPostASAP, 0, nil);
      queue_note(queue, @"C", nil, @"2", NSPostASAP, 0, nil);
      queue_note(queue, @"A", @"x", @"3", NSPostASAP, 0, nil);
      queue_note(queue, @"A", @"x", @"4", NSPostASAP, both, nil);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-coalesce", "across-modes", ^{
      queue_note(queue, @"A", @"x", @"1", NSPostASAP, both, @[ other_mode ]);
      queue_note(queue, @"A", @"x", @"2", NSPostASAP, both, nil);
      run_mode(other_mode);
      event(@"|");
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-modes", "other-mode", ^{
      queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[ other_mode ]);
      queue_note(queue, @"A", nil, @"2", NSPostWhenIdle, 0, @[ other_mode ]);
      queue_note(queue, @"A", nil, @"3", NSPostASAP, 0, nil);
      run_mode(NSDefaultRunLoopMode);
      event(@"|");
      run_mode(other_mode);
      return events_taken();
    });
    attempt("queue-modes", "two-modes-delivered-once", ^{
      queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[ other_mode, NSDefaultRunLoopMode ]);
      run_mode(NSDefaultRunLoopMode);
      event(@"|");
      run_mode(other_mode);
      return events_taken();
    });
    attempt("queue-modes", "common-modes", ^{
      queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[ NSRunLoopCommonModes ]);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-modes", "empty-list", ^{
      queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[]);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-modes", "now-in-other-mode", ^{
      queue_note(queue, @"A", nil, @"1", NSPostNow, 0, @[ other_mode ]);
      event(@"|");
      run_mode(other_mode);
      return events_taken();
    });
    for (int mask = 0; mask < 4; mask++) {
        char name[20];
        snprintf(name, sizeof(name), "mask-%d", mask);
        attempt("queue-dequeue", name, ^{
          queue_note(queue, @"A", @"x", @"1", NSPostASAP, 0, nil);
          queue_note(queue, @"B", @"x", @"2", NSPostWhenIdle, 0, nil);
          queue_note(queue, @"A", @"y", @"3", NSPostWhenIdle, 0, nil);
          queue_note(queue, @"A", @"x", @"4", NSPostASAP, 0, @[ other_mode ]);
          [queue dequeueNotificationsMatching:note(@"A", @"x", nil) coalesceMask:(NSUInteger)mask];
          run_mode(NSDefaultRunLoopMode);
          event(@"|");
          run_mode(other_mode);
          return events_taken();
        });
    }
    attempt("queue-lifetime", "queue-dropped-before-run", ^{
      @autoreleasepool {
          NSNotificationQueue *const dropped =
              [[NSNotificationQueue alloc] initWithNotificationCenter:own];
          queue_note(dropped, @"A", nil, @"1", NSPostASAP, 0, nil);
      }
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    attempt("queue-lifetime", "object-retained-while-waiting", ^{
      int waiting;
      int const before = alive;
      @autoreleasepool {
          queue_note(queue, @"A", [Living new], nil, NSPostASAP, 0, nil);
      }
      waiting = alive - before;
      @autoreleasepool {
          run_mode(NSDefaultRunLoopMode);
      }
      (void)events_taken();
      return [NSString stringWithFormat:@"waiting=%d after=%d", waiting, alive - before];
    });
    attempt("queue-lifetime", "enqueued-on-other-thread", ^{
      dispatch_semaphore_t const done = dispatch_semaphore_create(0);
      [NSThread detachNewThreadWithBlock:^{
        queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, nil);
        dispatch_semaphore_signal(done);
      }];
      dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
      usleep(50000);
      run_mode(NSDefaultRunLoopMode);
      return events_taken();
    });
    [keeps_mode invalidate];
    attempt("queue-modes", "mode-without-sources", ^{
      queue_note(queue, @"A", nil, @"1", NSPostASAP, 0, @[ @"empty-mode" ]);
      run_mode(@"empty-mode");
      return events_taken();
    });
    [own removeObserver:token];
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        events = [NSMutableArray array];
        if (enter_isolated(argc, argv)) {
            isolated("stress", "add-remove-post", ^{
              return stress();
            });
            return 0;
        }
        describe_class("NSNotification");
        describe_class("NSConcreteNotification");
        describe_class("NSNotificationCenter");
        describe_class("NSNotificationQueue");
        probe_notification();
        probe_order();
        probe_wrong();
        probe_removal();
        probe_lifetime();
        isolated("stress", "add-remove-post", ^{
          return stress();
        });
        probe_queues();
        probe_threads();
        probe_notification_queue();
    }
    return 0;
}
