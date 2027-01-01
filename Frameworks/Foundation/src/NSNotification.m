/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

/* The abstract class raises from its initializers, and the concrete one has no state above
   it to set up. */
#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

@interface NSConcreteNotification : NSNotification {
    NSString *_name;
    id _object;
    NSDictionary *_userInfo;
}
- (instancetype)initWithName:(NSString *)name object:(id)object userInfo:(NSDictionary *)userInfo;
@end

@implementation NSNotification

+ (id)allocWithZone:(NSZone *)zone
{
    if (self == [NSNotification class])
        return class_createInstance([NSConcreteNotification class], 0);
    return [super allocWithZone:zone];
}

- (instancetype)init
{
    _NSRaise(NSGenericException, @"*** -[%s init]: should never be used",
             object_getClassName(self));
}

- (instancetype)initWithName:(NSNotificationName)name
                      object:(id)object
                    userInfo:(NSDictionary *)userInfo
{
    _NSRaise(NSInvalidArgumentException,
             @"*** initialization method -initWithName:object:userInfo: cannot be sent to an "
             @"abstract object of class %s: Create a concrete instance!",
             object_getClassName(self));
}

+ (instancetype)notificationWithName:(NSNotificationName)aName object:(id)anObject
{
    return [[[self alloc] initWithName:aName object:anObject userInfo:nil] autorelease];
}

+ (instancetype)notificationWithName:(NSNotificationName)aName
                              object:(id)anObject
                            userInfo:(NSDictionary *)aUserInfo
{
    return [[[self alloc] initWithName:aName object:anObject userInfo:aUserInfo] autorelease];
}

- (NSNotificationName)name
{
    _NSRaise(NSInvalidArgumentException,
             @"*** -name only defined for abstract class.  Define -[%s name]!",
             object_getClassName(self));
}

- (id)object
{
    _NSRaise(NSInvalidArgumentException,
             @"*** -object only defined for abstract class.  Define -[%s object]!",
             object_getClassName(self));
}

- (NSDictionary *)userInfo
{
    _NSRaise(NSInvalidArgumentException,
             @"*** -userInfo only defined for abstract class.  Define -[%s userInfo]!",
             object_getClassName(self));
}

- (id)copyWithZone:(NSZone *)zone
{
    return [self retain];
}

- (NSString *)description
{
    NSMutableString *const text = [NSMutableString
        stringWithFormat:@"%s %p {name = %@", object_getClassName(self), self, [self name]];

    if ([self object] != nil)
        [text appendFormat:@"; object = %@", [self object]];
    if ([self userInfo] != nil)
        [text appendFormat:@"; userInfo = %@", [self userInfo]];
    [text appendString:@"}"];
    return text;
}

- (NSString *)debugDescription
{
    return [self description];
}

- (BOOL)isEqual:(id)other
{
    if (self == other)
        return YES;
    if (![other isKindOfClass:[NSNotification class]])
        return NO;
    NSNotification *const that = other;

    if ([[self name] isEqual:[that name]] == NO)
        return NO;
    if ([self object] != [that object])
        return NO;
    NSDictionary *const mine = [self userInfo], *const theirs = [that userInfo];
    if (mine == theirs)
        return YES;
    if (mine == nil || theirs == nil)
        return NO;
    return [mine isEqual:theirs];
}

- (NSUInteger)hash
{
    return [[self name] hash];
}

@end

@implementation NSConcreteNotification

- (instancetype)initWithName:(NSString *)name object:(id)object userInfo:(NSDictionary *)userInfo
{
    if (name == nil) {
        [self release];
        return nil;
    }
    _name = [name copy];
    _object = [object retain];
    _userInfo = [userInfo retain];
    return self;
}

- (void)dealloc
{
    [_name release];
    [_object release];
    [_userInfo release];
    [super dealloc];
}

- (NSString *)name
{
    return _name;
}

- (id)object
{
    return _object;
}

- (NSDictionary *)userInfo
{
    return _userInfo;
}

@end
