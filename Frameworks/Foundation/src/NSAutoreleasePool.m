/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include <objc/objc-internal.h>

@implementation NSAutoreleasePool

+ (void)addObject:(id)anObject
{
    objc_autorelease(anObject);
}

- (instancetype)init
{
    self = [super init];
    if (self != nil) {
        _token = objc_autoreleasePoolPush();
    }
    return self;
}

- (void)drain
{
    [self release];
}

- (oneway void)release
{
    void *token = _token;
    _token = NULL;
    if (token != NULL) {
        objc_autoreleasePoolPop(token);
    }
    [super release];
}

@end
