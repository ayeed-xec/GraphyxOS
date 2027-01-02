/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The NSMethodSignature, NSInvocation and forwarding cases of probe foundation/invocation
   (R66) and of the follow-up probe on macOS 26.3, one per line, against Apple's Foundation
   and against ours. */

#define OBJC_OLD_DISPATCH_PROTOTYPES 1
#import <Foundation/Foundation.h>
#include <complex.h>
#include <fcntl.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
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

static NSString *flatten(NSString *string)
{
    NSString *const flat = [string stringByReplacingOccurrencesOfString:@"\n" withString:@"\\n"];
    NSRegularExpression *const hex =
        [NSRegularExpression regularExpressionWithPattern:@"0x[0-9a-f]+" options:0 error:NULL];
    return [hex stringByReplacingMatchesInString:flat
                                         options:0
                                           range:NSMakeRange(0, [flat length])
                                    withTemplate:@"0xPTR"];
}

static void signature_case(const char *types)
{
    @try {
        NSMethodSignature *const signature = [NSMethodSignature signatureWithObjCTypes:types];
        if (signature == nil) {
            printf("sig [%s] nil\n", types);
            return;
        }
        printf("sig [%s] count=%lu frame=%lu ret=[%s] retlen=%lu oneway=%d", types,
               (unsigned long)[signature numberOfArguments], (unsigned long)[signature frameLength],
               [signature methodReturnType], (unsigned long)[signature methodReturnLength],
               [signature isOneway]);
        for (NSUInteger i = 0; i < [signature numberOfArguments]; i++)
            printf(" arg%lu=[%s]", (unsigned long)i, [signature getArgumentTypeAtIndex:i]);
        printf("\n");
    }
    @catch (NSException *exception) {
        printf("sig [%s] raised %s: %s\n", types, [[exception name] UTF8String],
               [[exception reason] UTF8String]);
    }
}

static void debug_case(const char *types)
{
    NSMethodSignature *const signature = [NSMethodSignature signatureWithObjCTypes:types];
    printf("debug [%s] %s\n", types, [flatten([signature debugDescription]) UTF8String]);
}

static void index_case(const char *types, NSUInteger index)
{
    NSMethodSignature *const signature = [NSMethodSignature signatureWithObjCTypes:types];
    @try {
        printf("index [%s] %lu -> [%s]\n", types, (unsigned long)index,
               [signature getArgumentTypeAtIndex:index]);
    }
    @catch (NSException *exception) {
        printf("index [%s] %lu raised %s: %s\n", types, (unsigned long)index,
               [[exception name] UTF8String], [[exception reason] UTF8String]);
    }
}

#ifdef OURS
bool _NSMethodSignatureIsCallable(NSMethodSignature *signature);

static bool sig_refused(const char *types)
{
    @try {
        (void)[NSMethodSignature signatureWithObjCTypes:types];
    }
    @catch (NSException *exception) {
        return [[exception name] isEqualToString:NSInvalidArgumentException];
    }
    return false;
}

static char *sig_repeated(const char *head, const char *piece, size_t count, const char *tail)
{
    const size_t head_length = strlen(head);
    const size_t piece_length = strlen(piece);
    char *const text = malloc(head_length + piece_length * count + strlen(tail) + 1);

    memcpy(text, head, head_length);
    for (size_t i = 0; i < count; i++)
        memcpy(text + head_length + i * piece_length, piece, piece_length);
    strcpy(text + head_length + piece_length * count, tail);
    return text;
}

/* What our NSMethodSignature does with strings that macOS is not asked about, because it may
   crash on them or never return: print a line only when our behaviour is wrong. */
static void sig_ours_checks(void)
{
    static const char *const refused[] = {
        /* Sizes that are not numbers of the machine. */
        "v@:{a=[9223372036854775807c][9223372036854775807c][2c]}",
        "v@:{a=[9223372036854775807c]q}",
        /* A member name as the last thing in the string. */
        "v@:{a=\"x\"",
        "v@:{a=i\"x\"",
    };
    static const struct {
        const char *types;
        bool callable;
    } calls[] = {
        {"v@:", true},           {"{P=ii}@:q", true}, {"v@:{E=}q", true}, {"v@:^{B=b3}q", true},
        {"v@:{B=b3b5}q", false}, {"{B=b3}@:", false}, {"v@:{P}q", false}, {"v@:{a={B=b3}q}", false},
        {"v@:[2{B=b3}]", false}, {"{ii}@:", true},
    };
    char *types;

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        if (!sig_refused(refused[i]))
            printf("ours-signature: not refused: %s\n", refused[i]);
    }
    for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); i++) {
        NSMethodSignature *const s = [NSMethodSignature signatureWithObjCTypes:calls[i].types];
        if (_NSMethodSignatureIsCallable(s) != calls[i].callable)
            printf("ours-signature: callable is not %d: %s\n", calls[i].callable, calls[i].types);
    }
    if (_NSMethodSignatureIsCallable(nil))
        printf("ours-signature: nil is callable\n");

    /* Nesting has a limit instead of the stack's. */
    types = sig_repeated("v@:", "^", 100000, "i");
    if (!sig_refused(types))
        printf("ours-signature: 100000 pointers not refused\n");
    free(types);
    types = sig_repeated("v@:", "^{a=[2", 100000, "i");
    if (!sig_refused(types))
        printf("ours-signature: 100000 nested types not refused\n");
    free(types);
    types = sig_repeated("v@:", "^", 200, "i");
    if ([[NSMethodSignature signatureWithObjCTypes:types] numberOfArguments] != 3)
        printf("ours-signature: 200 pointers refused\n");
    free(types);

    /* One object per string, found by its bytes, with nothing of the caller's kept. */
    types = strdup("q@:q^vd");
    {
        NSMethodSignature *const made = [NSMethodSignature signatureWithObjCTypes:types];
        memset(types, 'x', strlen(types));
        free(types);
        if (made != [NSMethodSignature signatureWithObjCTypes:"q@:q^vd"])
            printf("ours-signature: two objects for one string\n");
        if ([NSMethodSignature signatureWithObjCTypes:"v@:{\xff\xfe=i}"] !=
            [NSMethodSignature signatureWithObjCTypes:"v@:{\xff\xfe=i}"])
            printf("ours-signature: two objects for one string that is not text\n");
    }

    /* All qualifiers are kept, however many. */
    {
        NSMethodSignature *const s = [NSMethodSignature signatureWithObjCTypes:"rrrrrrrrVv@:"];
        if (![s isOneway] || strcmp([s methodReturnType], "rrrrrrrrVv") != 0)
            printf("ours-signature: the ninth qualifier is lost\n");
    }

    /* The description of 2^48 elements ends. */
    {
        NSMethodSignature *const s =
            [NSMethodSignature signatureWithObjCTypes:"v@:^[65536[65536[65536c]]]"];
        if ([[s debugDescription] length] > 100000)
            printf("ours-signature: an endless description\n");
    }

    /* 100 000 refused strings leave nothing allocated: the resident size stays where it is.
       Before the parser freed what it had built this grew by tens of megabytes. */
    {
        struct rusage before, after;

        for (int i = 0; i < 1000; i++) {
            @autoreleasepool {
                (void)sig_refused("v@:{a=i{b=^{c=dd}[4q]}(u=i)}");
            }
        }
        getrusage(RUSAGE_SELF, &before);
        for (int i = 0; i < 100000; i++) {
            @autoreleasepool {
                (void)sig_refused("v@:{a=i{b=^{c=dd}[4q]}(u=i)}");
            }
        }
        getrusage(RUSAGE_SELF, &after);
        /* ru_maxrss is in bytes on macOS. */
        if (after.ru_maxrss - before.ru_maxrss > 8 * 1024 * 1024)
            printf("ours-signature: 100000 refused strings grew the process by %ld bytes\n",
                   (long)(after.ru_maxrss - before.ru_maxrss));
    }
}
#endif

/* ---- NSInvocation and forwarding: the rest of probe foundation/invocation (R66). ---- */

typedef struct {
    int a, b;
} TwoInts;
typedef struct {
    long a, b;
} TwoLongs;
typedef struct {
    long a, b, c;
} ThreeLongs;
typedef struct {
    double x, y;
} TwoDoubles;
typedef struct {
    float a, b, c, d;
} FourFloats;
typedef struct {
    double a, b, c, d;
} FourDoubles;
typedef struct {
    double a, b, c, d, e;
} FiveDoubles;
typedef struct {
    long a;
    double b;
} LongDouble;
typedef struct {
    char bytes[3];
} ThreeChars;
typedef struct {
    float a;
    int b;
} FloatInt;
typedef struct {
    long values[40];
} Large;
typedef struct {
    unsigned a : 3;
    unsigned b : 5;
} Bits;
typedef union {
    int i;
    double d;
} Either;
typedef struct {
} Empty;

static NSMutableArray *inv_events;
static NSMutableArray *inv_held;
static int inv_alive;

static void inv_event(NSString *format, ...) NS_FORMAT_FUNCTION(1, 2);
static void inv_event(NSString *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    [inv_events addObject:[[NSString alloc] initWithFormat:format arguments:arguments]];
    va_end(arguments);
}

static NSString *inv_events_text(void)
{
    NSString *const text = [inv_events componentsJoinedByString:@" "];

    [inv_events removeAllObjects];
    return text;
}

static const char *inv_kind(id object)
{
    return object != nil ? object_getClassName(object) : "nil";
}

static void inv_emit(NSString *text)
{
    NSString *line = flatten(text);

    line = [line stringByReplacingOccurrencesOfString:@"OurNSInvocation"
                                           withString:@"NSInvocation"];
    line = [line stringByReplacingOccurrencesOfString:@"OurNSConcreteProtocolChecker"
                                           withString:@"NSConcreteProtocolChecker"];
    line = [line stringByReplacingOccurrencesOfString:@"OurNSProtocolChecker"
                                           withString:@"NSProtocolChecker"];
    line = [line stringByReplacingOccurrencesOfString:@"OurNSProxy" withString:@"NSProxy"];
    line = [line stringByReplacingOccurrencesOfString:@"OurNSMethodSignature"
                                           withString:@"NSMethodSignature"];
    printf("%s\n", [line UTF8String]);
}

/* Runs body in a fresh child so the runtime's method cache starts clean, like the probe. */
static void inv_attempt(const char *section, const char *name, NSString * (^body)(void))
{
    int status = 0;
    pid_t pid;

    fflush(NULL);
    pid = fork();
    if (pid == 0) {
        NSString *text;

        @try {
            text = [NSString stringWithFormat:@"%s case=%s value=%@", section, name, body()];
        }
        @catch (NSException *exception) {
            text = [NSString stringWithFormat:@"%s case=%s raised=%@ reason=%@ userinfo=%@",
                                              section, name, [exception name], [exception reason],
                                              [exception userInfo] == nil
                                                  ? @"(null)"
                                                  : [[exception userInfo] description]];
        }
        inv_emit(text);
        fflush(NULL);
        _exit(0);
    }
    waitpid(pid, &status, 0);
    if (WIFSIGNALED(status))
        inv_emit([NSString
            stringWithFormat:@"%s case=%s value=signal=%d", section, name, WTERMSIG(status)]);
    else if (WIFEXITED(status) && WEXITSTATUS(status) != 0)
        inv_emit([NSString
            stringWithFormat:@"%s case=%s value=exit=%d", section, name, WEXITSTATUS(status)]);
}

static void inv_signal(const char *section, const char *name, void (^body)(void))
{
    inv_attempt(section, name, ^NSString * {
      body();
      return @"done";
    });
}

static NSString *inv_hex(const unsigned char *bytes, NSUInteger length)
{
    NSMutableString *const text = [NSMutableString string];

    for (NSUInteger i = 0; i < length; i++)
        [text appendFormat:@"%02x", bytes[i]];
    return text;
}

static NSMethodSignature *inv_signature_for(id target, SEL selector)
{
    Class const cls = object_getClass(target);
    Method const method = class_isMetaClass(cls) ? class_getClassMethod((Class)target, selector)
                                                 : class_getInstanceMethod(cls, selector);

    return [NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(method)];
}

static NSInvocation *inv_invocation_for(id target, SEL selector)
{
    NSInvocation *const invocation =
        [NSInvocation invocationWithMethodSignature:inv_signature_for(target, selector)];

    [invocation setTarget:target];
    [invocation setSelector:selector];
    [inv_held addObject:target];
    return invocation;
}

static NSInvocation *inv_object_invocation(const char *string);

static NSString *inv_object_result(NSInvocation *invocation)
{
    __unsafe_unretained id result = nil;

    [invocation getReturnValue:&result];
    return result;
}

@interface Living : NSObject
@end
@implementation Living
- (instancetype)init
{
    self = [super init];
    inv_alive++;
    return self;
}
- (void)dealloc
{
    inv_alive--;
}
@end

