/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "Decimal.h"

typedef unsigned __int128 wide;

#define WIDE(high, low) ((wide)(high) << 64 | (low))

enum { LEAST_EXPONENT = -128, MOST_EXPONENT = 127, MOST_DIGITS = 38 };

_Static_assert(sizeof(struct decimal_value) == 20 && _Alignof(struct decimal_value) == 4,
               "the layout of NSDecimal");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "the order of the words of a mantissa");

struct divisor {
    wide normalized;
    uint64_t reciprocal;
    int shift;
};

struct parts {
    wide mantissa;
    int exponent;
    bool negative;
};

static const struct divisor TENS[] = {
    {WIDE(0x8000000000000000, 0x0000000000000000), 0xffffffffffffffff, 127},
    {WIDE(0xa000000000000000, 0x0000000000000000), 0x9999999999999999, 124},
    {WIDE(0xc800000000000000, 0x0000000000000000), 0x47ae147ae147ae14, 121},
    {WIDE(0xfa00000000000000, 0x0000000000000000), 0x0624dd2f1a9fbe76, 118},
    {WIDE(0x9c40000000000000, 0x0000000000000000), 0xa36e2eb1c432ca57, 114},
    {WIDE(0xc350000000000000, 0x0000000000000000), 0x4f8b588e368f0846, 111},
    {WIDE(0xf424000000000000, 0x0000000000000000), 0x0c6f7a0b5ed8d36b, 108},
    {WIDE(0x9896800000000000, 0x0000000000000000), 0xad7f29abcaf48578, 104},
    {WIDE(0xbebc200000000000, 0x0000000000000000), 0x5798ee2308c39df9, 101},
    {WIDE(0xee6b280000000000, 0x0000000000000000), 0x12e0be826d694b2e, 98},
    {WIDE(0x9502f90000000000, 0x0000000000000000), 0xb7cdfd9d7bdbab7d, 94},
    {WIDE(0xba43b74000000000, 0x0000000000000000), 0x5fd7fe17964955fd, 91},
    {WIDE(0xe8d4a51000000000, 0x0000000000000000), 0x19799812dea11197, 88},
    {WIDE(0x9184e72a00000000, 0x0000000000000000), 0xc25c268497681c26, 84},
    {WIDE(0xb5e620f480000000, 0x0000000000000000), 0x6849b86a12b9b01e, 81},
    {WIDE(0xe35fa931a0000000, 0x0000000000000000), 0x203af9ee756159b2, 78},
    {WIDE(0x8e1bc9bf04000000, 0x0000000000000000), 0xcd2b297d889bc2b6, 74},
    {WIDE(0xb1a2bc2ec5000000, 0x0000000000000000), 0x70ef54646d496892, 71},
    {WIDE(0xde0b6b3a76400000, 0x0000000000000000), 0x2725dd1d243aba0e, 68},
    {WIDE(0x8ac7230489e80000, 0x0000000000000000), 0xd83c94fb6d2ac34a, 64},
    {WIDE(0xad78ebc5ac620000, 0x0000000000000000), 0x79ca10c9242235d5, 61},
    {WIDE(0xd8d726b7177a8000, 0x0000000000000000), 0x2e3b40a0e9b4f7dd, 58},
    {WIDE(0x878678326eac9000, 0x0000000000000000), 0xe392010175ee5962, 54},
    {WIDE(0xa968163f0a57b400, 0x0000000000000000), 0x82db34012b25144e, 51},
    {WIDE(0xd3c21bcecceda100, 0x0000000000000000), 0x357c299a88ea76a5, 48},
    {WIDE(0x84595161401484a0, 0x0000000000000000), 0xef2d0f5da7dd8aa2, 44},
    {WIDE(0xa56fa5b99019a5c8, 0x0000000000000000), 0x8c240c4aecb13bb5, 41},
    {WIDE(0xcecb8f27f4200f3a, 0x0000000000000000), 0x3ce9a36f23c0fc90, 38},
    {WIDE(0x813f3978f8940984, 0x4000000000000000), 0xfb0f6be50601941b, 34},
    {WIDE(0xa18f07d736b90be5, 0x5000000000000000), 0x95a5efea6b34767c, 31},
    {WIDE(0xc9f2c9cd04674ede, 0xa400000000000000), 0x4484bfeebc29f863, 28},
    {WIDE(0xfc6f7c4045812296, 0x4d00000000000000), 0x039d66589687f9e9, 25},
    {WIDE(0x9dc5ada82b70b59d, 0xf020000000000000), 0x9f623d5a8a732974, 21},
    {WIDE(0xc5371912364ce305, 0x6c28000000000000), 0x4c4e977ba1f5bac3, 18},
    {WIDE(0xf684df56c3e01bc6, 0xc732000000000000), 0x09d8792fb4c49569, 15},
    {WIDE(0x9a130b963a6c115c, 0x3c7f400000000000), 0xa95a5b7f87a0ef0f, 11},
    {WIDE(0xc097ce7bc90715b3, 0x4b9f100000000000), 0x54484932d2e725a5, 8},
    {WIDE(0xf0bdc21abb48db20, 0x1e86d40000000000), 0x1039d428a8b8eaea, 5},
    {WIDE(0x96769950b50d88f4, 0x1314448000000000), 0xb38fb9daa78e44ab, 1},
};

