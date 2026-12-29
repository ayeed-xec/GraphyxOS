/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSEXCEPTION_H
#define FOUNDATION_NSEXCEPTION_H

#include <Foundation/NSAssertionHandler.h>
#include <Foundation/NSObjCRuntime.h>
#include <Foundation/NSObject.h>

NS_ASSUME_NONNULL_BEGIN

@class NSString, NSDictionary;

typedef NSString *NSExceptionName NS_EXTENSIBLE_STRING_ENUM;

FOUNDATION_EXPORT NSExceptionName const NSGenericException;
FOUNDATION_EXPORT NSExceptionName const NSRangeException;
FOUNDATION_EXPORT NSExceptionName const NSInvalidArgumentException;
FOUNDATION_EXPORT NSExceptionName const NSInternalInconsistencyException;
FOUNDATION_EXPORT NSExceptionName const NSMallocException;
FOUNDATION_EXPORT NSExceptionName const NSObjectInaccessibleException;
FOUNDATION_EXPORT NSExceptionName const NSUnderflowException;
FOUNDATION_EXPORT NSExceptionName const NSParseErrorException;
FOUNDATION_EXPORT NSExceptionName const NSFileHandleOperationException;

@interface NSException : NSObject <NSCopying> {
  @package
    NSString *_name;
    NSString *_reason;
    NSDictionary *_userInfo;
}
+ (NSException *)exceptionWithName:(NSString *)name
                            reason:(nullable NSString *)reason
                          userInfo:(nullable NSDictionary *)userInfo;
- (instancetype)initWithName:(NSString *)aName
                      reason:(nullable NSString *)aReason
                    userInfo:(nullable NSDictionary *)aUserInfo NS_DESIGNATED_INITIALIZER;
- (NSString *)name;
- (nullable NSString *)reason;
- (nullable NSDictionary *)userInfo;
- (void)raise NS_SWIFT_UNAVAILABLE("");
+ (void)raise:(NSString *)name format:(NSString *)format, ... NS_FORMAT_FUNCTION(2, 3);
+ (void)raise:(NSString *)name
       format:(NSString *)format
    arguments:(va_list)argList NS_FORMAT_FUNCTION(2, 0);
- (id)copyWithZone:(nullable NSZone *)zone;
@end

#define NSAssert(condition, desc, ...)                                                             \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            [[NSAssertionHandler currentHandler]                                                   \
                handleFailureInMethod:_cmd                                                         \
                               object:self                                                         \
                                 file:[NSString stringWithUTF8String:__FILE__]                     \
                           lineNumber:__LINE__                                                     \
                          description:(desc), ##__VA_ARGS__];                                      \
        }                                                                                          \
    } while (0)

#define NSCAssert(condition, desc, ...)                                                            \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            [[NSAssertionHandler currentHandler]                                                   \
                handleFailureInFunction:[NSString stringWithUTF8String:__PRETTY_FUNCTION__]        \
                                   file:[NSString stringWithUTF8String:__FILE__]                   \
                             lineNumber:__LINE__                                                   \
                            description:(desc), ##__VA_ARGS__];                                    \
        }                                                                                          \
    } while (0)

#define NSAssert1(cond, desc, a1) NSAssert(cond, desc, a1)
#define NSAssert2(cond, desc, a1, a2) NSAssert(cond, desc, a1, a2)
#define NSAssert3(cond, desc, a1, a2, a3) NSAssert(cond, desc, a1, a2, a3)
#define NSAssert4(cond, desc, a1, a2, a3, a4) NSAssert(cond, desc, a1, a2, a3, a4)
#define NSAssert5(cond, desc, a1, a2, a3, a4, a5) NSAssert(cond, desc, a1, a2, a3, a4, a5)
#define NSCAssert1(cond, desc, a1) NSCAssert(cond, desc, a1)
#define NSCAssert2(cond, desc, a1, a2) NSCAssert(cond, desc, a1, a2)
#define NSCAssert3(cond, desc, a1, a2, a3) NSCAssert(cond, desc, a1, a2, a3)
#define NSCAssert4(cond, desc, a1, a2, a3, a4) NSCAssert(cond, desc, a1, a2, a3, a4)
#define NSCAssert5(cond, desc, a1, a2, a3, a4, a5) NSCAssert(cond, desc, a1, a2, a3, a4, a5)

#define NSParameterAssert(condition)                                                               \
    NSAssert(condition, @"Invalid parameter not satisfying: %s", #condition)
#define NSCParameterAssert(condition)                                                              \
    NSCAssert(condition, @"Invalid parameter not satisfying: %s", #condition)

NS_ASSUME_NONNULL_END

#endif
