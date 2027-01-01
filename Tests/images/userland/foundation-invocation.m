/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSInvocation, message forwarding, NSProxy and NSProtocolChecker, as a program uses them.
 *
 * Every kind of value the calling standard treats in its own way goes through a call made by an
 * invocation, and through a message nobody implements: integers of each width and sign,
 * floating point, more arguments than there are registers, structures in general registers, in
 * vector registers, in both, in memory, and a long double. The receiving methods compare what
 * arrives with what was sent, so a value in a wrong register is seen at once.
 */

#include "foundation.h"

struct pair {
    long first;
    long second;
};

struct reals {
    double x;
    double y;
};

struct mixed {
    double real;
    long whole;
};

struct floats {
    float a, b, c, d;
};

struct large {
    long words[5];
};

struct small {
    char letter;
    short number;
};

@protocol Sums
- (long)sumOf:(long)a and:(long)b;
- (long)weigh:(struct mixed)value plus:(long)extra times:(long)factor;
@end

@interface Receiver : NSObject <Sums> {
  @public
    int calls;
}
@end

@implementation Receiver

- (long)weigh:(struct mixed)value plus:(long)extra times:(long)factor
{
    calls++;
    return ((long)value.real + value.whole + extra) * factor;
}

- (long)sumOf:(long)a and:(long)b
{
    calls++;
    return a + b;
}

- (long)narrow:(signed char)c
         short:(short)s
           int:(int)i
          bool:(BOOL)flag
         uchar:(unsigned char)uc
        ushort:(unsigned short)us
{
    calls++;
    /* Read as full registers would be: a value that was not widened by its sign is wrong. */
    return (long)c * 1000000 + (long)s * 10000 + (long)i * 100 + (long)flag * 50 + (long)uc +
           (long)us;
}

- (double)scale:(float)f by:(double)d
{
    calls++;
    return (double)f * d;
}

- (float)half:(float)f
{
    calls++;
    return f / 2;
}

- (long)many:(long)a
           b:(long)b
           c:(long)c
           d:(long)d
           e:(long)e
           f:(long)f
           g:(long)g
           h:(long)h
           i:(long)i
           j:(long)j
           k:(int)k
           l:(char)l
{
    calls++;
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j + 11 * k +
           12 * l;
}

- (double)manyReals:(double)a
                  b:(double)b
                  c:(double)c
                  d:(double)d
                  e:(double)e
                  f:(double)f
                  g:(double)g
                  h:(double)h
                  i:(double)i
                  j:(float)j
                  k:(long)k
{
    calls++;
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * (double)j +
           11 * (double)k;
}

- (struct pair)swap:(struct pair)value
{
    calls++;
    return (struct pair){value.second, value.first};
}

- (struct reals)turn:(struct reals)value
{
    calls++;
    return (struct reals){-value.y, value.x};
}

- (struct mixed)bump:(struct mixed)value
{
    calls++;
    return (struct mixed){value.real + 0.5, value.whole + 1};
}

- (struct floats)reverse:(struct floats)value
{
    calls++;
    return (struct floats){value.d, value.c, value.b, value.a};
}

- (struct large)shift:(struct large)value by:(long)amount
{
    struct large result;

    calls++;
    for (int i = 0; i < 5; i++)
        result.words[i] = value.words[i] + amount;
    return result;
}

- (struct small)tiny:(struct small)value
{
    calls++;
    return (struct small){(char)(value.letter + 1), (short)(value.number - 1)};
}

/* Structures after the registers are used up are on the stack. */
- (long)late:(long)a
           b:(long)b
           c:(long)c
           d:(long)d
           e:(long)e
           f:(long)f
           p:(struct pair)p
           s:(struct small)s
           l:(struct large)l
{
    calls++;
    return a + b + c + d + e + f + p.first * 2 + p.second * 3 + s.letter + s.number + l.words[0] +
           l.words[4];
}

- (long double)extend:(long double)value plus:(int)more
{
    calls++;
    return value * 2 + more;
}

- (NSRange)grow:(NSRange)range
{
    calls++;
    return NSMakeRange(range.location + 1, range.length * 2);
}

- (NSString *)join:(NSString *)a with:(const char *)b
{
    calls++;
    return [NSString stringWithFormat:@"%@-%s", a, b];
}

