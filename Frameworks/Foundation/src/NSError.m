/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

#include <string.h>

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

@protocol _NSDictionaryLookup <NSObject>
- (id)objectForKey:(id)key;
@end

@interface NSError () {
    NSString *_domain;
    NSInteger _code;
    NSDictionary *_userInfo;
}
@end

@implementation NSError

- (instancetype)initWithDomain:(NSErrorDomain)domain
                          code:(NSInteger)code
                      userInfo:(nullable NSDictionary *)dict
{
    self = [super init];
    if (self == nil) {
        return nil;
    }
    if (domain == nil) {
        [self release];
        [NSException raise:NSInvalidArgumentException
                    format:@"*** -[NSError initWithDomain:code:userInfo:]: nil argument"];
        return nil;
    }
    _domain = [domain copy];
    _code = code;
    _userInfo = [(id)dict retain];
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
    [_userInfo release];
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

- (nullable NSDictionary *)userInfo
{
    return _userInfo;
}

- (id)objectForKey:(id)key
{
    if (_userInfo == nil) {
        return nil;
    }
    return [(id<_NSDictionaryLookup>)_userInfo objectForKey:key];
}

- (nullable NSString *)localizedDescription
{
    NSString *description = [self objectForKey:NSLocalizedDescriptionKey];
    if (description != nil) {
        return description;
    }
    return [NSString stringWithFormat:@"The operation couldn\u2019t be completed. (%@ error %ld.)",
                                      _domain, (long)_code];
}

- (nullable NSString *)localizedFailureReason
{
    return [self objectForKey:NSLocalizedFailureReasonErrorKey];
}

- (nullable NSString *)localizedRecoverySuggestion
{
    return [self objectForKey:NSLocalizedRecoverySuggestionErrorKey];
}

- (nullable NSArray *)localizedRecoveryOptions
{
    return [self objectForKey:NSLocalizedRecoveryOptionsErrorKey];
}

- (nullable id)recoveryAttempter
{
    return [self objectForKey:NSRecoveryAttempterErrorKey];
}

- (nullable NSString *)helpAnchor
{
    return [self objectForKey:NSHelpAnchorErrorKey];
}

- (NSError *)errorByAddingUserInfo:(NSDictionary *)userInfo
{
    if (_userInfo == nil) {
        return [NSError errorWithDomain:_domain code:_code userInfo:userInfo];
    }
    return [NSError errorWithDomain:_domain
                               code:_code
                           userInfo:userInfo != nil ? userInfo : _userInfo];
}

- (NSError *)errorWithUserInfo:(nullable NSDictionary *)userInfo
{
    return [NSError errorWithDomain:_domain code:_code userInfo:userInfo];
}

- (NSString *)description
{
    CFMutableStringRef text = CFStringCreateMutable(kCFAllocatorDefault, 0);
    CFStringAppendFormat(text, NULL, CFSTR("Error Domain=%@ Code=%ld \"%@\""), (CFStringRef)_domain,
                         (long)_code, (CFStringRef)[self localizedDescription]);
    if (_userInfo != nil) {
        CFStringAppend(text, CFSTR(" UserInfo={"));
        BOOL first = YES;
        NSString *keys[] = {
            NSLocalizedRecoverySuggestionErrorKey,
            NSLocalizedDescriptionKey,
            NSLocalizedFailureReasonErrorKey,
            NSDebugDescriptionErrorKey,
            NSFilePathErrorKey,
            NSLocalizedRecoveryOptionsErrorKey,
            NSHelpAnchorErrorKey,
            NSStringEncodingErrorKey,
            NSRecoveryAttempterErrorKey,
            NSUnderlyingErrorKey,
        };
        for (NSUInteger index = 0; index < sizeof(keys) / sizeof(keys[0]); index++) {
            id value = [self objectForKey:keys[index]];
            if (value == nil) {
                continue;
            }
            if (!first) {
                CFStringAppend(text, CFSTR(", "));
            }
            first = NO;
            CFStringRef description;
            if (index == sizeof(keys) / sizeof(keys[0]) - 1) {
                description =
                    CFStringCreateWithFormat(kCFAllocatorDefault, NULL, CFSTR("%p {%@}"),
                                             (void *)value, (CFStringRef)[value description]);
            }
            else {
                description = CFStringCreateWithFormat(kCFAllocatorDefault, NULL, CFSTR("%@"),
                                                       (CFStringRef)[value description]);
            }
            CFStringAppendFormat(text, NULL, CFSTR("%@=%@"), (CFStringRef)keys[index], description);
            CFRelease(description);
        }
        CFStringAppend(text, CFSTR("}"));
    }
    return (NSString *)CFAutorelease(text);
}

- (BOOL)isEqual:(nullable id)object
{
    if (object == self) {
        return YES;
    }
    if (object == nil || ![object isKindOfClass:[NSError class]]) {
        return NO;
    }
    NSError *other = (NSError *)object;
    if (_code != other->_code || ![_domain isEqualToString:other->_domain]) {
        return NO;
    }
    if (_userInfo == other->_userInfo) {
        return YES;
    }
    if (_userInfo == nil || other->_userInfo == nil) {
        return NO;
    }
    return [(id)_userInfo isEqual:(id)other->_userInfo];
}

- (NSUInteger)hash
{
    return [_domain hash] ^ (NSUInteger)_code;
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [[NSError alloc] initWithDomain:_domain code:_code userInfo:_userInfo];
}

@end
