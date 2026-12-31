/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The class of what CFErrorCreate makes (ADR-500). NSError, which is Foundation's, becomes its
 * superclass in __CFInitializeObjC and has the methods that this does not.
 */

#include "CFCollections.h"

#include "CFError_Private.h"

@implementation __NSCFError

CF_STORAGE_LIFECYCLE(_kCFRuntimeIDCFError)

/* A program's [[error class] alloc] gets what NSError gives. */
+ (id)allocWithZone:(struct _NSZone *)zone
{
    return [[__NSCFError superclass] allocWithZone:zone];
}

- (NSString *)domain
{
    return (NSString *)CFErrorGetDomain((CFErrorRef)self);
}

- (NSInteger)code
{
    return CFErrorGetCode((CFErrorRef)self);
}

- (NSDictionary *)userInfo
{
    return [(NSDictionary *)CFErrorCopyUserInfo((CFErrorRef)self) autorelease];
}

/* The three that CFError makes also without Foundation. */
- (NSString *)localizedDescription
{
    return [(NSString *)CFErrorCopyDescription((CFErrorRef)self) autorelease];
}

- (NSString *)localizedFailureReason
{
    return [(NSString *)CFErrorCopyFailureReason((CFErrorRef)self) autorelease];
}

- (NSString *)localizedRecoverySuggestion
{
    return [(NSString *)CFErrorCopyRecoverySuggestion((CFErrorRef)self) autorelease];
}

- (NSString *)description
{
    return [(NSString *)_CFErrorCreateDebugDescription((CFErrorRef)self) autorelease];
}

- (BOOL)isEqual:(id)object
{
    return object == self || (object != nil && CFEqual((CFTypeRef)self, (CFTypeRef)object));
}

- (NSUInteger)hash
{
    return CFHash((CFTypeRef)self);
}

/* An error does not change. */
- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end