- (void)nothing
{
    calls++;
}

- (long)fail
{
    calls++;
    [NSException raise:NSGenericException format:@"from the method"];
    return 0;
}

@end

/* Has none of the methods of Receiver; passes every message on in the way `mode` says. */
@interface Relay : NSObject {
  @public
    Receiver *receiver;
    int mode; /* 0: forwardInvocation, 1: forwardingTarget, 2: neither */
    NSInvocation *kept;
    int forwarded;
}
@end

@implementation Relay

- (id)forwardingTargetForSelector:(SEL)selector
{
    (void)selector;
    return mode == 1 ? receiver : nil;
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    return mode == 2 ? nil : [receiver methodSignatureForSelector:selector];
}

- (void)forwardInvocation:(NSInvocation *)invocation
{
    forwarded++;
    [kept release];
    kept = [invocation retain];
    [invocation invokeWithTarget:receiver];
}

- (void)dealloc
{
    [kept release];
    [super dealloc];
}

@end

@interface Stand : NSProxy {
  @public
    Receiver *receiver;
}
@end

@implementation Stand

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    return [receiver methodSignatureForSelector:selector];
}

- (void)forwardInvocation:(NSInvocation *)invocation
{
    [invocation invokeWithTarget:receiver];
}

@end

static NSInvocation *invocation_for(id target, SEL selector)
{
    NSMethodSignature *const signature = [target methodSignatureForSelector:selector];
    NSInvocation *const invocation = [NSInvocation invocationWithMethodSignature:signature];

    [invocation setTarget:target];
    [invocation setSelector:selector];
    return invocation;
}

static BOOL large_is(struct large value, long first)
{
    for (int i = 0; i < 5; i++) {
        if (value.words[i] != first + i)
            return NO;
    }
    return YES;
}

static void invoke_values(Receiver *receiver)
{
    NSInvocation *invocation;

    {
        long a = 40, b = 2, result = 0;
        invocation = invocation_for(receiver, @selector(sumOf:and:));
        [invocation setArgument:&a atIndex:2];
        [invocation setArgument:&b atIndex:3];
        CHECK([invocation target] == receiver);
        CHECK([invocation selector] == @selector(sumOf:and:));
        CHECK([invocation methodSignature] ==
              [receiver methodSignatureForSelector:@selector(sumOf:and:)]);
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result == 42);
        b = 0;
        [invocation getArgument:&b atIndex:3];
        CHECK(b == 2);
        /* An invocation can be used again. */
        a = -50;
        [invocation setArgument:&a atIndex:2];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result == -48);
    }
    {
        signed char c = -3;
        short s = -7;
        int i = -11;
        BOOL flag = YES;
        unsigned char uc = 200;
        unsigned short us = 60000;
        long result = 0;
        signed char back = 0;
        invocation = invocation_for(receiver, @selector(narrow:short:int:bool:uchar:ushort:));
        [invocation setArgument:&c atIndex:2];
        [invocation setArgument:&s atIndex:3];
        [invocation setArgument:&i atIndex:4];
        [invocation setArgument:&flag atIndex:5];
        [invocation setArgument:&uc atIndex:6];
        [invocation setArgument:&us atIndex:7];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result == -3L * 1000000 - 7L * 10000 - 11L * 100 + 50 + 200 + 60000);
        [invocation getArgument:&back atIndex:2];
        CHECK(back == -3);
    }
    {
        float f = 1.5f, halved = 0;
        double d = 4, result = 0;
        invocation = invocation_for(receiver, @selector(scale:by:));
        [invocation setArgument:&f atIndex:2];
        [invocation setArgument:&d atIndex:3];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result == 6.0);
        invocation = invocation_for(receiver, @selector(half:));
        [invocation setArgument:&f atIndex:2];
        [invocation invoke];
        [invocation getReturnValue:&halved];
        CHECK(halved == 0.75f);
    }
    {
        long values[10], result = 0, expected = 0;
        int k = -4;
        char l = 5;
        invocation = invocation_for(receiver, @selector(many:b:c:d:e:f:g:h:i:j:k:l:));
        for (int n = 0; n < 10; n++) {
            values[n] = 100 + n;
            expected += (n + 1) * values[n];
            [invocation setArgument:&values[n] atIndex:2 + n];
        }
        [invocation setArgument:&k atIndex:12];
        [invocation setArgument:&l atIndex:13];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result == expected + 11 * -4 + 12 * 5);
    }
    {
        double values[9], result = 0, expected = 0;
        float j = 0.25f;
        long k = 3;
        invocation = invocation_for(receiver, @selector(manyReals:b:c:d:e:f:g:h:i:j:k:));
        for (int n = 0; n < 9; n++) {
            values[n] = 1.5 + n;
            expected += (n + 1) * values[n];
            [invocation setArgument:&values[n] atIndex:2 + n];
        }
        [invocation setArgument:&j atIndex:11];
        [invocation setArgument:&k atIndex:12];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result == expected + 2.5 + 33);
    }
}

