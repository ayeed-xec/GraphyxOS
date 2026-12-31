/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "Decimal.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct decimal_value Decimal;

enum { PLACES = 512, ERRORS_SHOWN = 20 };

struct digits {
    int count;
    unsigned char at[PLACES];
};

struct value {
    struct digits digits;
    int exponent;
    bool negative;
    bool nan;
};

static long failed;
static uint64_t state;

static uint64_t draw(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state * 0x2545F4914F6CDD1DULL;
}

static int below(int limit)
{
    return (int)(draw() % (uint64_t)limit);
}

static void trim(struct digits *number)
{
    while (number->count > 0 && number->at[number->count - 1] == 0)
        number->count--;
}

static void multiply_small(struct digits *number, unsigned factor, unsigned carry)
{
    for (int i = 0; i < number->count || carry != 0; i++) {
        if (i >= PLACES)
            abort();
        if (i >= number->count)
            number->at[number->count++] = 0;
        carry += number->at[i] * factor;
        number->at[i] = (unsigned char)(carry % 10);
        carry /= 10;
    }
    trim(number);
}

static struct digits from_words(const uint16_t *words, int count)
{
    struct digits result = {0};

    while (count-- > 0)
        multiply_small(&result, 65536, words[count]);
    return result;
}

static int compare(const struct digits *left, const struct digits *right)
{
    if (left->count != right->count)
        return left->count < right->count ? -1 : 1;
    for (int i = left->count - 1; i >= 0; i--) {
        if (left->at[i] != right->at[i])
            return left->at[i] < right->at[i] ? -1 : 1;
    }
    return 0;
}

static void add_shifted(struct digits *number, const struct digits *other, int shift)
{
    unsigned carry = 0;

    for (int i = shift; i < shift + other->count || carry != 0; i++) {
        if (i >= PLACES)
            abort();
        while (number->count <= i)
            number->at[number->count++] = 0;
        carry += number->at[i] + (i - shift < other->count ? other->at[i - shift] : 0u);
        number->at[i] = (unsigned char)(carry % 10);
        carry /= 10;
    }
    trim(number);
}

static void subtract(struct digits *number, const struct digits *other)
{
    int borrow = 0;

    for (int i = 0; i < number->count; i++) {
        int digit = number->at[i] - borrow - (i < other->count ? other->at[i] : 0);

        borrow = digit < 0;
        number->at[i] = (unsigned char)(digit + 10 * borrow);
    }
    trim(number);
}

static struct digits product(const struct digits *left, const struct digits *right)
{
    struct digits result = {0};

    for (int i = 0; i < right->count; i++) {
        for (int times = 0; times < right->at[i]; times++)
            add_shifted(&result, left, i);
    }
    return result;
}

static void shift_up(struct digits *number, int places)
{
    if (number->count == 0 || places == 0)
        return;
    if (number->count + places > PLACES)
        abort();
    memmove(number->at + places, number->at, (size_t)number->count);
    memset(number->at, 0, (size_t)places);
    number->count += places;
}

static void shift_down(struct digits *number, int places)
{
    if (places >= number->count) {
        number->count = 0;
        return;
    }
    memmove(number->at, number->at + places, (size_t)(number->count - places));
    number->count -= places;
}

static struct digits quotient(const struct digits *left, const struct digits *right)
{
    struct digits result = {0}, rest = {0};

    for (int i = left->count - 1; i >= 0; i--) {
        unsigned digit = 0;

        shift_up(&rest, 1);
        if (rest.count == 0)
            rest.count = 1;
        rest.at[0] = left->at[i];
        trim(&rest);
        while (compare(&rest, right) >= 0) {
            subtract(&rest, right);
            digit++;
        }
        multiply_small(&result, 10, digit);
    }
    return result;
}

static bool fits(const struct digits *number)
{
    static uint16_t const most[] = {65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535};
    static struct digits limit;

    if (limit.count == 0)
        limit = from_words(most, DECIMAL_WORDS);
    return compare(number, &limit) <= 0;
}

