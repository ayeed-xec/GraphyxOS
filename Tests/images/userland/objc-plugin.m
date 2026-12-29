/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What objc.m opens: a class, and a category on a class of another library. */

#include <objc/NSObject.h>

static int loaded;

__attribute__((visibility("default"))) int plugin_loaded(void)
{
    return loaded;
}

@interface Plugin : NSObject
- (int)number;
@end

@implementation Plugin
+ (void)load
{
    loaded++;
}
- (int)number
{
    return 5;
}
@end

@implementation NSObject (FromPlugin)
- (int)fromPlugin
{
    return 6;
}
@end
