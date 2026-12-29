/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* CoreFoundation's and libdispatch's objects under ARC. */

#include "check.h"

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <objc/NSObject.h>

/* The setters send the block and the queue the messages of an object. */
@interface Owner : NSObject
@property(copy) int (^block)(int);
@property(strong) dispatch_queue_t queue;
@property(strong) id string;
@property(weak) id weak;
@end

@implementation Owner
@end

int arc_bridge_checks(void)
{
    CFStringRef string = CFStringCreateWithFormat(NULL, NULL, CFSTR("made %d by a format"), 1);
    __weak dispatch_queue_t queue;
    __weak id block;

    @autoreleasepool {
        Owner *owner = [Owner new];
        int base = 40;

        owner.block = ^(int more) {
          return base + more;
        };
        owner.queue = dispatch_queue_create("owned", DISPATCH_QUEUE_CONCURRENT);
        owner.string = (__bridge id)string;
        owner.weak = owner.string;
        queue = owner.queue;
        block = owner.block;
        CHECK(owner.block(2) == 42);
        CHECK(queue != nil && block != nil);
        CHECK(CFEqual((__bridge CFTypeRef)owner.weak, CFSTR("made 1 by a format")));
        CFRelease(string);
        CHECK(owner.weak != nil);
        owner.string = nil;
    }
    CHECK(block == nil && queue == nil);
    return failures;
}
