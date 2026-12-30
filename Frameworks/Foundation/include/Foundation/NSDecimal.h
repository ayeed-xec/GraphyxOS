/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSDECIMAL_H
#define FOUNDATION_NSDECIMAL_H

#include <Foundation/NSObjCRuntime.h>
#include <limits.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSUInteger, NSRoundingMode) {
    NSRoundPlain,
    NSRoundDown,
    NSRoundUp,
    NSRoundBankers,
};

typedef NS_ENUM(NSUInteger, NSCalculationError) {
    NSCalculationNoError = 0,
    NSCalculationLossOfPrecision,
    NSCalculationUnderflow,
    NSCalculationOverflow,
    NSCalculationDivideByZero,
};

#define NSDecimalMaxSize (8)
#define NSDecimalNoScale SHRT_MAX

typedef struct {
    signed int _exponent : 8;
    unsigned int _length : 4;
    unsigned int _isNegative : 1;
    unsigned int _isCompact : 1;
    unsigned int _reserved : 18;
    unsigned short _mantissa[NSDecimalMaxSize];
} NSDecimal;

static inline BOOL NSDecimalIsNotANumber(const NSDecimal *dcm) NS_AVAILABLE_MAC(10.0)
{
    return dcm->_length == 0 && dcm->_isNegative;
}

FOUNDATION_EXPORT void NSDecimalCopy(NSDecimal *destination, const NSDecimal *source)
    NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT void NSDecimalCompact(NSDecimal *number) NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSComparisonResult NSDecimalCompare(const NSDecimal *leftOperand,
                                                      const NSDecimal *rightOperand)
    NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT void NSDecimalRound(NSDecimal *result, const NSDecimal *number, NSInteger scale,
                                      NSRoundingMode roundingMode) NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSCalculationError NSDecimalNormalize(NSDecimal *number1, NSDecimal *number2,
                                                        NSRoundingMode roundingMode)
    NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSCalculationError NSDecimalAdd(NSDecimal *result, const NSDecimal *leftOperand,
                                                  const NSDecimal *rightOperand,
                                                  NSRoundingMode roundingMode)
    NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSCalculationError NSDecimalSubtract(NSDecimal *result,
                                                       const NSDecimal *leftOperand,
                                                       const NSDecimal *rightOperand,
                                                       NSRoundingMode roundingMode)
    NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSCalculationError NSDecimalMultiply(NSDecimal *result,
                                                       const NSDecimal *leftOperand,
                                                       const NSDecimal *rightOperand,
                                                       NSRoundingMode roundingMode)
    NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSCalculationError NSDecimalDivide(NSDecimal *result,
                                                     const NSDecimal *leftOperand,
                                                     const NSDecimal *rightOperand,
                                                     NSRoundingMode roundingMode)
    NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSCalculationError NSDecimalPower(NSDecimal *result, const NSDecimal *number,
                                                    NSUInteger power, NSRoundingMode roundingMode)
    NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSCalculationError NSDecimalMultiplyByPowerOf10(NSDecimal *result,
                                                                  const NSDecimal *number,
                                                                  short power,
                                                                  NSRoundingMode roundingMode)
    NS_AVAILABLE_MAC(10.0);
FOUNDATION_EXPORT NSString *NSDecimalString(const NSDecimal *dcm, id _Nullable locale)
    NS_AVAILABLE_MAC(10.0);

NS_ASSUME_NONNULL_END

#endif
