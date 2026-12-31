// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <complex.h>
#import <objc/message.h>

#include "../f2.h"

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

static NSMutableArray *events;
static NSMutableArray *held_targets;
static int alive;

static void event(NSString *format, ...) NS_FORMAT_FUNCTION(1, 2);
static void event(NSString *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    [events addObject:[[NSString alloc] initWithFormat:format arguments:arguments]];
    va_end(arguments);
}

static NSString *events_taken(void)
{
    NSString *const text = [events componentsJoinedByString:@" "];

    [events removeAllObjects];
    return text;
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
    event(@"%@|%s|%s", object, string, kind(block));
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

static NSInvocation *invocation_for(id target, SEL selector)
{
    NSInvocation *const invocation =
        [NSInvocation invocationWithMethodSignature:[target methodSignatureForSelector:selector]];

    [held_targets addObject:target];
    [invocation setSelector:selector];
    [invocation setTarget:target];
    return invocation;
}

static NSString *hex(const unsigned char *bytes, NSUInteger length)
{
    NSMutableString *const text = [NSMutableString string];

    for (NSUInteger i = 0; i < length; i++)
        [text appendFormat:@"%02x", bytes[i]];
    return text;
}

static NSString *object_result(NSInvocation *invocation)
{
    __unsafe_unretained id result = nil;

    [invocation getReturnValue:&result];
    return result;
}

static NSString *signature_text(NSMethodSignature *signature)
{
    NSMutableArray *const types = [NSMutableArray array];

    if (signature == nil)
        return @"nil";
    for (NSUInteger i = 0; i < [signature numberOfArguments]; i++)
        [types addObject:@([signature getArgumentTypeAtIndex:i])];
    return [NSString stringWithFormat:@"count=%lu frame=%lu return=%s length=%lu oneway=%d "
                                      @"arguments=%@",
                                      (unsigned long)[signature numberOfArguments],
                                      (unsigned long)[signature frameLength],
                                      [signature methodReturnType],
                                      (unsigned long)[signature methodReturnLength],
                                      [signature isOneway], [types componentsJoinedByString:@";"]];
}

static void probe_signatures(void)
{
    static const char *const types[] = {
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
        "^v@:",
        "^{P=ii}@:",
        "^?@:",
        "?@:",
        "t@:",
        "T@:",
        "jd@:",
        "jf@:",
        "Ai@:",
        "Vv@:",
        "Vv16@0:8",
        "v@:Vi",
        "r*@:r*",
        "rn^i@:N^vo^@O@R@",
        "@\"NSString\"16@0:8",
        "v@:@\"NSString\"@\"<NSCopying>\"",
        "v@:@?",
        "v@:@?<v@?i>",
        "{P=ii}@:",
        "{P=\"x\"i\"y\"i}@:",
        "{P}@:",
        "{?=}@:",
        "{P=}@:{P=}",
        "{R={O=dd}{S=dd}}@:{R={O=dd}{S=dd}}",
        "{F=ffff}@:{F=ffff}",
        "{L=qqqqq}@:{L=qqqqq}",
        "v@:(U=id)",
        "(U=id)@:",
        "v@:[4i]",
        "[4i]@:",
        "v@:{A=[4i]c}",
        "v@:b3",
        "v@:{B=b3b5}",
        "v@:{B=b3b5i}",
        "v@:{C=cic}",
        "v@:{N={C=ci}[2{D=ds}]}",
        "v@:^^^v",
        "v@:^[4i]",
        "v@:[100000i]",
        "v@:{A=[100000i]}",
        "v@:{A=[4294967296i]}",
        "v@:{A=[99999999999999999999i]}",
        "v@:{A=[0i]}",
        "v99999999999999999999@0:8",
        "v-16@0:8",
        "v@+0:-8",
        "v",
        "v@",
        "",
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
        "v@:r",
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
        "v@:@\"NSString",
        "v@:@?<v",
        "v@:v",
        "v@:cCsSiIqQfdB*#:",
    };

    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        char name[80];
        snprintf(name, sizeof(name), "\"%s\"", types[i]);
        child("signature", name, ^{
          return signature_text([NSMethodSignature signatureWithObjCTypes:types[i]]);
        });
    }
    child("signature", "NULL", ^{
      const char *volatile none = NULL;
      return signature_text([NSMethodSignature signatureWithObjCTypes:none]);
    });
    child("signature", "300-arguments", ^{
      NSMutableString *const text = [NSMutableString stringWithString:@"v@:"];
      for (int i = 0; i < 300; i++)
          [text appendString:@"i"];
      NSMethodSignature *const signature =
          [NSMethodSignature signatureWithObjCTypes:[text UTF8String]];
      return [NSString stringWithFormat:@"count=%lu frame=%lu",
                                        (unsigned long)[signature numberOfArguments],
                                        (unsigned long)[signature frameLength]];
    });
    child("signature", "nested-1000", ^{
      NSMutableString *const text = [NSMutableString stringWithString:@"v@:"];
      for (int i = 0; i < 1000; i++)
          [text appendString:@"{a="];
      [text appendString:@"i"];
      for (int i = 0; i < 1000; i++)
          [text appendString:@"}"];
      NSMethodSignature *const signature =
          [NSMethodSignature signatureWithObjCTypes:[text UTF8String]];
      return [NSString stringWithFormat:@"count=%lu frame=%lu",
                                        (unsigned long)[signature numberOfArguments],
                                        (unsigned long)[signature frameLength]];
    });
}