static struct value read_value(const Decimal *number)
{
    struct value result = {.digits = from_words(number->mantissa, number->length),
                           .exponent = number->exponent,
                           .negative = number->negative,
                           .nan = number->length == 0 && number->negative};
    return result;
}

static int words_of(const struct digits *number)
{
    static uint16_t const one[] = {0, 1};
    struct digits base = from_words(one, 2), rest = *number;
    int words = 0;

    for (; rest.count != 0; words++)
        rest = quotient(&rest, &base);
    return words;
}

static void squeeze(struct value *number)
{
    while (!fits(&number->digits)) {
        shift_down(&number->digits, 1);
        number->exponent++;
    }
}

static void compact(struct value *number)
{
    while (number->digits.count != 0 && number->digits.at[0] == 0 && number->exponent < 127) {
        shift_down(&number->digits, 1);
        number->exponent++;
    }
}

static enum decimal_error finish(struct value *number)
{
    enum decimal_error error = DECIMAL_OK;

    if (number->exponent > 127)
        error = DECIMAL_OVERFLOW;
    else if (number->exponent < -128)
        error = DECIMAL_UNDERFLOW;
    if (error != DECIMAL_OK)
        *number = (struct value){.nan = true, .negative = true};
    return error;
}

static enum decimal_error align(struct value *left, struct value *right)
{
    static int const spare[] = {38, 33, 28, 24, 19, 14, 9, 4, 0};
    struct value *const upper = left->exponent > right->exponent ? left : right;
    struct value *const lower = upper == left ? right : left;
    int const distance = upper->exponent - lower->exponent;
    struct digits scaled = upper->digits, reduced = lower->digits;
    int places;

    if (distance == 0)
        return DECIMAL_OK;
    shift_up(&scaled, distance);
    if (fits(&scaled)) {
        upper->digits = scaled;
        upper->exponent = lower->exponent;
        return DECIMAL_OK;
    }
    places = spare[words_of(&upper->digits)];
    shift_down(&reduced, distance - places);
    if (reduced.count != 0) {
        shift_up(&upper->digits, places);
        upper->exponent -= places;
    }
    lower->digits = reduced;
    lower->exponent = upper->exponent;
    return DECIMAL_LOSS_OF_PRECISION;
}

static struct value not_a_number(void)
{
    return (struct value){.nan = true, .negative = true};
}

static enum decimal_error expect_sum(struct value left, struct value right, bool minus,
                                     struct value *result)
{
    enum decimal_error error;
    int order;

    if (left.nan || right.nan) {
        *result = not_a_number();
        return DECIMAL_OVERFLOW;
    }
    if (minus && right.digits.count != 0)
        right.negative = !right.negative;
    if (left.digits.count == 0 || right.digits.count == 0) {
        *result = left.digits.count == 0 ? right : left;
        return DECIMAL_OK;
    }
    error = align(&left, &right);
    if (minus)
        error = DECIMAL_OK;
    if (left.digits.count == 0 || right.digits.count == 0) {
        *result = left.digits.count == 0 ? right : left;
        return error;
    }
    order = compare(&left.digits, &right.digits);
    if (left.negative == right.negative) {
        add_shifted(&left.digits, &right.digits, 0);
        *result = left;
    }
    else if (order == 0) {
        *result = (struct value){0};
    }
    else if (order > 0) {
        subtract(&left.digits, &right.digits);
        *result = left;
    }
    else {
        subtract(&right.digits, &left.digits);
        *result = right;
    }
    squeeze(result);
    if (finish(result) != DECIMAL_OK)
        return DECIMAL_OVERFLOW;
    compact(result);
    return error;
}

static enum decimal_error expect_product(struct value left, struct value right,
                                         struct value *result)
{
    *result = not_a_number();
    if (left.nan || right.nan)
        return DECIMAL_OVERFLOW;
    *result = (struct value){0};
    if (left.digits.count == 0 || right.digits.count == 0)
        return DECIMAL_OK;
    result->digits = product(&left.digits, &right.digits);
    result->exponent = left.exponent + right.exponent;
    result->negative = left.negative != right.negative;
    squeeze(result);
    compact(result);
    return finish(result);
}

