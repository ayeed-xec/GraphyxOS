/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#pragma clang diagnostic ignored "-Wincomplete-implementation"
#pragma clang diagnostic ignored "-Wobjc-protocol-method-implementation"

@protocol _NSFoundationCopying <NSObject>
- (id)copyWithZone:(nullable NSZone *)zone;
- (id)mutableCopyWithZone:(nullable NSZone *)zone;
@end

@implementation NSObject (NSObject)

- (NSString *)debugDescription
{
    return [self description];
}

- (id)copy
{
    return [(id<_NSFoundationCopying>)self copyWithZone:NULL];
}

- (id)mutableCopy
{
    return [(id<_NSFoundationCopying>)self mutableCopyWithZone:NULL];
}

@end