@interface Target : NSObject
@property int calls;
@end
@implementation Target
- (void)giveVoid
{
    self.calls++;
}
- (char)giveChar
{
    return -2;
}
- (unsigned char)giveUnsignedChar
{
    return 254;
}
- (short)giveShort
{
    return -3;
}
- (unsigned short)giveUnsignedShort
{
    return 65533;
}
- (int)giveInt
{
    return -4;
}
- (unsigned int)giveUnsignedInt
{
    return 4294967292U;
}
- (long)giveLong
{
    return -5;
}
- (long long)giveLongLong
{
    return LLONG_MIN + 1;
}
- (_Bool)giveBool
{
    return true;
}
- (float)giveFloat
{
    return 1.5F;
}
- (double)giveDouble
{
    return -2.25;
}
- (long double)giveLongDouble
{
    return 3.5L;
}
- (double _Complex)giveComplex
{
    return 1.0 + 2.0 * I;
}
- (const char *)giveString
{
    return "text";
}
- (SEL)giveSelector
{
    return @selector(giveSelector);
}
- (Class)giveClass
{
    return [Target class];
}
- (id)giveObject
{
    return @"object";
}
- (TwoInts)giveTwoInts
{
    return (TwoInts){1, 2};
}
- (TwoLongs)giveTwoLongs
{
    return (TwoLongs){1, 2};
}
- (ThreeLongs)giveThreeLongs
{
    return (ThreeLongs){1, 2, 3};
}
- (TwoDoubles)giveTwoDoubles
{
    return (TwoDoubles){1, 2};
}
- (FourFloats)giveFourFloats
{
    return (FourFloats){1, 2, 3, 4};
}
- (FourDoubles)giveFourDoubles
{
    return (FourDoubles){1, 2, 3, 4};
}
- (FiveDoubles)giveFiveDoubles
{
    return (FiveDoubles){1, 2, 3, 4, 5};
}
- (LongDouble)giveLongAndDouble
{
    return (LongDouble){1, 2};
}
- (ThreeChars)giveThreeChars
{
    return (ThreeChars){{1, 2, 3}};
}
- (FloatInt)giveFloatInt
{
    return (FloatInt){1, 2};
}
- (Large)giveLarge
{
    Large large;

    for (int i = 0; i < 40; i++)
        large.values[i] = i;
    return large;
}
- (Bits)giveBits
{
    return (Bits){5, 17};
}
- (Either)giveEither
{
    return (Either){.d = 2.5};
}
- (Empty)giveEmpty
{
    return (Empty){};
}
- (id)giveLiving
{
    return [[Living alloc] init];
}
- (NSString *)takeSmall:(char)a short:(short)b bool:(_Bool)c float:(float)d uint:(unsigned char)e
{
    return [NSString stringWithFormat:@"%d,%d,%d,%g,%d", a, b, c, (double)d, e];
}
- (NSString *)takeLongs:(long)a
                      b:(long)b
                      c:(long)c
                      d:(long)d
                      e:(long)e
                      f:(long)f
                      g:(long)g
                      h:(long)h
                      i:(long)i
                      j:(long)j
{
    return [NSString
        stringWithFormat:@"%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld", a, b, c, d, e, f, g, h, i, j];
}
- (NSString *)takeChars:(char)a
                      b:(char)b
                      c:(char)c
                      d:(char)d
                      e:(char)e
                      f:(char)f
                      g:(char)g
                      h:(short)h
                      i:(char)i
                      j:(int)j
{
    return
        [NSString stringWithFormat:@"%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", a, b, c, d, e, f, g, h, i, j];
}
- (NSString *)takeDoubles:(double)a
                        b:(double)b
                        c:(double)c
                        d:(double)d
                        e:(double)e
                        f:(double)f
                        g:(double)g
                        h:(double)h
                        i:(float)i
                        j:(double)j
{
    return [NSString
        stringWithFormat:@"%g,%g,%g,%g,%g,%g,%g,%g,%g,%g", a, b, c, d, e, f, g, h, (double)i, j];
}
- (NSString *)takeStructs:(TwoLongs)a
                        b:(FourFloats)b
                        c:(ThreeLongs)c
                        d:(FourDoubles)d
                        e:(TwoLongs)e
                        f:(TwoLongs)f
                        g:(ThreeChars)g
                        h:(LongDouble)h
{
    return [NSString stringWithFormat:@"%ld,%ld|%g,%g,%g,%g|%ld,%ld,%ld|%g,%g,%g,%g|%ld,%ld|%ld,"
                                      @"%ld|%d,%d,%d|%ld,%g",
                                      a.a, a.b, (double)b.a, (double)b.b, (double)b.c, (double)b.d,
                                      c.a, c.b, c.c, d.a, d.b, d.c, d.d, e.a, e.b, f.a, f.b,
                                      g.bytes[0], g.bytes[1], g.bytes[2], h.a, h.b];
}
- (NSString *)takeEither:(Either)a bits:(Bits)b longDouble:(long double)c
{
    return [NSString stringWithFormat:@"%g|%u,%u|%g", a.d, b.a, b.b, (double)c];
}
- (NSString *)changeLong:(long)a
                   large:(ThreeLongs)b
                       c:(long)c
                       d:(long)d
                       e:(long)e
                       f:(long)f
                       g:(long)g
{
    volatile long *const first = &a;
    volatile ThreeLongs *const second = &b;
    volatile long *const last = &g;

    *first = 100;
    second->a = 100;
    *last = 100;
    return [NSString stringWithFormat:@"%ld,%ld,%ld,%ld", c, d, e, f];
}
- (void)takeObject:(id)object string:(const char *)string block:(void (^)(void))block
{
    inv_event(@"%@|%s|%s", object, string, inv_kind(block));
}
- (void)raise
{
    [NSException raise:@"Planned" format:@"by the target"];
}
- (int)takeInt:(int)value
{
    return value + 1;
}
+ (int)classTakeInt:(int)value
{
    return value + 2;
}
@end

static NSInvocation *inv_object_invocation(const char *string)
{
    NSInvocation *const invocation = inv_invocation_for([Target new], @selector(takeObject:
                                                                                    string:block:));

    [invocation setArgument:&string atIndex:3];
    return invocation;
}

static void inv_returns(void)
{
    static const char *const names[] = {
        "giveChar",          "giveUnsignedChar", "giveShort",       "giveUnsignedShort",
        "giveInt",           "giveUnsignedInt",  "giveLong",        "giveLongLong",
        "giveBool",          "giveFloat",        "giveDouble",      "giveLongDouble",
        "giveComplex",       "giveTwoInts",      "giveTwoLongs",    "giveThreeLongs",
        "giveTwoDoubles",    "giveFourFloats",   "giveFourDoubles", "giveFiveDoubles",
        "giveLongAndDouble", "giveThreeChars",   "giveFloatInt",    "giveLarge",
        "giveBits",          "giveEither",       "giveEmpty",
    };
    static const char *const indirect[] = {"giveThreeLongs", "giveFiveDoubles", "giveLarge"};

    inv_signal("return", "giveVoid", ^{
      unsigned char buffer[8];

      [inv_invocation_for([Target new], @selector(giveVoid)) getReturnValue:buffer];
    });
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        inv_attempt("return", names[i], ^NSString * {
          unsigned char buffer[400];
          SEL const selector = sel_registerName(names[i]);
          NSInvocation *const invocation = inv_invocation_for([Target new], selector);
          NSUInteger const length = [invocation methodSignature].methodReturnLength;

          memset(buffer, 0xaa, sizeof(buffer));
          [invocation invoke];
          [invocation getReturnValue:buffer];
          return [NSString stringWithFormat:@"length=%lu bytes=%@", (unsigned long)length,
                                            inv_hex(buffer, length + 8)];
        });
    }
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        BOOL skip = NO;

        for (size_t j = 0; j < sizeof(indirect) / sizeof(indirect[0]); j++)
            if (strcmp(names[i], indirect[j]) == 0)
                skip = YES;
        if (skip)
            continue;
        inv_attempt("return-before-invoke", names[i], ^NSString * {
          unsigned char buffer[400];
          SEL const selector = sel_registerName(names[i]);
          NSInvocation *const invocation = inv_invocation_for([Target new], selector);
          NSUInteger const length = [invocation methodSignature].methodReturnLength;

          memset(buffer, 0xaa, sizeof(buffer));
          [invocation getReturnValue:buffer];
          return [NSString stringWithFormat:@"length=%lu bytes=%@", (unsigned long)length,
                                            inv_hex(buffer, length + 8)];
        });
    }
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        inv_attempt("return-nil-target", names[i], ^NSString * {
          unsigned char buffer[400];
          unsigned char pattern[400];
          SEL const selector = sel_registerName(names[i]);
          NSInvocation *const invocation = inv_invocation_for([Target new], selector);
          NSUInteger const length = [invocation methodSignature].methodReturnLength;
          __unsafe_unretained id none = nil;

          memset(pattern, 0x55, sizeof(pattern));
          memset(buffer, 0xaa, sizeof(buffer));
          [invocation setReturnValue:pattern];
          [invocation invokeWithTarget:none];
          [invocation getReturnValue:buffer];
          return [NSString stringWithFormat:@"length=%lu bytes=%@", (unsigned long)length,
                                            inv_hex(buffer, length + 8)];
        });
    }
    for (size_t i = 0; i < sizeof(indirect) / sizeof(indirect[0]); i++)
        (void)i;
    inv_signal("return-nil-target", "giveVoid", ^{
      unsigned char pattern[8];
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveVoid));
      __unsafe_unretained id none = nil;

      memset(pattern, 0x55, sizeof(pattern));
      [invocation setReturnValue:pattern];
      [invocation invokeWithTarget:none];
    });
    inv_attempt("return", "giveString", ^NSString * {
      const char *text = NULL;
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveString));

      [invocation invoke];
      [invocation getReturnValue:&text];
      return @(text);
    });
    inv_attempt("return", "giveSelector", ^NSString * {
      SEL value = NULL;
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveSelector));

      [invocation invoke];
      [invocation getReturnValue:&value];
      return @(sel_getName(value));
    });
    inv_attempt("return", "giveClass", ^NSString * {
      __unsafe_unretained Class value = Nil;
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveClass));

      [invocation invoke];
      [invocation getReturnValue:&value];
      return @(class_getName(value));
    });
    inv_attempt("return", "giveObject", ^NSString * {
      __unsafe_unretained id value = nil;
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveObject));

      [invocation invoke];
      [invocation getReturnValue:&value];
      return [NSString stringWithFormat:@"%s:%@", inv_kind(value), value];
    });
    inv_attempt("return", "giveLiving", ^NSString * {
      __unsafe_unretained id value = nil;
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveLiving));

      [invocation invoke];
      [invocation getReturnValue:&value];
      return @(inv_kind(value));
    });
}