static enum decimal_error expect_quotient(struct value left, struct value right,
                                          struct value *result)
{
    enum decimal_error error;

    *result = not_a_number();
    if (left.nan || right.nan)
        return DECIMAL_OVERFLOW;
    if (right.digits.count == 0)
        return DECIMAL_DIVIDE_BY_ZERO;
    *result = (struct value){0};
    if (left.digits.count == 0)
        return DECIMAL_OK;
    if (left.exponent - right.exponent >= 19) {
        struct value first = left, second = right;

        align(&first, &second);
        if (first.digits.count != 0 && second.digits.count != 0) {
            left = first;
            right = second;
        }
    }
    shift_up(&left.digits, 38);
    result->digits = quotient(&left.digits, &right.digits);
    result->exponent = left.exponent - right.exponent - 38;
    result->negative = left.negative != right.negative;
    squeeze(result);
    error = finish(result);
    if (error == DECIMAL_OK)
        compact(result);
    return error;
}

static enum decimal_error expect_power(struct value base, int power, struct value *result)
{
    enum decimal_error error = DECIMAL_OK;

    *result = not_a_number();
    if (base.nan)
        return DECIMAL_OVERFLOW;
    *result = (struct value){.digits = {.count = 1, .at = {1}}};
    for (; power != 0; power /= 2) {
        if (power % 2 != 0)
            error = expect_product(*result, base, result);
        if (error == DECIMAL_OK && power > 1)
            error = expect_product(base, base, &base);
        if (error != DECIMAL_OK) {
            *result = not_a_number();
            return error;
        }
    }
    return DECIMAL_OK;
}

static bool expect_round(struct value number, int scale, enum decimal_rounding mode,
                         struct value *result)
{
    int const places = -scale - number.exponent;
    struct digits dropped = number.digits, half = {.count = places, .at = {0}};
    struct digits const one = {.count = 1, .at = {1}};
    int order;
    bool away;

    *result = number;
    if (places <= 0 || number.nan) {
        if (number.nan && places > 0)
            result->exponent = -scale > 127 ? 127 : -scale;
        return true;
    }
    if (dropped.count > places)
        dropped.count = places;
    trim(&dropped);
    half.at[places - 1] = 5;
    order = compare(&dropped, &half);
    shift_down(&result->digits, places);
    if (mode == DECIMAL_ROUND_DOWN)
        away = number.negative && dropped.count != 0;
    else if (mode == DECIMAL_ROUND_UP)
        away = !number.negative && dropped.count != 0;
    else if (mode == DECIMAL_ROUND_BANKERS && order == 0)
        away = result->digits.count != 0 && result->digits.at[0] % 2 != 0;
    else
        away = order >= 0;
    if (away)
        add_shifted(&result->digits, &one, 0);
    result->exponent = -scale;
    if (result->exponent > 127) {
        shift_up(&result->digits, result->exponent - 127);
        result->exponent = 127;
        if (!fits(&result->digits))
            return false;
    }
    if (result->digits.count == 0)
        result->negative = false;
    compact(result);
    return true;
}

static int expect_order(struct value left, struct value right)
{
    int order;

    if (left.nan || right.nan)
        return (int)right.nan - (int)left.nan;
    if (left.negative != right.negative)
        return left.negative ? -1 : 1;
    if (left.exponent > right.exponent)
        shift_up(&left.digits, left.exponent - right.exponent);
    else
        shift_up(&right.digits, right.exponent - left.exponent);
    order = compare(&left.digits, &right.digits);
    return left.negative ? -order : order;
}

static void show(const char *name, const Decimal *number)
{
    printf("  %s %c%de%d%s:", name, number->negative ? '-' : '+', number->length, number->exponent,
           number->compact ? "c" : "");
    for (int i = DECIMAL_WORDS - 1; i >= 0; i--)
        printf("%04x", number->mantissa[i]);
    printf("\n");
}

static void expect(bool right, const char *what, const Decimal *left, const Decimal *other,
                   const Decimal *result)
{
    if (right)
        return;
    if (failed++ < ERRORS_SHOWN) {
        printf("%s\n", what);
        show("left ", left);
        show("right", other);
        show("gives", result);
    }
}

