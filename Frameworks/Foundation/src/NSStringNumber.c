/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "NSStringNumber.h"

/* The members of the white space set (documented as what is skipped) in the first plane:
   space, tab and the Unicode space separators. */
static bool is_space(uint16_t unit)
{
    return unit == 0x20 || unit == 0x09 || unit == 0xA0 || unit == 0x1680 ||
           (unit >= 0x2000 && unit <= 0x200A) || unit == 0x202F || unit == 0x205F || unit == 0x3000;
}

static bool is_digit(uint16_t unit)
{
    return unit >= '0' && unit <= '9';
}

static size_t skip_space(const uint16_t *units, size_t length)
{
    size_t at = 0;

    while (at < length && is_space(units[at]))
        at++;
    return at;
}

long long string_number_integer(const uint16_t *units, size_t length, long long least,
                                long long most)
{
    size_t at = skip_space(units, length);
    bool negative = false;
    /* The magnitude, which for `least` is one more than a long long holds. */
    unsigned long long value = 0;
    unsigned long long const limit = (unsigned long long)most + (least < -most ? 1ULL : 0ULL);
    bool beyond = false;

    if (at < length && (units[at] == '-' || units[at] == '+'))
        negative = units[at++] == '-';
    for (; at < length && is_digit(units[at]); at++) {
        unsigned const digit = (unsigned)(units[at] - '0');

        if (beyond || value > (limit - digit) / 10)
            beyond = true;
        else
            value = value * 10 + digit;
    }
    if (negative) {
        if (beyond || value >= limit)
            return least;
        return -(long long)value;
    }
    return beyond || value > (unsigned long long)most ? most : (long long)value;
}

size_t string_number_real_extent(const uint16_t *units, size_t length, size_t *start)
{
    size_t at = skip_space(units, length), digits = 0;

    *start = at;
    if (at < length && (units[at] == '-' || units[at] == '+'))
        at++;
    for (; at < length && is_digit(units[at]); at++)
        digits++;
    if (at < length && units[at] == '.') {
        size_t after = at + 1;

        for (; after < length && is_digit(units[after]); after++)
            digits++;
        if (digits > 0)
            at = after;
    }
    if (digits == 0)
        return 0;
    if (at < length && (units[at] == 'e' || units[at] == 'E')) {
        size_t after = at + 1;

        if (after < length && (units[after] == '-' || units[after] == '+'))
            after++;
        if (after < length && is_digit(units[after])) {
            while (after < length && is_digit(units[after]))
                after++;
            at = after;
        }
    }
    return at - *start;
}

bool string_number_bool(const uint16_t *units, size_t length)
{
    size_t at = skip_space(units, length);

    if (at < length && (units[at] == '-' || units[at] == '+'))
        at++;
    while (at < length && units[at] == '0')
        at++;
    if (at == length)
        return false;
    return units[at] == 'Y' || units[at] == 'y' || units[at] == 'T' || units[at] == 't' ||
           (units[at] >= '1' && units[at] <= '9');
}