static void probe_signature_use(void)
{
    NSMethodSignature *const signature = [NSMethodSignature signatureWithObjCTypes:"i@:cd"];
    static unsigned long const indexes[] = {0, 1, 2, 3, 4, 5, 1000, NSUIntegerMax};
    static const char *const pairs[][2] = {
        {"v@:", "v@:"},   {"v@:", "v16@0:8"},           {"v@:", "i@:"},
        {"v@:i", "v@:I"}, {"v@:@", "v@:@\"NSString\""}, {"v@:r*", "v@:*"},
        {"Vv@:", "v@:"},  {"v@:{P=ii}", "v@:{Q=ii}"},   {"v@:{P=ii}", "v@:{P=\"x\"i\"y\"i}"},
    };

    for (size_t i = 0; i < sizeof(indexes) / sizeof(indexes[0]); i++) {
        char name[40];
        snprintf(name, sizeof(name), "%lu", indexes[i]);
        child("signature-index", name, ^{
          return @([signature getArgumentTypeAtIndex:indexes[i]]);
        });
    }
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        char name[80];
        snprintf(name, sizeof(name), "\"%s\"/\"%s\"", pairs[i][0], pairs[i][1]);
        attempt("signature-equal", name, ^{
          NSMethodSignature *const one = [NSMethodSignature signatureWithObjCTypes:pairs[i][0]];
          NSMethodSignature *const two = [NSMethodSignature signatureWithObjCTypes:pairs[i][1]];
          return [NSString stringWithFormat:@"same=%d equal=%d hash=%d", one == two,
                                            [one isEqual:two], [one hash] == [two hash]];
        });
    }
    attempt("signature-equal", "other-objects", ^{
      return [NSString stringWithFormat:@"string=%d nil=%d", [signature isEqual:@"i@:cd"],
                                        [signature isEqual:nothing]];
    });
    attempt("signature-class", "class", ^{
      return [NSString stringWithFormat:@"%s", object_getClassName(signature)];
    });
    attempt("signature-shared", "same-method-twice", ^{
      Target *const target = [Target new];
      return [NSString
          stringWithFormat:@"same=%d class-and-instance=%d",
                           [target methodSignatureForSelector:@selector(giveInt)] ==
                               [target methodSignatureForSelector:@selector(giveInt)],
                           [target methodSignatureForSelector:@selector(giveInt)] ==
                               [Target instanceMethodSignatureForSelector:@selector(giveInt)]];
    });
    child("signature-copy", "copy", ^{
      return [NSString
          stringWithFormat:@"copying=%d", [signature respondsToSelector:@selector(copyWithZone:)]];
    });
    child("signature-new", "init", ^{
      return shown([[NSMethodSignature alloc] init]);
    });
    child("signature-description", "\"v@:\"", ^{
      return [[NSMethodSignature signatureWithObjCTypes:"v@:"] description];
    });
    child("signature-description", "\"{P=ii}@:cd@{L=qqq}\"", ^{
      return [[NSMethodSignature signatureWithObjCTypes:"{P=ii}@:cd@{L=qqq}"] description];
    });
    child("signature-description", "debug", ^{
      return [[NSMethodSignature signatureWithObjCTypes:"v@:"] debugDescription];
    });
    child("signature-missing", "instance", ^{
      return shown([[Target new] methodSignatureForSelector:NSSelectorFromString(@"missing")]);
    });
    child("signature-missing", "NULL", ^{
      SEL volatile none = NULL;
      return shown([[Target new] methodSignatureForSelector:none]);
    });
    child("signature-missing", "class-NULL", ^{
      SEL volatile none = NULL;
      return shown([Target instanceMethodSignatureForSelector:none]);
    });
    child("signature-missing", "class", ^{
      return shown([Target instanceMethodSignatureForSelector:NSSelectorFromString(@"missing")]);
    });
}

