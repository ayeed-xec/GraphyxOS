/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSNULL_H
#define FOUNDATION_NSNULL_H

#include <Foundation/NSObject.h>

NS_ASSUME_NONNULL_BEGIN

@interface NSNull : NSObject <NSCopying, NSMutableCopying>
+ (NSNull *)null;
@end

NS_ASSUME_NONNULL_END

#endif