static const struct {
    int digits;
    wide inverse;
    wide limit;
} FIVES[] = {
    {32, WIDE(0x62b42691ad836eb1, 0x16590f420a835081),
     WIDE(0x0000000000000000, 0x0033ec47ab514e65)},
    {16, WIDE(0xf60b3275305c1066, 0xe4a4d1417cd9a041),
     WIDE(0x000000000734aca5, 0xf6226f0ada6175f3)},
    {8, WIDE(0xf36b7213ee9f5a78, 0xc767074b22e90e21), WIDE(0x00002af31dc46118, 0x73bf3f70834acdae)},
    {4, WIDE(0x495182a9930be0de, 0xd288ce703afb7e91), WIDE(0x0068db8bac710cb2, 0x95e9e1b089a02752)},
    {2, WIDE(0x28f5c28f5c28f5c2, 0x8f5c28f5c28f5c29), WIDE(0x0a3d70a3d70a3d70, 0xa3d70a3d70a3d70a)},
    {1, WIDE(0xcccccccccccccccc, 0xcccccccccccccccd), WIDE(0x3333333333333333, 0x3333333333333333)},
};

static int bits(wide value)
{
    uint64_t const high = (uint64_t)(value >> 64), low = (uint64_t)value;

    if (high != 0)
        return 128 - __builtin_clzll(high);
    return low != 0 ? 64 - __builtin_clzll(low) : 0;
}

static wide power_of_ten(int digits)
{
    return TENS[digits].normalized >> TENS[digits].shift;
}

static int digits_of(wide value)
{
    int digits = bits(value) * 1233 >> 12;

    while (digits <= MOST_DIGITS && value >= power_of_ten(digits))
        digits++;
    return digits;
}

static wide multiply_wide(wide left, wide right, wide *high)
{
    uint64_t const left_low = (uint64_t)left, left_high = (uint64_t)(left >> 64);
    uint64_t const right_low = (uint64_t)right, right_high = (uint64_t)(right >> 64);
    wide const low = (wide)left_low * right_low;
    wide const first = (wide)left_high * right_low + (uint64_t)(low >> 64);
    wide const second = (wide)left_low * right_high + (uint64_t)first;

    *high = (wide)left_high * right_high + (uint64_t)(first >> 64) + (uint64_t)(second >> 64);
    return second << 64 | (uint64_t)low;
}

static uint64_t divide_half(uint64_t *rest, uint32_t next, uint64_t by)
{
    uint64_t const high = by >> 32, low = (uint32_t)by;
    uint64_t quotient = *rest / high, left = *rest % high;

    while (quotient >> 32 != 0 || quotient * low > (left << 32 | next)) {
        quotient--;
        left += high;
        if (left >> 32 != 0)
            break;
    }
    *rest = (*rest << 32 | next) - quotient * by;
    return quotient;
}

static uint64_t reciprocal(wide divisor)
{
    uint64_t const high = (uint64_t)(divisor >> 64), low = (uint64_t)divisor;
    uint64_t rest = ~high;
    uint64_t const upper = divide_half(&rest, UINT32_MAX, high);
    uint64_t result = upper << 32 | divide_half(&rest, UINT32_MAX, high);
    wide product;

    rest = high * result + low;
    if (rest < low) {
        result--;
        if (rest >= high) {
            result--;
            rest -= high;
        }
        rest -= high;
    }
    product = (wide)result * low;
    rest += (uint64_t)(product >> 64);
    if (rest < (uint64_t)(product >> 64)) {
        result--;
        if (((wide)rest << 64 | (uint64_t)product) >= divisor)
            result--;
    }
    return result;
}

