/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSException, which libobjc throws and catches as any object, and what a process says
 * before an exception that nothing caught ends it.
 */

#include "CoreFoundation_Prefix.h"

#include "CFInternal.h"
#include "CFLogUtilities.h"
#include <objc/objc-exception.h>

@implementation NSException

+ (NSException *)exceptionWithName:(NSString *)name
                            reason:(NSString *)reason
                          userInfo:(NSDictionary *)userInfo
{
    return [[[self alloc] initWithName:name reason:reason userInfo:userInfo] autorelease];
}

+ (void)raise:(NSString *)name format:(NSString *)format, ...
{
    va_list arguments;

    va_start(arguments, format);
    [self raise:name format:format arguments:arguments];
    va_end(arguments);
}

+ (void)raise:(NSString *)name format:(NSString *)format arguments:(va_list)arguments
{
    CFStringRef const reason = CFStringCreateWithFormatAndArguments(kCFAllocatorSystemDefault, NULL,
                                                                    (CFStringRef)format, arguments);
    NSException *const exception = [self exceptionWithName:name
                                                    reason:(NSString *)reason
                                                  userInfo:nil];

    CFRelease(reason);
    [exception raise];
}

- (id)initWithName:(NSString *)name reason:(NSString *)reason userInfo:(NSDictionary *)userInfo
{
    if ((self = [super init]) != nil) {
        _name = name != nil
                    ? (NSString *)CFStringCreateCopy(kCFAllocatorSystemDefault, (CFStringRef)name)
                    : nil;
        _reason = reason != nil ? (NSString *)CFStringCreateCopy(kCFAllocatorSystemDefault,
                                                                 (CFStringRef)reason)
                                : nil;
        _userInfo = [userInfo retain];
    }
    return self;
}

- (void)dealloc
{
    [_name release];
    [_reason release];
    [_userInfo release];
    [super dealloc];
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [self retain]; /* It never changes. */
}

- (NSString *)name
{
    return _name;
}

- (NSString *)reason
{
    return _reason;
}

- (NSDictionary *)userInfo
{
    return _userInfo;
}

- (void)raise
{
    objc_exception_throw(self);
}

- (NSString *)description
{
    return _reason != nil ? _reason : _name;
}

@end

static objc_uncaught_exception_handler previousHandler;

static void handleUncaught(id exception)
{
    if ([exception isKindOfClass:[NSException class]]) {
        NSException *const e = (NSException *)exception;
        CFLog(kCFLogLevelCritical,
              CFSTR("*** Terminating app due to uncaught exception '%@', reason: '%@'"), [e name],
              [e reason]);
    }
    else {
        CFLog(kCFLogLevelCritical,
              CFSTR("*** Terminating app due to uncaught exception of class '%s'"),
              object_getClassName(exception));
    }
    if (previousHandler != NULL)
        previousHandler(exception);
}

CF_PRIVATE void __CFInitializeExceptions(void)
{
    previousHandler = objc_setUncaughtExceptionHandler(handleUncaught);
}
