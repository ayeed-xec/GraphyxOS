/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSUUID_H
#define FOUNDATION_NSUUID_H

#include <Foundation/NSObjCRuntime.h>
#include <Foundation/NSObject.h>
#include <uuid/uuid.h>

NS_ASSUME_NONNULL_BEGIN

NS_AVAILABLE_MAC(10.8)
@interface NSUUID : NSObject <NSCopying>
+ (instancetype)UUID;
- (instancetype)init NS_DESIGNATED_INITIALIZER;
- (nullable instancetype)initWithUUIDString:(NSString *)string;
- (instancetype)initWithUUIDBytes:(const uuid_t _Nullable)bytes;
- (void)getUUIDBytes:(uuid_t _Nonnull)uuid;
- (NSComparisonResult)compare:(NSUUID *)otherUUID NS_AVAILABLE_MAC(12.0);
@property(readonly, copy) NSString *UUIDString;
@end

NS_ASSUME_NONNULL_END

#endif
