// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CFNumber and CFBoolean.
//
// What differs from the real runtime:
// - CFNumberGetType gives the fixed-width type of the type passed to CFNumberCreate. The real
//   runtime shares objects for the integers -1 to 12 and reports them as kCFNumberSInt32Type.
// - CFNumberGetValue returns false whenever the value does not fit, as documented. The real one
//   returns true for 128..255 read as SInt8 and for 32768..65535 read as SInt16.
// - A floating-point value outside an integer type gives the nearest end of its range, and NaN
// gives
//   0. The real one leaves that to the processor.
// - There is no CFNumberCompare; CFEqual compares the exact values, across types too.
#include "standin.h"

#include <CoreFoundation/CFNumber.h>
#include <float.h>
#include <math.h>
#include <string.h>

struct __CFNumber {
    CFRuntimeBase base;
    CFNumberType type; // one of the six fixed-width types
    int64_t integer;   // the value, for the integer types
    double real;       // the value, for the floating-point types
};

struct __CFBoolean {
    CFRuntimeBase base;
};

static const struct __CFBoolean boolean_true = {STATIC_BASE(TYPE_BOOLEAN)};
static const struct __CFBoolean boolean_false = {STATIC_BASE(TYPE_BOOLEAN)};
static const struct __CFNumber positive_infinity = {STATIC_BASE(TYPE_NUMBER), kCFNumberFloat64Type,
                                                    0, INFINITY};
static const struct __CFNumber negative_infinity = {STATIC_BASE(TYPE_NUMBER), kCFNumberFloat64Type,
                                                    0, -INFINITY};
static const struct __CFNumber not_a_number = {STATIC_BASE(TYPE_NUMBER), kCFNumberFloat64Type, 0,
                                               NAN};

const CFBooleanRef kCFBooleanTrue = &boolean_true;
const CFBooleanRef kCFBooleanFalse = &boolean_false;
const CFNumberRef kCFNumberPositiveInfinity = &positive_infinity;
const CFNumberRef kCFNumberNegativeInfinity = &negative_infinity;
const CFNumberRef kCFNumberNaN = &not_a_number;

static CFStringRef boolean_format(CFTypeRef cf, CFDictionaryRef options)
{
    (void)options;
    return cf == kCFBooleanTrue ? CFSTR("true") : CFSTR("false");
}

const CFRuntimeClass boolean_class = {.className = "CFBoolean",
                                      .copyFormattingDesc = boolean_format};

CFTypeID CFBooleanGetTypeID(void)
{
    return TYPE_BOOLEAN;
}

Boolean CFBooleanGetValue(CFBooleanRef boolean)
{
    standin_check(boolean, TYPE_BOOLEAN, __func__);
    return boolean == kCFBooleanTrue;
}

static bool is_real(CFNumberRef number)
{
    return number->type == kCFNumberFloat32Type || number->type == kCFNumberFloat64Type;
}

// True if the double is exactly an int64_t. Negative zero is not: it equals only itself.
static bool real_is_integer(double real, int64_t *integer)
{
    if (!(real >= -0x1p63 && real < 0x1p63) || trunc(real) != real || (real == 0 && signbit(real)))
        return false;
    *integer = (int64_t)real;
    return true;
}

static Boolean number_equal(CFTypeRef cf1, CFTypeRef cf2)
{
    CFNumberRef a = cf1, b = cf2;
    int64_t integer;

    if (!is_real(a) && !is_real(b))
        return a->integer == b->integer;
    if (is_real(a) && is_real(b))
        return (isnan(a->real) && isnan(b->real)) ||
               (a->real == b->real && !signbit(a->real) == !signbit(b->real));
    return real_is_integer(is_real(a) ? a->real : b->real, &integer) &&
           integer == (is_real(a) ? b->integer : a->integer);
}

static CFHashCode number_hash(CFTypeRef cf)
{
    CFNumberRef number = cf;
    int64_t integer = number->integer;
    uint64_t bits = 0;

    if (!is_real(number) || real_is_integer(number->real, &integer))
        return (CFHashCode)integer * 2654435761u;
    // Every NaN equals every other.
    if (!isnan(number->real))
        memcpy(&bits, &number->real, sizeof bits);
    return (CFHashCode)(bits ^ bits >> 32);
}

static CFStringRef number_format(CFTypeRef cf, CFDictionaryRef options)
{
    CFNumberRef number = cf;

    (void)options;
    if (!is_real(number))
        return CFStringCreateWithFormat(NULL, NULL, CFSTR("%lld"), (long long)number->integer);
    if (isnan(number->real))
        return CFSTR("nan");
    if (isinf(number->real))
        return number->real > 0 ? CFSTR("+infinity") : CFSTR("-infinity");
    if (number->real == 0)
        return CFSTR("0.0");
    return CFStringCreateWithFormat(NULL, NULL, CFSTR("%.*g"), DBL_DIG + 2, number->real);
}

const CFRuntimeClass number_class = {.className = "CFNumber",
                                     .equal = number_equal,
                                     .hash = number_hash,
                                     .copyFormattingDesc = number_format};

CFTypeID CFNumberGetTypeID(void)
{
    return TYPE_NUMBER;
}