static void inv_arguments(void)
{
    inv_attempt("arguments", "small", ^NSString * {
      char a = -1;
      short b = -2;
      _Bool c = true;
      float d = 1.5F;
      unsigned char e = 200;
      NSInvocation *const invocation =
          inv_invocation_for([Target new], @selector(takeSmall:short:bool:float:uint:));

      [invocation setArgument:&a atIndex:2];
      [invocation setArgument:&b atIndex:3];
      [invocation setArgument:&c atIndex:4];
      [invocation setArgument:&d atIndex:5];
      [invocation setArgument:&e atIndex:6];
      [invocation invoke];
      return inv_object_result(invocation);
    });
    inv_attempt("arguments", "small-sent-directly", ^NSString * {
      return [[Target new] takeSmall:-1 short:-2 bool:true float:1.5F uint:200];
    });
    inv_attempt("arguments", "ten-longs", ^NSString * {
      NSInvocation *const invocation =
          inv_invocation_for([Target new], @selector(takeLongs:b:c:d:e:f:g:h:i:j:));
      long first = 0;
      long last = 0;

      for (long i = 0; i < 10; i++) {
          long const value = 10 + i;

          [invocation setArgument:&value atIndex:2 + i];
      }
      [invocation invoke];
      [invocation getArgument:&first atIndex:2];
      [invocation getArgument:&last atIndex:11];
      return [NSString
          stringWithFormat:@"%@ first=%ld last=%ld", inv_object_result(invocation), first, last];
    });
    inv_attempt("arguments", "ten-chars", ^NSString * {
      NSInvocation *const invocation =
          inv_invocation_for([Target new], @selector(takeChars:b:c:d:e:f:g:h:i:j:));
      char first = 0;
      char last = 0;
      char a = 'a';
      char b = 'b';
      char c = 'c';
      char d = 'd';
      char e = 'e';
      char f = 'f';
      char g = 'g';
      short h = 104;
      char i = 'i';
      int j = 106;

      [invocation setArgument:&a atIndex:2];
      [invocation setArgument:&b atIndex:3];
      [invocation setArgument:&c atIndex:4];
      [invocation setArgument:&d atIndex:5];
      [invocation setArgument:&e atIndex:6];
      [invocation setArgument:&f atIndex:7];
      [invocation setArgument:&g atIndex:8];
      [invocation setArgument:&h atIndex:9];
      [invocation setArgument:&i atIndex:10];
      [invocation setArgument:&j atIndex:11];
      [invocation invoke];
      [invocation getArgument:&first atIndex:2];
      [invocation getArgument:&last atIndex:11];
      return [NSString
          stringWithFormat:@"%@ first=%d last=%d", inv_object_result(invocation), first, last];
    });
    inv_attempt("arguments", "ten-doubles", ^NSString * {
      NSInvocation *const invocation =
          inv_invocation_for([Target new], @selector(takeDoubles:b:c:d:e:f:g:h:i:j:));
      double first = 0;
      double last = 0;
      double values[8];
      float i = 9.25F;
      double j = 10.25;

      for (long k = 0; k < 8; k++) {
          values[k] = 1.25 + k;
          [invocation setArgument:&values[k] atIndex:2 + k];
      }
      [invocation setArgument:&i atIndex:10];
      [invocation setArgument:&j atIndex:11];
      [invocation invoke];
      [invocation getArgument:&first atIndex:2];
      [invocation getArgument:&last atIndex:11];
      return [NSString
          stringWithFormat:@"%@ first=%g last=%g", inv_object_result(invocation), first, last];
    });
    inv_attempt("arguments", "structs", ^NSString * {
      TwoLongs a = {11, 12};
      FourFloats b = {1.5F, 2.5F, 3.5F, 4.5F};
      ThreeLongs c = {21, 22, 23};
      FourDoubles d = {5, 6, 7, 8};
      TwoLongs e = {31, 32};
      TwoLongs f = {41, 42};
      ThreeChars g = {{1, 2, 3}};
      LongDouble h = {51, 52.5};
      NSInvocation *const invocation =
          inv_invocation_for([Target new], @selector(takeStructs:b:c:d:e:f:g:h:));

      [invocation setArgument:&a atIndex:2];
      [invocation setArgument:&b atIndex:3];
      [invocation setArgument:&c atIndex:4];
      [invocation setArgument:&d atIndex:5];
      [invocation setArgument:&e atIndex:6];
      [invocation setArgument:&f atIndex:7];
      [invocation setArgument:&g atIndex:8];
      [invocation setArgument:&h atIndex:9];
      [invocation invoke];
      return inv_object_result(invocation);
    });
    inv_attempt("arguments", "union-bits-longdouble", ^NSString * {
      Either a = {.d = 2.5};
      Bits b = {5, 17};
      long double c = 3.5L;
      NSInvocation *const invocation =
          inv_invocation_for([Target new], @selector(takeEither:bits:longDouble:));

      [invocation setArgument:&a atIndex:2];
      [invocation setArgument:&b atIndex:3];
      [invocation setArgument:&c atIndex:4];
      [invocation invoke];
      return inv_object_result(invocation);
    });
    inv_attempt("arguments", "callee-changes-them", ^NSString * {
      long value = 1;
      ThreeLongs large = {1, 2, 3};
      NSInvocation *const invocation =
          inv_invocation_for([Target new], @selector(changeLong:large:c:d:e:f:g:));
      long first = 0;
      long last = 0;

      [invocation setArgument:&value atIndex:2];
      [invocation setArgument:&large atIndex:3];
      for (long i = 4; i < 9; i++)
          [invocation setArgument:&value atIndex:i];
      [invocation invoke];
      [invocation getArgument:&first atIndex:2];
      [invocation getArgument:&last atIndex:8];
      return [NSString stringWithFormat:@"first=%ld last=%ld result=%@", first, last,
                                        inv_object_result(invocation)];
    });
    inv_attempt("arguments", "class-method", ^NSString * {
      int value = 4;
      int result = 0;
      NSInvocation *const invocation = inv_invocation_for([Target class], @selector(classTakeInt:));

      [invocation setArgument:&value atIndex:2];
      [invocation invoke];
      [invocation getReturnValue:&result];
      return [NSString stringWithFormat:@"%d target=%s", result, inv_kind([invocation target])];
    });
    inv_attempt("arguments", "default-values", ^NSString * {
      long values[5] = {-1, -1, -1, -1, -1};
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:qqq"]];

      for (int i = 0; i < 5; i++)
          [invocation getArgument:&values[i] atIndex:i];
      return
          [NSString stringWithFormat:@"%ld,%ld,%ld,%ld,%ld target=%s selector=%d", values[0],
                                     values[1], values[2], values[3], values[4],
                                     inv_kind([invocation target]), [invocation selector] != NULL];
    });
    inv_attempt("arguments", "target-and-selector-by-index", ^NSString * {
      int value = 3;
      Target *const target = [Target new];
      NSInvocation *const invocation = inv_invocation_for(target, @selector(takeInt:));
      __unsafe_unretained id readTarget = nil;
      SEL readSelector = NULL;

      [invocation setArgument:&value atIndex:2];
      [invocation getArgument:&readTarget atIndex:0];
      [invocation getArgument:&readSelector atIndex:1];
      return [NSString stringWithFormat:@"target=%d selector=%d", readTarget == target,
                                        readSelector == @selector(takeInt:)];
    });
    {
        static const NSInteger indexes[] = {-3, -2, -1, 3, 4, 5};

        for (size_t i = 0; i < sizeof(indexes) / sizeof(indexes[0]); i++) {
            long const index = indexes[i];
            char name[16];

            snprintf(name, sizeof(name), "%ld", (long)index);
            inv_attempt("argument-index-set", name, ^NSString * {
              long value[4] = {1};
              NSInvocation *const invocation =
                  inv_invocation_for([Target new], @selector(takeInt:));

              [invocation setArgument:&value atIndex:(NSInteger)index];
              return @"done";
            });
            inv_attempt("argument-index-get", name, ^NSString * {
              long value[4] = {1};
              NSInvocation *const invocation =
                  inv_invocation_for([Target new], @selector(takeInt:));

              [invocation getArgument:&value atIndex:(NSInteger)index];
              return @"done";
            });
        }
    }
    inv_attempt("argument-NULL", "set", ^NSString * {
      void *volatile none = NULL;

      [inv_invocation_for([Target new], @selector(takeInt:)) setArgument:none atIndex:2];
      return @"done";
    });
    inv_attempt("argument-NULL", "get", ^NSString * {
      void *volatile none = NULL;

      [inv_invocation_for([Target new], @selector(takeInt:)) getArgument:none atIndex:2];
      return @"done";
    });
    inv_attempt("argument-NULL", "getReturnValue", ^NSString * {
      void *volatile none = NULL;

      [inv_invocation_for([Target new], @selector(giveInt)) getReturnValue:none];
      return @"done";
    });
    inv_attempt("argument-NULL", "setReturnValue", ^NSString * {
      void *volatile none = NULL;

      [inv_invocation_for([Target new], @selector(giveInt)) setReturnValue:none];
      return @"done";
    });
    inv_signal("void-return", "getArgument", ^{
      long value[4] = {1};
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveVoid));

      [invocation getArgument:&value atIndex:-1];
    });
    inv_signal("void-return", "getReturnValue", ^{
      unsigned char buffer[8];

      [inv_invocation_for([Target new], @selector(giveVoid)) getReturnValue:buffer];
    });
    inv_signal("void-return", "setReturnValue", ^{
      unsigned char buffer[8] = {0};

      [inv_invocation_for([Target new], @selector(giveVoid)) setReturnValue:buffer];
    });
}

static void inv_retaining(void)
{
    inv_attempt("retain", "flag", ^NSString * {
      NSInvocation *const invocation = inv_object_invocation("a");
      BOOL const before = [invocation argumentsRetained];

      [invocation retainArguments];
      BOOL const once = [invocation argumentsRetained];
      [invocation retainArguments];
      return [NSString stringWithFormat:@"before=%d after=%d twice=%d", before, once,
                                        [invocation argumentsRetained]];
    });
    inv_attempt("retain", "string-set-before", ^NSString * {
      char text[] = "first";
      char *kept = NULL;
      NSInvocation *const invocation = inv_object_invocation(text);

      [invocation retainArguments];
      [invocation getArgument:&kept atIndex:3];
      text[0] = 'X';
      return [NSString stringWithFormat:@"same=%d text=%s", kept == text, kept];
    });
    inv_attempt("retain", "string-set-after", ^NSString * {
      char text[] = "first";
      char *source = text;
      char *kept = NULL;
      NSInvocation *const invocation = inv_object_invocation("other");

      [invocation retainArguments];
      [invocation setArgument:&source atIndex:3];
      [invocation getArgument:&kept atIndex:3];
      text[0] = 'X';
      return [NSString stringWithFormat:@"same=%d text=%s", kept == text, kept];
    });
    inv_attempt("retain", "string-NULL", ^NSString * {
      char *kept = (char *)"set";
      NSInvocation *const invocation = inv_object_invocation(NULL);

      [invocation retainArguments];
      [invocation getArgument:&kept atIndex:3];
      return [NSString stringWithFormat:@"null=%d", kept == NULL];
    });
    static const char *const names[] = {"without", "before", "after"};
    for (int retained = 0; retained < 3; retained++) {
        inv_attempt("retain-block", names[retained], ^NSString * {
          int captured = retained;
          void *kept = NULL;
          NSInvocation *const invocation = inv_object_invocation("a");
          void *block = (__bridge void *)^{
            (void)captured;
          };

          if (retained == 2)
              [invocation retainArguments];
          [invocation setArgument:&block atIndex:4];
          if (retained == 1)
              [invocation retainArguments];
          [invocation getArgument:&kept atIndex:4];
          return
              [NSString stringWithFormat:@"given=%s kept=%s same=%d", inv_kind((__bridge id)block),
                                         inv_kind((__bridge id)kept), kept == block];
        });
        inv_attempt("retain-object", names[retained], ^NSString * {
          NSInvocation *invocation = inv_object_invocation("a");
          int during;
          int left;

          @autoreleasepool {
              Living *const object = [Living new];
              void *const pointer = (__bridge void *)object;

              if (retained == 2)
                  [invocation retainArguments];
              [invocation setArgument:(void *)&pointer atIndex:2];
              if (retained == 1)
                  [invocation retainArguments];
          }
          during = inv_alive;
          @autoreleasepool {
              invocation = nil;
          }
          left = inv_alive;
          return [NSString stringWithFormat:@"alive=%d after-release=%d", during, left];
        });
        inv_attempt("retain-target", names[retained], ^NSString * {
          NSInvocation *invocation;
          int during;

          @autoreleasepool {
              Living *const object = [Living new];

              invocation = [NSInvocation
                  invocationWithMethodSignature:[object
                                                    methodSignatureForSelector:@selector(hash)]];
              if (retained == 2)
                  [invocation retainArguments];
              [invocation setTarget:object];
              if (retained == 1)
                  [invocation retainArguments];
          }
          during = inv_alive;
          return [NSString stringWithFormat:@"alive=%d class=%s", during, inv_kind(invocation)];
        });
        inv_attempt("retain-result", names[retained], ^NSString * {
          NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveLiving));

          @autoreleasepool {
              if (retained == 1)
                  [invocation retainArguments];
              [invocation invoke];
              if (retained == 2)
                  [invocation retainArguments];
          }
          return [NSString stringWithFormat:@"alive=%d", inv_alive];
        });
    }
}

@protocol Missing
- (void)missingVoid;
- (int)missingInt:(int)value;
- (double)missingDouble:(double)value;
- (id)missingObject;
- (ThreeLongs)missingThreeLongs:(ThreeLongs)value;
- (FourFloats)missingFourFloats:(FourFloats)value;
- (TwoLongs)missingTwoLongs;
- (NSString *)missingMany:(long)a
                        b:(long)b
                        c:(long)c
                        d:(long)d
                        e:(long)e
                        f:(long)f
                        g:(double)g
                        h:(char)h;
@end

@interface Answers : NSObject <Missing>
@end
@implementation Answers
- (void)missingVoid
{
    inv_event(@"answers-void");
}
- (int)missingInt:(int)value
{
    return value * 2;
}
- (double)missingDouble:(double)value
{
    return value * 2;
}
- (id)missingObject
{
    return @"answer";
}
- (ThreeLongs)missingThreeLongs:(ThreeLongs)value
{
    return (ThreeLongs){value.a * 2, value.b * 2, value.c * 2};
}
- (FourFloats)missingFourFloats:(FourFloats)value
{
    return (FourFloats){value.a * 2, value.b * 2, value.c * 2, value.d * 2};
}
- (TwoLongs)missingTwoLongs
{
    return (TwoLongs){5, 6};
}
- (NSString *)missingMany:(long)a
                        b:(long)b
                        c:(long)c
                        d:(long)d
                        e:(long)e
                        f:(long)f
                        g:(double)g
                        h:(char)h
{
    return [NSString stringWithFormat:@"%ld,%ld,%ld,%ld,%ld,%ld,%g,%d", a, b, c, d, e, f, g, h];
}
@end

typedef enum {
    kDefault,
    kSuper,
    kAnswer,
    kIgnore,
    kSelfTarget,
    kKeep,
    kChange,
} Mode;

static Mode mode;
static NSInvocation *kept_invocation;

@interface Forwarder : NSObject
@end
@implementation Forwarder
+ (BOOL)resolveInstanceMethod:(SEL)selector
{
    if (strncmp(sel_getName(selector), "missing", 7) == 0)
        inv_event(@"resolveInstanceMethod:%s", sel_getName(selector));
    return [super resolveInstanceMethod:selector];
}
+ (BOOL)resolveClassMethod:(SEL)selector
{
    if (strncmp(sel_getName(selector), "missing", 7) == 0)
        inv_event(@"resolveClassMethod:%s", sel_getName(selector));
    return [super resolveClassMethod:selector];
}
- (BOOL)respondsToSelector:(SEL)selector
{
    inv_event(@"respondsToSelector:%s", sel_getName(selector));
    return [super respondsToSelector:selector];
}
- (id)forwardingTargetForSelector:(SEL)selector
{
    inv_event(@"forwardingTargetForSelector:%s", sel_getName(selector));
    return mode == kSelfTarget ? self : [super forwardingTargetForSelector:selector];
}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    inv_event(@"methodSignatureForSelector:%s", sel_getName(selector));
    if (mode == kDefault || mode == kSelfTarget)
        return [super methodSignatureForSelector:selector];
    return [Answers instanceMethodSignatureForSelector:selector];
}
- (void)forwardInvocation:(NSInvocation *)invocation
{
    inv_event(@"forwardInvocation:%s target-is-self=%d retained=%d count=%lu",
              sel_getName([invocation selector]), [invocation target] == self,
              [invocation argumentsRetained],
              (unsigned long)[[invocation methodSignature] numberOfArguments]);
    if (mode == kSuper)
        [super forwardInvocation:invocation];
    if (mode == kAnswer)
        [invocation invokeWithTarget:[Answers new]];
    if (mode == kChange) {
        int value = 123;
        [invocation setReturnValue:&value];
    }
    if (mode == kKeep) {
        [invocation retainArguments];
        kept_invocation = invocation;
    }
}
- (void)doesNotRecognizeSelector:(SEL)selector
{
    inv_event(@"doesNotRecognizeSelector:%s", sel_getName(selector));
    [super doesNotRecognizeSelector:selector];
}
@end

