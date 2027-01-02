/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The numbers that a string starts with (NSStringNumber.c): what the documentation of
 * NSString's intValue, integerValue, longLongValue, doubleValue and boolValue says, the ends of
 * each width, and long texts.
 */

#include "NSStringNumber.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;

#define CHECK(...)                                                                                 \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(__VA_ARGS__)) {                                                                      \
            failures++;                                                                            \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #__VA_ARGS__);                       \
        }                                                                                          \
    } while (0)

/* The text as UTF-16, in memory of exactly its size so that a read past it is seen. */
static uint16_t *wide(const char *text, size_t *length)
{
    size_t const count = strlen(text);
    uint16_t *const units = malloc(count * sizeof(*units) + 1);

    for (size_t i = 0; i < count; i++)
        units[i] = (unsigned char)text[i];
    *length = count;
    return units;
}

static long long whole(const char *text, long long least, long long most)
{
    size_t length;
    uint16_t *const units = wide(text, &length);
    long long const value = string_number_integer(units, length, least, most);

    free(units);
    return value;
}

/* As -[NSString doubleValue] converts what the reader found. */
static double real(const char *text)
{
    size_t length, start;
    uint16_t *const units = wide(text, &length);
    size_t const count = string_number_real_extent(units, length, &start);
    char *const number = malloc(count + 1);
    double value = 0;

    for (size_t i = 0; i < count; i++)
        number[i] = (char)units[start + i];
    number[count] = 0;
    if (count != 0) {
        errno = 0;
        value = strtod(number, NULL);
        if (errno == ERANGE && fabs(value) < 1)
            value = 0;
    }
    free(number);
    free(units);
    return value;
}

static bool truth(const char *text)
{
    size_t length;
    uint16_t *const units = wide(text, &length);
    bool const value = string_number_bool(units, length);

    free(units);
    return value;
}

#define INT(text) whole(text, INT_MIN, INT_MAX)
#define LONG(text) whole(text, LLONG_MIN, LLONG_MAX)

int main(void)
{
    CHECK(INT("") == 0);
    CHECK(INT("12") == 12);
    CHECK(INT("  \t12abc") == 12);
    CHECK(INT("-12") == -12);
    CHECK(INT("+12") == 12);
    CHECK(INT("abc") == 0);
    CHECK(INT("-") == 0);
    CHECK(INT("- 1") == 0);
    CHECK(INT("12.9") == 12);
    CHECK(INT("2147483647") == INT_MAX);
    CHECK(INT("2147483648") == INT_MAX);
    CHECK(INT("-2147483648") == INT_MIN);
    CHECK(INT("-2147483649") == INT_MIN);
    CHECK(INT("99999999999999999999999999999999") == INT_MAX);
    CHECK(INT("-99999999999999999999999999999999") == INT_MIN);
    CHECK(LONG("9223372036854775807") == LLONG_MAX);
    CHECK(LONG("9223372036854775808") == LLONG_MAX);
    CHECK(LONG("-9223372036854775807") == -LLONG_MAX);
    CHECK(LONG("-9223372036854775808") == LLONG_MIN);
    CHECK(LONG("-9223372036854775809") == LLONG_MIN);
    CHECK(LONG("000000000000000000000000000000042") == 42);

    CHECK(real("") == 0);
    CHECK(real("2.25") == 2.25);
    CHECK(real("  -2.25x") == -2.25);
    CHECK(real(".5") == 0.5);
    CHECK(real("5.") == 5);
    CHECK(real(".") == 0);
    CHECK(real("1e3") == 1000);
    CHECK(real("1E-2") == 0.01);
    CHECK(real("1e") == 1);
    CHECK(real("1e+") == 1);
    CHECK(real("0x10") == 0);
    CHECK(real("inf") == 0);
    CHECK(real("nan") == 0);
    CHECK(real("1e999") == HUGE_VAL);
    CHECK(real("-1e999") == -HUGE_VAL);
    CHECK(real("1e-999") == 0);
    CHECK(real("0.1") == 0.1);
    {
        /* Longer than the room on the stack. */
        char text[600];

        memset(text, '1', sizeof(text) - 1);
        text[sizeof(text) - 1] = 0;
        CHECK(real(text) == HUGE_VAL);
        text[300] = '.';
        CHECK(real(text) > 1e299 && real(text) < 1.2e299);
    }

    CHECK(!truth(""));
    CHECK(truth("YES"));
    CHECK(truth("y"));
    CHECK(truth("true"));
    CHECK(truth("T"));
    CHECK(truth("1"));
    CHECK(truth("9x"));
    CHECK(truth("  -0007"));
    CHECK(truth("+t"));
    CHECK(!truth("0"));
    CHECK(!truth("000"));
    CHECK(!truth("no"));
    CHECK(!truth("false"));
    CHECK(!truth("x1"));
    CHECK(!truth("--1"));

    {
        /* Unicode spaces are skipped; a line break is not in the white space set. */
        const uint16_t spaced[] = {0x00A0, 0x3000, 0x2003, '7'};
        const uint16_t broken[] = {'\n', '7'};

        CHECK(string_number_integer(spaced, 4, INT_MIN, INT_MAX) == 7);
        CHECK(string_number_integer(broken, 2, INT_MIN, INT_MAX) == 0);
        CHECK(string_number_integer(NULL, 0, INT_MIN, INT_MAX) == 0);
        size_t start = 9;

        CHECK(string_number_real_extent(NULL, 0, &start) == 0 && start == 0);
        CHECK(string_number_real_extent(spaced, 4, &start) == 1 && start == 3);
        CHECK(!string_number_bool(NULL, 0));
    }

    printf("foundation_string_number: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
