/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSDECIMALNUMBER_H
#define FOUNDATION_NSDECIMALNUMBER_H

#include <Foundation/NSDecimal.h>
#include <Foundation/NSException.h>
#include <Foundation/NSNumber.h>

NS_ASSUME_NONNULL_BEGIN

@class NSDecimalNumber;

FOUNDATION_EXPORT NSExceptionName const NSDecimalNumberExactnessException NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSExceptionName const NSDecimalNumberOverflowException NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSExceptionName const NSDecimalNumberUnderflowException NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSExceptionName const NSDecimalNumberDivideByZeroException NS_AVAILABLE_MAC(10.0);

NS_AVAILABLE_MAC(10.0)
@protocol NSDecimalNumberBehaviors
- (NSRoundingMode)roundingMode;
- (short)scale;
- (nullable NSDecimalNumber *)exceptionDuringOperation:(SEL)operation
                                                 error:(NSCalculationError)error
                                           leftOperand:(NSDecimalNumber *)leftOperand
                                          rightOperand:(nullable NSDecimalNumber *)rightOperand;
@end

NS_AVAILABLE_MAC(10.0)
@interface NSDecimalNumber : NSNumber {
  @private
    NSDecimal _decimal;
}
- (instancetype)initWithMantissa:(unsigned long long)mantissa
                        exponent:(short)exponent
                      isNegative:(BOOL)flag;
- (instancetype)initWithDecimal:(NSDecimal)dcm NS_DESIGNATED_INITIALIZER;
- (instancetype)initWithString:(nullable NSString *)numberValue;
- (instancetype)initWithString:(nullable NSString *)numberValue locale:(nullable id)locale;

+ (NSDecimalNumber *)decimalNumberWithMantissa:(unsigned long long)mantissa
                                      exponent:(short)exponent
                                    isNegative:(BOOL)flag;
+ (NSDecimalNumber *)decimalNumberWithDecimal:(NSDecimal)dcm;
+ (NSDecimalNumber *)decimalNumberWithString:(nullable NSString *)numberValue;
+ (NSDecimalNumber *)decimalNumberWithString:(nullable NSString *)numberValue
                                      locale:(nullable id)locale;

@property(class, readonly, copy) NSDecimalNumber *zero;
@property(class, readonly, copy) NSDecimalNumber *one;
@property(class, readonly, copy) NSDecimalNumber *minimumDecimalNumber;
@property(class, readonly, copy) NSDecimalNumber *maximumDecimalNumber;
@property(class, readonly, copy) NSDecimalNumber *notANumber;
@property(class, strong) id<NSDecimalNumberBehaviors> defaultBehavior;

- (NSDecimalNumber *)decimalNumberByAdding:(NSDecimalNumber *)decimalNumber;
- (NSDecimalNumber *)decimalNumberByAdding:(NSDecimalNumber *)decimalNumber
                              withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior;
- (NSDecimalNumber *)decimalNumberBySubtracting:(NSDecimalNumber *)decimalNumber;
- (NSDecimalNumber *)decimalNumberBySubtracting:(NSDecimalNumber *)decimalNumber
                                   withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior;
- (NSDecimalNumber *)decimalNumberByMultiplyingBy:(NSDecimalNumber *)decimalNumber;
- (NSDecimalNumber *)decimalNumberByMultiplyingBy:(NSDecimalNumber *)decimalNumber
                                     withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior;
- (NSDecimalNumber *)decimalNumberByDividingBy:(NSDecimalNumber *)decimalNumber;
- (NSDecimalNumber *)decimalNumberByDividingBy:(NSDecimalNumber *)decimalNumber
                                  withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior;
- (NSDecimalNumber *)decimalNumberByRaisingToPower:(NSUInteger)power;
- (NSDecimalNumber *)decimalNumberByRaisingToPower:(NSUInteger)power
                                      withBehavior:(nullable id<NSDecimalNumberBehaviors>)behavior;
- (NSDecimalNumber *)decimalNumberByMultiplyingByPowerOf10:(short)power;
- (NSDecimalNumber *)decimalNumberByMultiplyingByPowerOf10:(short)power
                                              withBehavior:
                                                  (nullable id<NSDecimalNumberBehaviors>)behavior;
- (NSDecimalNumber *)decimalNumberByRoundingAccordingToBehavior:
    (nullable id<NSDecimalNumberBehaviors>)behavior;

@property(readonly) NSDecimal decimalValue;
@property(readonly) double doubleValue;
@property(readonly) const char *objCType NS_RETURNS_INNER_POINTER;
- (NSString *)descriptionWithLocale:(nullable id)locale;
- (NSComparisonResult)compare:(NSNumber *)decimalNumber;
@end

NS_AVAILABLE_MAC(10.0)
@interface NSDecimalNumberHandler : NSObject <NSDecimalNumberBehaviors> {
  @private
    short _scale;
    unsigned _roundingMode : 3;
    unsigned _raiseOnExactness : 1;
    unsigned _raiseOnOverflow : 1;
    unsigned _raiseOnUnderflow : 1;
    unsigned _raiseOnDivideByZero : 1;
}
@property(class, readonly, strong) NSDecimalNumberHandler *defaultDecimalNumberHandler;
- (instancetype)initWithRoundingMode:(NSRoundingMode)roundingMode
                               scale:(short)scale
                    raiseOnExactness:(BOOL)exact
                     raiseOnOverflow:(BOOL)overflow
                    raiseOnUnderflow:(BOOL)underflow
                 raiseOnDivideByZero:(BOOL)divideByZero NS_DESIGNATED_INITIALIZER;
+ (instancetype)decimalNumberHandlerWithRoundingMode:(NSRoundingMode)roundingMode
                                               scale:(short)scale
                                    raiseOnExactness:(BOOL)exact
                                     raiseOnOverflow:(BOOL)overflow
                                    raiseOnUnderflow:(BOOL)underflow
                                 raiseOnDivideByZero:(BOOL)divideByZero;
@end

@interface NSNumber (NSDecimalNumberExtensions)
@property(readonly) NSDecimal decimalValue NS_AVAILABLE_MAC(10.0);
@end

@interface NSString (NSDecimalNumberExtensions)
@property(readonly) NSDecimal decimalValue NS_AVAILABLE_MAC(10.0);
@end

NS_ASSUME_NONNULL_END

#endif
