/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef QUARTZCORE_CAMEDIATIMING_H
#define QUARTZCORE_CAMEDIATIMING_H

#include <QuartzCore/CABase.h>

#ifdef __OBJC__
NS_ASSUME_NONNULL_BEGIN

typedef NSString *CAMediaTimingFillMode CA_STRING_ENUM;

/* How a layer or an animation makes its time from its parent's:
   (parent's - beginTime) * speed + timeOffset. */
@protocol CAMediaTiming
@property CFTimeInterval beginTime;
@property CFTimeInterval duration;
@property float speed;
@property CFTimeInterval timeOffset;
@property float repeatCount;
@property CFTimeInterval repeatDuration;
@property BOOL autoreverses;
@property(copy) CAMediaTimingFillMode fillMode;
@end

CA_EXTERN CAMediaTimingFillMode const kCAFillModeForwards;
CA_EXTERN CAMediaTimingFillMode const kCAFillModeBackwards;
CA_EXTERN CAMediaTimingFillMode const kCAFillModeBoth;
CA_EXTERN CAMediaTimingFillMode const kCAFillModeRemoved;

NS_ASSUME_NONNULL_END
#endif

#endif