static uint64_t divide_step(wide *rest, uint64_t next, const struct divisor *by)
{
    uint64_t const high = (uint64_t)(by->normalized >> 64), low = (uint64_t)by->normalized;
    wide const estimate = (wide)by->reciprocal * (uint64_t)(*rest >> 64) + *rest;
    uint64_t quotient = (uint64_t)(estimate >> 64);
    uint64_t const top = (uint64_t)*rest - quotient * high;
    wide result = ((wide)top << 64 | next) - (wide)quotient * low - by->normalized;

    quotient++;
    if ((uint64_t)(result >> 64) >= (uint64_t)estimate) {
        quotient--;
        result += by->normalized;
    }
    if (__builtin_expect(result >= by->normalized, 0)) {
        quotient++;
        result -= by->normalized;
    }
    *rest = result;
    return quotient;
}

static wide divide_wide(wide high, wide low, const struct divisor *by, wide *remainder)
{
    int const shift = by->shift;
    wide rest = shift != 0 ? high << shift | low >> (128 - shift) : high;
    uint64_t upper, lower;

    low <<= shift;
    upper = divide_step(&rest, (uint64_t)(low >> 64), by);
    lower = divide_step(&rest, (uint64_t)low, by);
    *remainder = rest >> shift;
    return WIDE(upper, lower);
}

static wide drop_digits(wide mantissa, int digits, wide *dropped)
{
    if (digits > MOST_DIGITS) {
        *dropped = mantissa;
        return 0;
    }
    return divide_wide(0, mantissa, &TENS[digits], dropped);
}

static wide fit(wide high, wide low, int *exponent)
{
    wide rest;
    int digits;

    if (high == 0)
        return low;
    digits = digits_of(high);
    *exponent += digits;
    if (digits > MOST_DIGITS) {
        high = divide_wide(0, high, &TENS[1], &rest);
        low = divide_wide(rest, low, &TENS[1], &rest);
        digits = MOST_DIGITS;
    }
    return divide_wide(high, low, &TENS[digits], &rest);
}

static struct parts load(const struct decimal_value *number)
{
    struct parts parts = {.exponent = number->exponent, .negative = number->negative};

    __builtin_memcpy(&parts.mantissa, number->mantissa, sizeof(parts.mantissa));
    if (number->length < DECIMAL_WORDS)
        parts.mantissa &= ((wide)1 << (16 * number->length)) - 1;
    return parts;
}

static void store(struct decimal_value *result, struct parts parts, bool compact)
{
    result->exponent = (int8_t)parts.exponent;
    result->length = ((unsigned)(bits(parts.mantissa) + 15) / 16) & 15;
    result->negative = parts.negative;
    result->compact = compact;
    result->reserved = 0;
    __builtin_memcpy(result->mantissa, &parts.mantissa, sizeof(parts.mantissa));
}

static void limit(struct decimal_value *number)
{
    if (number->length > DECIMAL_WORDS)
        number->length = DECIMAL_WORDS;
    number->reserved = 0;
}

static void store_like(struct decimal_value *result, struct parts parts,
                       const struct decimal_value *number)
{
    unsigned const length = number->length;

    store(result, parts, number->compact);
    result->length = length & 15;
    limit(result);
}

static enum decimal_error store_nan(struct decimal_value *result, enum decimal_error error)
{
    store(result, (struct parts){.negative = true}, false);
    return error;
}

static void compact(struct parts *parts)
{
    if (parts->mantissa == 0 || (parts->mantissa & 1) != 0)
        return;
    for (size_t i = 0; i < sizeof(FIVES) / sizeof(FIVES[0]); i++) {
        int const digits = FIVES[i].digits;
        wide quotient;

        if ((parts->mantissa & (((wide)1 << digits) - 1)) != 0 ||
            parts->exponent + digits > MOST_EXPONENT)
            continue;
        quotient = parts->mantissa * FIVES[i].inverse;
        if (quotient <= FIVES[i].limit) {
            parts->mantissa = quotient >> digits;
            parts->exponent += digits;
        }
    }
}