static void invoke_structures(Receiver *receiver)
{
    NSInvocation *invocation;

    {
        struct pair value = {1, 2}, result = {0, 0};
        invocation = invocation_for(receiver, @selector(swap:));
        [invocation setArgument:&value atIndex:2];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result.first == 2 && result.second == 1);
    }
    {
        struct reals value = {1.5, 2.5}, result = {0, 0};
        invocation = invocation_for(receiver, @selector(turn:));
        [invocation setArgument:&value atIndex:2];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result.x == -2.5 && result.y == 1.5);
    }
    {
        struct mixed value = {1.25, 7}, result = {0, 0};
        invocation = invocation_for(receiver, @selector(bump:));
        [invocation setArgument:&value atIndex:2];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result.real == 1.75 && result.whole == 8);
    }
    {
        struct floats value = {1, 2, 3, 4}, result = {0, 0, 0, 0};
        invocation = invocation_for(receiver, @selector(reverse:));
        [invocation setArgument:&value atIndex:2];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result.a == 4 && result.b == 3 && result.c == 2 && result.d == 1);
    }
    {
        struct large value = {{10, 11, 12, 13, 14}}, result, zero;
        long amount = 5;
        invocation = invocation_for(receiver, @selector(shift:by:));
        /* Before the call the result is zero (documented for an invocation not yet invoked:
           the value is undefined; this project gives zeros). */
        memset(&zero, 0xff, sizeof(zero));
        [invocation getReturnValue:&zero];
        CHECK(zero.words[0] == 0 && zero.words[4] == 0);
        [invocation setArgument:&value atIndex:2];
        [invocation setArgument:&amount atIndex:3];
        /* The invocation has its own copy of a structure that is passed by address. */
        value.words[0] = 999;
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(large_is(result, 15));
    }
    {
        struct small value = {'a', 100}, result = {0, 0};
        invocation = invocation_for(receiver, @selector(tiny:));
        [invocation setArgument:&value atIndex:2];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result.letter == 'b' && result.number == 99);
    }
    {
        long values[6] = {1, 2, 3, 4, 5, 6}, result = 0;
        struct pair p = {10, 20};
        struct small s = {3, 400};
        struct large l = {{1000, 0, 0, 0, 5000}};
        invocation = invocation_for(receiver, @selector(late:b:c:d:e:f:p:s:l:));
        for (int n = 0; n < 6; n++)
            [invocation setArgument:&values[n] atIndex:2 + n];
        [invocation setArgument:&p atIndex:8];
        [invocation setArgument:&s atIndex:9];
        [invocation setArgument:&l atIndex:10];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result == 21 + 20 + 60 + 3 + 400 + 1000 + 5000);
    }
    {
        long double value = 1.25L, result = 0;
        int more = 3;
        invocation = invocation_for(receiver, @selector(extend:plus:));
        [invocation setArgument:&value atIndex:2];
        [invocation setArgument:&more atIndex:3];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result == 5.5L);
    }
    {
        NSRange range = NSMakeRange(4, 6), result = NSMakeRange(0, 0);
        invocation = invocation_for(receiver, @selector(grow:));
        [invocation setArgument:&range atIndex:2];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result.location == 5 && result.length == 12);
    }
}

/* Kept out of the compiler's sight, which refuses a literal nil where the header says nonnull. */
static id volatile nobody;
static void *volatile nowhere;