static bool is(const Decimal *number, const struct value *expected)
{
    struct value const got = read_value(number);

    for (int i = number->length; i < DECIMAL_WORDS; i++) {
        if (number->mantissa[i] != 0)
            return false;
    }
    if (number->length > 0 && number->mantissa[number->length - 1] == 0)
        return false;
    return number->reserved == 0 && got.exponent == expected->exponent &&
           got.negative == expected->negative && compare(&got.digits, &expected->digits) == 0;
}

static Decimal random_number(void)
{
    Decimal number = {.exponent = (int8_t)(below(256) - 128)};
    unsigned __int128 mantissa = (unsigned __int128)draw() << 64 | draw();
    unsigned __int128 ten = 1;
    int const size = below(129);

    if (below(2) != 0)
        number.exponent = (int8_t)(below(40) - 20);
    for (int i = below(39); i > 0; i--)
        ten *= 10;
    mantissa = size == 0 ? 0 : mantissa >> (128 - size);
    switch (below(6)) {
    case 0:
        mantissa = mantissa < ~(unsigned __int128)0 / ten ? mantissa * ten : ten;
        break;
    case 1:
        mantissa = ~(unsigned __int128)0 - (unsigned)below(100);
        break;
    case 2:
        mantissa = (unsigned)below(100);
        break;
    case 3:
        mantissa = ten + (unsigned)below(3) - 1;
        break;
    default:
        break;
    }
    for (int i = 0; i < DECIMAL_WORDS; i++) {
        number.mantissa[i] = (uint16_t)(mantissa >> (16 * i));
        if (number.mantissa[i] != 0)
            number.length = (unsigned)(i + 1) & 15;
    }
    number.negative = (unsigned)below(2) & (number.length != 0 || below(8) == 0) & 1;
    return number;
}

static void check_pair(const Decimal *x, const Decimal *y)
{
    struct value const left = read_value(x), right = read_value(y);
    struct value expected;
    enum decimal_error error;
    Decimal result, other;

    error = expect_sum(left, right, false, &expected);
    expect(decimal_add(&result, x, y) == error && is(&result, &expected), "add", x, y, &result);
    error = expect_sum(left, right, true, &expected);
    expect(decimal_subtract(&result, x, y) == error && is(&result, &expected), "subtract", x, y,
           &result);
    error = expect_product(left, right, &expected);
    expect(decimal_multiply(&result, x, y) == error && is(&result, &expected), "multiply", x, y,
           &result);
    error = expect_quotient(left, right, &expected);
    expect(decimal_divide(&result, x, y) == error && is(&result, &expected), "divide", x, y,
           &result);
    expect(decimal_compare(x, y) == expect_order(left, right), "compare", x, y, x);

    result = *x;
    other = *y;
    if (x->exponent != y->exponent) {
        struct value first = left, second = right;

        error = align(&first, &second);
        expect(decimal_normalize(&result, &other) == error && is(&result, &first) &&
                   is(&other, &second),
               "normalize", x, y, &result);
    }
    result = *x;
    decimal_add(&result, &result, &result);
    decimal_add(&other, x, x);
    expect(memcmp(&result, &other, sizeof(result)) == 0, "one place for all", x, x, &result);
}