static void store_compact(struct decimal_value *result, struct parts parts)
{
    if (parts.mantissa == 0) {
        parts.negative = false;
        if (parts.exponent > MOST_EXPONENT)
            parts.exponent = MOST_EXPONENT;
    }
    compact(&parts);
    store(result, parts, parts.mantissa != 0);
}

void decimal_copy(struct decimal_value *result, const struct decimal_value *number)
{
    size_t const length = number->length < DECIMAL_WORDS ? number->length : DECIMAL_WORDS;

    result->exponent = number->exponent;
    result->length = (unsigned)length & 15;
    result->negative = number->negative;
    result->compact = number->compact;
    result->reserved = 0;
    __builtin_memmove(result->mantissa, number->mantissa, length * sizeof(number->mantissa[0]));
}

void decimal_compact(struct decimal_value *number)
{
    struct parts parts;

    limit(number);
    if (number->compact || number->length == 0)
        return;
    parts = load(number);
    if (parts.mantissa == 0)
        parts = (struct parts){0};
    compact(&parts);
    __builtin_memcpy(number->mantissa, &parts.mantissa,
                     number->length * sizeof(number->mantissa[0]));
    number->exponent = (int8_t)parts.exponent;
    number->length = ((unsigned)(bits(parts.mantissa) + 15) / 16) & 15;
    number->negative = parts.negative;
    number->compact = parts.mantissa != 0;
}

static int compare_magnitudes(struct parts left, struct parts right)
{
    int const distance = left.exponent - right.exponent;
    wide high, scaled;

    if (distance < 0)
        return -compare_magnitudes(right, left);
    if (left.mantissa == 0 || right.mantissa == 0 || distance == 0)
        return (left.mantissa > right.mantissa) - (left.mantissa < right.mantissa);
    if (distance > MOST_DIGITS)
        return 1;
    scaled = multiply_wide(left.mantissa, power_of_ten(distance), &high);
    if (high != 0)
        return 1;
    return (scaled > right.mantissa) - (scaled < right.mantissa);
}

int decimal_compare(const struct decimal_value *left, const struct decimal_value *right)
{
    int order;

    if (decimal_is_nan(left) || decimal_is_nan(right))
        return (int)decimal_is_nan(right) - (int)decimal_is_nan(left);
    if (left->negative != right->negative)
        return left->negative ? -1 : 1;
    if (left->length == 0 || right->length == 0)
        order = (left->length != 0) - (right->length != 0);
    else
        order = compare_magnitudes(load(left), load(right));
    return left->negative ? -order : order;
}

static bool rounds_away(wide quotient, wide dropped, int digits, bool negative,
                        enum decimal_rounding mode)
{
    wide half;

    if (mode == DECIMAL_ROUND_DOWN)
        return negative && dropped != 0;
    if (mode == DECIMAL_ROUND_UP)
        return !negative && dropped != 0;
    if (digits > MOST_DIGITS)
        return false;
    half = power_of_ten(digits) >> 1;
    if (mode == DECIMAL_ROUND_BANKERS && dropped == half)
        return (quotient & 1) != 0;
    return dropped >= half;
}

void decimal_round(struct decimal_value *result, const struct decimal_value *number, int64_t scale,
                   enum decimal_rounding mode)
{
    struct parts parts = load(number);
    int64_t const exponent = scale > -MOST_EXPONENT ? -scale : MOST_EXPONENT;
    int64_t excess = 0;
    int digits;
    wide dropped, high;

    if (scale >= -(int64_t)parts.exponent) {
        store_like(result, parts, number);
        return;
    }
    if (scale < -MOST_EXPONENT)
        excess = scale < -2 * MOST_EXPONENT ? MOST_EXPONENT : -scale - MOST_EXPONENT;
    digits = (int)(exponent + excess) - parts.exponent;
    parts.exponent = (int)exponent;
    if (decimal_is_nan(number)) {
        store(result, parts, false);
        return;
    }
    parts.mantissa = drop_digits(parts.mantissa, digits, &dropped);
    if (rounds_away(parts.mantissa, dropped, digits, parts.negative, mode))
        parts.mantissa++;
    if (parts.mantissa != 0 && excess > 0) {
        if (excess > MOST_DIGITS)
            return;
        parts.mantissa = multiply_wide(parts.mantissa, power_of_ten((int)excess), &high);
        if (high != 0)
            return;
    }
    store_compact(result, parts);
}

