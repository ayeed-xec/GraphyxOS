/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSBlock, the class above every block. libclosure defines the classes of stack, heap
 * and global blocks below NSObject, and its data.m leaves it to CoreFoundation to put
 * NSBlock between them when it starts. It gives a block -copy, so a property or a
 * collection can keep one.
 */

#include "CoreFoundation_Prefix.h"

#include "CFInternal.h"
#include <Block.h>
#include <Block_private.h>

@interface NSBlock : NSObject
- (void)invoke;
@end

@implementation NSBlock

+ (id)allocWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return nil; /* The compiler makes blocks. */
}

- (id)copy
{
    return (id)_Block_copy((const void *)self);
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return (id)_Block_copy((const void *)self);
}

- (void)invoke
{
    ((void (^)(void))self)();
}

@end

/* What the runtime keeps beside a block ends with it: its weak references become nil. */
static void destructBlock(const void *block)
{
    objc_destructInstance((id)block);
}

CF_PRIVATE void __CFInitializeBlocks(void)
{
    /* libdispatch set these for a process with libSystem alone, where the last does nothing. */
    static const Block_callbacks_RR callbacks = {
        sizeof(callbacks),
        (void (*)(const void *))objc_retain,
        (void (*)(const void *))objc_release,
        destructBlock,
    };
    static const char *const names[] = {
        "__NSStackBlock__",
        "__NSMallocBlock__",
        "__NSAutoBlock__",
        "__NSGlobalBlock__",
    };
    Class const parent = [NSBlock class];

    _Block_use_RR2(&callbacks);
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        Class const block = objc_lookUpClass(names[i]);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        if (block != Nil)
            class_setSuperclass(block, parent);
#pragma clang diagnostic pop
    }
}
