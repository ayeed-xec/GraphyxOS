/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The least Objective-C program: a class, a category, one object and one message. */

#include <objc/NSObject.h>

@interface Start : NSObject
@end

@implementation Start
@end

@implementation Start (Status)
- (int)status
{
    return 0;
}
@end

int main(void)
{
    Start *const object = [Start new];
    int const status = [object status];

    [object release];
    return status;
}
