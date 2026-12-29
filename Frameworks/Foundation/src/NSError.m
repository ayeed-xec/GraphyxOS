/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

#include <dispatch/dispatch.h>

NSErrorDomain const NSCocoaErrorDomain = @"NSCocoaErrorDomain";
NSErrorDomain const NSPOSIXErrorDomain = @"NSPOSIXErrorDomain";
NSErrorDomain const NSOSStatusErrorDomain = @"NSOSStatusErrorDomain";
NSErrorDomain const NSMachErrorDomain = @"NSMachErrorDomain";

NSErrorUserInfoKey const NSUnderlyingErrorKey = @"NSUnderlyingError";
NSErrorUserInfoKey const NSLocalizedDescriptionKey = @"NSLocalizedDescription";
NSErrorUserInfoKey const NSLocalizedFailureReasonErrorKey = @"NSLocalizedFailureReason";
NSErrorUserInfoKey const NSLocalizedRecoverySuggestionErrorKey = @"NSLocalizedRecoverySuggestion";
NSErrorUserInfoKey const NSLocalizedRecoveryOptionsErrorKey = @"NSLocalizedRecoveryOptions";
NSErrorUserInfoKey const NSRecoveryAttempterErrorKey = @"NSRecoveryAttempter";
NSErrorUserInfoKey const NSHelpAnchorErrorKey = @"NSHelpAnchor";
NSErrorUserInfoKey const NSFilePathErrorKey = @"NSFilePath";
NSErrorUserInfoKey const NSStringEncodingErrorKey = @"NSStringEncoding";
NSErrorUserInfoKey const NSDebugDescriptionErrorKey = @"NSDebugDescription";

/*
 * CFError.c makes the texts of an NSError too: it reads the error through the accessors below,
 * and knows what the POSIX and Mach domains call their codes.
 */
@interface NSError () {
    NSString *_domain;
    NSInteger _code;
    NSDictionary *_userInfo;
}
@end

/* Every error without user information has this one. It becomes an NSDictionary when Foundation
   has the class. */
static NSDictionary *EmptyDictionary(void)
{
    static dispatch_once_t once;
    static CFDictionaryRef empty;

    dispatch_once(&once, ^{
      empty = CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                 &kCFTypeDictionaryValueCallBacks);
    });
    return (NSDictionary *)empty;
}

static id UserInfoValue(NSError *error, NSString *key)
{
    return (id)CFDictionaryGetValue((CFDictionaryRef)[error userInfo], (CFStringRef)key);
}

@implementation NSError

- (instancetype)initWithDomain:(NSErrorDomain)domain
                          code:(NSInteger)code
                      userInfo:(nullable NSDictionary *)dict
{
    if ((self = [super init]) == nil)
        return nil;
    if (domain == nil) {
        [self release];
        _NSRaise(NSInvalidArgumentException, @"*** -[NSError %s]: nil domain", sel_getName(_cmd));
    }
    _domain = [domain copy];
    _code = code;
    _userInfo = dict == nil ? [(id)EmptyDictionary() retain]
                            : (NSDictionary *)CFDictionaryCreateCopy(kCFAllocatorDefault,
                                                                     (CFDictionaryRef)dict);
    return self;
}

+ (instancetype)errorWithDomain:(NSErrorDomain)domain
                           code:(NSInteger)code
                       userInfo:(nullable NSDictionary *)dict
{
    return [[[self alloc] initWithDomain:domain code:code userInfo:dict] autorelease];
}

- (void)dealloc
{
    [_domain release];
    [(id)_userInfo release];
    [super dealloc];
}

- (NSErrorDomain)domain
{
    return _domain;
}

- (NSInteger)code
{
    return _code;
}

/* An error of a subclass that does not call the initializer above has an empty one as well. */
- (NSDictionary *)userInfo
{
    return _userInfo != nil ? _userInfo : EmptyDictionary();
}

- (NSString *)localizedDescription
{
    return (NSString *)CFAutorelease(_CFErrorCreateLocalizedDescription((CFErrorRef)self));
}

- (nullable NSString *)localizedFailureReason
{
    return [(NSString *)_CFErrorCreateLocalizedFailureReason((CFErrorRef)self) autorelease];
}

- (nullable NSString *)localizedRecoverySuggestion
{
    return [(NSString *)_CFErrorCreateLocalizedRecoverySuggestion((CFErrorRef)self) autorelease];
}

- (nullable NSArray *)localizedRecoveryOptions
{
    return UserInfoValue(self, NSLocalizedRecoveryOptionsErrorKey);
}

- (nullable id)recoveryAttempter
{
    return UserInfoValue(self, NSRecoveryAttempterErrorKey);
}

- (nullable NSString *)helpAnchor
{
    return UserInfoValue(self, NSHelpAnchorErrorKey);
}

- (NSString *)description
{
    return (NSString *)CFAutorelease(_CFErrorCreateDebugDescription((CFErrorRef)self));
}

- (BOOL)isEqual:(nullable id)object
{
    NSError *const other = object;

    if (object == self)
        return YES;
    return [object isKindOfClass:[NSError class]] && [self code] == [other code] &&
           [[self domain] isEqualToString:[other domain]] &&
           CFEqual((CFDictionaryRef)[self userInfo], (CFDictionaryRef)[other userInfo]);
}

- (NSUInteger)hash
{
    return [[self domain] hash] + (NSUInteger)[self code];
}

- (CFTypeID)_cfTypeID
{
    return CFErrorGetTypeID();
}

/* An error does not change. */
- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end