@interface Redirector : NSObject
@end
@implementation Redirector
- (id)forwardingTargetForSelector:(SEL)selector
{
    inv_event(@"target-for:%s", sel_getName(selector));
    return [Answers new];
}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    inv_event(@"signature-for:%s", sel_getName(selector));
    return [super methodSignatureForSelector:selector];
}
@end

@interface Adder : NSObject
@end
@implementation Adder
+ (BOOL)resolveInstanceMethod:(SEL)selector
{
    if (selector == @selector(missingInt:)) {
        inv_event(@"resolve");
        class_addMethod(self, selector, imp_implementationWithBlock(^(id receiver, int value) {
                          (void)receiver;
                          return value + 1000;
                        }),
                        "i@:i");
        return YES;
    }
    return [super resolveInstanceMethod:selector];
}
@end

@interface Swallower : NSObject
@end
@implementation Swallower
- (void)doesNotRecognizeSelector:(SEL)selector
{
    inv_event(@"swallowed:%s", sel_getName(selector));
}
@end

@interface WrongSignature : NSObject
@end
@implementation WrongSignature
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    (void)selector;
    return [NSMethodSignature signatureWithObjCTypes:"v@:"];
}
- (void)forwardInvocation:(NSInvocation *)invocation
{
    inv_event(@"count=%lu", (unsigned long)[[invocation methodSignature] numberOfArguments]);
}
@end

@interface Forwarded : Forwarder
@end
@implementation Forwarded
@end

static void inv_forward(const char *name, Mode chosen, void (^body)(id<Missing> receiver))
{
    inv_attempt("forward", name, ^NSString * {
      NSString *raised = @"none";

      mode = chosen;
      @try {
          body((id<Missing>)[Forwarder new]);
      }
      @catch (NSException *exception) {
          raised =
              [NSString stringWithFormat:@"%@ reason=%@", [exception name], [exception reason]];
      }
      mode = kDefault;
      return [NSString stringWithFormat:@"%@ raised=%@", inv_events_text(), raised];
    });
}

static void inv_invoking(void)
{
    inv_attempt("invoke", "twice", ^NSString * {
      Target *const target = [Target new];
      NSInvocation *const invocation = inv_invocation_for(target, @selector(giveVoid));

      [invocation invoke];
      [invocation invoke];
      return [NSString stringWithFormat:@"calls=%d", target.calls];
    });
    inv_attempt("invoke", "with-target-changes-target", ^NSString * {
      Target *const first = [Target new];
      Target *const second = [Target new];
      NSInvocation *const invocation = inv_invocation_for(first, @selector(giveVoid));

      [invocation invokeWithTarget:second];
      return [NSString stringWithFormat:@"first=%d second=%d target=%s", first.calls, second.calls,
                                        [invocation target] == second ? "second" : "first"];
    });
    inv_attempt("invoke", "target-raises", ^NSString * {
      Target *const target = [Target new];
      NSInvocation *const invocation = inv_invocation_for(target, @selector(raise));
      NSString *caught = nil;

      @try {
          [invocation invoke];
      }
      @catch (NSException *exception) {
          caught = [exception name];
      }
      [invocation setSelector:@selector(giveVoid)];
      [invocation invoke];
      return [NSString stringWithFormat:@"caught=%@ calls-after=%d", caught, target.calls];
    });
    inv_attempt("invoke", "no-target-no-selector", ^NSString * {
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:"]];

      [invocation invoke];
      return @"done";
    });
    inv_attempt("invoke", "selector-unknown-to-target", ^NSString * {
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveVoid));

      [invocation setSelector:sel_registerName("missing")];
      [invocation invoke];
      return @"done";
    });
    inv_attempt("invoke", "selector-of-other-type", ^NSString * {
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveInt));

      [invocation setSelector:@selector(giveDouble)];
      [invocation invoke];
      return [NSString stringWithFormat:@"length=%lu", (unsigned long)[[invocation methodSignature]
                                                           methodReturnLength]];
    });
    inv_attempt("invoke", "signature-one-argument", ^NSString * {
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@"]];

      [inv_held addObject:[Target new]];
      [invocation setTarget:[inv_held lastObject]];
      [invocation setSelector:@selector(giveVoid)];
      [invocation invoke];
      return @"done";
    });
    inv_attempt("invoke", "signature-no-argument", ^NSString * {
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v"]];

      [inv_held addObject:[Target new]];
      [invocation setTarget:[inv_held lastObject]];
      return @"done";
    });
    inv_attempt("invoke", "nil-signature", ^NSString * {
      id const nothing = nil;

      return
          [NSString stringWithFormat:@"%@", [NSInvocation invocationWithMethodSignature:nothing]];
    });
    inv_attempt("invoke", "alloc-init", ^NSString * {
      return [NSString stringWithFormat:@"%@", [[NSInvocation alloc] init]];
    });
    inv_attempt("invoke", "using-imp", ^NSString * {
      int value = 5;
      int result = 0;
      Target *const target = [Target new];
      NSInvocation *const invocation = inv_invocation_for(target, @selector(takeInt:));
      IMP const other = imp_implementationWithBlock(^(id receiver, int number) {
        return receiver == target ? number * 10 : -1;
      });

      [invocation setArgument:&value atIndex:2];
      [invocation invokeUsingIMP:other];
      [invocation getReturnValue:&result];
      return [NSString stringWithFormat:@"%d", result];
    });
    inv_signal("invoke", "using-NULL-imp", ^{
      IMP volatile none = NULL;

      [inv_invocation_for([Target new], @selector(giveVoid)) invokeUsingIMP:none];
    });
    inv_attempt("invoke", "using-imp-nil-target", ^NSString * {
      __block int calls = 0;
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(giveVoid));
      id const nothing = nil;

      [invocation setTarget:nothing];
      [invocation invokeUsingIMP:imp_implementationWithBlock(^(id receiver) {
                    calls += receiver == nil ? 1 : 100;
                  })];
      return [NSString stringWithFormat:@"calls=%d", calls];
    });
    inv_attempt("invoke", "equality-copy-description", ^NSString * {
      NSInvocation *const one = inv_invocation_for([Target new], @selector(giveInt));

      return [NSString stringWithFormat:@"class=%s copying=%d coding=%d %@", inv_kind(one),
                                        [one respondsToSelector:@selector(copyWithZone:)],
                                        [one respondsToSelector:@selector(encodeWithCoder:)],
                                        [one description]];
    });
    inv_attempt("invoke", "description-with-arguments", ^NSString * {
      int value = 5;
      NSInvocation *const invocation = inv_invocation_for([Target new], @selector(takeInt:));

      [invocation setArgument:&value atIndex:2];
      [invocation invoke];
      return [invocation debugDescription];
    });
    inv_attempt("invoke", "signature-identity", ^NSString * {
      NSMethodSignature *const signature = [NSMethodSignature signatureWithObjCTypes:"v@:"];

      return
          [NSString stringWithFormat:@"%d", [[NSInvocation invocationWithMethodSignature:signature]
                                                methodSignature] == signature];
    });
    inv_attempt("invoke", "block-signature", ^NSString * {
      int value = 4;
      int result = 0;
      int (^const block)(int) = ^(int number) {
        return number * 3;
      };
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"i@?i"]];

      [invocation setArgument:&value atIndex:1];
      [invocation invokeWithTarget:block];
      [invocation getReturnValue:&result];
      return [NSString stringWithFormat:@"%d", result];
    });
}

static void inv_forwarding(void)
{
    inv_forward("default", kDefault, ^(id<Missing> receiver) {
      [receiver missingVoid];
    });
    inv_forward("default-twice", kDefault, ^(id<Missing> receiver) {
      @try {
          [receiver missingVoid];
      }
      @catch (NSException *exception) {
          inv_event(@"caught");
      }
      /* A second, fresh selector: a repeated missing selector's leading resolve depends on the
         runtime's cache state after the first exception. */
      ((void (*)(id, SEL))objc_msgSend)(receiver, sel_registerName("missingOther"));
    });
    inv_forward("super-forwardInvocation", kSuper, ^(id<Missing> receiver) {
      [receiver missingVoid];
    });
    inv_forward("answered-void", kAnswer, ^(id<Missing> receiver) {
      [receiver missingVoid];
    });
    inv_forward("answered-twice", kAnswer, ^(id<Missing> receiver) {
      [receiver missingVoid];
      inv_event(@"again");
      [receiver missingVoid];
    });
    inv_forward("answered-int", kAnswer, ^(id<Missing> receiver) {
      inv_event(@"result=%d", [receiver missingInt:21]);
    });
    inv_forward("answered-double", kAnswer, ^(id<Missing> receiver) {
      inv_event(@"result=%g", [receiver missingDouble:1.25]);
    });
    inv_forward("answered-object", kAnswer, ^(id<Missing> receiver) {
      inv_event(@"result=%@", [receiver missingObject]);
    });
    inv_forward("answered-three-longs", kAnswer, ^(id<Missing> receiver) {
      ThreeLongs const result = [receiver missingThreeLongs:(ThreeLongs){1, 2, 3}];

      inv_event(@"result=%ld,%ld,%ld", result.a, result.b, result.c);
    });
    inv_forward("answered-two-longs", kAnswer, ^(id<Missing> receiver) {
      TwoLongs const result = [receiver missingTwoLongs];

      inv_event(@"result=%ld,%ld", result.a, result.b);
    });
    inv_forward("answered-four-floats", kAnswer, ^(id<Missing> receiver) {
      FourFloats const result = [receiver missingFourFloats:(FourFloats){1, 2, 3, 4}];

      inv_event(@"result=%g,%g,%g,%g", (double)result.a, (double)result.b, (double)result.c,
                (double)result.d);
    });
    inv_forward("answered-many", kAnswer, ^(id<Missing> receiver) {
      inv_event(@"result=%@", [receiver missingMany:1 b:2 c:3 d:4 e:5 f:6 g:7.5 h:-8]);
    });
    inv_forward("ignored-int", kIgnore, ^(id<Missing> receiver) {
      inv_event(@"result=%d", [receiver missingInt:21]);
    });
    inv_forward("ignored-double", kIgnore, ^(id<Missing> receiver) {
      inv_event(@"result=%g", [receiver missingDouble:1.25]);
    });
    inv_forward("ignored-object", kIgnore, ^(id<Missing> receiver) {
      inv_event(@"result=%s", inv_kind([receiver missingObject]));
    });
    inv_forward("ignored-three-longs", kIgnore, ^(id<Missing> receiver) {
      volatile ThreeLongs result = [receiver missingThreeLongs:(ThreeLongs){1, 2, 3}];
      (void)result;
      inv_event(@"returned");
    });
    inv_forward("set-return", kChange, ^(id<Missing> receiver) {
      inv_event(@"result=%d", [receiver missingInt:21]);
    });
    inv_forward("target-is-self", kSelfTarget, ^(id<Missing> receiver) {
      [receiver missingVoid];
    });
    inv_forward("kept", kKeep, ^(id<Missing> receiver) {
      int value = 0;
      int result = 0;

      inv_event(@"result=%d", [receiver missingInt:21]);
      [kept_invocation getArgument:&value atIndex:2];
      [kept_invocation invokeWithTarget:[Answers new]];
      [kept_invocation getReturnValue:&result];
      inv_event(@"argument=%d later=%d", value, result);
    });
    inv_attempt("forward", "class-method", ^NSString * {
      NSString *raised = @"none";

      @try {
          ((void (*)(id, SEL))objc_msgSend)([Forwarder class], @selector(missingVoid));
      }
      @catch (NSException *exception) {
          raised = [exception reason];
      }
      return [NSString stringWithFormat:@"%@ raised=%@", inv_events_text(), raised];
    });
    inv_attempt("forward", "subclass-names", ^NSString * {
      NSString *raised = @"none";

      @try {
          [(id<Missing>)[Forwarded new] missingInt:1];
      }
      @catch (NSException *exception) {
          raised = [exception reason];
      }
      return [NSString stringWithFormat:@"%@ raised=%@", inv_events_text(), raised];
    });
    inv_attempt("forward", "redirect", ^NSString * {
      int const result = [(id<Missing>)[Redirector new] missingInt:4];
      ThreeLongs const three =
          [(id<Missing>)[Redirector new] missingThreeLongs:(ThreeLongs){1, 2, 3}];

      return [NSString stringWithFormat:@"%@ result=%d,%ld", inv_events_text(), result, three.c];
    });
    inv_attempt("forward", "redirect-signature", ^NSString * {
      NSMethodSignature *const signature =
          [[Redirector new] methodSignatureForSelector:@selector(missingInt:)];

      return [NSString
          stringWithFormat:@"%@ signature=%s responds=%d", inv_events_text(), inv_kind(signature),
                           [[Redirector new] respondsToSelector:@selector(missingInt:)]];
    });
    inv_attempt("forward", "resolve-adds", ^NSString * {
      int const first = [(id<Missing>)[Adder new] missingInt:4];
      int const second = [(id<Missing>)[Adder new] missingInt:5];

      return [NSString stringWithFormat:@"%@ result=%d,%d", inv_events_text(), first, second];
    });
    inv_attempt("forward", "resolve-in-respondsToSelector", ^NSString * {
      BOOL const responds = [[Adder new] respondsToSelector:@selector(missingInt:)];

      return [NSString stringWithFormat:@"responds=%d %@", responds, inv_events_text()];
    });
    inv_attempt("forward", "resolve-in-methodSignature", ^NSString * {
      return [NSString stringWithFormat:@"signature=%s %@",
                                        inv_kind([[Adder new]
                                            methodSignatureForSelector:@selector(missingInt:)]),
                                        inv_events_text()];
    });
    inv_signal("forward", "doesNotRecognize-returns", ^{
      [(id<Missing>)[Swallower new] missingVoid];
    });
    inv_attempt("forward", "wrong-signature", ^NSString * {
      [(id<Missing>)[WrongSignature new] missingInt:3];
      return inv_events_text();
    });
    inv_attempt("forward", "nil-receiver", ^NSString * {
      id const nothing = nil;

      return [NSString stringWithFormat:@"%d", [(id<Missing>)nothing missingInt:3]];
    });
    inv_attempt("forward", "direct-forwardInvocation", ^NSString * {
      [[Target new] forwardInvocation:inv_invocation_for([Target new], @selector(giveInt))];
      return @"done";
    });
    inv_attempt("forward", "direct-doesNotRecognize", ^NSString * {
      [[Target new] doesNotRecognizeSelector:@selector(giveInt)];
      return @"done";
    });
    inv_attempt("forward", "direct-doesNotRecognize-class", ^NSString * {
      [Target doesNotRecognizeSelector:@selector(giveInt)];
      return @"done";
    });
    inv_attempt("forward", "direct-doesNotRecognize-NULL", ^NSString * {
      SEL volatile none = NULL;

      [[Target new] doesNotRecognizeSelector:none];
      return @"done";
    });
}

