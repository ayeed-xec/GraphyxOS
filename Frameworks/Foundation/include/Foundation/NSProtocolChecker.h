/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSPROTOCOLCHECKER_H
#define FOUNDATION_NSPROTOCOLCHECKER_H

#include <Foundation/NSProxy.h>

NS_ASSUME_NONNULL_BEGIN

@class Protocol;

/* A proxy that passes on the methods of one protocol only: the methods it requires, and the
   optional ones its target implements. Every other selector raises NSInvalidArgumentException.
   The checker retains its target until it is released. */
@interface NSProtocolChecker : NSProxy

@property(readonly, nullable) Protocol *protocol;
@property(readonly, nullable) id target;

+ (id)protocolCheckerWithTarget:(nullable id)anObject protocol:(nullable Protocol *)aProtocol;
- (instancetype)initWithTarget:(nullable id)anObject protocol:(nullable Protocol *)aProtocol;

@end

NS_ASSUME_NONNULL_END

#endif /* FOUNDATION_NSPROTOCOLCHECKER_H */
