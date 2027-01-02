/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef QUARTZCORE_CAVALUEFUNCTION_H
#define QUARTZCORE_CAVALUEFUNCTION_H

#include <QuartzCore/CABase.h>

#ifdef __OBJC__
NS_ASSUME_NONNULL_BEGIN

typedef NSString *CAValueFunctionName CA_STRING_ENUM;

/* Makes a transform from the number, or the three numbers, that an animation gives. */
CA_CLASS @interface CAValueFunction : NSObject {
  @private
    NSString *_name;
}
+ (nullable instancetype)functionWithName:(CAValueFunctionName)name;
@property(readonly) CAValueFunctionName name;
@end

CA_EXTERN CAValueFunctionName const kCAValueFunctionRotateX;
CA_EXTERN CAValueFunctionName const kCAValueFunctionRotateY;
CA_EXTERN CAValueFunctionName const kCAValueFunctionRotateZ;
CA_EXTERN CAValueFunctionName const kCAValueFunctionScale;
CA_EXTERN CAValueFunctionName const kCAValueFunctionScaleX;
CA_EXTERN CAValueFunctionName const kCAValueFunctionScaleY;
CA_EXTERN CAValueFunctionName const kCAValueFunctionScaleZ;
CA_EXTERN CAValueFunctionName const kCAValueFunctionTranslate;
CA_EXTERN CAValueFunctionName const kCAValueFunctionTranslateX;
CA_EXTERN CAValueFunctionName const kCAValueFunctionTranslateY;
CA_EXTERN CAValueFunctionName const kCAValueFunctionTranslateZ;

NS_ASSUME_NONNULL_END
#endif

#endif
