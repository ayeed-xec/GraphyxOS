/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the compiler asks of the runtime with ARC. */

#include "objc.h"

#include <dispatch/dispatch.h>
#include <objc/NSObject.h>
#include <objc/runtime.h>
#include <os/log.h>
#include <string.h>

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

    /* A log handle is an object too, and so is the one that every program shares. */
    static os_log_t kept;
    @autoreleasepool {
        os_log_t log = os_log_create("org.graphyx.arc", "test");

        kept = log;
        log = OS_LOG_DEFAULT;
        os_log_debug(log, "the shared handle");
    }
    CHECK(strcmp(object_getClassName(kept), "OS_os_log") == 0);
    CHECK(strcmp(object_getClassName(OS_LOG_DEFAULT), "OS_os_log") == 0);
    os_log_debug(kept, "a handle that was kept");
    /* One handle for a pair of names, as long as the program runs. */
    const void *address = (__bridge const void *)kept;
    kept = nil;
    CHECK((__bridge const void *)os_log_create("org.graphyx.arc", "test") == address);
    CHECK((__bridge const void *)os_log_create("org.graphyx.arc", "other") != address);
    /* The handle that logs nothing is nil, which can be kept and let go like any other. */
    __strong os_log_t disabled = OS_LOG_DISABLED;
    kept = disabled;
    os_log_error(kept, "logged nowhere");
    CHECK(kept == nil && !os_log_type_enabled(kept, OS_LOG_TYPE_ERROR));
    void (^later)(void) = ^{
      os_log_error(disabled, "logged nowhere");
    };
    later();
    return finish("objc-arc");
}