static enum decimal_error normalize(struct parts *left, struct parts *right)
{
    static const signed char spare[] = {38, 33, 28, 24, 19, 14, 9, 4, 0};
    struct parts *const upper = left->exponent > right->exponent ? left : right;
    struct parts *const lower = upper == left ? right : left;
    int const distance = upper->exponent - lower->exponent;
    int digits;
    wide high, scaled;

    if (distance == 0)
        return DECIMAL_OK;
    if (upper->mantissa == 0) {
        upper->exponent = lower->exponent;
        return DECIMAL_OK;
    }
    if (distance <= MOST_DIGITS) {
        scaled = multiply_wide(upper->mantissa, power_of_ten(distance), &high);
        if (high == 0) {
            upper->mantissa = scaled;
            upper->exponent = lower->exponent;
            return DECIMAL_OK;
        }
    }
    digits = spare[(bits(upper->mantissa) + 15) / 16];
    lower->mantissa = drop_digits(lower->mantissa, distance - digits, &scaled);
    if (lower->mantissa != 0) {
        upper->mantissa *= power_of_ten(digits);
        upper->exponent -= digits;
    }
    lower->exponent = upper->exponent;
    return DECIMAL_LOSS_OF_PRECISION;
}

enum decimal_error decimal_normalize(struct decimal_value *left, struct decimal_value *right)
{
    struct parts first = load(left), second = load(right);
    enum decimal_error error;
    bool both;

    limit(left);
    limit(right);
    if (left->exponent == right->exponent)
        return DECIMAL_OK;
    error = normalize(&first, &second);
    both = error != DECIMAL_OK && first.mantissa != 0 && second.mantissa != 0;
    if (both || first.exponent != left->exponent)
        store(left, first, false);
    if (both || second.exponent != right->exponent)
        store(right, second, false);
    return error;
}

static enum decimal_error add(struct decimal_value *result, const struct decimal_value *left,
                              const struct decimal_value *right, bool subtract)
{
    struct parts first = load(left), second = load(right);
    enum decimal_error error;

    if (decimal_is_nan(left) || decimal_is_nan(right))
        return store_nan(result, DECIMAL_OVERFLOW);
    if (subtract && second.mantissa != 0)
        second.negative = !second.negative;
    if (first.mantissa == 0) {
        store_like(result, second, right);
        return DECIMAL_OK;
    }
    if (second.mantissa == 0) {
        store_like(result, first, left);
        return DECIMAL_OK;
    }
    error = normalize(&first, &second);
    if (subtract)
        error = DECIMAL_OK;
    if (first.mantissa == 0 || second.mantissa == 0) {
        store_like(result, first.mantissa == 0 ? second : first,
                   first.mantissa == 0 ? right : left);
        return error;
    }
    if (first.negative == second.negative) {
        first.mantissa += second.mantissa;
        first.mantissa = fit(first.mantissa < second.mantissa, first.mantissa, &first.exponent);
        if (first.exponent > MOST_EXPONENT)
            return store_nan(result, DECIMAL_OVERFLOW);
    }
    else if (first.mantissa == second.mantissa) {
        first = (struct parts){0};
    }
    else if (first.mantissa > second.mantissa) {
        first.mantissa -= second.mantissa;
    }
    else {
        first.mantissa = second.mantissa - first.mantissa;
        first.negative = second.negative;
    }
    store_compact(result, first);
    return error;
}

enum decimal_error decimal_add(struct decimal_value *result, const struct decimal_value *left,
                               const struct decimal_value *right)
{
    return add(result, left, right, false);
}

enum decimal_error decimal_subtract(struct decimal_value *result, const struct decimal_value *left,
                                    const struct decimal_value *right)
{
    return add(result, left, right, true);
}

static enum decimal_error multiply(struct parts *left, const struct parts *right)
{
    wide high;
    wide const low = multiply_wide(left->mantissa, right->mantissa, &high);

    if (left->mantissa == 0 || right->mantissa == 0) {
        *left = (struct parts){0};
        return DECIMAL_OK;
    }
    left->exponent += right->exponent;
    left->negative ^= right->negative;
    left->mantissa = fit(high, low, &left->exponent);
    if (left->exponent > MOST_EXPONENT)
        return DECIMAL_OVERFLOW;
    compact(left);
    return left->exponent < LEAST_EXPONENT ? DECIMAL_UNDERFLOW : DECIMAL_OK;
}

