/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef DECIMAL_H
#define DECIMAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { DECIMAL_WORDS = 8, DECIMAL_TEXT_LENGTH = 168 };

struct decimal_value {
    signed int exponent : 8;
    unsigned int length : 4;
    unsigned int negative : 1;
    unsigned int compact : 1;
    unsigned int reserved : 18;
    uint16_t mantissa[DECIMAL_WORDS];
} __attribute__((may_alias));

enum decimal_error {
    DECIMAL_OK,
    DECIMAL_LOSS_OF_PRECISION,
    DECIMAL_UNDERFLOW,
    DECIMAL_OVERFLOW,
    DECIMAL_DIVIDE_BY_ZERO,
};

enum decimal_rounding {
    DECIMAL_ROUND_PLAIN,
    DECIMAL_ROUND_DOWN,
    DECIMAL_ROUND_UP,
    DECIMAL_ROUND_BANKERS,
};

#pragma GCC visibility push(hidden)

static inline bool decimal_is_nan(const struct decimal_value *number)
{
    return number->length == 0 && number->negative;
}

void decimal_copy(struct decimal_value *result, const struct decimal_value *number);
void decimal_compact(struct decimal_value *number);
int decimal_compare(const struct decimal_value *left, const struct decimal_value *right);
void decimal_round(struct decimal_value *result, const struct decimal_value *number, int64_t scale,
                   enum decimal_rounding mode);
enum decimal_error decimal_normalize(struct decimal_value *left, struct decimal_value *right);
enum decimal_error decimal_add(struct decimal_value *result, const struct decimal_value *left,
                               const struct decimal_value *right);
enum decimal_error decimal_subtract(struct decimal_value *result, const struct decimal_value *left,
                                    const struct decimal_value *right);
enum decimal_error decimal_multiply(struct decimal_value *result, const struct decimal_value *left,
                                    const struct decimal_value *right);
enum decimal_error decimal_divide(struct decimal_value *result, const struct decimal_value *left,
                                  const struct decimal_value *right);
enum decimal_error decimal_power(struct decimal_value *result, const struct decimal_value *number,
                                 uint64_t power);
enum decimal_error decimal_scale(struct decimal_value *result, const struct decimal_value *number,
                                 int16_t power);

struct decimal_value decimal_from_integer(uint64_t mantissa, int exponent, bool negative);
struct decimal_value decimal_from_double(double value);
struct decimal_value decimal_from_digits(uint64_t mantissa, int exponent, bool negative);
struct decimal_value decimal_from_text(const uint16_t *text, size_t length,
                                       const uint16_t *separator, size_t separator_length);

double decimal_to_double(const struct decimal_value *number);
int64_t decimal_to_int64(const struct decimal_value *number);
uint64_t decimal_to_uint64(const struct decimal_value *number);
size_t decimal_to_text(const struct decimal_value *number, char text[DECIMAL_TEXT_LENGTH]);

#pragma GCC visibility pop

#endif