#ifdef OURS
/* Deliberate differences from macOS: print a line only when our behaviour is wrong. */
static void inv_ours_checks(void)
{
    /* macOS crashes with a signal on a nil selector; ours raises NSInvalidArgumentException
       naming the null selector (the same message as doesNotRecognizeSelector:NULL). */
    NSInvocation *const invocation = [NSInvocation
        invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:"]];
    NSString *name = nil;

    [inv_held addObject:[Target new]];
    [invocation setTarget:[inv_held lastObject]];
    @try {
        [invocation invoke];
    }
    @catch (NSException *exception) {
        name = [exception name];
    }
    if (![name isEqualToString:NSInvalidArgumentException])
        printf("ours-nil-selector: raised %s\n", [name UTF8String]);
}
#endif

/* ---- NSProxy and NSProtocolChecker: probe foundation/proxy and the follow-up probes ---- */

typedef struct {
    long a, b, c;
} PxThreeLongs;

@protocol PxBase
- (int)baseInt;
@end

@protocol PxWork <PxBase>
- (int)addOne:(int)value;
- (id)giveSelf;
- (id)giveOther;
- (void)doNothing;
- (PxThreeLongs)giveThreeLongs;
- (void)raise;
+ (int)classWork;
@optional
- (int)optionalPresent;
- (int)optionalAbsent;
@end

static NSMutableArray *px_events;
static int px_alive;
static id const px_nothing = nil;

@interface PxWorker : NSObject <PxWork>
- (int)outside;
@end
@implementation PxWorker
- (instancetype)init
{
    self = [super init];
    px_alive++;
    return self;
}
- (void)dealloc
{
    px_alive--;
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
    [px_events addObject:@"nothing-done"];
}
- (PxThreeLongs)giveThreeLongs
{
    PxThreeLongs value = {1, 2, 3};
    return value;
}
- (void)raise
{
    [NSException raise:@"Planned" format:@"by the worker"];
}
+ (int)classWork
{
    return 1;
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

static void px_note(NSString *text)
{
    [px_events addObject:text];
}

static NSString *px_events_taken(void)
{
    NSString *const text =
        [px_events count] != 0 ? [px_events componentsJoinedByString:@" "] : @"none";
    [px_events removeAllObjects];
    return text;
}

/* The signature of a PxWorker method, built through the NSMethodSignature under test, so our
   NSInvocation is paired with our NSMethodSignature in the OURS build. */
static NSMethodSignature *px_signature(Class cls, SEL selector)
{
    Method const method = selector != NULL ? class_getInstanceMethod(cls, selector) : NULL;

    return method != NULL
               ? [NSMethodSignature signatureWithObjCTypes:method_getTypeEncoding(method)]
               : nil;
}

static NSString *px_shown(id object)
{
    return [NSString stringWithFormat:@"%s:%@", inv_kind(object), object];
}

static NSString *px_yes_no(BOOL value)
{
    return value ? @"yes" : @"no";
}

@interface PxRelay : NSProxy
@property(strong) id inner;
+ (instancetype)relayTo:(id)inner;
@end
@implementation PxRelay
+ (instancetype)relayTo:(id)inner
{
    PxRelay *const relay = [self alloc];

    relay.inner = inner;
    return relay;
}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    [px_events addObject:[NSString stringWithFormat:@"signature:%s", sel_getName(selector)]];
    return px_signature([PxWorker class], selector);
}
- (void)forwardInvocation:(NSInvocation *)invocation
{
    [px_events
        addObject:[NSString stringWithFormat:@"forward:%s", sel_getName([invocation selector])]];
    [invocation invokeWithTarget:self.inner];
}
@end

@interface PxBare : NSProxy
@end
@implementation PxBare
@end

@interface PxHalfBare : NSProxy
@end
@implementation PxHalfBare
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    (void)selector;
    return [NSMethodSignature signatureWithObjCTypes:"v@:"];
}
@end

@interface PxNoSignature : NSProxy
@end
@implementation PxNoSignature
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    (void)selector;
    return nil;
}
@end

@interface PxSubChecker : NSProtocolChecker
@end
@implementation PxSubChecker
@end

@interface PxRedirect : NSProxy
@end
@implementation PxRedirect
- (id)forwardingTargetForSelector:(SEL)selector
{
    [px_events addObject:[NSString stringWithFormat:@"target:%s", sel_getName(selector)]];
    return [PxWorker new];
}
@end

static void px_relay(const char *name, NSString * (^body)(id relay))
{
    inv_attempt("proxy-relay", name, ^NSString * {
      id const proxy = [PxRelay relayTo:[PxWorker new]];
      NSString *result;
      [px_events removeAllObjects];
      result = body(proxy);
      return [NSString stringWithFormat:@"result=%@ events=%@", result, px_events_taken()];
    });
}

static void px_bare(const char *name, NSString * (^body)(void))
{
    inv_attempt("proxy-bare", name, body);
}

static void px_class(const char *name, NSString * (^body)(void))
{
    inv_attempt("proxy-class", name, body);
}

static void px_checker(const char *name, NSString * (^body)(id checker, PxWorker *worker))
{
    inv_attempt("proxy-checker", name, ^NSString * {
      PxWorker *const worker = [PxWorker new];
      return body([NSProtocolChecker protocolCheckerWithTarget:worker protocol:@protocol(PxWork)],
                  worker);
    });
}

/* macOS aborts by signal on the checker's isKindOfClass: and isMemberOfClass: (its log names
   __NSMessageBuilder); ours raises the protocol's exception. Both report value=crash. */
#ifdef OURS
static void px_checker_crash(const char *name, NSString * (^body)(id __unsafe_unretained checker))
{
    @autoreleasepool {
        PxWorker *const worker = [PxWorker new];
        id const proxy = [NSProtocolChecker protocolCheckerWithTarget:worker
                                                             protocol:@protocol(PxWork)];
        NSString *const expected = [NSString
            stringWithFormat:
                @"*** NSProtocolChecker: target protocol does not recognize selector: %s:", name];

        @try {
            (void)body(proxy);
            inv_emit([NSString stringWithFormat:@"proxy-checker case=%s value=no-exception", name]);
        }
        @catch (NSException *exception) {
            if ([[exception name] isEqualToString:NSInvalidArgumentException] &&
                [[exception reason] isEqualToString:expected])
                inv_emit([NSString stringWithFormat:@"proxy-checker case=%s value=crash", name]);
            else
                inv_emit([NSString stringWithFormat:@"proxy-checker case=%s ours=%@ reason=%@",
                                                    name, [exception name], [exception reason]]);
        }
    }
}
#else
static void px_checker_crash(const char *name, NSString * (^body)(id __unsafe_unretained checker))
{
    int status = 0;
    pid_t pid;

    fflush(NULL);
    pid = fork();
    if (pid == 0) {
        int const devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, 2);
            close(devnull);
        }
        @autoreleasepool {
            PxWorker *const worker = [PxWorker new];
            id const proxy = [NSProtocolChecker protocolCheckerWithTarget:worker
                                                                 protocol:@protocol(PxWork)];
            (void)body(proxy);
            inv_emit([NSString stringWithFormat:@"proxy-checker case=%s value=returned", name]);
        }
        fflush(NULL);
        _exit(0);
    }
    waitpid(pid, &status, 0);
    if (WIFSIGNALED(status))
        inv_emit([NSString stringWithFormat:@"proxy-checker case=%s value=crash", name]);
    else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        inv_emit([NSString
            stringWithFormat:@"proxy-checker case=%s value=exit=%d", name, WEXITSTATUS(status)]);
}
#endif