enum decimal_error decimal_multiply(struct decimal_value *result, const struct decimal_value *left,
                                    const struct decimal_value *right)
{
    struct parts first = load(left);
    struct parts const second = load(right);
    enum decimal_error error;

    if (decimal_is_nan(left) || decimal_is_nan(right))
        return store_nan(result, DECIMAL_OVERFLOW);
    error = multiply(&first, &second);
    if (error != DECIMAL_OK)
        return store_nan(result, error);
    store(result, first, first.mantissa != 0);
    return DECIMAL_OK;
}

static enum decimal_error divide(struct parts *left, const struct parts *right)
{
    struct parts first = *left, second = *right;
    struct divisor by;
    wide high, low, rest;

    if (first.exponent - second.exponent >= 19) {
        normalize(&first, &second);
        if (first.mantissa == 0 || second.mantissa == 0) {
            first = *left;
            second = *right;
        }
    }
    by.shift = 128 - bits(second.mantissa);
    by.normalized = second.mantissa << by.shift;
    by.reciprocal = reciprocal(by.normalized);
    low = multiply_wide(first.mantissa, power_of_ten(MOST_DIGITS), &high);
    if (high >= second.mantissa)
        high = divide_wide(0, high, &by, &rest);
    else {
        rest = high;
        high = 0;
    }
    low = divide_wide(rest, low, &by, &rest);
    left->exponent = first.exponent - second.exponent - MOST_DIGITS;
    left->negative = first.negative != second.negative;
    left->mantissa = fit(high, low, &left->exponent);
    if (left->exponent > MOST_EXPONENT)
        return DECIMAL_OVERFLOW;
    return left->exponent < LEAST_EXPONENT ? DECIMAL_UNDERFLOW : DECIMAL_OK;
}

enum decimal_error decimal_divide(struct decimal_value *result, const struct decimal_value *left,
                                  const struct decimal_value *right)
{
    struct parts first = load(left);
    struct parts const second = load(right);
    enum decimal_error error;

    if (decimal_is_nan(left) || decimal_is_nan(right))
        return store_nan(result, DECIMAL_OVERFLOW);
    if (second.mantissa == 0)
        return store_nan(result, DECIMAL_DIVIDE_BY_ZERO);
    if (left->length == 0) {
        store(result, (struct parts){0}, false);
        return DECIMAL_OK;
    }
    error = divide(&first, &second);
    if (error != DECIMAL_OK)
        return store_nan(result, error);
    compact(&first);
    store(result, first, first.mantissa != 0);
    return DECIMAL_OK;
}

enum decimal_error decimal_power(struct decimal_value *result, const struct decimal_value *number,
                                 uint64_t power)
{
    struct parts const one = {.mantissa = 1};
    struct parts base = load(number), total = one;
    bool const inverse = power > INT64_MAX;
    enum decimal_error error = DECIMAL_OK;

    if (decimal_is_nan(number))
        return store_nan(result, DECIMAL_OVERFLOW);
    if (inverse)
        power = -power;
    for (; power != 0; power >>= 1) {
        if ((power & 1) != 0)
            error = multiply(&total, &base);
        if (error == DECIMAL_OK && power > 1)
            error = multiply(&base, &base);
        if (error != DECIMAL_OK)
            return store_nan(result, error);
    }
    if (inverse) {
        if (total.mantissa == 0)
            return store_nan(result, DECIMAL_OK);
        base = total;
        total = one;
        error = divide(&total, &base);
        if (error != DECIMAL_OK)
            return store_nan(result, error);
        compact(&total);
    }
    store(result, total, total.mantissa != 0);
    return DECIMAL_OK;
}

enum decimal_error decimal_scale(struct decimal_value *result, const struct decimal_value *number,
                                 int16_t power)
{
    struct parts parts = load(number);

    if (decimal_is_nan(number))
        return store_nan(result, DECIMAL_OVERFLOW);
    if (parts.mantissa == 0) {
        store(result, (struct parts){0}, false);
        return DECIMAL_OK;
    }
    parts.exponent += power;
    if (parts.exponent > MOST_EXPONENT)
        return store_nan(result, DECIMAL_OVERFLOW);
    if (parts.exponent < LEAST_EXPONENT)
        return store_nan(result, DECIMAL_UNDERFLOW);
    store_like(result, parts, number);
    return DECIMAL_OK;
}

