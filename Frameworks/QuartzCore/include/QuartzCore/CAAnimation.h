/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef QUARTZCORE_CAANIMATION_H
#define QUARTZCORE_CAANIMATION_H

#include <QuartzCore/CALayer.h>

#ifdef __OBJC__
@class CAMediaTimingFunction, CAValueFunction;
@protocol CAAnimationDelegate;

NS_ASSUME_NONNULL_BEGIN

typedef NSString *CAAnimationCalculationMode CA_STRING_ENUM;
typedef NSString *CAAnimationRotationMode CA_STRING_ENUM;
typedef NSString *CATransitionType CA_STRING_ENUM;
typedef NSString *CATransitionSubtype CA_STRING_ENUM;

CA_CLASS @interface CAAnimation : NSObject<NSCopying, CAMediaTiming, CAAction> {
  @private
    NSMutableDictionary *_values;
    struct ca_media *_media;
}
+ (instancetype)animation;
+ (nullable id)defaultValueForKey:(NSString *)key;
- (BOOL)shouldArchiveValueForKey:(NSString *)key;
- (nullable id)valueForKey:(NSString *)key;
- (void)setValue:(nullable id)value forKey:(NSString *)key;
@property(nullable, strong) CAMediaTimingFunction *timingFunction;
/* Held strongly. */
@property(nullable, strong) id<CAAnimationDelegate> delegate;
@property(getter=isRemovedOnCompletion) BOOL removedOnCompletion;
@end

@protocol CAAnimationDelegate <NSObject>
@optional
- (void)animationDidStart:(CAAnimation *)anim;
- (void)animationDidStop:(CAAnimation *)anim finished:(BOOL)flag;
@end

CA_CLASS @interface CAPropertyAnimation : CAAnimation
+ (instancetype)animationWithKeyPath:(nullable NSString *)path;
@property(nullable, copy) NSString *keyPath;
@property(getter=isAdditive) BOOL additive;
@property(getter=isCumulative) BOOL cumulative;
@property(nullable, strong) CAValueFunction *valueFunction;
@end

CA_CLASS @interface CABasicAnimation : CAPropertyAnimation
@property(nullable, strong) id fromValue;
@property(nullable, strong) id toValue;
@property(nullable, strong) id byValue;
@end

CA_CLASS @interface CAKeyframeAnimation : CAPropertyAnimation
@property(nullable, copy) NSArray *values;
@property(nullable) CGPathRef path;
@property(nullable, copy) NSArray<NSNumber *> *keyTimes;
@property(nullable, copy) NSArray<CAMediaTimingFunction *> *timingFunctions;
@property(copy) CAAnimationCalculationMode calculationMode;
@property(nullable, copy) NSArray<NSNumber *> *tensionValues;
@property(nullable, copy) NSArray<NSNumber *> *continuityValues;
@property(nullable, copy) NSArray<NSNumber *> *biasValues;
@property(nullable, copy) CAAnimationRotationMode rotationMode;
@end

CA_CLASS @interface CASpringAnimation : CABasicAnimation
- (instancetype)initWithPerceptualDuration:(CFTimeInterval)perceptualDuration
                                    bounce:(CGFloat)bounce;
@property CGFloat mass;
@property CGFloat stiffness;
@property CGFloat damping;
@property CGFloat initialVelocity;
@property BOOL allowsOverdamping;
@property(readonly) CFTimeInterval settlingDuration;
@property(readonly) CFTimeInterval perceptualDuration;
@property(readonly) CGFloat bounce;
@end

CA_CLASS @interface CATransition : CAAnimation
@property(copy) CATransitionType type;
@property(nullable, copy) CATransitionSubtype subtype;
@property float startProgress;
@property float endProgress;
@property(nullable, strong) id filter;
@end

CA_CLASS @interface CAAnimationGroup : CAAnimation
@property(nullable, copy) NSArray<CAAnimation *> *animations;
@end

CA_EXTERN CAAnimationCalculationMode const kCAAnimationLinear;
CA_EXTERN CAAnimationCalculationMode const kCAAnimationDiscrete;
CA_EXTERN CAAnimationCalculationMode const kCAAnimationPaced;
CA_EXTERN CAAnimationCalculationMode const kCAAnimationCubic;
CA_EXTERN CAAnimationCalculationMode const kCAAnimationCubicPaced;
CA_EXTERN CAAnimationRotationMode const kCAAnimationRotateAuto;
CA_EXTERN CAAnimationRotationMode const kCAAnimationRotateAutoReverse;
CA_EXTERN CATransitionType const kCATransitionFade;
CA_EXTERN CATransitionType const kCATransitionMoveIn;
CA_EXTERN CATransitionType const kCATransitionPush;
CA_EXTERN CATransitionType const kCATransitionReveal;
CA_EXTERN CATransitionSubtype const kCATransitionFromRight;
CA_EXTERN CATransitionSubtype const kCATransitionFromLeft;
CA_EXTERN CATransitionSubtype const kCATransitionFromTop;
CA_EXTERN CATransitionSubtype const kCATransitionFromBottom;

NS_ASSUME_NONNULL_END
#endif

#endif
