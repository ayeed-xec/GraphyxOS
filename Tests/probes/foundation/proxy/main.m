// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <objc/message.h>

#include "../f2.h"

static NSMutableArray *events;
static int alive;

static NSString *events_taken(void)
{
    NSString *const text = [events componentsJoinedByString:@" "];

    [events removeAllObjects];
    return [text length] != 0 ? text : @"none";
}

typedef struct {
    long a, b, c;
} ThreeLongs;

@protocol Base
- (int)baseInt;
@end

@protocol Work <Base>
- (int)addOne:(int)value;
- (id)giveSelf;
- (id)giveOther;
- (void)doNothing;
- (ThreeLongs)giveThreeLongs;
- (void)raise;
+ (int)classWork;
@optional
- (int)optionalPresent;
- (int)optionalAbsent;
@end

@interface Worker : NSObject <Work>
- (int)outside;
@end
@implementation Worker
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
- (int)baseInt
{
    return 1;
}
- (int)addOne:(int)value
{
    return value + 1;
}
- (id)giveSelf
{
    return self;
}
- (id)giveOther
{
    return @"other";
}
- (void)doNothing
{
    [events addObject:@"nothing-done"];
}
- (ThreeLongs)giveThreeLongs
{
    return (ThreeLongs){1, 2, 3};
}
- (void)raise
{
    [NSException raise:@"Planned" format:@"by the worker"];
}
+ (int)classWork
{
    return 3;
}
- (int)optionalPresent
{
    return 4;
}
- (int)outside
{
    return 5;
}
- (NSString *)description
{
    return @"the-worker";
}
@end

@interface Relay : NSProxy
@property(strong) id inner;
+ (instancetype)relayTo:(id)inner;
@end
@implementation Relay
+ (instancetype)relayTo:(id)inner
{
    Relay *const relay = [self alloc];

    relay.inner = inner;
    return relay;
}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    [events addObject:[NSString stringWithFormat:@"signature:%s", sel_getName(selector)]];
    return [self.inner methodSignatureForSelector:selector];
}
- (void)forwardInvocation:(NSInvocation *)invocation
{
    [events
        addObject:[NSString stringWithFormat:@"forward:%s", sel_getName([invocation selector])]];
    [invocation invokeWithTarget:self.inner];
}
@end

@interface Bare : NSProxy
@end
@implementation Bare
@end

@interface HalfBare : NSProxy
@end
@implementation HalfBare
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    (void)selector;
    return [NSMethodSignature signatureWithObjCTypes:"v@:"];
}
@end

@interface NoSignature : NSProxy
@end
@implementation NoSignature
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    (void)selector;
    return nil;
}
@end

@interface Redirect : NSProxy
@end
@implementation Redirect
- (id)forwardingTargetForSelector:(SEL)selector
{
    [events addObject:[NSString stringWithFormat:@"target:%s", sel_getName(selector)]];
    return [Worker new];
}
@end

static void relay(const char *name, NSString * (^body)(id relay))
{
    child("relay", name, ^{
      id const proxy = [Relay relayTo:[Worker new]];
      NSString *result;
      [events removeAllObjects];
      result = body(proxy);
      return [NSString stringWithFormat:@"result=%@ events=%@", result, events_taken()];
    });
}

static NSString *yes_or_no(BOOL value)
{
    return value ? @"yes" : @"no";
}

static void probe_implemented(void)
{
    static const BOOL required[] = {YES, NO};

    for (int i = 0; i < 2; i++) {
        unsigned int count = 0;
        struct objc_method_description *const list =
            protocol_copyMethodDescriptionList(@protocol(NSObject), required[i], YES, &count);
        NSMutableArray *const lines = [NSMutableArray array];
        for (unsigned int j = 0; j < count; j++)
            [lines
                addObject:[NSString stringWithFormat:@"%s:instance=%d,class=%d",
                                                     sel_getName(list[j].name),
                                                     class_getInstanceMethod([NSProxy class],
                                                                             list[j].name) != NULL,
                                                     class_getClassMethod([NSProxy class],
                                                                          list[j].name) != NULL]];
        free(list);
        [lines sortUsingSelector:@selector(compare:)];
        probe_note("protocol-methods", "required=%d %s", required[i],
                   text_of([lines componentsJoinedByString:@" "]));
    }
    probe_note("proxy-conforms", "NSObject=%d instance-size-is-pointer=%d",
               class_conformsToProtocol([NSProxy class], @protocol(NSObject)),
               class_getInstanceSize([NSProxy class]) == sizeof(void *));
}

