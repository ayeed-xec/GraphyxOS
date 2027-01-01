/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The string constants. That each value is macOS's is not measured (R350). */

#include "QuartzCorePrivate.h"

CAMediaTimingFillMode const kCAFillModeForwards = @"forwards";
CAMediaTimingFillMode const kCAFillModeBackwards = @"backwards";
CAMediaTimingFillMode const kCAFillModeBoth = @"both";
CAMediaTimingFillMode const kCAFillModeRemoved = @"removed";

CAMediaTimingFunctionName const kCAMediaTimingFunctionLinear = @"linear";
CAMediaTimingFunctionName const kCAMediaTimingFunctionEaseIn = @"easeIn";
CAMediaTimingFunctionName const kCAMediaTimingFunctionEaseOut = @"easeOut";
CAMediaTimingFunctionName const kCAMediaTimingFunctionEaseInEaseOut = @"easeInEaseOut";
CAMediaTimingFunctionName const kCAMediaTimingFunctionDefault = @"default";

CAValueFunctionName const kCAValueFunctionRotateX = @"rotateX";
CAValueFunctionName const kCAValueFunctionRotateY = @"rotateY";
CAValueFunctionName const kCAValueFunctionRotateZ = @"rotateZ";
CAValueFunctionName const kCAValueFunctionScale = @"scale";
CAValueFunctionName const kCAValueFunctionScaleX = @"scaleX";
CAValueFunctionName const kCAValueFunctionScaleY = @"scaleY";
CAValueFunctionName const kCAValueFunctionScaleZ = @"scaleZ";
CAValueFunctionName const kCAValueFunctionTranslate = @"translate";
CAValueFunctionName const kCAValueFunctionTranslateX = @"translateX";
CAValueFunctionName const kCAValueFunctionTranslateY = @"translateY";
CAValueFunctionName const kCAValueFunctionTranslateZ = @"translateZ";

CALayerContentsGravity const kCAGravityCenter = @"center";
CALayerContentsGravity const kCAGravityTop = @"top";
CALayerContentsGravity const kCAGravityBottom = @"bottom";
CALayerContentsGravity const kCAGravityLeft = @"left";
CALayerContentsGravity const kCAGravityRight = @"right";
CALayerContentsGravity const kCAGravityTopLeft = @"topLeft";
CALayerContentsGravity const kCAGravityTopRight = @"topRight";
CALayerContentsGravity const kCAGravityBottomLeft = @"bottomLeft";
CALayerContentsGravity const kCAGravityBottomRight = @"bottomRight";
CALayerContentsGravity const kCAGravityResize = @"resize";
CALayerContentsGravity const kCAGravityResizeAspect = @"resizeAspect";
CALayerContentsGravity const kCAGravityResizeAspectFill = @"resizeAspectFill";

CALayerContentsFormat const kCAContentsFormatRGBA8Uint = @"RGBA8";
CALayerContentsFormat const kCAContentsFormatRGBA16Float = @"RGBAh";
CALayerContentsFormat const kCAContentsFormatGray8Uint = @"Gray8";

CALayerContentsFilter const kCAFilterNearest = @"nearest";
CALayerContentsFilter const kCAFilterLinear = @"linear";
CALayerContentsFilter const kCAFilterTrilinear = @"trilinear";

CALayerCornerCurve const kCACornerCurveCircular = @"circular";
CALayerCornerCurve const kCACornerCurveContinuous = @"continuous";

NSString *const kCAOnOrderIn = @"onOrderIn";
NSString *const kCAOnOrderOut = @"onOrderOut";
NSString *const kCATransition = @"transition";

NSString *const kCATransactionAnimationDuration = @"animationDuration";
NSString *const kCATransactionDisableActions = @"disableActions";
NSString *const kCATransactionAnimationTimingFunction = @"animationTimingFunction";
NSString *const kCATransactionCompletionBlock = @"completionBlock";

CAAnimationCalculationMode const kCAAnimationLinear = @"linear";
CAAnimationCalculationMode const kCAAnimationDiscrete = @"discrete";
CAAnimationCalculationMode const kCAAnimationPaced = @"paced";
CAAnimationCalculationMode const kCAAnimationCubic = @"cubic";
CAAnimationCalculationMode const kCAAnimationCubicPaced = @"cubicPaced";
CAAnimationRotationMode const kCAAnimationRotateAuto = @"auto";
CAAnimationRotationMode const kCAAnimationRotateAutoReverse = @"autoReverse";

CATransitionType const kCATransitionFade = @"fade";
CATransitionType const kCATransitionMoveIn = @"moveIn";
CATransitionType const kCATransitionPush = @"push";
CATransitionType const kCATransitionReveal = @"reveal";
CATransitionSubtype const kCATransitionFromRight = @"fromRight";
CATransitionSubtype const kCATransitionFromLeft = @"fromLeft";
CATransitionSubtype const kCATransitionFromTop = @"fromTop";
CATransitionSubtype const kCATransitionFromBottom = @"fromBottom";
