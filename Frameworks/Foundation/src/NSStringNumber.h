/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The numbers that a string starts with, behind NSString's intValue, integerValue,
 * longLongValue, floatValue, doubleValue and boolValue; in plain C so that it can be run
 * without the Objective-C runtime and without a C library. The text is UTF-16 and is never taken
 * for the user's locale: the decimal separator is a full stop (documented).
 */

#ifndef FOUNDATION_NSSTRINGNUMBER_H
#define FOUNDATION_NSSTRINGNUMBER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#pragma GCC visibility push(hidden)

/* The whole number after leading white space, with an optional sign; 0 without a digit there,
   `least` or `most` when the digits say less or more than those (documented for each width). */
long long string_number_integer(const uint16_t *units, size_t length, long long least,
                                long long most);

/* Where the decimal number after leading white space is: sign, digits, fraction, exponent,
   all ASCII. Returns how many units it has, 0 without a digit there, and sets `start`. The
   caller converts: this file is compiled without a C library (Tools/ci/check-arch.sh), and
   the C library must be given nothing else, since it also reads hexadecimal, "inf" and "nan". */
size_t string_number_real_extent(const uint16_t *units, size_t length, size_t *start);

/* Documented: after leading white space, a sign and zeros, one of Y y T t or a digit 1 to 9. */
bool string_number_bool(const uint16_t *units, size_t length);

#pragma GCC visibility pop

#endif