static void check_one(const Decimal *x)
{
    struct value const number = read_value(x);
    struct value expected;
    enum decimal_error error;
    Decimal result, again;
    char text[DECIMAL_TEXT_LENGTH];
    uint16_t units[DECIMAL_TEXT_LENGTH];
    uint16_t const point = '.';
    size_t length;
    int const scale = below(2) != 0 ? below(80) - 40 : below(400) - 200;
    int const power = below(2) != 0 ? below(10) : below(300);
    int const tens = below(300) - 150;
    enum decimal_rounding const mode = (enum decimal_rounding)below(4);

    result = *x;
    if (expect_round(number, scale, mode, &expected)) {
        decimal_round(&result, x, scale, mode);
        expect(is(&result, &expected), "round", x, x, &result);
    }
    else {
        decimal_round(&result, x, scale, mode);
        expect(memcmp(&result, x, sizeof(result)) == 0, "round too far", x, x, &result);
    }
    error = expect_power(number, power, &expected);
    expect(decimal_power(&result, x, (uint64_t)power) == error && is(&result, &expected), "power",
           x, x, &result);

    expected = number;
    expected.exponent += tens;
    if (number.nan) {
        expected = not_a_number();
        error = DECIMAL_OVERFLOW;
    }
    else {
        if (number.digits.count == 0)
            expected.exponent = 0;
        error = finish(&expected);
    }
    expect(decimal_scale(&result, x, (int16_t)tens) == error && is(&result, &expected),
           "power of ten", x, x, &result);

    expected = number;
    compact(&expected);
    result = *x;
    decimal_compact(&result);
    expect(is(&result, &expected) && result.compact == (x->length != 0), "compact", x, x, &result);
    expect(decimal_compare(&result, x) == 0, "compact is equal", x, x, &result);

    length = decimal_to_text(x, text);
    for (size_t i = 0; i < length; i++)
        units[i] = (unsigned char)text[i];
    again = decimal_from_text(units, length, &point, 1);
    if (x->exponent <= 0)
        expect(memcmp(&again, &result, sizeof(again)) == 0 || x->length == 0, "text", x, x, &again);
}

static uint16_t *own_units(const char *text, size_t length)
{
    uint16_t *const units = malloc(length * sizeof(uint16_t) + 1);

    if (units == NULL)
        abort();
    for (size_t i = 0; i < length; i++)
        units[i] = (unsigned char)text[i];
    return units;
}

static void check_text(void)
{
    static const char letters[] = "0123456789012345678900000.,eE-+ x:";
    char text[80];
    size_t const length = (size_t)below(80), first = (size_t)below(80);
    uint16_t *units, *separator;
    Decimal number;

    for (size_t i = 0; i < length; i++)
        text[i] = letters[below(sizeof(letters) - 1)];
    units = own_units(text, length);
    separator = own_units("::", 2);
    number = decimal_from_text(units, length, separator, 1 + first % 2);
    expect(number.length <= DECIMAL_WORDS && number.reserved == 0, "damaged text", &number, &number,
           &number);
    free(units);
    free(separator);
}

static void expect_whole(const char *what, const Decimal *result)
{
    expect(result->length <= DECIMAL_WORDS && result->reserved == 0, what, result, result, result);
}

static void check_garbage(void)
{
    union {
        unsigned char bytes[sizeof(Decimal)];
        Decimal number;
    } one, two;
    Decimal result;
    char text[DECIMAL_TEXT_LENGTH];
    union {
        uint64_t bits;
        double number;
    } real = {.bits = draw()};

    for (size_t i = 0; i < sizeof(one.bytes); i++) {
        one.bytes[i] = (unsigned char)draw();
        two.bytes[i] = (unsigned char)draw();
    }
    decimal_add(&result, &one.number, &two.number);
    expect_whole("add", &result);
    decimal_subtract(&result, &one.number, &two.number);
    expect_whole("subtract", &result);
    decimal_multiply(&result, &one.number, &two.number);
    expect_whole("multiply", &result);
    decimal_divide(&result, &one.number, &two.number);
    expect_whole("divide", &result);
    decimal_power(&result, &one.number, draw());
    expect_whole("power", &result);
    decimal_scale(&result, &one.number, (int16_t)draw());
    expect_whole("scale", &result);
    decimal_scale(&result, &one.number, 0);
    expect_whole("scale by 0", &result);
    decimal_round(&result, &one.number, (int64_t)draw(), (enum decimal_rounding)below(8));
    expect_whole("round", &result);
    decimal_round(&result, &one.number, below(300) - 150, (enum decimal_rounding)below(8));
    expect_whole("round near", &result);
    decimal_copy(&result, &one.number);
    expect_whole("copy", &result);
    decimal_compare(&one.number, &two.number);
    decimal_to_double(&one.number);
    decimal_to_int64(&one.number);
    decimal_to_uint64(&one.number);
    expect(decimal_to_text(&one.number, text) <= sizeof(text), "text of garbage", &one.number,
           &one.number, &one.number);
    result = decimal_from_double(real.number);
    expect_whole("double", &result);
    result = decimal_from_digits(draw(), below(1000) - 500, below(2) != 0);
    expect_whole("digits", &result);
    result = decimal_from_integer(draw(), below(1000) - 500, below(2) != 0);
    expect_whole("integer", &result);
    result = one.number;
    decimal_compact(&result);
    expect_whole("compact", &result);
    if (below(2) != 0)
        two.number.exponent = one.number.exponent;
    decimal_normalize(&one.number, &two.number);
    expect_whole("normalize left", &one.number);
    expect_whole("normalize right", &two.number);
}