static void inv_proxy_relay(void)
{
    px_relay("addOne", ^(id proxy) {
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    px_relay("three-longs", ^(id proxy) {
      return [NSString stringWithFormat:@"%ld", [proxy giveThreeLongs].c];
    });
    px_relay("giveSelf", ^(id proxy) {
      return px_yes_no([proxy giveSelf] == proxy);
    });
    px_relay("raise", ^(id proxy) {
      @try {
          [proxy raise];
      }
      @catch (NSException *exception) {
          return [exception name];
      }
      return @"no";
    });
    px_relay("class", ^(id proxy) {
      return NSStringFromClass([proxy class]);
    });
    px_relay("superclass", ^(id proxy) {
      return NSStringFromClass([proxy superclass]);
    });
    px_relay("self", ^(id proxy) {
      return px_yes_no([proxy self] == proxy);
    });
    px_relay("isProxy", ^(id proxy) {
      return px_yes_no([proxy isProxy]);
    });
    px_relay("hash", ^(id proxy) {
      return px_yes_no([proxy hash] == (NSUInteger)(__bridge void *)proxy);
    });
    px_relay("isEqual-self", ^(id proxy) {
      return px_yes_no([proxy isEqual:proxy]);
    });
    px_relay("isEqual-inner", ^(id proxy) {
      return px_yes_no([proxy isEqual:[(PxRelay *)proxy inner]]);
    });
    px_relay("isKindOfClass", ^(id proxy) {
      return
          [NSString stringWithFormat:@"worker=%d proxy=%d", [proxy isKindOfClass:[PxWorker class]],
                                     [proxy isKindOfClass:[NSProxy class]]];
    });
    px_relay("isMemberOfClass", ^(id proxy) {
      return [NSString stringWithFormat:@"worker=%d relay=%d",
                                        [proxy isMemberOfClass:[PxWorker class]],
                                        [proxy isMemberOfClass:[PxRelay class]]];
    });
    px_relay("conformsToProtocol", ^(id proxy) {
      return [NSString stringWithFormat:@"work=%d nsobject=%d",
                                        [proxy conformsToProtocol:@protocol(PxWork)],
                                        [proxy conformsToProtocol:@protocol(NSObject)]];
    });
    px_relay("respondsToSelector", ^(id proxy) {
      return [NSString stringWithFormat:@"addOne=%d hash=%d missing=%d",
                                        [proxy respondsToSelector:@selector(addOne:)],
                                        [proxy respondsToSelector:@selector(hash)],
                                        [proxy respondsToSelector:NSSelectorFromString(@"zz")]];
    });
    px_relay("performSelector", ^(id proxy) {
      return [((id(*)(id, SEL, SEL))objc_msgSend)(proxy, @selector(performSelector:),
                                                  @selector(giveOther)) description];
    });
    px_relay("performSelector-own", ^(id proxy) {
      return px_yes_no(((id(*)(id, SEL, SEL))objc_msgSend)(proxy, @selector(performSelector:),
                                                           @selector(self)) == proxy);
    });
    px_relay("performSelector-one", ^(id proxy) {
      return px_yes_no(((BOOL(*)(id, SEL, SEL, id))objc_msgSend)(
          proxy, @selector(performSelector:withObject:), @selector(isEqual:), proxy));
    });
    px_relay("description", ^(id proxy) {
      return [proxy description];
    });
    px_relay("debugDescription", ^(id proxy) {
      return [proxy debugDescription];
    });
    px_relay("format", ^(id proxy) {
      return [NSString stringWithFormat:@"%@", proxy];
    });
    px_relay("valueForKey", ^(id proxy) {
      return [[proxy valueForKey:@"outside"] description];
    });
    px_relay("copy", ^(id proxy) {
      return px_shown([proxy copy]);
    });
    px_relay("missing", ^(id proxy) {
      ((void (*)(id, SEL))objc_msgSend)(proxy, NSSelectorFromString(@"zz"));
      return @"done";
    });
    px_relay("init", ^(id proxy) {
      return px_yes_no(((id(*)(id, SEL))objc_msgSend)(proxy, @selector(init)) == proxy);
    });
    px_relay("in-array", ^(id proxy) {
      NSArray *const array = @[ proxy ];
      return [NSString stringWithFormat:@"index=%d", [array indexOfObject:proxy] == 0];
    });
    px_relay("in-set", ^(id proxy) {
      NSSet *const set = [NSSet setWithObject:proxy];
      return px_yes_no([set containsObject:proxy]);
    });
    px_relay("weak", ^(id proxy) {
      __weak id weak = proxy;
      BOOL const formed = weak != nil;
      __weak id cleared;
      @autoreleasepool {
          id const other = [PxRelay relayTo:@"x"];
          cleared = other;
      }
      return [NSString stringWithFormat:@"formed=%d cleared=%d", formed, cleared == nil];
    });
    px_relay("isKindOfClass-function", ^(id proxy) {
      return [NSString stringWithFormat:@"class=%s", object_getClassName(proxy)];
    });
}

static void inv_proxy_bare(void)
{
    px_bare("unknown-message", ^NSString * {
      return [NSString stringWithFormat:@"%d", [(id)[PxBare alloc] addOne:1]];
    });
    px_bare("init", ^NSString * {
      return px_shown(((id(*)(id, SEL))objc_msgSend)([PxBare alloc], @selector(init)));
    });
    px_bare("signature-only", ^NSString * {
      [(id)[PxHalfBare alloc] doNothing];
      return @"done";
    });
    px_bare("nil-signature", ^NSString * {
      [(id)[PxNoSignature alloc] doNothing];
      return @"done";
    });
    px_bare("respondsToSelector", ^NSString * {
      return px_yes_no([[PxBare alloc] respondsToSelector:@selector(hash)]);
    });
    px_bare("isKindOfClass", ^NSString * {
      return px_yes_no([[PxBare alloc] isKindOfClass:[NSProxy class]]);
    });
    px_bare("isMemberOfClass", ^NSString * {
      return px_yes_no([[PxBare alloc] isMemberOfClass:[PxBare class]]);
    });
    px_bare("conformsToProtocol", ^NSString * {
      return px_yes_no([[PxBare alloc] conformsToProtocol:@protocol(NSObject)]);
    });
    px_bare("methodSignature", ^NSString * {
      return px_shown([[PxBare alloc] methodSignatureForSelector:@selector(hash)]);
    });
    px_bare("methodSignature-missing", ^NSString * {
      return px_shown([[PxBare alloc] methodSignatureForSelector:@selector(giveOther)]);
    });
    px_bare("forwardInvocation", ^NSString * {
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:"]];
      [invocation setSelector:@selector(doNothing)];
      [[PxBare alloc] forwardInvocation:invocation];
      return @"done";
    });
    px_bare("forwardInvocation-nil", ^NSString * {
      [[PxBare alloc] forwardInvocation:px_nothing];
      return @"done";
    });
    px_bare("description", ^NSString * {
      return [[PxBare alloc] description];
    });
    px_bare("debugDescription", ^NSString * {
      return [[PxBare alloc] debugDescription];
    });
    px_bare("nsproxy-itself", ^NSString * {
      return [NSString stringWithFormat:@"%@", [[NSProxy alloc] description]];
    });
    px_bare("redirect", ^NSString * {
      id const proxy = [PxRedirect alloc];
      int const result = [proxy addOne:4];
      return [NSString stringWithFormat:@"%d %@", result, px_events_taken()];
    });
    px_bare("redirect-kind", ^NSString * {
      id const proxy = [PxRedirect alloc];
      BOOL const is_kind = [proxy isKindOfClass:[PxWorker class]];
      return [NSString stringWithFormat:@"%d %@", is_kind, px_events_taken()];
    });
    px_bare("bare-isProxy", ^NSString * {
      return px_yes_no([[PxBare alloc] isProxy]);
    });
    px_bare("bare-zone", ^NSString * {
      id const bare = [PxBare alloc];
      return px_yes_no(((void *(*)(id, SEL))objc_msgSend)(bare, sel_registerName("zone")) != NULL);
    });
    px_bare("bare-retain", ^NSString * {
      id const bare = [PxBare alloc];
      return px_yes_no(((id(*)(id, SEL))objc_msgSend)(bare, NSSelectorFromString(@"retain")) ==
                       bare);
    });
    px_bare("bare-retainCount", ^NSString * {
      id const bare = [PxBare alloc];
      return
          [NSString stringWithFormat:@"%lu", (unsigned long)((NSUInteger(*)(id, SEL))objc_msgSend)(
                                                 bare, sel_registerName("retainCount"))];
    });
    px_bare("bare-allowsWeakReference", ^NSString * {
      id const bare = [PxBare alloc];
      return px_yes_no(
          ((BOOL(*)(id, SEL))objc_msgSend)(bare, sel_registerName("allowsWeakReference")));
    });
    px_bare("bare-retainWeakReference", ^NSString * {
      id const bare = [PxBare alloc];
      return px_yes_no(
          ((BOOL(*)(id, SEL))objc_msgSend)(bare, sel_registerName("retainWeakReference")));
    });
    px_bare("bare-performSelector-self", ^NSString * {
      id const bare = [PxBare alloc];
      return px_yes_no(((id(*)(id, SEL, SEL))objc_msgSend)(bare, @selector(performSelector:),
                                                           @selector(self)) == bare);
    });
    px_bare("bare-performSelector-description", ^NSString * {
      id const bare = [PxBare alloc];
      return [((id(*)(id, SEL, SEL))objc_msgSend)(bare, @selector(performSelector:),
                                                  @selector(description)) description];
    });
    px_bare("bare-performSelector-one", ^NSString * {
      id const bare = [PxBare alloc];
      return px_yes_no(((BOOL(*)(id, SEL, SEL, id))objc_msgSend)(
          bare, @selector(performSelector:withObject:), @selector(isEqual:), bare));
    });
    px_bare("bare-performSelector-two", ^NSString * {
      id const bare = [PxBare alloc];
      return px_yes_no(((BOOL(*)(id, SEL, SEL, id, id))objc_msgSend)(
          bare, @selector(performSelector:withObject:withObject:), @selector(isEqual:), bare,
          bare));
    });
    px_bare("bare-performSelector-NULL", ^NSString * {
      ((id(*)(id, SEL, SEL))objc_msgSend)([PxBare alloc], @selector(performSelector:), (SEL)NULL);
      return @"done";
    });
    px_bare("bare-performSelector-withObject-NULL", ^NSString * {
      ((id(*)(id, SEL, SEL, id))objc_msgSend)(
          [PxBare alloc], @selector(performSelector:withObject:), (SEL)NULL, px_nothing);
      return @"done";
    });
    px_bare("bare-methodForSelector", ^NSString * {
      id const bare = [PxBare alloc];
      return px_yes_no(((IMP(*)(id, SEL, SEL))objc_msgSend)(bare, @selector(methodForSelector:),
                                                            @selector(hash)) != NULL);
    });
}

static void inv_proxy_class(void)
{
    px_class("description", ^NSString * {
      return [((id(*)(id, SEL))objc_msgSend)([NSProxy class], @selector(description)) description];
    });
    px_class("respondsToSelector", ^NSString * {
      return [NSString stringWithFormat:@"alloc=%d hash=%d init=%d new=%d",
                                        [NSProxy respondsToSelector:@selector(alloc)],
                                        [NSProxy respondsToSelector:@selector(hash)],
                                        [NSProxy respondsToSelector:@selector(init)],
                                        [NSProxy respondsToSelector:@selector(new)]];
    });
    px_class("class-superclass", ^NSString * {
      return [NSString stringWithFormat:@"%@ superclass=%s", NSStringFromClass([PxBare class]),
                                        inv_kind(((id(*)(id, SEL))objc_msgSend)(
                                            [NSProxy class], @selector(superclass)))];
    });
    px_class("hash-isEqual", ^NSString * {
      id const class = [NSProxy class];
      return [NSString stringWithFormat:@"hash-is-address=%d equal=%d",
                                        [class hash] == (NSUInteger)(__bridge void *)class,
                                        [class isEqual:class]];
    });
    px_class("isKindOfClass", ^NSString * {
      id const class = [NSProxy class];
      return [NSString stringWithFormat:@"%d", [class isKindOfClass:[NSProxy class]]];
    });
    px_class("conformsToProtocol", ^NSString * {
      id const class = [NSProxy class];
      return [NSString stringWithFormat:@"%d", [class conformsToProtocol:@protocol(NSObject)]];
    });
    px_class("instancesRespond", ^NSString * {
      return px_yes_no(((BOOL(*)(id, SEL, SEL))objc_msgSend)(
          [NSProxy class], @selector(instancesRespondToSelector:), @selector(hash)));
    });
    px_class("instanceMethodSignature", ^NSString * {
      return px_shown(((id(*)(id, SEL, SEL))objc_msgSend)(
          [NSProxy class], @selector(instanceMethodSignatureForSelector:), @selector(hash)));
    });
    px_class("new", ^NSString * {
      return px_shown(((id(*)(id, SEL))objc_msgSend)([PxBare class], @selector(new)));
    });
    px_class("missing", ^NSString * {
      return px_shown(((id(*)(id, SEL))objc_msgSend)([PxBare class], NSSelectorFromString(@"zz")));
    });
    px_class("isProxy", ^NSString * {
      id const class = [NSProxy class];
      return px_yes_no(((BOOL(*)(id, SEL))objc_msgSend)(class, @selector(isProxy)));
    });
    px_class("self-class", ^NSString * {
      id const class = [NSProxy class];
      id const self = ((id(*)(id, SEL))objc_msgSend)(class, @selector(self));
      id const klass = ((id(*)(id, SEL))objc_msgSend)(class, @selector(class));
      return [NSString stringWithFormat:@"self=%d class=%d", self == class, klass == class];
    });
    px_class("memory", ^NSString * {
      id const class = [NSProxy class];
      id const copy = ((id(*)(id, SEL))objc_msgSend)(class, @selector(copy));
      id const mutable = ((id(*)(id, SEL))objc_msgSend)(class, @selector(mutableCopy));
      id const retained = ((id(*)(id, SEL))objc_msgSend)(class, NSSelectorFromString(@"retain"));
      id const autorel =
          ((id(*)(id, SEL))objc_msgSend)(class, NSSelectorFromString(@"autorelease"));
      void *const zone = ((void *(*)(id, SEL))objc_msgSend)(class, @selector(zone));
      return [NSString stringWithFormat:@"copy=%d mutable=%d retain=%d autorelease=%d zone=%d",
                                        copy == class, mutable == class, retained == class,
                                        autorel == class, zone != NULL];
    });
    px_class("retainCount", ^NSString * {
      return
          [NSString stringWithFormat:@"%lu", (unsigned long)((NSUInteger(*)(id, SEL))objc_msgSend)(
                                                 [NSProxy class], sel_registerName("retainCount"))];
    });
    px_class("isKindOfClass-both", ^NSString * {
      id const class = [NSProxy class];
      return
          [NSString stringWithFormat:@"proxy=%d nsobject=%d", [class isKindOfClass:[NSProxy class]],
                                     [class isKindOfClass:[NSObject class]]];
    });
    px_class("isMemberOfClass", ^NSString * {
      id const class = [NSProxy class];
      return [NSString stringWithFormat:@"%d", [class isMemberOfClass:[NSProxy class]]];
    });
    px_class("isSubclassOfClass", ^NSString * {
      Class const cls = [PxBare class];
      return [NSString stringWithFormat:@"proxy=%d nsobject=%d",
                                        ((BOOL(*)(id, SEL, Class))objc_msgSend)(
                                            cls, @selector(isSubclassOfClass:), [NSProxy class]),
                                        ((BOOL(*)(id, SEL, Class))objc_msgSend)(
                                            cls, @selector(isSubclassOfClass:), [NSObject class])];
    });
    px_class("conforms-coding", ^NSString * {
      id const class = [NSProxy class];
      return [NSString stringWithFormat:@"%d", [class conformsToProtocol:@protocol(NSCoding)]];
    });
    px_class("responds-extra", ^NSString * {
      id const class = [PxBare class];
      return [NSString
          stringWithFormat:@"finalize=%d resolveInstance=%d resolveClass=%d debug=%d desc=%d",
                           [class respondsToSelector:@selector(finalize)],
                           [class respondsToSelector:@selector(resolveInstanceMethod:)],
                           [class respondsToSelector:@selector(resolveClassMethod:)],
                           [class respondsToSelector:@selector(debugDescription)],
                           [class respondsToSelector:@selector(description)]];
    });
    px_class("instanceMethodForSelector", ^NSString * {
      id const class = [PxBare class];
      IMP const imp = ((IMP(*)(id, SEL, SEL))objc_msgSend)(
          class, @selector(instanceMethodForSelector:), @selector(hash));
      return px_yes_no(imp != NULL);
    });
    px_class("methodForSelector", ^NSString * {
      id const class = [PxBare class];
      IMP const imp = ((IMP(*)(id, SEL, SEL))objc_msgSend)(class, @selector(methodForSelector:),
                                                           @selector(instanceMethodForSelector:));
      return px_yes_no(imp != NULL);
    });
    px_class("doesNotRecognize", ^NSString * {
      ((void (*)(id, SEL, SEL))objc_msgSend)([NSProxy class], @selector(doesNotRecognizeSelector:),
                                             NSSelectorFromString(@"zz"));
      return @"done";
    });
    px_class("methodSignature", ^NSString * {
      return px_shown(((id(*)(id, SEL, SEL))objc_msgSend)(
          [NSProxy class], @selector(methodSignatureForSelector:), @selector(new)));
    });
    px_class("performSelector-alloc", ^NSString * {
      __unsafe_unretained id const created = ((id(*)(id, SEL, SEL))objc_msgSend)(
          [NSProxy class], @selector(performSelector:), @selector(alloc));
      return px_shown(created);
    });
    px_class("performSelector-init", ^NSString * {
      ((id(*)(id, SEL, SEL))objc_msgSend)([NSProxy class], @selector(performSelector:),
                                          @selector(init));
      return @"done";
    });
    px_class("performSelector-description", ^NSString * {
      return [((id(*)(id, SEL, SEL))objc_msgSend)([NSProxy class], @selector(performSelector:),
                                                  @selector(description)) description];
    });
    px_class("performSelector-one", ^NSString * {
      return px_yes_no(((BOOL(*)(id, SEL, SEL, id))objc_msgSend)(
          [NSProxy class], @selector(performSelector:withObject:), @selector(isEqual:),
          [NSProxy class]));
    });
    px_class("performSelector-two", ^NSString * {
      return px_yes_no(((BOOL(*)(id, SEL, SEL, id, id))objc_msgSend)(
          [NSProxy class], @selector(performSelector:withObject:withObject:), @selector(isEqual:),
          [NSProxy class], [NSProxy class]));
    });
    px_class("performSelector-new", ^NSString * {
      ((id(*)(id, SEL, SEL))objc_msgSend)([NSProxy class], @selector(performSelector:),
                                          @selector(new));
      return @"done";
    });
    px_class("init", ^NSString * {
      ((id(*)(id, SEL))objc_msgSend)([NSProxy class], @selector(init));
      return @"done";
    });
    px_class("dealloc", ^NSString * {
      ((void (*)(id, SEL))objc_msgSend)([NSProxy class], NSSelectorFromString(@"dealloc"));
      return @"done";
    });
    px_class("finalize", ^NSString * {
      ((void (*)(id, SEL))objc_msgSend)([NSProxy class], @selector(finalize));
      return @"done";
    });
    px_class("instancesRespond-extra", ^NSString * {
      id const class = [NSProxy class];
      return [NSString
          stringWithFormat:@"alloc=%d init=%d new=%d hash=%d",
                           ((BOOL(*)(id, SEL, SEL))objc_msgSend)(
                               class, @selector(instancesRespondToSelector:), @selector(alloc)),
                           ((BOOL(*)(id, SEL, SEL))objc_msgSend)(
                               class, @selector(instancesRespondToSelector:), @selector(init)),
                           ((BOOL(*)(id, SEL, SEL))objc_msgSend)(
                               class, @selector(instancesRespondToSelector:), @selector(new)),
                           [class instancesRespondToSelector:@selector(hash)]];
    });
    px_class("isAncestorOfObject", ^NSString * {
      id const class = [NSProxy class];
      BOOL const self =
          ((BOOL(*)(id, SEL, id))objc_msgSend)(class, @selector(isAncestorOfObject:), class);
      BOOL const nsobject = ((BOOL(*)(id, SEL, id))objc_msgSend)(
          class, @selector(isAncestorOfObject:), [NSObject class]);
      return [NSString stringWithFormat:@"self=%d nsobject=%d", self, nsobject];
    });
    px_class("class-retainWeak", ^NSString * {
      id const class = [NSProxy class];
      return [NSString stringWithFormat:@"retainWeak=%d allowsWeak=%d",
                                        ((BOOL(*)(id, SEL))objc_msgSend)(
                                            class, sel_registerName("retainWeakReference")),
                                        ((BOOL(*)(id, SEL))objc_msgSend)(
                                            class, sel_registerName("allowsWeakReference"))];
    });
}

static void inv_proxy_checker(void)
{
    px_checker("allowed", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    px_checker("allowed-void", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      [proxy doNothing];
      return px_events_taken();
    });
    px_checker("allowed-struct", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%ld", [proxy giveThreeLongs].c];
    });
    px_checker("inherited", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy baseInt]];
    });
    px_checker("optional-present", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy optionalPresent]];
    });
    px_checker("optional-absent", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy optionalAbsent]];
    });
    px_checker("denied", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"%d", [proxy outside]];
    });
    px_checker("denied-NSObject-method", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [[proxy valueForKey:@"outside"] description];
    });
    px_checker("missing-everywhere", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      ((void (*)(id, SEL))objc_msgSend)(proxy, NSSelectorFromString(@"zz"));
      return @"done";
    });
    px_checker("target-raises", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      [proxy raise];
      return @"done";
    });
    px_checker("return-self", ^NSString *(id proxy, PxWorker *worker) {
      id const result = [proxy giveSelf];
      return [NSString
          stringWithFormat:@"is-checker=%d is-target=%d", result == proxy, result == worker];
    });
    px_checker("return-other", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [proxy giveOther];
    });
    px_checker("getters", ^NSString *(id proxy, PxWorker *worker) {
      return [NSString
          stringWithFormat:@"target=%d protocol=%@", [(NSProtocolChecker *)proxy target] == worker,
                           NSStringFromProtocol([(NSProtocolChecker *)proxy protocol])];
    });
    px_checker("respondsToSelector", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString
          stringWithFormat:@"addOne=%d baseInt=%d present=%d absent=%d outside=%d hash=%d "
                           @"target=%d",
                           [proxy respondsToSelector:@selector(addOne:)],
                           [proxy respondsToSelector:@selector(baseInt)],
                           [proxy respondsToSelector:@selector(optionalPresent)],
                           [proxy respondsToSelector:@selector(optionalAbsent)],
                           [proxy respondsToSelector:@selector(outside)],
                           [proxy respondsToSelector:@selector(hash)],
                           [proxy respondsToSelector:@selector(target)]];
    });
    px_checker("conformsToProtocol", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"work=%d base=%d nsobject=%d coding=%d",
                                        [proxy conformsToProtocol:@protocol(PxWork)],
                                        [proxy conformsToProtocol:@protocol(PxBase)],
                                        [proxy conformsToProtocol:@protocol(NSObject)],
                                        [proxy conformsToProtocol:@protocol(NSCoding)]];
    });
    px_checker("class", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString stringWithFormat:@"object=%s class=%@ superclass=%@ proxy=%d",
                                        object_getClassName(proxy), [proxy class],
                                        [proxy superclass], [proxy isProxy]];
    });
    px_checker("performSelector", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return px_shown(((id(*)(id, SEL, SEL))objc_msgSend)(proxy, @selector(performSelector:),
                                                          @selector(giveOther)));
    });
    px_checker("forwarding-target", ^NSString *(id proxy, PxWorker *worker) {
      return [NSString
          stringWithFormat:@"allowed-is-target=%d present-is-target=%d absent-is-target=%d",
                           [proxy forwardingTargetForSelector:@selector(addOne:)] == worker,
                           [proxy forwardingTargetForSelector:@selector(optionalPresent)] == worker,
                           [proxy forwardingTargetForSelector:@selector(optionalAbsent)] == worker];
    });
    px_checker("forwarding-target-denied", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return px_shown([proxy forwardingTargetForSelector:@selector(outside)]);
    });
    px_checker("forwardInvocation-return-self", ^NSString *(id proxy, PxWorker *worker) {
      __unsafe_unretained id result = nil;
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:px_signature([PxWorker class], @selector(giveSelf))];
      [invocation setSelector:@selector(giveSelf)];
      [invocation setTarget:proxy];
      [proxy forwardInvocation:invocation];
      [invocation getReturnValue:&result];
      return [NSString stringWithFormat:@"is-checker=%d is-target=%d invocation-target=%s",
                                        result == proxy, result == worker,
                                        inv_kind([invocation target])];
    });
    px_checker("forwardInvocation-denied", ^NSString *(id proxy, PxWorker *worker) {
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:px_signature([PxWorker class], @selector(outside))];
      [invocation setSelector:@selector(outside)];
      [proxy forwardInvocation:invocation];
      return @"done";
    });
    px_checker("description", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [proxy description];
    });
    px_checker("debugDescription", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [proxy debugDescription];
    });
    px_checker("hash-and-equal", ^NSString *(id proxy, PxWorker *worker) {
      id const other = [NSProtocolChecker protocolCheckerWithTarget:worker
                                                           protocol:@protocol(PxWork)];
      return [NSString stringWithFormat:@"own-hash=%d worker-hash=%d self=%d worker=%d other=%d",
                                        [proxy hash] == (NSUInteger)(__bridge void *)proxy,
                                        [proxy hash] == [worker hash], [proxy isEqual:proxy],
                                        [proxy isEqual:worker], [proxy isEqual:other]];
    });
    px_checker("signatures", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return [NSString
          stringWithFormat:@"addOne=%s absent=%s",
                           inv_kind([proxy methodSignatureForSelector:@selector(addOne:)]),
                           inv_kind([proxy methodSignatureForSelector:@selector(optionalAbsent)])];
    });
    px_checker("signature-denied", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      return px_shown([proxy methodSignatureForSelector:@selector(outside)]);
    });
    px_checker("forwardInvocation-optional-absent", ^NSString *(id proxy, PxWorker *worker) {
      struct objc_method_description const description =
          protocol_getMethodDescription(@protocol(PxWork), @selector(optionalAbsent), NO, YES);
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature
                                            signatureWithObjCTypes:description.types]];
      (void)worker;
      [invocation setSelector:@selector(optionalAbsent)];
      [proxy forwardInvocation:invocation];
      return @"done";
    });
    px_checker("doesNotRecognize-NULL", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      [proxy doesNotRecognizeSelector:(SEL)NULL];
      return @"done";
    });
    px_checker("NULL-selectors", ^NSString *(id proxy, PxWorker *worker) {
      (void)worker;
      void *const signature = ((void *(*)(id, SEL, SEL))objc_msgSend)(
          proxy, @selector(methodSignatureForSelector:), (SEL)NULL);
      void *const target = ((void *(*)(id, SEL, SEL))objc_msgSend)(
          proxy, @selector(forwardingTargetForSelector:), (SEL)NULL);
      return [NSString stringWithFormat:@"conforms=%d responds=%d signature-nil=%d target-nil=%d",
                                        [proxy conformsToProtocol:NULL],
                                        ((BOOL(*)(id, SEL, SEL))objc_msgSend)(
                                            proxy, @selector(respondsToSelector:), (SEL)NULL),
                                        signature == NULL, target == NULL];
    });
    /* Sent through objc_msgSend and taken __unsafe_unretained: as a plain send clang uses the
       non-throwing objc_opt_isKindOfClass, and an ARC block parameter is released only after
       the send, so a raised exception would leave the checker retained. */
    px_checker_crash("isKindOfClass", ^NSString *(id __unsafe_unretained proxy) {
      BOOL result = ((BOOL(*)(id, SEL, Class))objc_msgSend)(proxy, @selector(isKindOfClass:),
                                                            [PxWorker class]);
      return [NSString stringWithFormat:@"%d", result];
    });
    px_checker_crash("isMemberOfClass", ^NSString *(id __unsafe_unretained proxy) {
      BOOL result = ((BOOL(*)(id, SEL, Class))objc_msgSend)(proxy, @selector(isMemberOfClass:),
                                                            [PxWorker class]);
      return [NSString stringWithFormat:@"%d", result];
    });
    inv_attempt("proxy-checker", "retains-target", ^NSString * {
      id proxy;
      int during;
      @autoreleasepool {
          proxy = [NSProtocolChecker protocolCheckerWithTarget:[PxWorker new]
                                                      protocol:@protocol(PxWork)];
      }
      during = proxy != nil ? px_alive : -1;
      @autoreleasepool {
          proxy = nil;
      }
      return [NSString stringWithFormat:@"during=%d after=%d", during, px_alive];
    });
    inv_attempt("proxy-checker", "nil-target", ^NSString * {
      return px_shown([NSProtocolChecker protocolCheckerWithTarget:px_nothing
                                                          protocol:@protocol(PxWork)]);
    });
    inv_attempt("proxy-checker", "nil-target-message", ^NSString * {
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:px_nothing
                                                           protocol:@protocol(PxWork)];
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    inv_attempt("proxy-checker", "nil-target-denied", ^NSString * {
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:px_nothing
                                                           protocol:@protocol(PxWork)];
      return [NSString stringWithFormat:@"%d", [proxy outside]];
    });
    inv_attempt("proxy-checker", "nil-protocol", ^NSString * {
      return px_shown([NSProtocolChecker protocolCheckerWithTarget:[PxWorker new]
                                                          protocol:px_nothing]);
    });
    inv_attempt("proxy-checker", "nil-protocol-message", ^NSString * {
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:[PxWorker new]
                                                           protocol:px_nothing];
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    inv_attempt("proxy-checker", "target-not-conforming", ^NSString * {
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:[NSObject new]
                                                           protocol:@protocol(PxWork)];
      return [NSString stringWithFormat:@"%d", [proxy addOne:4]];
    });
    inv_attempt("proxy-checker", "alloc-init", ^NSString * {
      return px_shown(((id(*)(id, SEL))objc_msgSend)([NSProtocolChecker alloc], @selector(init)));
    });
    inv_attempt("proxy-checker", "init-with-target", ^NSString * {
      NSProtocolChecker *const proxy = [[NSProtocolChecker alloc] initWithTarget:[PxWorker new]
                                                                        protocol:@protocol(PxWork)];
      return [NSString stringWithFormat:@"%d", [(id)proxy addOne:4]];
    });
    inv_attempt("proxy-checker", "subclass-alloc", ^NSString * {
      NSProtocolChecker *const proxy = [[PxSubChecker alloc] initWithTarget:[PxWorker new]
                                                                   protocol:@protocol(PxWork)];
      return [NSString stringWithFormat:@"%@", NSStringFromClass([proxy class])];
    });
    inv_attempt("proxy-checker", "protocol-NSObject", ^NSString * {
      id const proxy = [NSProtocolChecker protocolCheckerWithTarget:[PxWorker new]
                                                           protocol:@protocol(NSObject)];
      return [NSString stringWithFormat:@"%@ class=%@", [proxy description], [proxy class]];
    });
}