struct decimal_value decimal_from_integer(uint64_t mantissa, int exponent, bool negative)
{
    struct decimal_value result;
    struct parts const parts = {mantissa, (int8_t)exponent, negative};

    if (mantissa == 0)
        store(&result, parts, false);
    else
        store_compact(&result, parts);
    return result;
}

struct decimal_value decimal_from_double(double value)
{
    struct decimal_value result;
    struct parts parts = {.negative = value < 0};
    double const limit = 0x1p64;

    if (value < 0)
        value = -value;
    if (value != value) {
        store_nan(&result, DECIMAL_OK);
        return result;
    }
    if (value > 1.8e146) {
        parts.exponent = MOST_EXPONENT;
        parts.mantissa = UINT64_MAX;
    }
    else if (value >= 1e-110) {
        while (value < limit) {
            value *= 10;
            parts.exponent--;
        }
        while (value > limit) {
            value /= 10;
            parts.exponent++;
        }
        parts.exponent = (int8_t)parts.exponent;
        parts.mantissa = value == limit ? UINT64_MAX : (uint64_t)value;
    }
    store_compact(&result, parts);
    return result;
}

struct decimal_value decimal_from_digits(uint64_t mantissa, int exponent, bool negative)
{
    struct decimal_value result;

    if (mantissa == 0) {
        store(&result, (struct parts){0}, false);
        return result;
    }
    while (mantissa % 10 == 0) {
        mantissa /= 10;
        exponent++;
    }
    store_nan(&result, DECIMAL_OK);
    if (exponent >= LEAST_EXPONENT && exponent <= MOST_EXPONENT)
        store_compact(&result, (struct parts){mantissa, exponent, negative});
    return result;
}

static bool is_digit(uint16_t unit)
{
    return unit >= '0' && unit <= '9';
}

static bool is_exponent(uint16_t unit)
{
    return unit == 'e' || unit == 'E';
}

static bool separates(const uint16_t *text, size_t length, const uint16_t *separator,
                      size_t separator_length)
{
    if (separator_length > length)
        return false;
    for (size_t i = 0; i < separator_length; i++) {
        if (text[i] != separator[i])
            return false;
    }
    return true;
}

static bool starts_number(const uint16_t *text, size_t length, const uint16_t *separator,
                          size_t separator_length)
{
    return length != 0 && (is_digit(text[0]) || is_exponent(text[0]) || text[0] == '-' ||
                           text[0] == '+' || separates(text, length, separator, separator_length));
}

struct decimal_value decimal_from_text(const uint16_t *text, size_t length,
                                       const uint16_t *separator, size_t separator_length)
{
    struct parts parts = {0};
    struct decimal_value result;
    int64_t exponent = 0;
    size_t at = 0;
    bool fraction = false, full = false;

    store_nan(&result, DECIMAL_OK);
    if (!starts_number(text, length, separator, separator_length))
        return result;
    if (text[0] == '-' || text[0] == '+') {
        parts.negative = text[0] == '-';
        at = 1;
    }
    while (at < length) {
        if (is_digit(text[at])) {
            wide high;
            wide const digit = (wide)(text[at] - '0');
            wide const longer = multiply_wide(parts.mantissa, 10, &high) + digit;

            full = full || high != 0 || longer < digit;
            if (!full)
                parts.mantissa = longer;
            exponent += (int)full - (int)fraction;
            at++;
        }
        else if (!fraction && separates(text + at, length - at, separator, separator_length)) {
            fraction = true;
            at += separator_length;
        }
        else {
            break;
        }
    }
    if (at < length && is_exponent(text[at])) {
        bool negative = false;
        int64_t written = 0;

        at++;
        if (at < length && (text[at] == '-' || text[at] == '+'))
            negative = text[at++] == '-';
        else if (parts.mantissa == 0 && parts.negative &&
                 !starts_number(text + at, length - at, separator, separator_length))
            return result;
        for (; at < length && is_digit(text[at]); at++) {
            if (written < INT32_MAX)
                written = written * 10 + (text[at] - '0');
        }
        exponent += negative ? -written : written;
    }
    if (exponent < LEAST_EXPONENT || exponent > MOST_EXPONENT)
        return result;
    if (parts.mantissa != 0 || !parts.negative)
        parts.exponent = (int)exponent;
    store_compact(&result, parts);
    return result;
}

