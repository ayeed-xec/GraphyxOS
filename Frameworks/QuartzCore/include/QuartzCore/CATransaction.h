/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef QUARTZCORE_CATRANSACTION_H
#define QUARTZCORE_CATRANSACTION_H

#include <QuartzCore/CABase.h>

#ifdef __OBJC__
@class CAMediaTimingFunction;

NS_ASSUME_NONNULL_BEGIN

/* Groups changes to layers, on the calling thread. */
CA_CLASS @interface CATransaction : NSObject
+ (void)begin;
+ (void)commit;
+ (void)flush;
+ (void)lock;
+ (void)unlock;
+ (CFTimeInterval)animationDuration;
+ (void)setAnimationDuration:(CFTimeInterval)dur;
+ (nullable CAMediaTimingFunction *)animationTimingFunction;
+ (void)setAnimationTimingFunction:(nullable CAMediaTimingFunction *)function;
+ (BOOL)disableActions;
+ (void)setDisableActions:(BOOL)flag;
+ (nullable void (^)(void))completionBlock;
+ (void)setCompletionBlock:(nullable void (^)(void))block;
+ (nullable id)valueForKey:(NSString *)key;
+ (void)setValue:(nullable id)anObject forKey:(NSString *)key;
@end

CA_EXTERN NSString *const kCATransactionAnimationDuration;
CA_EXTERN NSString *const kCATransactionDisableActions;
CA_EXTERN NSString *const kCATransactionAnimationTimingFunction;
CA_EXTERN NSString *const kCATransactionCompletionBlock;

NS_ASSUME_NONNULL_END
#endif

#endif
