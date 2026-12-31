/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "Decimal.h"
#include "FoundationPrivate.h"

#include <stdlib.h>
#include <string.h>

#define VALUE(number) ((struct decimal_value *)(number))
#define CONST_VALUE(number) ((const struct decimal_value *)(number))

_Static_assert(sizeof(NSDecimal) == sizeof(struct decimal_value), "one layout for both");
_Static_assert((int)NSRoundPlain == (int)DECIMAL_ROUND_PLAIN &&
                   (int)NSRoundDown == (int)DECIMAL_ROUND_DOWN &&
                   (int)NSRoundUp == (int)DECIMAL_ROUND_UP &&
                   (int)NSRoundBankers == (int)DECIMAL_ROUND_BANKERS,
               "one set of rounding modes for both");
_Static_assert((int)NSCalculationLossOfPrecision == (int)DECIMAL_LOSS_OF_PRECISION &&
                   (int)NSCalculationUnderflow == (int)DECIMAL_UNDERFLOW &&
                   (int)NSCalculationOverflow == (int)DECIMAL_OVERFLOW &&
                   (int)NSCalculationDivideByZero == (int)DECIMAL_DIVIDE_BY_ZERO,
               "one set of errors for both");

void NSDecimalCopy(NSDecimal *destination, const NSDecimal *source)
{
    decimal_copy(VALUE(destination), CONST_VALUE(source));
}

void NSDecimalCompact(NSDecimal *number)
{
    decimal_compact(VALUE(number));
}

NSComparisonResult NSDecimalCompare(const NSDecimal *leftOperand, const NSDecimal *rightOperand)
{
    return (NSComparisonResult)decimal_compare(CONST_VALUE(leftOperand), CONST_VALUE(rightOperand));
}

void NSDecimalRound(NSDecimal *result, const NSDecimal *number, NSInteger scale,
                    NSRoundingMode roundingMode)
{
    decimal_round(VALUE(result), CONST_VALUE(number), scale, (enum decimal_rounding)roundingMode);
}

NSCalculationError NSDecimalNormalize(NSDecimal *number1, NSDecimal *number2,
                                      NSRoundingMode roundingMode)
{
    (void)roundingMode;
    return (NSCalculationError)decimal_normalize(VALUE(number1), VALUE(number2));
}

NSCalculationError NSDecimalAdd(NSDecimal *result, const NSDecimal *leftOperand,
                                const NSDecimal *rightOperand, NSRoundingMode roundingMode)
{
    (void)roundingMode;
    return (NSCalculationError)decimal_add(VALUE(result), CONST_VALUE(leftOperand),
                                           CONST_VALUE(rightOperand));
}

NSCalculationError NSDecimalSubtract(NSDecimal *result, const NSDecimal *leftOperand,
                                     const NSDecimal *rightOperand, NSRoundingMode roundingMode)
{
    (void)roundingMode;
    return (NSCalculationError)decimal_subtract(VALUE(result), CONST_VALUE(leftOperand),
                                                CONST_VALUE(rightOperand));
}

NSCalculationError NSDecimalMultiply(NSDecimal *result, const NSDecimal *leftOperand,
                                     const NSDecimal *rightOperand, NSRoundingMode roundingMode)
{
    (void)roundingMode;
    return (NSCalculationError)decimal_multiply(VALUE(result), CONST_VALUE(leftOperand),
                                                CONST_VALUE(rightOperand));
}

NSCalculationError NSDecimalDivide(NSDecimal *result, const NSDecimal *leftOperand,
                                   const NSDecimal *rightOperand, NSRoundingMode roundingMode)
{
    (void)roundingMode;
    return (NSCalculationError)decimal_divide(VALUE(result), CONST_VALUE(leftOperand),
                                              CONST_VALUE(rightOperand));
}

NSCalculationError NSDecimalPower(NSDecimal *result, const NSDecimal *number, NSUInteger power,
                                  NSRoundingMode roundingMode)
{
    (void)roundingMode;
    return (NSCalculationError)decimal_power(VALUE(result), CONST_VALUE(number), power);
}

NSCalculationError NSDecimalMultiplyByPowerOf10(NSDecimal *result, const NSDecimal *number,
                                                short power, NSRoundingMode roundingMode)
{
    (void)roundingMode;
    return (NSCalculationError)decimal_scale(VALUE(result), CONST_VALUE(number), power);
}

BOOL _NSGetDecimalSeparator(id locale, CFTypeRef *separator)
{
    CFTypeID const type = CFGetTypeID((CFTypeRef)locale);

    if (type == CFLocaleGetTypeID()) {
        *separator = CFLocaleGetValue((CFLocaleRef)(CFTypeRef)locale, kCFLocaleDecimalSeparator);
        return YES;
    }
    if (type != CFDictionaryGetTypeID())
        return NO;
    *separator =
        CFDictionaryGetValue((CFDictionaryRef)(CFTypeRef)locale, kCFLocaleDecimalSeparator);
    if (*separator == NULL)
        *separator =
            CFDictionaryGetValue((CFDictionaryRef)(CFTypeRef)locale, @"NSDecimalSeparator");
    return YES;
}

enum { ROOM = DECIMAL_TEXT_LENGTH + 32 };

static CFStringRef CreateText(const char *text, size_t length, CFStringRef separator)
{
    const char *const point = separator != NULL ? memchr(text, '.', length) : NULL;
    UniChar room[ROOM];
    UniChar *units = room;
    CFStringRef result;
    size_t before, width, total;

    if (point == NULL)
        return CFStringCreateWithBytes(kCFAllocatorDefault, (const UInt8 *)text, (CFIndex)length,
                                       kCFStringEncodingASCII, false);
    before = (size_t)(point - text);
    width = (size_t)CFStringGetLength(separator);
    total = length - 1 + width;
    if (total > ROOM)
        units = calloc(total, sizeof(*units));
    if (units == NULL)
        return NULL;
    @try {
        for (size_t i = 0; i < before; i++)
            units[i] = (UniChar)text[i];
        for (size_t i = 0; i < width; i++)
            units[before + i] = CFStringGetCharacterAtIndex(separator, (CFIndex)(width - 1 - i));
        for (size_t i = before + 1; i < length; i++)
            units[width + i - 1] = (UniChar)text[i];
        result = CFStringCreateWithCharacters(kCFAllocatorDefault, units, (CFIndex)total);
    }
    @finally {
        if (units != room)
            free(units);
    }
    return result;
}

NSString *NSDecimalString(const NSDecimal *dcm, id _Nullable locale)
{
    char text[DECIMAL_TEXT_LENGTH];
    size_t const length = decimal_to_text(CONST_VALUE(dcm), text);
    CFTypeRef separator = NULL;
    CFStringRef string;

    if (locale != nil && _NSGetDecimalSeparator(locale, &separator) && separator != NULL &&
        CFGetTypeID(separator) != CFStringGetTypeID())
        separator = NULL;
    string = CreateText(text, length, (CFStringRef)separator);
    if (string == NULL)
        _NSRaise(NSMallocException, @"*** Out of memory for the text of a decimal");
    return [(NSString *)string autorelease];
}