double decimal_to_double(const struct decimal_value *number)
{
    struct parts const parts = load(number);
    double value = 0;

    if (decimal_is_nan(number))
        return __builtin_nan("");
    if (parts.mantissa <= UINT64_MAX) {
        value = (double)(uint64_t)parts.mantissa;
    }
    else {
        for (int word = (bits(parts.mantissa) - 1) / 16; word >= 0; word--)
            value = value * 65536 + (uint16_t)(parts.mantissa >> (16 * word));
    }
    for (int digit = 0; digit < parts.exponent; digit++)
        value *= 10;
    for (int digit = 0; digit > parts.exponent; digit--)
        value /= 10;
    return parts.negative ? -value : value;
}

uint64_t decimal_to_uint64(const struct decimal_value *number)
{
    struct parts const parts = load(number);
    uint64_t value = (uint64_t)parts.mantissa;

    if (decimal_is_nan(number))
        return 9;
    for (int digit = 0; digit < parts.exponent && value != 0; digit++)
        value *= 10;
    for (int digit = 0; digit > parts.exponent && value != 0; digit--)
        value /= 10;
    return parts.negative ? -value : value;
}

int64_t decimal_to_int64(const struct decimal_value *number)
{
    struct parts const parts = load(number);
    int64_t value = (int64_t)(uint64_t)parts.mantissa;

    if (decimal_is_nan(number))
        return 9;
    for (int digit = 0; digit < parts.exponent && value != 0; digit++)
        value = (int64_t)((uint64_t)value * 10);
    for (int digit = 0; digit > parts.exponent && value != 0; digit--)
        value /= 10;
    return parts.negative ? (int64_t) - (uint64_t)value : value;
}

static char *print_digits(uint64_t value, int digits, char *end)
{
    for (; digits > 0 || value != 0; digits--) {
        *--end = (char)('0' + value % 10);
        value /= 10;
    }
    return end;
}

static void fill_zeros(char *text, int count)
{
    static const char zeros[DECIMAL_TEXT_LENGTH + 1] =
        "00000000000000000000000000000000000000000000000000000000"
        "00000000000000000000000000000000000000000000000000000000"
        "00000000000000000000000000000000000000000000000000000000";

    __builtin_memcpy(text, zeros, (size_t)count);
}

size_t decimal_to_text(const struct decimal_value *number, char text[DECIMAL_TEXT_LENGTH])
{
    enum { HALF = 19 };
    struct parts const parts = load(number);
    char digits[2 * HALF + 2];
    char *const end = digits + sizeof(digits);
    char *first = end;
    char *next = text;
    int length, whole;

    if (decimal_is_nan(number)) {
        __builtin_memcpy(text, "NaN", 3);
        return 3;
    }
    if (parts.mantissa == 0) {
        text[0] = '0';
        return 1;
    }
    if (parts.mantissa <= UINT64_MAX) {
        first = print_digits((uint64_t)parts.mantissa, 0, end);
    }
    else {
        wide low;
        wide const high = drop_digits(parts.mantissa, HALF, &low);

        first = print_digits((uint64_t)low, HALF, end);
        if (high > UINT64_MAX) {
            wide const top = drop_digits(high, HALF, &low);

            first = print_digits((uint64_t)low, HALF, first);
            first = print_digits((uint64_t)top, 0, first);
        }
        else {
            first = print_digits((uint64_t)high, 0, first);
        }
    }
    length = (int)(end - first);
    whole = length + parts.exponent;
    if (parts.negative)
        *next++ = '-';
    if (whole <= 0) {
        *next++ = '0';
        *next++ = '.';
        fill_zeros(next, -whole);
        next += -whole;
        __builtin_memcpy(next, first, (size_t)length);
        next += length;
    }
    else if (whole < length) {
        __builtin_memcpy(next, first, (size_t)whole);
        next += whole;
        *next++ = '.';
        __builtin_memcpy(next, first + whole, (size_t)(length - whole));
        next += length - whole;
    }
    else {
        __builtin_memcpy(next, first, (size_t)length);
        next += length;
        fill_zeros(next, parts.exponent);
        next += parts.exponent;
    }
    return (size_t)(next - text);
}