static void probe_returns(void)
{
    static const char *const names[] = {
        "giveVoid",          "giveChar",          "giveUnsignedChar", "giveShort",
        "giveUnsignedShort", "giveInt",           "giveUnsignedInt",  "giveLong",
        "giveLongLong",      "giveBool",          "giveFloat",        "giveDouble",
        "giveLongDouble",    "giveComplex",       "giveTwoInts",      "giveTwoLongs",
        "giveThreeLongs",    "giveTwoDoubles",    "giveFourFloats",   "giveFourDoubles",
        "giveFiveDoubles",   "giveLongAndDouble", "giveThreeChars",   "giveFloatInt",
        "giveLarge",         "giveBits",          "giveEither",       "giveEmpty",
    };

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        child("return", names[i], ^{
          unsigned char buffer[400];
          SEL const selector = sel_registerName(names[i]);
          NSInvocation *const invocation = invocation_for([Target new], selector);
          NSUInteger const length = [[invocation methodSignature] methodReturnLength];
          memset(buffer, 0xaa, sizeof(buffer));
          [invocation invoke];
          [invocation getReturnValue:buffer];
          return [NSString stringWithFormat:@"type=%s length=%lu bytes=%@",
                                            [[invocation methodSignature] methodReturnType],
                                            (unsigned long)length,
                                            hex(buffer, MIN(length + 8, (NSUInteger)56))];
        });
        child("return-before-invoke", names[i], ^{
          unsigned char buffer[400];
          SEL const selector = sel_registerName(names[i]);
          NSInvocation *const invocation = invocation_for([Target new], selector);
          NSUInteger const length = [[invocation methodSignature] methodReturnLength];
          memset(buffer, 0xaa, sizeof(buffer));
          [invocation getReturnValue:buffer];
          return hex(buffer, MIN(length + 8, (NSUInteger)56));
        });
        child("return-nil-target", names[i], ^{
          unsigned char buffer[400];
          SEL const selector = sel_registerName(names[i]);
          NSInvocation *const invocation = invocation_for([Target new], selector);
          NSUInteger const length = [[invocation methodSignature] methodReturnLength];
          memset(buffer, 0x55, sizeof(buffer));
          [invocation setReturnValue:buffer];
          memset(buffer, 0xaa, sizeof(buffer));
          [invocation invokeWithTarget:nothing];
          [invocation getReturnValue:buffer];
          return [NSString stringWithFormat:@"target=%s bytes=%@", kind([invocation target]),
                                            hex(buffer, MIN(length + 8, (NSUInteger)56))];
        });
    }
    child("return", "giveString", ^{
      const char *text = NULL;
      NSInvocation *const invocation = invocation_for([Target new], @selector(giveString));
      [invocation invoke];
      [invocation getReturnValue:&text];
      return @(text);
    });
    child("return", "giveSelector", ^{
      SEL selector = NULL;
      NSInvocation *const invocation = invocation_for([Target new], @selector(giveSelector));
      [invocation invoke];
      [invocation getReturnValue:&selector];
      return NSStringFromSelector(selector);
    });
    child("return", "giveClass", ^{
      __unsafe_unretained Class class = Nil;
      NSInvocation *const invocation = invocation_for([Target new], @selector(giveClass));
      [invocation invoke];
      [invocation getReturnValue:&class];
      return NSStringFromClass(class);
    });
    child("return", "giveObject", ^{
      NSInvocation *const invocation = invocation_for([Target new], @selector(giveObject));
      [invocation invoke];
      return object_result(invocation);
    });
    child("return-set", "negative-index", ^{
      int value = 9;
      int result = 0;
      int through = 0;
      NSInvocation *const invocation = invocation_for([Target new], @selector(giveInt));
      [invocation setArgument:&value atIndex:-1];
      [invocation getReturnValue:&result];
      [invocation getArgument:&through atIndex:-1];
      return [NSString stringWithFormat:@"return=%d through=%d", result, through];
    });
}

