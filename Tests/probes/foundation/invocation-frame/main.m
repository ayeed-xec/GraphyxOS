// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R240, R241: what a method signature says of its frame on each processor, and what an
// invocation holds once its arguments are retained.

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

#include "../../probe.h"

static void frame(const char *types)
{
    NSMethodSignature *signature = nil;
    @try {
        signature = [NSMethodSignature signatureWithObjCTypes:types];
    }
    @catch (NSException *exception) {
        probe_note("frame", "types=<%s> raised=%s", types, [[exception name] UTF8String]);
        return;
    }
    probe_note("frame", "types=<%s> length=%lu return=%lu arguments=%lu", types,
               (unsigned long)[signature frameLength],
               (unsigned long)[signature methodReturnLength],
               (unsigned long)[signature numberOfArguments]);
    for (NSString *row in [[signature debugDescription] componentsSeparatedByString:@"\n"])
        probe_note("layout", "types=<%s> row=<%s>", types, [row UTF8String]);
}

@interface Held : NSObject
- (id)echo:(id)value;
@end

@implementation Held
- (id)echo:(id)value
{
    return value;
}
@end

static long count_of(id object)
{
    return (long)CFGetRetainCount((__bridge CFTypeRef)object);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

#if defined(__x86_64__)
    probe_note("processor", "name=x86_64");
#elif defined(__arm64__)
    probe_note("processor", "name=arm64");
#endif
    static const char *const types[] = {
        "v@:",
        "q@:q",
        "v@:cCsSiIlLqQBfd",
        "v@:qqqqqqqqqq",
        "v@:dddddddddd",
        "v@:qqqqqqcsi",
        "D@:D",
        "D@:Dq",
        "{pair=qq}@:{pair=qq}",
        "{reals=dd}@:{reals=dd}",
        "{mixed=dq}@:{mixed=dq}",
        "{other=qd}@:{other=qd}",
        "{floats=ffff}@:{floats=ffff}",
        "{three=fff}@:{three=fff}",
        "{large=qqqqq}@:{large=qqqqq}",
        "{small=cs}@:{small=cs}",
        "{odd=ccc}@:{odd=ccc}",
        "{wide=dD}@:{wide=dD}",
        "{nested={in=fd}i}@:{nested={in=fd}i}",
        "{array=[2d]}@:{array=[2d]}",
        "v@:qqqqq{pair=qq}q",
        "v@:ddddddd{reals=dd}d",
        "v@:qqqqqq{small=cs}{large=qqqqq}",
        "v@:{empty=}q",
        "T@:T",
        "v@:^v*#:@?",
    };
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
        frame(types[i]);

    @autoreleasepool {
        Held *const target = [[Held alloc] init];
        Held *const second = [[Held alloc] init];
        NSObject *const first = [[NSObject alloc] init];
        NSObject *const next = [[NSObject alloc] init];
        NSInvocation *const invocation = [NSInvocation
            invocationWithMethodSignature:[target methodSignatureForSelector:@selector(echo:)]];
        __unsafe_unretained id value = first;
        __unsafe_unretained id receiver = target;

        probe_note("retain", "step=start target=%ld first=%ld", count_of(target), count_of(first));
        [invocation setTarget:receiver];
        [invocation setSelector:@selector(echo:)];
        [invocation setArgument:&value atIndex:2];
        probe_note("retain", "step=set target=%ld first=%ld", count_of(target), count_of(first));
        [invocation retainArguments];
        probe_note("retain", "step=retained target=%ld first=%ld", count_of(target),
                   count_of(first));
        value = next;
        [invocation setArgument:&value atIndex:2];
        probe_note("retain", "step=replaced first=%ld next=%ld", count_of(first), count_of(next));
        receiver = second;
        [invocation setTarget:receiver];
        probe_note("retain", "step=retarget target=%ld second=%ld", count_of(target),
                   count_of(second));
        [invocation invoke];
        probe_note("retain", "step=invoked next=%ld", count_of(next));
        value = first;
        [invocation setReturnValue:&value];
        probe_note("retain", "step=set-return first=%ld next=%ld", count_of(first), count_of(next));
        [invocation invoke];
        [invocation invoke];
        probe_note("retain", "step=invoked-thrice next=%ld", count_of(next));
    }
    return 0;
}
