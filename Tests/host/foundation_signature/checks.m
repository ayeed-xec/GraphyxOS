/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The NSMethodSignature cases of probe foundation/invocation (R66) and of the follow-up
   probe on macOS 26.3, one per line, against Apple's Foundation and against ours. */

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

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
#endif
    return 0;
}