static void probe_arguments(void)
{
    child("arguments", "small", ^{
      char a = -1;
      short b = -2;
      _Bool c = true;
      float d = 1.5F;
      unsigned char e = 200;
      NSInvocation *const invocation =
          invocation_for([Target new], @selector(takeSmall:short:bool:float:uint:));
      [invocation setArgument:&a atIndex:2];
      [invocation setArgument:&b atIndex:3];
      [invocation setArgument:&c atIndex:4];
      [invocation setArgument:&d atIndex:5];
      [invocation setArgument:&e atIndex:6];
      [invocation invoke];
      return object_result(invocation);
    });
    child("arguments", "small-sent-directly", ^{
      return [[Target new] takeSmall:-1 short:-2 bool:true float:1.5F uint:200];
    });
    child("arguments", "ten-longs", ^{
      NSInvocation *const invocation =
          invocation_for([Target new], @selector(takeLongs:b:c:d:e:f:g:h:i:j:));
      for (long i = 0; i < 10; i++)
          [invocation setArgument:&i atIndex:i + 2];
      [invocation invoke];
      return object_result(invocation);
    });
    child("arguments", "ten-chars", ^{
      NSInvocation *const invocation =
          invocation_for([Target new], @selector(takeChars:b:c:d:e:f:g:h:i:j:));
      for (int i = 0; i < 10; i++) {
          int const value = -i - 1;
          [invocation setArgument:(void *)&value atIndex:i + 2];
      }
      [invocation invoke];
      return object_result(invocation);
    });
    child("arguments", "ten-doubles", ^{
      NSInvocation *const invocation =
          invocation_for([Target new], @selector(takeDoubles:b:c:d:e:f:g:h:i:j:));
      for (int i = 0; i < 10; i++) {
          double value = i + 0.5;
          float narrow = i + 0.5F;
          [invocation setArgument:i == 8 ? (void *)&narrow : (void *)&value atIndex:i + 2];
      }
      [invocation invoke];
      return object_result(invocation);
    });
    child("arguments", "structs", ^{
      TwoLongs a = {1, 2};
      FourFloats b = {3, 4, 5, 6};
      ThreeLongs c = {7, 8, 9};
      FourDoubles d = {10, 11, 12, 13};
      TwoLongs e = {14, 15};
      TwoLongs f = {16, 17};
      ThreeChars g = {{18, 19, 20}};
      LongDouble h = {21, 22};
      NSInvocation *const invocation =
          invocation_for([Target new], @selector(takeStructs:b:c:d:e:f:g:h:));
      [invocation setArgument:&a atIndex:2];
      [invocation setArgument:&b atIndex:3];
      [invocation setArgument:&c atIndex:4];
      [invocation setArgument:&d atIndex:5];
      [invocation setArgument:&e atIndex:6];
      [invocation setArgument:&f atIndex:7];
      [invocation setArgument:&g atIndex:8];
      [invocation setArgument:&h atIndex:9];
      [invocation invoke];
      return object_result(invocation);
    });
    child("arguments", "union-bits-longdouble", ^{
      Either a = {.d = 2.5};
      Bits b = {5, 17};
      long double c = 3.5L;
      NSInvocation *const invocation =
          invocation_for([Target new], @selector(takeEither:bits:longDouble:));
      [invocation setArgument:&a atIndex:2];
      [invocation setArgument:&b atIndex:3];
      [invocation setArgument:&c atIndex:4];
      [invocation invoke];
      return object_result(invocation);
    });
    child("arguments", "callee-changes-them", ^{
      long value = 1;
      ThreeLongs large = {1, 2, 3};
      NSInvocation *const invocation =
          invocation_for([Target new], @selector(changeLong:large:c:d:e:f:g:));
      [invocation setArgument:&value atIndex:2];
      [invocation setArgument:&large atIndex:3];
      for (long i = 4; i < 9; i++)
          [invocation setArgument:&value atIndex:i];
      [invocation invoke];
      long first = 0;
      long last = 0;
      [invocation getArgument:&first atIndex:2];
      [invocation getArgument:&large atIndex:3];
      [invocation getArgument:&last atIndex:8];
      return [NSString stringWithFormat:@"%@ first=%ld struct=%ld last=%ld",
                                        object_result(invocation), first, large.a, last];
    });
    child("arguments", "class-method", ^{
      int value = 5;
      int result = 0;
      NSInvocation *const invocation = invocation_for([Target class], @selector(classTakeInt:));
      [invocation setArgument:&value atIndex:2];
      [invocation invoke];
      [invocation getReturnValue:&result];
      return [NSString stringWithFormat:@"%d", result];
    });
    child("arguments", "default-values", ^{
      long values[5] = {-1, -1, -1, -1, -1};
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:qqq"]];
      for (int i = 0; i < 5; i++)
          [invocation getArgument:&values[i] atIndex:i];
      return [NSString stringWithFormat:@"%ld,%ld,%ld,%ld,%ld target=%s selector=%d", values[0],
                                        values[1], values[2], values[3], values[4],
                                        kind([invocation target]), [invocation selector] != NULL];
    });
    child("arguments", "target-and-selector-by-index", ^{
      __unsafe_unretained id target = @"target";
      SEL selector = @selector(giveInt);
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"i@:"]];
      [invocation setArgument:&target atIndex:0];
      [invocation setArgument:&selector atIndex:1];
      return [NSString stringWithFormat:@"%@ %@", [invocation target],
                                        NSStringFromSelector([invocation selector])];
    });
    for (int index = -3; index < 6; index++) {
        char name[20];
        if (index >= -1 && index <= 2)
            continue;
        snprintf(name, sizeof(name), "%d", index);
        child("argument-index-set", name, ^{
          long value[4] = {1};
          NSInvocation *const invocation = invocation_for([Target new], @selector(takeInt:));
          [invocation setArgument:value atIndex:index];
          return @"done";
        });
        child("argument-index-get", name, ^{
          long value[4] = {1};
          NSInvocation *const invocation = invocation_for([Target new], @selector(takeInt:));
          [invocation getArgument:value atIndex:index];
          return @"done";
        });
    }
    child("argument-NULL", "set", ^{
      void *volatile none = NULL;
      [invocation_for([Target new], @selector(takeInt:)) setArgument:none atIndex:2];
      return @"done";
    });
    child("argument-NULL", "get", ^{
      void *volatile none = NULL;
      [invocation_for([Target new], @selector(takeInt:)) getArgument:none atIndex:2];
      return @"done";
    });
    child("argument-NULL", "getReturnValue", ^{
      void *volatile none = NULL;
      NSInvocation *const invocation = invocation_for([Target new], @selector(giveInt));
      [invocation invoke];
      [invocation getReturnValue:none];
      return @"done";
    });
    child("argument-NULL", "setReturnValue", ^{
      void *volatile none = NULL;
      [invocation_for([Target new], @selector(giveInt)) setReturnValue:none];
      return @"done";
    });
    child("void-return", "getArgument", ^{
      long value = 77;
      [invocation_for([Target new], @selector(giveVoid)) getArgument:&value atIndex:-1];
      return [NSString stringWithFormat:@"%ld", value];
    });
    child("void-return", "getReturnValue", ^{
      long value = 77;
      [invocation_for([Target new], @selector(giveVoid)) getReturnValue:&value];
      return [NSString stringWithFormat:@"%ld", value];
    });
    child("void-return", "setReturnValue", ^{
      long value = 77;
      [invocation_for([Target new], @selector(giveVoid)) setReturnValue:&value];
      return @"done";
    });
}