// The fixed-width type that holds a C type on this host.
static CFNumberType canonical_type(CFNumberType type, const char *function)
{
    switch (type) {
    case kCFNumberSInt8Type:
    case kCFNumberCharType:
        return kCFNumberSInt8Type;
    case kCFNumberSInt16Type:
    case kCFNumberShortType:
        return kCFNumberSInt16Type;
    case kCFNumberSInt32Type:
    case kCFNumberIntType:
        return kCFNumberSInt32Type;
    case kCFNumberLongType:
    case kCFNumberCFIndexType:
    case kCFNumberNSIntegerType:
        return sizeof(long) == 8 ? kCFNumberSInt64Type : kCFNumberSInt32Type;
    case kCFNumberSInt64Type:
    case kCFNumberLongLongType:
        return kCFNumberSInt64Type;
    case kCFNumberFloat32Type:
    case kCFNumberFloatType:
        return kCFNumberFloat32Type;
    case kCFNumberFloat64Type:
    case kCFNumberDoubleType:
    case kCFNumberCGFloatType: // CFCGTypes.h: always a double
        return kCFNumberFloat64Type;
    }
    standin_die("%s: %ld is not a number type", function, (long)type);
}

CFNumberRef CFNumberCreate(CFAllocatorRef allocator, CFNumberType theType, const void *valuePtr)
{
    struct __CFNumber value = {.type = canonical_type(theType, __func__)};
    int8_t i8;
    int16_t i16;
    int32_t i32;
    float f32;

    switch (value.type) {
    case kCFNumberSInt8Type:
        memcpy(&i8, valuePtr, sizeof i8);
        value.integer = i8;
        break;
    case kCFNumberSInt16Type:
        memcpy(&i16, valuePtr, sizeof i16);
        value.integer = i16;
        break;
    case kCFNumberSInt32Type:
        memcpy(&i32, valuePtr, sizeof i32);
        value.integer = i32;
        break;
    case kCFNumberSInt64Type:
        memcpy(&value.integer, valuePtr, sizeof value.integer);
        break;
    case kCFNumberFloat32Type:
        memcpy(&f32, valuePtr, sizeof f32);
        value.real = (double)f32;
        break;
    default:
        memcpy(&value.real, valuePtr, sizeof value.real);
        break;
    }
    if (isnan(value.real))
        return kCFNumberNaN;
    if (isinf(value.real))
        return value.real > 0 ? kCFNumberPositiveInfinity : kCFNumberNegativeInfinity;

    struct __CFNumber *number = (struct __CFNumber *)(uintptr_t)_CFRuntimeCreateInstance(
        allocator, TYPE_NUMBER, sizeof *number - sizeof(CFRuntimeBase), NULL);

    if (number != NULL) {
        number->type = value.type;
        number->integer = value.integer;
        number->real = value.real;
    }
    return number;
}

CFNumberType CFNumberGetType(CFNumberRef number)
{
    standin_check(number, TYPE_NUMBER, __func__);
    return number->type;
}

// The number as an int64_t; false if that is not its exact value.
static bool get_integer(CFNumberRef number, int64_t *integer)
{
    double real = number->real;

    *integer = number->integer;
    if (!is_real(number))
        return true;
    if (isnan(real))
        *integer = 0;
    else if (real >= 0x1p63)
        *integer = INT64_MAX;
    else if (real < -0x1p63)
        *integer = INT64_MIN;
    else
        *integer = (int64_t)real;
    return real < 0x1p63 && (double)*integer == real;
}

// The number as a double; false if that is not its exact value.
static bool get_real(CFNumberRef number, double *real)
{
    *real = is_real(number) ? number->real : (double)number->integer;
    return is_real(number) || (*real < 0x1p63 && (int64_t)*real == number->integer);
}

Boolean CFNumberGetValue(CFNumberRef number, CFNumberType theType, void *valuePtr)
{
    int64_t integer, low, high;
    double real;
    bool exact;

    standin_check(number, TYPE_NUMBER, __func__);
    theType = canonical_type(theType, __func__);
    if (theType == kCFNumberFloat64Type) {
        exact = get_real(number, &real);
        memcpy(valuePtr, &real, sizeof real);
        return exact;
    }
    if (theType == kCFNumberFloat32Type) {
        float f32;

        exact = get_real(number, &real);
        // C does not define the conversion of a finite double beyond the range of float.
        if (isfinite(real) && fabs(real) > (double)FLT_MAX)
            f32 = real > 0 ? INFINITY : -INFINITY;
        else
            f32 = (float)real;
        memcpy(valuePtr, &f32, sizeof f32);
        return exact && (double)f32 == real;
    }

    exact = get_integer(number, &integer);
    if (theType == kCFNumberSInt64Type) {
        memcpy(valuePtr, &integer, sizeof integer);
        return exact;
    }
    low = theType == kCFNumberSInt8Type    ? INT8_MIN
          : theType == kCFNumberSInt16Type ? INT16_MIN
                                           : INT32_MIN;
    high = -(low + 1);
    exact = exact && integer >= low && integer <= high;
    if (is_real(number))
        integer = integer < low ? low : integer > high ? high : integer;
    // An integer that does not fit loses its upper bits, as in the real runtime.
    if (theType == kCFNumberSInt8Type) {
        int8_t i8 = (int8_t)integer;
        memcpy(valuePtr, &i8, sizeof i8);
    }
    else if (theType == kCFNumberSInt16Type) {
        int16_t i16 = (int16_t)integer;
        memcpy(valuePtr, &i16, sizeof i16);
    }
    else {
        int32_t i32 = (int32_t)integer;
        memcpy(valuePtr, &i32, sizeof i32);
    }
    return exact;
}