static void inv_proxy(void)
{
    px_events = [NSMutableArray array];
    px_alive = 0;
    inv_proxy_relay();
    inv_proxy_bare();
    inv_proxy_class();
    inv_proxy_checker();
}

/* Key-value coding of NSObject: probe foundation/kvc's NSObject cases (accessor and instance
   variable lookup, types, undefined keys, key paths, validation), run against Apple's Foundation
   and against NSKeyValueCoding.m's category loaded on top of it in the same process. */
#define main probe_original_main
#include "../../probes/foundation/kvc/main.m"
#undef main

static void kvc_probe(void)
{
    events = [NSMutableArray array];
    probe_orders();
    probe_types();
    probe_keys();
    probe_paths();
    probe_operators();
    probe_containers();
    probe_collections();
    probe_mutable_proxies();
}

static void inv_probe(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    inv_events = [NSMutableArray array];
    inv_held = [NSMutableArray array];
    inv_returns();
    inv_arguments();
    inv_retaining();
    inv_invoking();
    inv_forwarding();
    inv_proxy();
#ifdef OURS
    inv_ours_checks();
#endif
}

int main(void)
{
    static const char *const cases[] = {
        /* Basics and scalars. */
        "v",
        "v@:",
        "v16@0:8",
        "v24@0:8@16",
        "@@:",
        "c@:",
        "C@:",
        "s@:",
        "S@:",
        "i@:",
        "I@:",
        "l@:",
        "L@:",
        "q@:",
        "Q@:",
        "f@:",
        "d@:",
        "D@:",
        "B@:",
        "*@:",
        "#@:",
        ":@:",
        "t@:",
        "T@:",
        "v@:*",
        "v@:#",
        "v@::",
        "v@:^v",
        "v@:t",
        "v@:T",
        "v@:^?",
        "v@:^^^v",
        "v@:r^i",
        "v@:rn^i",
        "v@:r*",
        "r*@:r*",
        "v@:Vv",
        "Vv@:",
        "Vv16@0:8",
        "v@:O@",
        "v@:R@",
        "v@:N^v",
        "v@:o^@",
        /* Structs, names, bitfields, arrays, class info. */
        "{P=ii}@:",
        "{P=\"x\"i\"y\"i}@:",
        "{P=i\"x\"}@:",
        "{P=\"x\"}@:",
        "{=ii}@:",
        "{ii}@:",
        "{\"x\"i}@:",
        "v@:{P=\"x\"i\"y\"i}",
        "{P}@:q",
        "v@:{P}",
        "{P=}@:i",
        "v@:{P=}",
        "{?=}@:i",
        "{?=\"a\"i\"b\"f}@:",
        "{B=b3b5i}@:",
        "{N={C=ci}[2{D=ds}]}@:q",
        "v@:{R={O=dd}{S=dd}}",
        "{R={O=dd}{S=dd}}@:q",
        "{F=ffff}@:q",
        "v@:{F=ffff}",
        "v@:{L=qqqqq}",
        "v@:{C=cic}",
        "v@:f{?=ff}",
        "{?=ff}@:q",
        "v@:{a={b=cc}c}",
        "v@:{a={b=\"x\"i}c}",
        "v@:{a={b}}",
        "v@:{a={b}c}",
        "v@:{a={b=ii}c}",
        "{{a}b}@:",
        "v@:{a={b}i}",
        "v@:{a=i{b}}",
        "v@:{a={b=ii}}",
        "v@:@\"NSString\"@\"<NSCopying>\"@\"X\"",
        "v@:^{X=ii}",
        "v@:@?<v@?i>",
        "v@:^{}",
        "{a={b=\"x\"i}}@:",
        "{a={b=ii}}@:",
        /* Frame length and spending of registers. */
        "v@:iiiiiiii",
        "v@:iiiiiiiii",
        "v@:iiiiiiiiii",
        "v@:ffffffffff",
        "v@:ddddddddd",
        "v@:DDDDDDDD",
        "v@:DDDDDDDDD",
        "v@:DDDDDDDDDD",
        "v@:qiiiiiiii",
        "v@:f@f@f@f@f@f@f@f@f@",
        "v@:@:@:@:@:@:@:@:@:@",
        "v@:{a=qq}",
        "v@:{a=qq}{b=qq}{c=qq}{d=qq}",
        "v@:{a=dd}{b=dd}{c=dd}{d=dd}",
        "v@:{a=dd}{b=dd}{c=dd}{d=dd}{e=dd}",
        "v@:{a=fff}{b=fff}",
        "v@:{a=ff}{b=ff}{c=ff}{d=ff}{e=ff}",
        "v@:{a=ddd}{b=ddd}{c=ddd}",
        "v@:{a=qq}{b=qq}qqqqqq",
        "v@:{a=i}qqqqqqqq",
        "v@:^{X=ii}qqqqqqqq",
        "v@:^viiiiiiii",
        "v@:[4i]iiiiiiii",
        "v@:[100i]iiiiiiii",
        "v@:{a=dd}{b=dd}{c=dd}",
        "{a=qq}@:qqqqqqqq",
        "v@:{a={b=qq}}iiiiiiii",
        "v@:{a=iiiiiiii}iiiiiiii",
        "v@:{a=cccccccccccc}iiiiiiii",
        "v@:{a=qqq}iiiiiiii",
        "v@:{a=ddd}iiiiiiii",
        "v@:{a=fffff}iiiiiiiii",
        "v@:{a=ffff}iiiiiiiii",
        "v@:{a=qq}iiiiiiii",
        "v@:{a=iiiiiiii}iiiiiiiiiiii",
        "v@:{a={b=ff}}iiiiiiiii",
        "v@:{a={b=ff}{c=ff}}iiiiiiiii",
        "v@:{a=ffi}iiiiiiiii",
        "v@:{a=fd}iiiiiiiii",
        "v@:tiiiiiiii",
        "v@:tiiiiii",
        "v@:Tiiiiiiii",
        "v@:tq",
        "v@:Diiiiiiiii",
        "v@:fdiiiiiiiii",
        "v@:iiiiiiiifd",
        "v@:{a=qq}{b=dd}{c=qq}",
        /* Normal arrays. */
        "v@:[1i]",
        "v@:[4i]",
        "v@:[4[3i]]",
        "[4i]@:",
        "v@:{A=[4i]c}",
        "v@:[65536i]",
        "v@:[65536{=c}]",
        "v@:[65536c]",
        "v@:{A=[100000i]}",
        /* Errors. */
        "?@:",
        "jd@:",
        "jf@:",
        "Ai@:",
        "v@:(U=id)",
        "(U=id)@:",
        "v@:b3",
        "v@:[100000i]",
        "v@:[65537i]",
        "v@:[65537{=c}]",
        "v@:[262144c]",
        "v-16@0:8",
        "v@+0:-8",
        "v@:?",
        " ",
        "v @ :",
        "z",
        "v@:z",
        "v@:!",
        "v@:%",
        "v@:\"name\"",
        "8",
        "r",
        "^",
        "v@:^",
        "{P=ii@:",
        "v@:{P=ii",
        "v@:}",
        "v@:]",
        "v@:)",
        "v@:(U=i",
        "v@:[4i",
        "v@:[i]",
        "v@:[]",
        "v@:b",
        "v@:A",
        "v@:j",
        "v@:@\"NSString",
        "v@:@?<v",
        "v@:[0i]",
        "v@:[1]",
        "v@:[+1i]",
        "v@:[99999999999999999999i]",
        "v@:*i",
        "v@:ri",
        "v@:r",
        "v@:^",
        NULL,
    };

    for (int i = 0; cases[i] != NULL; i++)
        signature_case(cases[i]);

    printf("null nil=%d\n", [NSMethodSignature signatureWithObjCTypes:NULL] == nil);
    printf("empty nil=%d\n", [NSMethodSignature signatureWithObjCTypes:""] == nil);

    {
        NSMethodSignature *const made = [[NSMethodSignature alloc] init];
        printf("init nil=%d\n", made == nil);
    }

    {
        NSMethodSignature *const signature = [NSMethodSignature signatureWithObjCTypes:"v@:"];
        const char *const name = object_getClassName(signature);
        const size_t length = strlen(name);
        const bool named = length >= 15 && strcmp(name + length - 15, "NSMethodSignature") == 0;
        printf("class named=%d super=%s\n", named,
               object_getClassName(class_getSuperclass(object_getClass(signature))));
        printf("description %s\n", [flatten([signature description]) UTF8String]);
    }

    {
        NSMethodSignature *const a = [NSMethodSignature signatureWithObjCTypes:"v@:"];
        NSMethodSignature *const b = [NSMethodSignature signatureWithObjCTypes:"v@:"];
        NSMethodSignature *const c = [NSMethodSignature signatureWithObjCTypes:"v16@0:8"];
        printf("same-literal=%d\n", a == b);
        printf("offsets equal=%d hash=%d\n", [a isEqual:c], [a hash] == [c hash]);
    }
    {
        NSMethodSignature *const a = [NSMethodSignature signatureWithObjCTypes:"v@:@"];
        NSMethodSignature *const b = [NSMethodSignature signatureWithObjCTypes:"v@:@\"NSString\""];
        printf("classinfo equal=%d hash=%d\n", [a isEqual:b], [a hash] == [b hash]);
    }
    {
        NSMethodSignature *const a = [NSMethodSignature signatureWithObjCTypes:"v@:r*"];
        NSMethodSignature *const b = [NSMethodSignature signatureWithObjCTypes:"v@:*"];
        printf("qualifier equal=%d hash=%d\n", [a isEqual:b], [a hash] == [b hash]);
    }
    {
        NSMethodSignature *const a = [NSMethodSignature signatureWithObjCTypes:"Vv@:"];
        NSMethodSignature *const b = [NSMethodSignature signatureWithObjCTypes:"v@:"];
        printf("oneway equal=%d\n", [a isEqual:b]);
    }
    {
        NSMethodSignature *const a = [NSMethodSignature signatureWithObjCTypes:"{P=ii}@:"];
        NSMethodSignature *const b = [NSMethodSignature signatureWithObjCTypes:"{Q=ii}@:"];
        NSMethodSignature *const c =
            [NSMethodSignature signatureWithObjCTypes:"{P=\"x\"i\"y\"i}@:"];
        printf("struct equal=%d other=%d\n", [a isEqual:b], [a isEqual:c]);
    }
    {
        NSMethodSignature *const a = [NSMethodSignature signatureWithObjCTypes:"v@:"];
        NSMethodSignature *const b = [NSMethodSignature signatureWithObjCTypes:"v@:i"];
        printf("arity equal=%d self=%d nil=%d\n", [a isEqual:b], [a isEqual:a], [a isEqual:nil]);
    }

    index_case("v@:ii", 0);
    index_case("v@:ii", 3);
    index_case("v@:ii", 4);
    index_case("v@:ii", 5);
    index_case("v@:ii", 1000);
    index_case("v", 0);

    debug_case("v@:");
    debug_case("i@:cd");
    debug_case("{P=ii}@:");
    debug_case("d@:");
    debug_case("Vv@:");
    debug_case("*@:");
    debug_case("v@:fD");
    debug_case("@?@:");
    debug_case("v@:@\"NSString\"");
    debug_case("v@:r*");
    debug_case("v@:{a=dd}");
    debug_case("^v@:");
    debug_case("v@:t");

    /* arm64 frame layout: stack arguments, aggregates, pointers and indirect values. */
    debug_case("v@:qqqqqqqqqq");
    debug_case("v@:dddddddddd");
    debug_case("v@:iiiiiiiiii");
    debug_case("v@:ccccccccc");
    debug_case("v@:fffffffff");
    debug_case("v@:{T=qqqq}");
    debug_case("v@:{L=qqqqq}");
    debug_case("v@:{C=cic}");
    debug_case("v@:{N={C=ci}[2{D=ds}]}");
    debug_case("v@:{R={S=qd}q}");
    debug_case("{T=qqqq}@:");
    debug_case("{T=qqqq}i@:");
    debug_case("{L=qqqqq}@:");
    debug_case("{a=dd}@:");
    debug_case("{a=fff}@:");
    debug_case("{a=dddd}@:");
    debug_case("{a=ddd}i@:");
    debug_case("{F=ffff}@:");
    debug_case("{F=fffff}@:");
    debug_case("{R={O=dd}{S=dd}}@:");
    debug_case("t@:");
    debug_case("D@:");
    debug_case("v@:^v");
    debug_case("v@:r^v");
    debug_case("v@:i^v");
    debug_case("v@:o^@");
    debug_case("v@:^[4i]");
    debug_case("v@:^^{T=ii}");
    debug_case("v@:^{N={C=ci}[2{D=ds}]}");
    debug_case("v@:^{A=[2i]}");
    debug_case("v@:r{T=qqqq}");
    debug_case("v@:o{T=qqqq}");
    debug_case("v@:N{T=qqqq}");
    debug_case("v@:r{P=ii}");
    debug_case("v@:iiiiiiii{T=qqqq}");
    debug_case("v@:iiiiiiii^v");
    debug_case("v@:{A=[2i]}");
    debug_case("v@:{A=[2{T=ii}]}");
    debug_case("v@:{A=[2q]}i");
    debug_case("v@:i{A=[2q]}");
    debug_case("v@:{F=fffff}");
    debug_case("v@:{a=ddddd}");
    debug_case("v@:dddddddd{a=dd}");
    debug_case("v@:ddddddd{a=ddd}");
    debug_case("v@:{a=ddd}");
    debug_case("v@:dd{a=ddd}");
    debug_case("v@:{}");
    debug_case("v@:{E=}");
    debug_case("{E=}@:i");
    debug_case("v@:{B=b3b5}");
    debug_case("v@:{Z={E=}}");
    debug_case("v@:r{T=ii}");
    debug_case("v@:@?");
    debug_case("v@:fD");

#ifdef OURS
    {
        /* Deliberate difference from macOS: a homogeneous float aggregate that does not fit
           in the eight vector registers goes on the stack (AAPCS64). macOS places it past
           the end of the save area instead. Print a line only when our frame is wrong. */
        struct {
            const char *types;
            unsigned long frame;
        } const spill[] = {
            {"v@:dddddd{a=ddd}", 248},
            {"v@:dddddd{F=fff}", 240},
            {"v@:dddddd{F=ffff}", 240},
        };
        for (size_t i = 0; i < sizeof(spill) / sizeof(spill[0]); i++) {
            NSMethodSignature *const s = [NSMethodSignature signatureWithObjCTypes:spill[i].types];
            if ([s frameLength] != spill[i].frame)
                printf("ours-spill %s: frame %lu, expected %lu\n", spill[i].types,
                       (unsigned long)[s frameLength], spill[i].frame);
        }
    }
    sig_ours_checks();
#endif
    @autoreleasepool {
        inv_probe();
        kvc_probe();
    }
    return 0;
}