static BOOL block_raises(void (^block)(void), NSString *name)
{
    @try {
        block();
    }
    @catch (NSException *exception) {
        return [[exception name] isEqual:name];
    }
    return NO;
}

static void invoke_rules(Receiver *receiver)
{
    NSInvocation *invocation = invocation_for(receiver, @selector(join:with:));
    NSString *result = nil;

    {
        NSAutoreleasePool *const inner = [[NSAutoreleasePool alloc] init];
        NSMutableString *word = [NSMutableString stringWithString:@"left"];
        char text[8] = "right";
        const char *pointer = text;
        NSUInteger const before = [word retainCount];

        CHECK([invocation argumentsRetained] == NO);
        [invocation setArgument:&word atIndex:2];
        [invocation setArgument:&pointer atIndex:3];
        CHECK([word retainCount] == before);
        [invocation retainArguments];
        CHECK([invocation argumentsRetained] == YES);
        CHECK([word retainCount] == before + 1);
        /* The C string was copied, so the caller's may change. */
        text[0] = 'n';
        pointer = NULL;
        [invocation getArgument:&pointer atIndex:3];
        CHECK(pointer != NULL && pointer != text && strcmp(pointer, "right") == 0);
        [inner drain];
    }
    [invocation invoke];
    [invocation getReturnValue:&result];
    CHECK([result isEqual:@"left-right"]);
    {
        /* An argument set after -retainArguments is retained, and the one before it let go. */
        NSObject *first = [[NSObject alloc] init];
        NSObject *second = [[NSObject alloc] init];
        [invocation setArgument:&first atIndex:2];
        CHECK([first retainCount] == 2);
        [invocation setArgument:&second atIndex:2];
        CHECK([first retainCount] == 1);
        CHECK([second retainCount] == 2);
        [first release];
        [second release];
    }

    /* A message to nil does nothing and answers zero. */
    {
        long a = 1, b = 2, sum = 77;
        int const before = receiver->calls;
        invocation = invocation_for(receiver, @selector(sumOf:and:));
        [invocation setArgument:&a atIndex:2];
        [invocation setArgument:&b atIndex:3];
        [invocation invokeWithTarget:nobody];
        [invocation getReturnValue:&sum];
        CHECK(sum == 0 && receiver->calls == before);
        [invocation invokeWithTarget:receiver];
        [invocation getReturnValue:&sum];
        CHECK(sum == 3);
        sum = 9;
        [invocation setReturnValue:&sum];
        sum = 0;
        [invocation getReturnValue:&sum];
        CHECK(sum == 9);
        [invocation invokeUsingIMP:[receiver methodForSelector:@selector(sumOf:and:)]];
        [invocation getReturnValue:&sum];
        CHECK(sum == 3);
    }

    invocation = invocation_for(receiver, @selector(sumOf:and:));
    CHECK(block_raises(
        ^{
          long value = 0;
          [invocation getArgument:&value atIndex:4];
        },
        NSInvalidArgumentException));
    CHECK(block_raises(
        ^{
          long value = 0;
          [invocation setArgument:&value atIndex:-2];
        },
        NSInvalidArgumentException));
    CHECK(block_raises(
        ^{
          [invocation setArgument:nowhere atIndex:2];
        },
        NSInvalidArgumentException));
    CHECK(block_raises(
        ^{
          [NSInvocation invocationWithMethodSignature:(NSMethodSignature *_Nonnull)nil];
        },
        NSInvalidArgumentException));
    /* An exception of the method passes through the call the invocation makes. */
    invocation = invocation_for(receiver, @selector(fail));
    CHECK(block_raises(
        ^{
          [invocation invoke];
        },
        NSGenericException));
    invocation = invocation_for(receiver, @selector(nothing));
    {
        int const before = receiver->calls;
        [invocation invoke];
        CHECK(receiver->calls == before + 1);
    }

    /* Arguments set last first: a structure with a double and an integer takes a vector and a
       general register, and writing it leaves the registers of the arguments after it alone. */
    invocation = invocation_for(receiver, @selector(weigh:plus:times:));
    {
        struct mixed value = {4.0, 5};
        long extra = 6, factor = 7, result = 0;

        [invocation setArgument:&factor atIndex:4];
        [invocation setArgument:&extra atIndex:3];
        [invocation setArgument:&value atIndex:2];
        [invocation invoke];
        [invocation getReturnValue:&result];
        CHECK(result == (4 + 5 + 6) * 7);
        extra = 0;
        factor = 0;
        [invocation getArgument:&extra atIndex:3];
        [invocation getArgument:&factor atIndex:4];
        CHECK(extra == 6 && factor == 7);
    }

    /* A type string may put a structure where the receiver or the selector is. Nothing is
       then read or written as a pointer. What macOS answers is request R249. */
    {
        NSInvocation *const odd = [NSInvocation
            invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v{S=qqqq}"]];
        NSInvocation *const odder = [NSInvocation
            invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@{S=qqqq}"]];
        long guard[6] = {1, 2, 3, 4, 5, 6};

        CHECK(block_raises(
            ^{
              (void)[odd target];
            },
            NSInvalidArgumentException));
        CHECK(block_raises(
            ^{
              [odd setTarget:receiver];
            },
            NSInvalidArgumentException));
        CHECK(block_raises(
            ^{
              [odd invoke];
            },
            NSInvalidArgumentException));
        CHECK(block_raises(
            ^{
              (void)[odder selector];
            },
            NSInvalidArgumentException));
        CHECK(block_raises(
            ^{
              [odder setSelector:@selector(nothing)];
            },
            NSInvalidArgumentException));
        CHECK([odder target] == nil);
        CHECK(guard[0] == 1 && guard[5] == 6);
    }
}

/* The same messages, sent to an object that has none of the methods. `relay` is typed as the
   receiver so that the compiler makes the calls a real sender makes. */
static void forward_values(Receiver *relay, Receiver *receiver)
{
    int const before = receiver->calls;
    long longs[10];
    long many;
    double reals;
    struct large sent = {{10, 11, 12, 13, 14}};

    CHECK([relay sumOf:40 and:2] == 42);
    CHECK([relay narrow:-3 short:-7 int:-11 bool:YES uchar:200
                 ushort:60000] == -3L * 1000000 - 7L * 10000 - 11L * 100 + 50 + 200 + 60000);
    CHECK([relay scale:1.5f by:4] == 6.0);
    CHECK([relay half:1.5f] == 0.75f);
    for (int n = 0; n < 10; n++)
        longs[n] = 100 + n;
    many = [relay many:100 b:101 c:102 d:103 e:104 f:105 g:106 h:107 i:108 j:109 k:-4 l:5];
    {
        long expected = 0;
        for (int n = 0; n < 10; n++)
            expected += (n + 1) * longs[n];
        CHECK(many == expected - 44 + 60);
    }
    reals = [relay manyReals:1.5 b:2.5 c:3.5 d:4.5 e:5.5 f:6.5 g:7.5 h:8.5 i:9.5 j:0.25f k:3];
    {
        double expected = 0;
        for (int n = 0; n < 9; n++)
            expected += (n + 1) * (1.5 + n);
        CHECK(reals == expected + 2.5 + 33);
    }
    {
        struct pair const result = [relay swap:(struct pair){1, 2}];
        CHECK(result.first == 2 && result.second == 1);
    }
    {
        struct reals const result = [relay turn:(struct reals){1.5, 2.5}];
        CHECK(result.x == -2.5 && result.y == 1.5);
    }
    {
        struct mixed const result = [relay bump:(struct mixed){1.25, 7}];
        CHECK(result.real == 1.75 && result.whole == 8);
    }
    {
        struct floats const result = [relay reverse:(struct floats){1, 2, 3, 4}];
        CHECK(result.a == 4 && result.b == 3 && result.c == 2 && result.d == 1);
    }
    CHECK(large_is([relay shift:sent by:5], 15));
    {
        struct small const result = [relay tiny:(struct small){'a', 100}];
        CHECK(result.letter == 'b' && result.number == 99);
    }
    {
        struct pair const p = {10, 20};
        struct small const s = {3, 400};
        struct large const l = {{1000, 0, 0, 0, 5000}};
        CHECK([relay late:1 b:2 c:3 d:4 e:5 f:6 p:p s:s
                        l:l] == 21 + 20 + 60 + 3 + 400 + 1000 + 5000);
    }
    CHECK([relay extend:1.25L plus:3] == 5.5L);
    {
        NSRange const result = [relay grow:NSMakeRange(4, 6)];
        CHECK(result.location == 5 && result.length == 12);
    }
    CHECK([[relay join:@"left" with:"right"] isEqual:@"left-right"]);
    [relay nothing];
    CHECK(receiver->calls == before + 17);
    CHECK(block_raises(
        ^{
          [relay fail];
        },
        NSGenericException));
}

static void forwarding(Receiver *receiver)
{
    Relay *const relay = [[Relay alloc] init];
    Receiver *const as_receiver = (Receiver *)(id)relay;

    relay->receiver = receiver;
    relay->mode = 0;
    forward_values(as_receiver, receiver);
    CHECK(relay->forwarded == 18);

    /* An invocation kept after the message has returned still has its arguments: what the
       sender passed by address was copied. */
    {
        struct large sent = {{10, 11, 12, 13, 14}}, held, result;
        long amount = 0;

        (void)[as_receiver shift:sent by:5];
        memset(&sent, 0, sizeof(sent));
        memset(&held, 0, sizeof(held));
        [relay->kept getArgument:&held atIndex:2];
        [relay->kept getArgument:&amount atIndex:3];
        CHECK(large_is(held, 10) && amount == 5);
        CHECK([relay->kept selector] == @selector(shift:by:));
        /* -invokeWithTarget: has set the target. */
        CHECK([relay->kept target] == (id)receiver);
        [relay->kept getReturnValue:&result];
        CHECK(large_is(result, 15));
    }

    relay->mode = 1;
    relay->forwarded = 0;
    forward_values(as_receiver, receiver);
    CHECK(relay->forwarded == 0);

    relay->mode = 2;
    CHECK(block_raises(
        ^{
          [as_receiver nothing];
        },
        NSInvalidArgumentException));
    CHECK(block_raises(
        ^{
          (void)[as_receiver shift:(struct large) {
              {
                  0, 0, 0, 0, 0
              }
          }
                                by:1];
        },
        NSInvalidArgumentException));
    CHECK(block_raises(
        ^{
          [(id)receiver performSelector:sel_registerName("noSuchMethodAnywhere")];
        },
        NSInvalidArgumentException));
    CHECK(block_raises(
        ^{
          [(id)[Receiver class] performSelector:sel_registerName("noSuchMethodAnywhere")];
        },
        NSInvalidArgumentException));
    [relay release];
}

static void proxies(Receiver *receiver)
{
    Stand *const stand = [Stand alloc];
    Receiver *const as_receiver = (Receiver *)(id)stand;
    NSProtocolChecker *checker;

    stand->receiver = receiver;
    CHECK([stand isProxy]);
    CHECK([(id)stand class] == [Stand class]);
    CHECK([Stand superclass] == [NSProxy class]);
    CHECK(class_getSuperclass([NSProxy class]) == Nil);
    CHECK([as_receiver sumOf:20 and:22] == 42);
    CHECK(large_is([as_receiver shift:(struct large) {
                       {
                           1, 2, 3, 4, 5
                       }
                   }
                                   by:1],
                   2));
    CHECK([as_receiver extend:2.0L plus:1] == 5.0L);
    CHECK([[as_receiver join:@"a" with:"b"] isEqual:@"a-b"]);
    [stand release];

    checker = [NSProtocolChecker protocolCheckerWithTarget:receiver protocol:@protocol(Sums)];
    CHECK([checker isProxy]);
    CHECK([checker target] == receiver);
    CHECK([checker protocol] == @protocol(Sums));
    CHECK([checker respondsToSelector:@selector(sumOf:and:)]);
    CHECK([(id)checker sumOf:1 and:2] == 3);
    CHECK(block_raises(
        ^{
          [(id)checker nothing];
        },
        NSInvalidArgumentException));
}

struct tally invocation_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    Receiver *const receiver = [[[Receiver alloc] init] autorelease];

    invoke_values(receiver);
    invoke_structures(receiver);
    invoke_rules(receiver);
    forwarding(receiver);
    proxies(receiver);
    [pool drain];
    return (struct tally){checks, failures};
}