static void probe_relay(void)
{
    relay("addOne", ^(id proxy) {
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    relay("three-longs", ^(id proxy) {
      return [NSString stringWithFormat:@"%ld", [proxy giveThreeLongs].c];
    });
    relay("giveSelf", ^(id proxy) {
      return yes_or_no([proxy giveSelf] == proxy);
    });
    relay("raise", ^(id proxy) {
      @try {
          [proxy raise];
      }
      @catch (NSException *exception) {
          return [exception name];
      }
      return @"no";
    });
    relay("class", ^(id proxy) {
      return NSStringFromClass([proxy class]);
    });
    relay("superclass", ^(id proxy) {
      return NSStringFromClass([proxy superclass]);
    });
    relay("self", ^(id proxy) {
      return yes_or_no([proxy self] == proxy);
    });
    relay("isProxy", ^(id proxy) {
      return yes_or_no([proxy isProxy]);
    });
    relay("hash", ^(id proxy) {
      return yes_or_no([proxy hash] == (NSUInteger)(__bridge void *)proxy);
    });
    relay("isEqual-self", ^(id proxy) {
      return yes_or_no([proxy isEqual:proxy]);
    });
    relay("isEqual-inner", ^(id proxy) {
      return yes_or_no([proxy isEqual:[(Relay *)proxy inner]]);
    });
    relay("isKindOfClass", ^(id proxy) {
      return [NSString stringWithFormat:@"worker=%d proxy=%d", [proxy isKindOfClass:[Worker class]],
                                        [proxy isKindOfClass:[NSProxy class]]];
    });
    relay("isMemberOfClass", ^(id proxy) {
      return
          [NSString stringWithFormat:@"worker=%d relay=%d", [proxy isMemberOfClass:[Worker class]],
                                     [proxy isMemberOfClass:[Relay class]]];
    });
    relay("conformsToProtocol", ^(id proxy) {
      return [NSString stringWithFormat:@"work=%d nsobject=%d",
                                        [proxy conformsToProtocol:@protocol(Work)],
                                        [proxy conformsToProtocol:@protocol(NSObject)]];
    });
    relay("respondsToSelector", ^(id proxy) {
      return [NSString stringWithFormat:@"addOne=%d hash=%d missing=%d",
                                        [proxy respondsToSelector:@selector(addOne:)],
                                        [proxy respondsToSelector:@selector(hash)],
                                        [proxy respondsToSelector:NSSelectorFromString(@"zz")]];
    });
    relay("performSelector", ^(id proxy) {
      return [((id(*)(id, SEL, SEL))objc_msgSend)(proxy, @selector(performSelector:),
                                                  @selector(giveOther)) description];
    });
    relay("performSelector-own", ^(id proxy) {
      return yes_or_no(((id(*)(id, SEL, SEL))objc_msgSend)(proxy, @selector(performSelector:),
                                                           @selector(self)) == proxy);
    });
    relay("performSelector-one", ^(id proxy) {
      return yes_or_no(((BOOL(*)(id, SEL, SEL, id))objc_msgSend)(
          proxy, @selector(performSelector:withObject:), @selector(isEqual:), proxy));
    });
    relay("description", ^(id proxy) {
      return [proxy description];
    });
    relay("debugDescription", ^(id proxy) {
      return [proxy debugDescription];
    });
    relay("format", ^(id proxy) {
      return [NSString stringWithFormat:@"%@", proxy];
    });
    relay("valueForKey", ^(id proxy) {
      return [[proxy valueForKey:@"outside"] description];
    });
    relay("copy", ^(id proxy) {
      return shown([proxy copy]);
    });
    relay("missing", ^(id proxy) {
      ((void (*)(id, SEL))objc_msgSend)(proxy, NSSelectorFromString(@"zz"));
      return @"done";
    });
    relay("init", ^(id proxy) {
      return yes_or_no(((id(*)(id, SEL))objc_msgSend)(proxy, @selector(init)) == proxy);
    });
    relay("in-array", ^(id proxy) {
      NSArray *const array = @[ proxy ];
      return [NSString stringWithFormat:@"index=%d", [array indexOfObject:proxy] == 0];
    });
    relay("in-set", ^(id proxy) {
      NSSet *const set = [NSSet setWithObject:proxy];
      return yes_or_no([set containsObject:proxy]);
    });
    relay("weak", ^(id proxy) {
      __weak id weak = proxy;
      BOOL const formed = weak != nil;
      __weak id cleared;
      @autoreleasepool {
          id const other = [Relay relayTo:@"x"];
          cleared = other;
      }
      return [NSString stringWithFormat:@"formed=%d cleared=%d", formed, cleared == nil];
    });
    relay("isKindOfClass-function", ^(id proxy) {
      return [NSString stringWithFormat:@"class=%s", object_getClassName(proxy)];
    });
}

static void probe_bare(void)
{
    child("bare", "unknown-message", ^{
      return [NSString stringWithFormat:@"%d", [(id)[Bare alloc] addOne:1]];
    });
    child("bare", "init", ^{
      return shown(((id(*)(id, SEL))objc_msgSend)([Bare alloc], @selector(init)));
    });
    child("bare", "signature-only", ^{
      [(id)[HalfBare alloc] doNothing];
      return @"done";
    });
    child("bare", "nil-signature", ^{
      [(id)[NoSignature alloc] doNothing];
      return @"done";
    });
    child("bare", "respondsToSelector", ^{
      return yes_or_no([[Bare alloc] respondsToSelector:@selector(hash)]);
    });
    child("bare", "isKindOfClass", ^{
      return yes_or_no([[Bare alloc] isKindOfClass:[NSProxy class]]);
    });
    child("bare", "isMemberOfClass", ^{
      return yes_or_no([[Bare alloc] isMemberOfClass:[Bare class]]);
    });
    child("bare", "conformsToProtocol", ^{
      return yes_or_no([[Bare alloc] conformsToProtocol:@protocol(NSObject)]);
    });
    child("bare", "methodSignature", ^{
      return shown([[Bare alloc] methodSignatureForSelector:@selector(hash)]);
    });
    child("bare", "methodSignature-missing", ^{
      return shown([[Bare alloc] methodSignatureForSelector:@selector(giveOther)]);
    });
    child("bare", "forwardInvocation", ^{
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:"]];
      [invocation setSelector:@selector(doNothing)];
      [[Bare alloc] forwardInvocation:invocation];
      return @"done";
    });
    child("bare", "forwardInvocation-nil", ^{
      [[Bare alloc] forwardInvocation:nothing];
      return @"done";
    });
    child("bare", "description", ^{
      return [[Bare alloc] description];
    });
    child("bare", "debugDescription", ^{
      return [[Bare alloc] debugDescription];
    });
    child("bare", "nsproxy-itself", ^{
      return [NSString stringWithFormat:@"%@", [[NSProxy alloc] description]];
    });
    child("bare", "redirect", ^{
      id const proxy = [Redirect alloc];
      int const result = [proxy addOne:4];
      return [NSString stringWithFormat:@"%d %@", result, events_taken()];
    });
    child("bare", "redirect-kind", ^{
      id const proxy = [Redirect alloc];
      BOOL const is_kind = [proxy isKindOfClass:[Worker class]];
      return [NSString stringWithFormat:@"%d %@", is_kind, events_taken()];
    });
}

static void probe_class_side(void)
{
    child("class-side", "description", ^{
      return [((id(*)(id, SEL))objc_msgSend)([NSProxy class], @selector(description)) description];
    });
    child("class-side", "respondsToSelector", ^{
      return [NSString stringWithFormat:@"alloc=%d hash=%d init=%d new=%d",
                                        [NSProxy respondsToSelector:@selector(alloc)],
                                        [NSProxy respondsToSelector:@selector(hash)],
                                        [NSProxy respondsToSelector:@selector(init)],
                                        [NSProxy respondsToSelector:@selector(new)]];
    });
    child("class-side", "class-superclass", ^{
      return [NSString stringWithFormat:@"%@ superclass=%s", NSStringFromClass([Bare class]),
                                        kind(((id(*)(id, SEL))objc_msgSend)(
                                            [NSProxy class], @selector(superclass)))];
    });
    child("class-side", "hash-isEqual", ^{
      id const class = [NSProxy class];
      return [NSString stringWithFormat:@"hash-is-address=%d equal=%d",
                                        [class hash] == (NSUInteger)(__bridge void *)class,
                                        [class isEqual:class]];
    });
    child("class-side", "isKindOfClass", ^{
      id const class = [NSProxy class];
      return [NSString stringWithFormat:@"%d", [class isKindOfClass:[NSProxy class]]];
    });
    child("class-side", "conformsToProtocol", ^{
      id const class = [NSProxy class];
      return [NSString stringWithFormat:@"%d", [class conformsToProtocol:@protocol(NSObject)]];
    });
    child("class-side", "instancesRespond", ^{
      return yes_or_no(((BOOL(*)(id, SEL, SEL))objc_msgSend)(
          [NSProxy class], @selector(instancesRespondToSelector:), @selector(hash)));
    });
    child("class-side", "instanceMethodSignature", ^{
      return shown(((id(*)(id, SEL, SEL))objc_msgSend)(
          [NSProxy class], @selector(instanceMethodSignatureForSelector:), @selector(hash)));
    });
    child("class-side", "new", ^{
      return shown(((id(*)(id, SEL))objc_msgSend)([Bare class], @selector(new)));
    });
    child("class-side", "missing", ^{
      return shown(((id(*)(id, SEL))objc_msgSend)([Bare class], NSSelectorFromString(@"zz")));
    });
}

static void checker(const char *name, NSString * (^body)(id checker, Worker *worker))
{
    child("checker", name, ^{
      Worker *const worker = [Worker new];
      return body([NSProtocolChecker protocolCheckerWithTarget:worker protocol:@protocol(Work)],
                  worker);
    });
}

static void probe_checker(void)
{
    checker("allowed", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    checker("allowed-void", ^(id proxy, Worker *worker) {
      (void)worker;
      [proxy doNothing];
      return events_taken();
    });
    checker("allowed-struct", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%ld", [proxy giveThreeLongs].c];
    });
    checker("inherited", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy baseInt]];
    });
    checker("optional-present", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy optionalPresent]];
    });
    checker("optional-absent", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy optionalAbsent]];
    });
    checker("denied", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy outside]];
    });
    checker("denied-NSObject-method", ^(id proxy, Worker *worker) {
      (void)worker;
      return [[proxy valueForKey:@"outside"] description];
    });
    checker("missing-everywhere", ^(id proxy, Worker *worker) {
      (void)worker;
      ((void (*)(id, SEL))objc_msgSend)(proxy, NSSelectorFromString(@"zz"));
      return @"done";
    });
    checker("target-raises", ^(id proxy, Worker *worker) {
      (void)worker;
      [proxy raise];
      return @"done";
    });
    checker("return-self", ^(id proxy, Worker *worker) {
      id const result = [proxy giveSelf];
      return [NSString
          stringWithFormat:@"is-checker=%d is-target=%d", result == proxy, result == worker];
    });
    checker("return-other", ^(id proxy, Worker *worker) {
      (void)worker;
      return [proxy giveOther];
    });
    checker("getters", ^(id proxy, Worker *worker) {
      return [NSString
          stringWithFormat:@"target=%d protocol=%@", [(NSProtocolChecker *)proxy target] == worker,
                           NSStringFromProtocol([(NSProtocolChecker *)proxy protocol])];
    });
    checker("respondsToSelector", ^(id proxy, Worker *worker) {
      (void)worker;
      return
          [NSString stringWithFormat:
                        @"addOne=%d baseInt=%d present=%d absent=%d outside=%d hash=%d target=%d",
                        [proxy respondsToSelector:@selector(addOne:)],
                        [proxy respondsToSelector:@selector(baseInt)],
                        [proxy respondsToSelector:@selector(optionalPresent)],
                        [proxy respondsToSelector:@selector(optionalAbsent)],
                        [proxy respondsToSelector:@selector(outside)],
                        [proxy respondsToSelector:@selector(hash)],
                        [proxy respondsToSelector:@selector(target)]];
    });
    checker("conformsToProtocol", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"work=%d base=%d nsobject=%d coding=%d",
                                        [proxy conformsToProtocol:@protocol(Work)],
                                        [proxy conformsToProtocol:@protocol(Base)],
                                        [proxy conformsToProtocol:@protocol(NSObject)],
                                        [proxy conformsToProtocol:@protocol(NSCoding)]];
    });
    checker("class", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"object=%s class=%@ superclass=%@ proxy=%d",
                                        object_getClassName(proxy), [proxy class],
                                        [proxy superclass], [proxy isProxy]];
    });
    checker("isKindOfClass", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy isKindOfClass:[Worker class]]];
    });
    checker("isMemberOfClass", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy isMemberOfClass:[Worker class]]];
    });
    checker("performSelector", ^(id proxy, Worker *worker) {
      (void)worker;
      return shown(((id(*)(id, SEL, SEL))objc_msgSend)(proxy, @selector(performSelector:),
                                                       @selector(giveOther)));
    });
    checker("forwarding-target", ^(id proxy, Worker *worker) {
      return [NSString
          stringWithFormat:@"allowed-is-target=%d",
                           [proxy forwardingTargetForSelector:@selector(addOne:)] == worker];
    });
    checker("forwarding-target-denied", ^(id proxy, Worker *worker) {
      (void)worker;
      return shown([proxy forwardingTargetForSelector:@selector(outside)]);
    });
    checker("forwardInvocation-return-self", ^(id proxy, Worker *worker) {
      __unsafe_unretained id result = nil;
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[worker methodSignatureForSelector:@selector(giveSelf)]];
      [invocation setSelector:@selector(giveSelf)];
      [invocation setTarget:proxy];
      [proxy forwardInvocation:invocation];
      [invocation getReturnValue:&result];
      return
          [NSString stringWithFormat:@"is-checker=%d is-target=%d invocation-target=%s",
                                     result == proxy, result == worker, kind([invocation target])];
    });
    checker("forwardInvocation-denied", ^(id proxy, Worker *worker) {
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[worker methodSignatureForSelector:@selector(outside)]];
      [invocation setSelector:@selector(outside)];
      [proxy forwardInvocation:invocation];
      return @"done";
    });
    checker("description", ^(id proxy, Worker *worker) {
      (void)worker;
      return [proxy description];
    });
    checker("debugDescription", ^(id proxy, Worker *worker) {
      (void)worker;
      return [proxy debugDescription];
    });
    checker("hash-and-equal", ^(id proxy, Worker *worker) {
      id const other = [NSProtocolChecker protocolCheckerWithTarget:worker
                                                           protocol:@protocol(Work)];
      return [NSString stringWithFormat:@"own-hash=%d worker-hash=%d self=%d worker=%d other=%d",
                                        [proxy hash] == (NSUInteger)(__bridge void *)proxy,
                                        [proxy hash] == [worker hash], [proxy isEqual:proxy],
                                        [proxy isEqual:worker], [proxy isEqual:other]];
    });
    checker("signatures", ^(id proxy, Worker *worker) {
      (void)worker;
      return [NSString
          stringWithFormat:@"addOne=%s absent=%s",
                           kind([proxy methodSignatureForSelector:@selector(addOne:)]),
                           kind([proxy methodSignatureForSelector:@selector(optionalAbsent)])];
    });
    checker("signature-denied", ^(id proxy, Worker *worker) {
      (void)worker;
      return shown([proxy methodSignatureForSelector:@selector(outside)]);
    });
    child("checker", "retains-target", ^{
      id proxy;
      int during;
      @autoreleasepool {
          proxy = [NSProtocolChecker protocolCheckerWithTarget:[Worker new]
                                                      protocol:@protocol(Work)];
      }
      during = proxy != nil ? alive : -1;
      @autoreleasepool {
          proxy = nil;
      }
      return [NSString stringWithFormat:@"during=%d after=%d", during, alive];
    });
    child("checker", "nil-target", ^{
      return shown([NSProtocolChecker protocolCheckerWithTarget:nothing protocol:@protocol(Work)]);
    });
    child("checker", "nil-target-message", ^{
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:nothing
                                                           protocol:@protocol(Work)];
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    child("checker", "nil-target-denied", ^{
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:nothing
                                                           protocol:@protocol(Work)];
      return [NSString stringWithFormat:@"%d", [proxy outside]];
    });
    child("checker", "nil-protocol", ^{
      return shown([NSProtocolChecker protocolCheckerWithTarget:[Worker new] protocol:nothing]);
    });
    child("checker", "nil-protocol-message", ^{
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:[Worker new] protocol:nothing];
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    child("checker", "target-not-conforming", ^{
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:[NSObject new]
                                                           protocol:@protocol(Work)];
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    child("checker", "alloc-init", ^{
      return shown(((id(*)(id, SEL))objc_msgSend)([NSProtocolChecker alloc], @selector(init)));
    });
    child("checker", "init-with-target", ^{
      NSProtocolChecker *const proxy = [[NSProtocolChecker alloc] initWithTarget:[Worker new]
                                                                        protocol:@protocol(Work)];
      return [NSString stringWithFormat:@"%d", [(id)proxy addOne:4]];
    });
    child("checker", "protocol-NSObject", ^{
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:[Worker new]
                                                           protocol:@protocol(NSObject)];
      return [NSString stringWithFormat:@"%@ class=%@", [proxy description], [proxy class]];
    });
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        probe_enter(argc, argv);
        events = [NSMutableArray array];
        describe_class("NSProxy");
        describe_class("NSProtocolChecker");
        describe_class("NSConcreteProtocolChecker");
        probe_implemented();
        probe_relay();
        probe_bare();
        probe_class_side();
        probe_checker();
    }
    return 0;
}