static NSInvocation *object_invocation(const char *string)
{
    NSInvocation *const invocation = invocation_for([Target new], @selector(takeObject:
                                                                                string:block:));

    [invocation setArgument:&string atIndex:3];
    return invocation;
}

static void probe_retaining(void)
{
    child("retain", "flag", ^{
      NSInvocation *const invocation = object_invocation("a");
      BOOL const before = [invocation argumentsRetained];
      [invocation retainArguments];
      BOOL const once = [invocation argumentsRetained];
      [invocation retainArguments];
      return [NSString stringWithFormat:@"before=%d after=%d twice=%d", before, once,
                                        [invocation argumentsRetained]];
    });
    child("retain", "string-set-before", ^{
      char text[] = "first";
      char *kept = NULL;
      NSInvocation *const invocation = object_invocation(text);
      [invocation retainArguments];
      [invocation getArgument:&kept atIndex:3];
      text[0] = 'X';
      return [NSString stringWithFormat:@"same=%d text=%s", kept == text, kept];
    });
    child("retain", "string-set-after", ^{
      char text[] = "first";
      char *source = text;
      char *kept = NULL;
      NSInvocation *const invocation = object_invocation("other");
      [invocation retainArguments];
      [invocation setArgument:&source atIndex:3];
      [invocation getArgument:&kept atIndex:3];
      text[0] = 'X';
      return [NSString stringWithFormat:@"same=%d text=%s", kept == text, kept];
    });
    child("retain", "string-NULL", ^{
      char *kept = (char *)"set";
      NSInvocation *const invocation = object_invocation(NULL);
      [invocation retainArguments];
      [invocation getArgument:&kept atIndex:3];
      return [NSString stringWithFormat:@"null=%d", kept == NULL];
    });
    for (int retained = 0; retained < 3; retained++) {
        static const char *const names[] = {"without", "before", "after"};
        child("retain-block", names[retained], ^{
          int captured = retained;
          void *kept = NULL;
          NSInvocation *const invocation = object_invocation("a");
          void *block = (__bridge void *)^{
            (void)captured;
          };
          if (retained == 2)
              [invocation retainArguments];
          [invocation setArgument:&block atIndex:4];
          if (retained == 1)
              [invocation retainArguments];
          [invocation getArgument:&kept atIndex:4];
          return [NSString stringWithFormat:@"given=%s kept=%s same=%d", kind((__bridge id)block),
                                            kind((__bridge id)kept), kept == block];
        });
        child("retain-object", names[retained], ^{
          NSInvocation *invocation = object_invocation("a");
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
          during = alive;
          @autoreleasepool {
              invocation = nil;
          }
          left = alive;
          return [NSString stringWithFormat:@"alive=%d after-release=%d", during, left];
        });
        child("retain-target", names[retained], ^{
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
          during = alive;
          return [NSString stringWithFormat:@"alive=%d class=%s", during, kind(invocation)];
        });
        child("retain-result", names[retained], ^{
          NSInvocation *const invocation = invocation_for([Target new], @selector(giveLiving));
          @autoreleasepool {
              if (retained == 1)
                  [invocation retainArguments];
              [invocation invoke];
              if (retained == 2)
                  [invocation retainArguments];
          }
          return [NSString stringWithFormat:@"alive=%d", alive];
        });
    }
    child("retain-replace", "object-twice", ^{
      NSInvocation *const invocation = object_invocation("a");
      int first;
      [invocation retainArguments];
      @autoreleasepool {
          Living *const object = [Living new];
          void *const pointer = (__bridge void *)object;
          first = alive;
          [invocation setArgument:(void *)&pointer atIndex:2];
      }
      @autoreleasepool {
          void *const pointer = NULL;
          [invocation setArgument:(void *)&pointer atIndex:2];
      }
      return [NSString stringWithFormat:@"first=%d after-replace=%d", first, alive];
    });
}

