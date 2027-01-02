/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef QUARTZCORE_CAMEDIATIMINGFUNCTION_H
#define QUARTZCORE_CAMEDIATIMINGFUNCTION_H

#include <QuartzCore/CABase.h>

#ifdef __OBJC__
NS_ASSUME_NONNULL_BEGIN

typedef NSString *CAMediaTimingFunctionName CA_STRING_ENUM;

/* A cubic Bezier curve from (0,0) to (1,1). */
CA_CLASS @interface CAMediaTimingFunction : NSObject {
  @private
    float _points[4];
}
+ (instancetype)functionWithName:(CAMediaTimingFunctionName)name;
/* clang-format off */
+ (instancetype)functionWithControlPoints:(float)c1x :(float)c1y :(float)c2x :(float)c2y;
- (instancetype)initWithControlPoints:(float)c1x :(float)c1y :(float)c2x :(float)c2y;
/* clang-format on */
/* 0 and 3 are the ends of the curve. */
- (void)getControlPointAtIndex:(size_t)idx values:(float[_Nonnull 2])ptr;
@end

CA_EXTERN CAMediaTimingFunctionName const kCAMediaTimingFunctionLinear;
CA_EXTERN CAMediaTimingFunctionName const kCAMediaTimingFunctionEaseIn;
CA_EXTERN CAMediaTimingFunctionName const kCAMediaTimingFunctionEaseOut;
CA_EXTERN CAMediaTimingFunctionName const kCAMediaTimingFunctionEaseInEaseOut;
CA_EXTERN CAMediaTimingFunctionName const kCAMediaTimingFunctionDefault;

NS_ASSUME_NONNULL_END
#endif

#endif
