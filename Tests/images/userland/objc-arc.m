/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the compiler asks of the runtime with ARC. */

#include "objc.h"

#include <dispatch/dispatch.h>
#include <objc/NSObject.h>

@interface Counted : NSObject
@end

/* The block is not a property: the setter of one sends it -copyWithZone:, a method of
 * NSBlock, which CoreFoundation puts above the classes of blocks. */
@interface Node : Counted {
  @public
    int (^block)(void);
}
@property(strong) Node *next;
@property(weak) Node *previous;
@end

@implementation Node
@end

__attribute__((noinline)) static Node *make(void)
{
    return [Node new];
}

int arc_checks(void)
{
    __weak Node *weak;

    @autoreleasepool {
        Node *first = make();
        Node *second = make();

        /* The caller takes what a function returns without the pool. */
        CHECK(first != nil && counted_alive == 2);
        first.next = second;
        second.previous = first;
        weak = second;
        second = nil;
        CHECK(weak != nil && weak.previous == first);
        first.next = nil;
    }
    CHECK(counted_alive == 0 && weak == nil);

    @autoreleasepool {
        Node *node = make();
        __weak Node *inside = node;

        node->block = ^{
          return inside != nil ? 3 : 0;
        };
        CHECK(node->block() == 3);
    }
    CHECK(counted_alive == 0);

    @autoreleasepool {
        dispatch_queue_t queue = dispatch_queue_create("org.graphyx.arc", NULL);
        __block int ran = 0;

        dispatch_sync(queue, ^{
          ran = 1;
        });
        CHECK(ran == 1);
    }
    return finish("objc-arc");
}