static void probe_invoking(void)
{
    child("invoke", "twice", ^{
      Target *const target = [Target new];
      NSInvocation *const invocation = invocation_for(target, @selector(giveVoid));
      [invocation invoke];
      [invocation invoke];
      return [NSString stringWithFormat:@"calls=%d", target.calls];
    });
    child("invoke", "with-target-changes-target", ^{
      Target *const first = [Target new];
      Target *const second = [Target new];
      NSInvocation *const invocation = invocation_for(first, @selector(giveVoid));
      [invocation invokeWithTarget:second];
      return [NSString stringWithFormat:@"first=%d second=%d target=%s", first.calls, second.calls,
                                        [invocation target] == second ? "second" : "first"];
    });
    child("invoke", "target-raises", ^{
      Target *const target = [Target new];
      NSInvocation *const invocation = invocation_for(target, @selector(raise));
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
    child("invoke", "no-target-no-selector", ^{
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:"]];
      [invocation invoke];
      return @"done";
    });
    child("invoke", "target-without-selector", ^{
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:"]];
      [held_targets addObject:[Target new]];
      [invocation setTarget:[held_targets lastObject]];
      [invocation invoke];
      return @"done";
    });
    child("invoke", "selector-unknown-to-target", ^{
      NSInvocation *const invocation = invocation_for([Target new], @selector(giveVoid));
      [invocation setSelector:NSSelectorFromString(@"missing")];
      [invocation invoke];
      return @"done";
    });
    child("invoke", "selector-of-other-type", ^{
      double result = 0;
      NSInvocation *const invocation = invocation_for([Target new], @selector(giveInt));
      [invocation setSelector:@selector(giveDouble)];
      [invocation invoke];
      NSUInteger const length = [[invocation methodSignature] methodReturnLength];
      (void)result;
      return [NSString stringWithFormat:@"length=%lu", (unsigned long)length];
    });
    child("invoke", "signature-one-argument", ^{
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@"]];
      [held_targets addObject:[Target new]];
      [invocation setTarget:[held_targets lastObject]];
      [invocation setSelector:@selector(giveVoid)];
      [invocation invoke];
      return @"done";
    });
    child("invoke", "signature-no-argument", ^{
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v"]];
      [held_targets addObject:[Target new]];
      [invocation setTarget:[held_targets lastObject]];
      return @"done";
    });
    child("invoke", "nil-signature", ^{
      return shown([NSInvocation invocationWithMethodSignature:nothing]);
    });
    child("invoke", "alloc-init", ^{
      return shown([[NSInvocation alloc] init]);
    });
    child("invoke", "using-imp", ^{
      int value = 5;
      int result = 0;
      Target *const target = [Target new];
      NSInvocation *const invocation = invocation_for(target, @selector(takeInt:));
      IMP const other = imp_implementationWithBlock(^(id receiver, int number) {
        return receiver == target ? number * 10 : -1;
      });
      [invocation setArgument:&value atIndex:2];
      [invocation invokeUsingIMP:other];
      [invocation getReturnValue:&result];
      return [NSString stringWithFormat:@"%d", result];
    });
    child("invoke", "using-NULL-imp", ^{
      IMP volatile none = NULL;
      [invocation_for([Target new], @selector(giveVoid)) invokeUsingIMP:none];
      return @"done";
    });
    child("invoke", "using-imp-nil-target", ^{
      __block int calls = 0;
      NSInvocation *const invocation = invocation_for([Target new], @selector(giveVoid));
      [invocation setTarget:nothing];
      [invocation invokeUsingIMP:imp_implementationWithBlock(^(id receiver) {
                    calls += receiver == nil ? 1 : 100;
                  })];
      return [NSString stringWithFormat:@"calls=%d", calls];
    });
    child("invoke", "equality-copy-description", ^{
      NSInvocation *const one = invocation_for([Target new], @selector(giveInt));
      return [NSString stringWithFormat:@"class=%s copying=%d coding=%d %@", kind(one),
                                        [one respondsToSelector:@selector(copyWithZone:)],
                                        [one respondsToSelector:@selector(encodeWithCoder:)],
                                        [one description]];
    });
    child("invoke", "description-with-arguments", ^{
      int value = 5;
      NSInvocation *const invocation = invocation_for([Target new], @selector(takeInt:));
      [invocation setArgument:&value atIndex:2];
      [invocation invoke];
      return [invocation debugDescription];
    });
    child("invoke", "signature-identity", ^{
      NSMethodSignature *const signature = [NSMethodSignature signatureWithObjCTypes:"v@:"];
      return
          [NSString stringWithFormat:@"%d", [[NSInvocation invocationWithMethodSignature:signature]
                                                methodSignature] == signature];
    });
    child("invoke", "block-signature", ^{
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
    event(@"answers-void");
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
        event(@"resolveInstanceMethod:%s", sel_getName(selector));
    return [super resolveInstanceMethod:selector];
}
+ (BOOL)resolveClassMethod:(SEL)selector
{
    if (strncmp(sel_getName(selector), "missing", 7) == 0)
        event(@"resolveClassMethod:%s", sel_getName(selector));
    return [super resolveClassMethod:selector];
}
- (BOOL)respondsToSelector:(SEL)selector
{
    event(@"respondsToSelector:%s", sel_getName(selector));
    return [super respondsToSelector:selector];
}
- (id)forwardingTargetForSelector:(SEL)selector
{
    event(@"forwardingTargetForSelector:%s", sel_getName(selector));
    return mode == kSelfTarget ? self : [super forwardingTargetForSelector:selector];
}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    event(@"methodSignatureForSelector:%s", sel_getName(selector));
    if (mode == kDefault || mode == kSelfTarget)
        return [super methodSignatureForSelector:selector];
    return [Answers instanceMethodSignatureForSelector:selector];
}
- (void)forwardInvocation:(NSInvocation *)invocation
{
    event(@"forwardInvocation:%s target-is-self=%d retained=%d count=%lu",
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
    event(@"doesNotRecognizeSelector:%s", sel_getName(selector));
    [super doesNotRecognizeSelector:selector];
}
@end

@interface Redirector : NSObject
@end
@implementation Redirector
- (id)forwardingTargetForSelector:(SEL)selector
{
    event(@"target-for:%s", sel_getName(selector));
    return [Answers new];
}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector
{
    event(@"signature-for:%s", sel_getName(selector));
    return [super methodSignatureForSelector:selector];
}
@end

@interface Adder : NSObject
@end
@implementation Adder
+ (BOOL)resolveInstanceMethod:(SEL)selector
{
    if (selector == @selector(missingInt:)) {
        event(@"resolve");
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
    event(@"swallowed:%s", sel_getName(selector));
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
    event(@"count=%lu", (unsigned long)[[invocation methodSignature] numberOfArguments]);
}
@end

@interface Forwarded : Forwarder
@end
@implementation Forwarded
@end

static void forward(const char *name, Mode chosen, void (^body)(id<Missing> receiver))
{
    child("forward", name, ^{
      NSString *raised = @"none";
      mode = chosen;
      @try {
          body((id<Missing>)[Forwarder new]);
      }
      @catch (NSException *exception) {
          raised =
              [NSString stringWithFormat:@"%@ reason=%@", [exception name], [exception reason]];
      }
      return [NSString stringWithFormat:@"%@ raised=%@", events_taken(), raised];
    });
}

static void probe_forwarding(void)
{
    forward("default", kDefault, ^(id<Missing> receiver) {
      [receiver missingVoid];
    });
    forward("default-twice", kDefault, ^(id<Missing> receiver) {
      @try {
          [receiver missingVoid];
      }
      @catch (NSException *exception) {
          event(@"caught");
      }
      [receiver missingVoid];
    });
    forward("super-forwardInvocation", kSuper, ^(id<Missing> receiver) {
      [receiver missingVoid];
    });
    forward("answered-void", kAnswer, ^(id<Missing> receiver) {
      [receiver missingVoid];
    });
    forward("answered-twice", kAnswer, ^(id<Missing> receiver) {
      [receiver missingVoid];
      event(@"again");
      [receiver missingVoid];
    });
    forward("answered-int", kAnswer, ^(id<Missing> receiver) {
      event(@"result=%d", [receiver missingInt:21]);
    });
    forward("answered-double", kAnswer, ^(id<Missing> receiver) {
      event(@"result=%g", [receiver missingDouble:1.25]);
    });
    forward("answered-object", kAnswer, ^(id<Missing> receiver) {
      event(@"result=%@", [receiver missingObject]);
    });
    forward("answered-three-longs", kAnswer, ^(id<Missing> receiver) {
      ThreeLongs const result = [receiver missingThreeLongs:(ThreeLongs){1, 2, 3}];
      event(@"result=%ld,%ld,%ld", result.a, result.b, result.c);
    });
    forward("answered-two-longs", kAnswer, ^(id<Missing> receiver) {
      TwoLongs const result = [receiver missingTwoLongs];
      event(@"result=%ld,%ld", result.a, result.b);
    });
    forward("answered-four-floats", kAnswer, ^(id<Missing> receiver) {
      FourFloats const result = [receiver missingFourFloats:(FourFloats){1, 2, 3, 4}];
      event(@"result=%g,%g,%g,%g", (double)result.a, (double)result.b, (double)result.c,
            (double)result.d);
    });
    forward("answered-many", kAnswer, ^(id<Missing> receiver) {
      event(@"result=%@", [receiver missingMany:1 b:2 c:3 d:4 e:5 f:6 g:7.5 h:-8]);
    });
    forward("ignored-int", kIgnore, ^(id<Missing> receiver) {
      event(@"result=%d", [receiver missingInt:21]);
    });
    forward("ignored-double", kIgnore, ^(id<Missing> receiver) {
      event(@"result=%g", [receiver missingDouble:1.25]);
    });
    forward("ignored-object", kIgnore, ^(id<Missing> receiver) {
      event(@"result=%s", kind([receiver missingObject]));
    });
    forward("ignored-three-longs", kIgnore, ^(id<Missing> receiver) {
      volatile ThreeLongs result = [receiver missingThreeLongs:(ThreeLongs){1, 2, 3}];
      (void)result;
      event(@"returned");
    });
    forward("set-return", kChange, ^(id<Missing> receiver) {
      event(@"result=%d", [receiver missingInt:21]);
    });
    forward("target-is-self", kSelfTarget, ^(id<Missing> receiver) {
      [receiver missingVoid];
    });
    forward("kept", kKeep, ^(id<Missing> receiver) {
      int value = 0;
      int result = 0;
      event(@"result=%d", [receiver missingInt:21]);
      [kept_invocation getArgument:&value atIndex:2];
      [kept_invocation invokeWithTarget:[Answers new]];
      [kept_invocation getReturnValue:&result];
      event(@"argument=%d later=%d", value, result);
    });
    child("forward", "class-method", ^{
      NSString *raised = @"none";
      @try {
          ((void (*)(id, SEL))objc_msgSend)([Forwarder class], @selector(missingVoid));
      }
      @catch (NSException *exception) {
          raised = [exception reason];
      }
      return [NSString stringWithFormat:@"%@ raised=%@", events_taken(), raised];
    });
    child("forward", "subclass-names", ^{
      NSString *raised = @"none";
      @try {
          [(id<Missing>)[Forwarded new] missingInt:1];
      }
      @catch (NSException *exception) {
          raised = [exception reason];
      }
      return [NSString stringWithFormat:@"%@ raised=%@", events_taken(), raised];
    });
    child("forward", "redirect", ^{
      int const result = [(id<Missing>)[Redirector new] missingInt:4];
      ThreeLongs const three =
          [(id<Missing>)[Redirector new] missingThreeLongs:(ThreeLongs){1, 2, 3}];
      return [NSString stringWithFormat:@"%@ result=%d,%ld", events_taken(), result, three.c];
    });
    child("forward", "redirect-signature", ^{
      NSMethodSignature *const signature =
          [[Redirector new] methodSignatureForSelector:@selector(missingInt:)];
      return [NSString
          stringWithFormat:@"%@ signature=%s responds=%d", events_taken(), kind(signature),
                           [[Redirector new] respondsToSelector:@selector(missingInt:)]];
    });
    child("forward", "resolve-adds", ^{
      int const first = [(id<Missing>)[Adder new] missingInt:4];
      int const second = [(id<Missing>)[Adder new] missingInt:5];
      return [NSString stringWithFormat:@"%@ result=%d,%d", events_taken(), first, second];
    });
    child("forward", "resolve-in-respondsToSelector", ^{
      BOOL const responds = [[Adder new] respondsToSelector:@selector(missingInt:)];
      return [NSString stringWithFormat:@"responds=%d %@", responds, events_taken()];
    });
    child("forward", "resolve-in-methodSignature", ^{
      return [NSString
          stringWithFormat:@"signature=%s %@",
                           kind([[Adder new] methodSignatureForSelector:@selector(missingInt:)]),
                           events_taken()];
    });
    child("forward", "doesNotRecognize-returns", ^{
      [(id<Missing>)[Swallower new] missingVoid];
      return events_taken();
    });
    child("forward", "wrong-signature", ^{
      [(id<Missing>)[WrongSignature new] missingInt:3];
      return events_taken();
    });
    child("forward", "nil-receiver", ^{
      return [NSString stringWithFormat:@"%d", [(id<Missing>)nothing missingInt:3]];
    });
    child("forward", "direct-forwardInvocation", ^{
      [[Target new] forwardInvocation:invocation_for([Target new], @selector(giveInt))];
      return @"done";
    });
    child("forward", "direct-doesNotRecognize", ^{
      [[Target new] doesNotRecognizeSelector:@selector(giveInt)];
      return @"done";
    });
    child("forward", "direct-doesNotRecognize-class", ^{
      [Target doesNotRecognizeSelector:@selector(giveInt)];
      return @"done";
    });
    child("forward", "direct-doesNotRecognize-NULL", ^{
      SEL volatile none = NULL;
      [[Target new] doesNotRecognizeSelector:none];
      return @"done";
    });
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        probe_enter(argc, argv);
        events = [NSMutableArray array];
        held_targets = [NSMutableArray array];
        describe_class("NSMethodSignature");
        describe_class("NSInvocation");
        probe_signatures();
        probe_signature_use();
        probe_returns();
        probe_arguments();
        probe_retaining();
        probe_invoking();
        probe_forwarding();
    }
    return 0;
}