static Decimal parse(const char *text)
{
    uint16_t *const units = own_units(text, strlen(text));
    uint16_t const point = '.';
    Decimal const number = decimal_from_text(units, strlen(text), &point, 1);

    free(units);
    return number;
}

static void expect_text(const char *what, const Decimal *number, const char *expected)
{
    char text[DECIMAL_TEXT_LENGTH + 1];

    text[decimal_to_text(number, text)] = '\0';
    if (strcmp(text, expected) != 0) {
        failed++;
        printf("%s: %s, expected %s\n", what, text, expected);
    }
}

static void expect_error(const char *what, enum decimal_error error, enum decimal_error expected)
{
    if (error != expected) {
        failed++;
        printf("%s: error %d, expected %d\n", what, (int)error, (int)expected);
    }
}

static void check_measured(void)
{
    static struct {
        const char *text, *result;
    } const texts[] = {
        {"1.50", "1.5"},
        {"-0", "0"},
        {"", "NaN"},
        {"x1", "NaN"},
        {"-", "0"},
        {"--1", "0"},
        {"e5", "0"},
        {"-e", "NaN"},
        {"-e5", "0"},
        {"0x10", "0"},
        {"1,5", "1"},
        {"1e", "1"},
        {"1e+", "1"},
        {"1.5e5.5", "150000"},
        {"10e-129", "NaN"},
        {"0e999", "NaN"},
        {"0.1e128",
         "10000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "00000000000000000000000000000000000000000000000"
         "0"},
        {"340282366920938463463374607431768211455", "340282366920938463463374607431768211455"},
        {"340282366920938463463374607431768211456", "340282366920938463463374607431768211450"},
        {"1e99999999999999999999", "NaN"},
        {"1e4294967297", "NaN"},
    };
    static struct {
        const char *text;
        int scale;
        const char *results[4];
    } const rounds[] = {
        {"2.5", 0, {"3", "2", "3", "2"}},         {"-2.5", 0, {"-3", "-3", "-2", "-2"}},
        {"3.5", 0, {"4", "3", "4", "4"}},         {"12.345", 1, {"12.3", "12.3", "12.4", "12.3"}},
        {"12.345", -1, {"10", "10", "20", "10"}}, {"0.001", 2, {"0", "0", "0.01", "0"}},
        {"-0.001", 2, {"0", "-0.01", "0", "0"}},  {"50", -2, {"100", "0", "100", "0"}},
    };
    static struct {
        double number;
        const char *scaled;
    } const reals[] = {
        {1.0 / 3, "0.333333333333333248"},
        {16777216, "16777216"},
        {-2.5, "-2.5"},
        {0, "0"},
        {NAN, "NaN"},
        {1e-111, "0"},
    };
    static struct {
        uint64_t mantissa;
        int exponent;
        bool negative;
        const char *result;
    } const digits[] = {
        {3333333333333333, -16, false, "0.3333333333333333"},
        {1677722, 1, false, "16777220"},
        {2500000000000000, -15, true, "-2.5"},
        {0, -15, true, "0"},
        {1000000, 121, true, "-1e127"},
        {1000000, 122, false, "NaN"},
        {15, -129, false, "NaN"},
        {9999999999999999, INT32_MAX - 16, false, "NaN"},
    };
    Decimal const third = parse("0.33333333333333333333333333333333333333");
    Decimal const zero = parse("0"), one = parse("1"), two = parse("2"), three = parse("3");
    Decimal const least = parse("1e-128"), five = parse("5");
    Decimal number, other;

    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        number = parse(texts[i].text);
        expect_text(texts[i].text, &number, texts[i].result);
    }
    for (size_t i = 0; i < sizeof(rounds) / sizeof(rounds[0]); i++) {
        for (int mode = 0; mode < 4; mode++) {
            number = parse(rounds[i].text);
            decimal_round(&number, &number, rounds[i].scale, (enum decimal_rounding)mode);
            expect_text(rounds[i].text, &number, rounds[i].results[mode]);
        }
    }
    for (size_t i = 0; i < sizeof(reals) / sizeof(reals[0]); i++) {
        number = decimal_from_double(reals[i].number);
        expect_text("a double in steps of ten", &number, reals[i].scaled);
    }
    for (size_t i = 0; i < sizeof(digits) / sizeof(digits[0]); i++) {
        number = decimal_from_digits(digits[i].mantissa, digits[i].exponent, digits[i].negative);
        other = parse(digits[i].result);
        expect(memcmp(&number, &other, sizeof(number)) == 0, digits[i].result, &number, &other,
               &number);
    }
    expect_error("1 / 3", decimal_divide(&number, &one, &three), DECIMAL_OK);
    expect(memcmp(&number, &third, sizeof(number)) == 0, "1 / 3", &one, &three, &number);
    expect_error("1 / 0", decimal_divide(&number, &one, &zero), DECIMAL_DIVIDE_BY_ZERO);
    expect_text("1 / 0", &number, "NaN");
    expect_error("0 / 0", decimal_divide(&number, &zero, &zero), DECIMAL_DIVIDE_BY_ZERO);
    expect_error("0 ^ 0", decimal_power(&number, &zero, 0), DECIMAL_OK);
    expect_text("0 ^ 0", &number, "1");
    expect_error("2 ^ -1", decimal_power(&number, &two, UINT64_MAX), DECIMAL_OK);
    expect_text("2 ^ -1", &number, "0.5");
    expect_error("0 ^ -1", decimal_power(&number, &zero, UINT64_MAX), DECIMAL_OK);
    expect_text("0 ^ -1", &number, "NaN");
    expect_error("1 ^ 2^63", decimal_power(&number, &one, (uint64_t)1 << 63), DECIMAL_OK);
    expect_text("1 ^ 2^63", &number, "1");
    expect_error("2 ^ 2^63", decimal_power(&number, &two, (uint64_t)1 << 63), DECIMAL_OVERFLOW);
    expect_error("1e-128 squared", decimal_multiply(&number, &least, &least), DECIMAL_UNDERFLOW);
    expect_text("1e-128 squared", &number, "NaN");
    decimal_round(&number, &five, INT64_MIN, DECIMAL_ROUND_PLAIN);
    expect_text("the lowest scale", &number, "0");

    number = parse("9223372036854775807.9");
    if (decimal_to_int64(&number) != 0 || decimal_to_uint64(&number) != 1844674407370955161ULL) {
        failed++;
        printf("the low 64 bits of a mantissa\n");
    }
    number = parse("1e23");
    if (decimal_to_double(&number) != 9.9999999999999992e22) {
        failed++;
        printf("the double of 1e23\n");
    }
    number = parse("x");
    if (decimal_to_int64(&number) != 9 || decimal_to_uint64(&number) != 9 ||
        !isnan(decimal_to_double(&number))) {
        failed++;
        printf("the numbers of NaN\n");
    }
}

int main(int count, char **arguments)
{
    long const rounds = count > 1 ? atol(arguments[1]) : 1000;

    state = (count > 2 ? strtoull(arguments[2], NULL, 10) : 1) * 0x9E3779B97F4A7C15ULL | 1;
    check_measured();
    for (long i = 0; i < rounds; i++) {
        Decimal const x = random_number();
        Decimal y = random_number();

        if (below(8) == 0)
            y.exponent = x.exponent;
        check_pair(&x, &y);
        check_one(&x);
        check_text();
        check_garbage();
    }
    printf("foundation_decimal: %ld rounds, %ld failed\n", rounds, failed);
    return failed != 0;
}
