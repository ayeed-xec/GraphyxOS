/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef OURS_H
#define OURS_H

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <pthread.h>
#include <stdlib.h>
#include <uuid/uuid.h>

#define NSUUID OurNSUUID
#define __NSConcreteUUID Our__NSConcreteUUID
#define NSAffineTransform OurNSAffineTransform
#define NSAffineTransformStruct OurNSAffineTransformStruct
#define NSDecimal OurNSDecimal
#define NSDecimalNumber OurNSDecimalNumber
#define NSDecimalNumberPlaceholder OurNSDecimalNumberPlaceholder
#define NSDecimalNumberHandler OurNSDecimalNumberHandler
#define NSDecimalNumberBehaviors OurNSDecimalNumberBehaviors
#define NSDecimalNumberExtensions OurNSDecimalNumberExtensions
#define NSRoundingMode OurNSRoundingMode
#define NSRoundPlain OurNSRoundPlain
#define NSRoundDown OurNSRoundDown
#define NSRoundUp OurNSRoundUp
#define NSRoundBankers OurNSRoundBankers
#define NSCalculationError OurNSCalculationError
#define NSCalculationNoError OurNSCalculationNoError
#define NSCalculationLossOfPrecision OurNSCalculationLossOfPrecision
#define NSCalculationUnderflow OurNSCalculationUnderflow
#define NSCalculationOverflow OurNSCalculationOverflow
#define NSCalculationDivideByZero OurNSCalculationDivideByZero
#define NSDecimalIsNotANumber OurNSDecimalIsNotANumber
#define NSDecimalCopy OurNSDecimalCopy
#define NSDecimalCompact OurNSDecimalCompact
#define NSDecimalCompare OurNSDecimalCompare
#define NSDecimalRound OurNSDecimalRound
#define NSDecimalNormalize OurNSDecimalNormalize
#define NSDecimalAdd OurNSDecimalAdd
#define NSDecimalSubtract OurNSDecimalSubtract
#define NSDecimalMultiply OurNSDecimalMultiply
#define NSDecimalDivide OurNSDecimalDivide
#define NSDecimalPower OurNSDecimalPower
#define NSDecimalMultiplyByPowerOf10 OurNSDecimalMultiplyByPowerOf10
#define NSDecimalString OurNSDecimalString
#define NSDecimalNumberExactnessException OurNSDecimalNumberExactnessException
#define NSDecimalNumberOverflowException OurNSDecimalNumberOverflowException
#define NSDecimalNumberUnderflowException OurNSDecimalNumberUnderflowException
#define NSDecimalNumberDivideByZeroException OurNSDecimalNumberDivideByZeroException
#define decimalValue ourDecimalValue
#define transformStruct ourTransformStruct
#define setTransformStruct setOurTransformStruct

#include "../../../Frameworks/Foundation/include/Foundation/NSAffineTransform.h"
#include "../../../Frameworks/Foundation/include/Foundation/NSDecimal.h"
#include "../../../Frameworks/Foundation/include/Foundation/NSDecimalNumber.h"
#include "../../../Frameworks/Foundation/include/Foundation/NSUUID.h"

#define FOUNDATION_PRIVATE_H

@interface NSObject (NoCoding)
+ (BOOL)supportsSecureCoding;
@end

typedef struct {
    CFNumberType type;
    __int128 integer;
    double real;
} _CFNumberContents;

CF_EXTERN_C_BEGIN
CFHashCode CFHashBytes(UInt8 *bytes, CFIndex length);
void _CFNumberGetContents(CFTypeRef number, _CFNumberContents *contents);
Boolean _CFNumberContentsAreReal(const _CFNumberContents *contents);
CFHashCode _CFNumberContentsHash(const _CFNumberContents *contents);
id _NSCreateInstance(Class name, SEL selector);
BOOL _NSGetDecimalSeparator(id locale, CFTypeRef *separator);
void _NSRaise(NSString *name, NSString *format, ...) NS_FORMAT_FUNCTION(2, 3)
    __attribute__((noreturn));
CF_EXTERN_C_END

extern long allocationsLeft;
extern BOOL allocationFailed;

void *TestCalloc(size_t count, size_t size);
id TestCreateInstance(Class name, size_t extra);
int TestSetSpecific(pthread_key_t key, const void *value);
CFStringRef TestCreateWithBytes(CFAllocatorRef allocator, const UInt8 *bytes, CFIndex length,
                                CFStringEncoding encoding, Boolean external);
CFStringRef TestCreateWithCharacters(CFAllocatorRef allocator, const UniChar *units,
                                     CFIndex length);

#ifndef TEST_SUPPORT
#define calloc TestCalloc
#define class_createInstance TestCreateInstance
#define pthread_setspecific TestSetSpecific
#define CFStringCreateWithBytes TestCreateWithBytes
#define CFStringCreateWithCharacters TestCreateWithCharacters
#endif

#define alarm(seconds) alarm((seconds) * 30)

#endif
