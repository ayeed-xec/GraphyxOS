// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <Foundation/Foundation.h>
#include <limits.h>
#include <stdint.h>
#include <sys/wait.h>

#include "../../probe.h"

typedef unsigned __int128 uint128;

typedef struct {
    const char *name;
    NSDecimal value;
} named_decimal;

typedef NSCalculationError (*binary_function)(NSDecimal *, const NSDecimal *, const NSDecimal *,
                                              NSRoundingMode);

static uint128 const all_ones = ~(uint128)0;
static NSRoundingMode const modes[] = {NSRoundPlain, NSRoundDown, NSRoundUp, NSRoundBankers};
static const char *const mode_names[] = {"plain", "down", "up", "bankers"};
static const struct {
    const char *name;
    binary_function function;
} operations[] = {
    {"add", NSDecimalAdd},
    {"subtract", NSDecimalSubtract},
    {"multiply", NSDecimalMultiply},
    {"divide", NSDecimalDivide},
};

static uint128 ten_to(unsigned power)
{
    uint128 value = 1;

    while (power-- > 0)
        value *= 10;
    return value;
}

static NSDecimal make(int sign, uint128 mantissa, int exponent)
{
    NSDecimal value;

    memset(&value, 0, sizeof(value));
    value._exponent = exponent;
    value._isNegative = sign < 0;
    while (mantissa != 0) {
        value._mantissa[value._length++] = (unsigned short)mantissa;
        mantissa >>= 16;
    }
    return value;
}

static NSDecimal not_a_number(void)
{
    NSDecimal value = make(1, 0, 0);

    value._isNegative = 1;
    return value;
}

static void poison(NSDecimal *value)
{
    memset(value, 0xaa, sizeof(*value));
}

static const char *spell(const NSDecimal *value)
{
    static char texts[16][64];
    static unsigned next;
    char *const text = texts[next++ % 16];
    NSDecimal untouched;

    poison(&untouched);
    if (memcmp(value, &untouched, sizeof(untouched)) == 0)
        return "untouched";
    int used = snprintf(text, 64, "%s%c%de%d:", value->_isNegative ? "-" : "+",
                        value->_isCompact ? 'c' : 'n', value->_length, value->_exponent);

    for (int i = value->_length < NSDecimalMaxSize ? value->_length : NSDecimalMaxSize; i-- > 0;)
        used += snprintf(text + used, 64 - (size_t)used, "%04x", value->_mantissa[i]);
    return text;
}

static NSString *in_child(NSString * (^body)(void))
{
    int status = 0, ends[2];
    char text[1024];
    ssize_t count;
    pid_t process;

    must(pipe(ends) == 0, "pipe");
    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        @autoreleasepool {
            const char *answer;

            @try {
                answer = [body() UTF8String];
            }
            @catch (NSException *exception) {
                answer = [[NSString stringWithFormat:@"raised %@ <%@>", [exception name],
                                                     [exception reason]] UTF8String];
            }
            if (answer == NULL)
                answer = "(null)";
            _exit(write(ends[1], answer, strlen(answer)) < 0);
        }
    }
    close(ends[1]);
    count = read(ends[0], text, sizeof(text) - 1);
    close(ends[0]);
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        return [NSString stringWithFormat:@"signal %d", signal_of(status)];
    text[count > 0 ? count : 0] = '\0';
    return [NSString stringWithUTF8String:text];
}

static void print_part(const char *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
    fflush(stdout);
}

static void line_in_child(void (^body)(void))
{
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        body();
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        print_part(" signal=%d", signal_of(status));
    print_part("\n");
}

static void probe_layout(void)
{
    NSDecimal value;
    struct {
        const char *name;
        NSDecimal value;
    } fields[6];
    uint32_t head;

    memset(fields, 0, sizeof(fields));
    fields[0].name = "exponent=-1";
    fields[0].value._exponent = -1;
    fields[1].name = "length=15";
    fields[1].value._length = 15;
    fields[2].name = "isNegative=1";
    fields[2].value._isNegative = 1;
    fields[3].name = "isCompact=1";
    fields[3].value._isCompact = 1;
    fields[4].name = "reserved=all";
    fields[4].value._reserved = 0x3ffff;
    fields[5].name = "exponent=-128";
    fields[5].value._exponent = -128;
    probe_note("layout", "size=%zu alignment=%zu mantissa-offset=%zu max-size=%d no-scale=%d",
               sizeof(value), _Alignof(NSDecimal), offsetof(NSDecimal, _mantissa), NSDecimalMaxSize,
               NSDecimalNoScale);
    probe_note("layout", "encoding=%s", @encode(NSDecimal));
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        memcpy(&head, &fields[i].value, sizeof(head));
        probe_note("layout", "field=%s first-word=%08x", fields[i].name, head);
    }
    probe_note("layout", "errors none=%lu precision=%lu underflow=%lu overflow=%lu zero=%lu",
               (unsigned long)NSCalculationNoError, (unsigned long)NSCalculationLossOfPrecision,
               (unsigned long)NSCalculationUnderflow, (unsigned long)NSCalculationOverflow,
               (unsigned long)NSCalculationDivideByZero);
}

static void raw_line(const char *name, const NSDecimal *value)
{
    char text[sizeof(NSDecimal) * 2 + 1];
    unsigned char bytes[sizeof(NSDecimal)];

    memcpy(bytes, value, sizeof(bytes));
    for (size_t i = 0; i < sizeof(bytes); i++)
        snprintf(text + 2 * i, 3, "%02x", bytes[i]);
    probe_note("raw", "case=%s bytes=%s", name, text);
}

static void probe_raw(void)
{
    NSDecimal const five = make(1, 5, 0), two = make(1, 25, -1), none = not_a_number();
    NSDecimal const zero = make(1, 0, 3), hundred = make(1, 100, 0), three = make(1, 3, 0);
    NSDecimal result, dirty = make(1, 100, 0);

    dirty._reserved = 0x15555;
    for (int i = 1; i < NSDecimalMaxSize; i++)
        dirty._mantissa[i] = 0x7777;
    raw_line("source-five", &five);
    poison(&result);
    NSDecimalCopy(&result, &five);
    raw_line("copy", &result);
    poison(&result);
    NSDecimalCopy(&result, &dirty);
    raw_line("copy-dirty", &result);
    result = dirty;
    NSDecimalCompact(&result);
    raw_line("compact-dirty", &result);
    poison(&result);
    NSDecimalRound(&result, &two, 0, NSRoundPlain);
    raw_line("round", &result);
    poison(&result);
    NSDecimalRound(&result, &two, NSDecimalNoScale, NSRoundPlain);
    raw_line("round-no-scale", &result);
    for (size_t i = 0; i < 4; i++) {
        char name[32];

        poison(&result);
        operations[i].function(&result, &five, &two, NSRoundPlain);
        raw_line(operations[i].name, &result);
        poison(&result);
        operations[i].function(&result, &five, &none, NSRoundPlain);
        snprintf(name, sizeof(name), "%s-nan", operations[i].name);
        raw_line(name, &result);
        poison(&result);
        operations[i].function(&result, &zero, &five, NSRoundPlain);
        snprintf(name, sizeof(name), "%s-zero-left", operations[i].name);
        raw_line(name, &result);
        poison(&result);
        operations[i].function(&result, &five, &zero, NSRoundPlain);
        snprintf(name, sizeof(name), "%s-zero-right", operations[i].name);
        raw_line(name, &result);
    }
    poison(&result);
    NSDecimalDivide(&result, &hundred, &three, NSRoundPlain);
    raw_line("divide-long", &result);
    poison(&result);
    NSDecimalPower(&result, &five, 0, NSRoundPlain);
    raw_line("power-0", &result);
    poison(&result);
    NSDecimalPower(&result, &five, 3, NSRoundPlain);
    raw_line("power-3", &result);
    poison(&result);
    NSDecimalMultiplyByPowerOf10(&result, &hundred, 2, NSRoundPlain);
    raw_line("power-of-10", &result);
}

static void probe_compact(void)
{
    NSDecimal flagged = make(1, 100, 0), leading = make(1, 5, 0), long_zero = make(1, 0, 0);
    NSDecimal negative_zero_words = make(-1, 1, 4), leading_ten = make(1, 50, 0);

    flagged._isCompact = 1;
    leading._length = 4;
    leading_ten._length = 8;
    long_zero._length = 3;
    long_zero._exponent = 5;
    negative_zero_words._mantissa[0] = 0;
    named_decimal const rows[] = {
        {"5", make(1, 5, 0)},
        {"100", make(1, 100, 0)},
        {"-100", make(-1, 100, 0)},
        {"1000000", make(1, 1000000, 0)},
        {"65536", make(1, 65536, 0)},
        {"655360", make(1, 655360, 0)},
        {"10^38", make(1, ten_to(38), 0)},
        {"10^38e-128", make(1, ten_to(38), -128)},
        {"2^128-1", make(1, all_ones, 0)},
        {"2^128-6", make(1, all_ones - 5, 0)},
        {"zero", make(1, 0, 0)},
        {"zero-e5", make(1, 0, 5)},
        {"zero-e-5", make(1, 0, -5)},
        {"nan", not_a_number()},
        {"10e126", make(1, 10, 126)},
        {"10e127", make(1, 10, 127)},
        {"100e126", make(1, 100, 126)},
        {"100e127", make(1, 100, 127)},
        {"1000e125", make(1, 1000, 125)},
        {"100-flagged-compact", flagged},
        {"5-with-zero-words", leading},
        {"50-with-zero-words", leading_ten},
        {"zero-with-zero-words", long_zero},
        {"negative-zero-word", negative_zero_words},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        NSDecimal value = rows[i].value, copy;

        NSDecimalCompact(&value);
        poison(&copy);
        NSDecimalCopy(&copy, &rows[i].value);
        probe_note("compact", "case=%s before=%s after=%s copy=%s nan=%d", rows[i].name,
                   spell(&rows[i].value), spell(&value), spell(&copy),
                   NSDecimalIsNotANumber(&rows[i].value));
    }
}

static void probe_compare(void)
{
    NSDecimal wide_zero = make(1, 0, 0), wide_five = make(1, 5, 0);

    wide_zero._length = 2;
    wide_five._length = 3;
    named_decimal const rows[] = {
        {"nan", not_a_number()},
        {"0", make(1, 0, 0)},
        {"0e9", make(1, 0, 9)},
        {"0-wide", wide_zero},
        {"5", make(1, 5, 0)},
        {"5-wide", wide_five},
        {"50e-1", make(1, 50, -1)},
        {"5000e-3", make(1, 5000, -3)},
        {"-5", make(-1, 5, 0)},
        {"-50e-1", make(-1, 50, -1)},
        {"1e127", make(1, 1, 127)},
        {"1e-128", make(1, 1, -128)},
        {"-1e127", make(-1, 1, 127)},
        {"-1e-128", make(-1, 1, -128)},
        {"max", make(1, all_ones, 127)},
        {"max-1", make(1, all_ones - 1, 127)},
        {"2^128-1", make(1, all_ones, 0)},
        {"2^128-1e-1", make(1, all_ones, -1)},
        {"10^38", make(1, ten_to(38), 0)},
        {"1e38", make(1, 1, 38)},
        {"1e39", make(1, 1, 39)},
        {"10^38+1e-38", make(1, ten_to(38) + 1, -38)},
        {"1", make(1, 1, 0)},
    };
    size_t const count = sizeof(rows) / sizeof(rows[0]);

    for (size_t i = 0; i < count; i++) {
        char line[256] = "";

        for (size_t j = 0; j < count; j++) {
            size_t const used = strlen(line);
            snprintf(line + used, sizeof(line) - used, "%s%ld", j != 0 ? "," : "",
                     (long)NSDecimalCompare(&rows[i].value, &rows[j].value));
        }
        probe_note("compare", "one=%s value=%s with-each-in-order=%s", rows[i].name,
                   spell(&rows[i].value), line);
    }
}

static void round_line(const char *name, const NSDecimal *value, NSInteger scale)
{
    line_in_child(^{
      print_part("round case=%s scale=%ld value=%s", name, (long)scale, spell(value));
      for (size_t i = 0; i < 4; i++) {
          NSDecimal result;

          poison(&result);
          NSDecimalRound(&result, value, scale, modes[i]);
          print_part(" %s=%s", mode_names[i], spell(&result));
      }
    });
}

static void probe_round(void)
{
    named_decimal const ties[] = {
        {"0.5", make(1, 5, -1)},        {"1.5", make(1, 15, -1)},
        {"2.5", make(1, 25, -1)},       {"-0.5", make(-1, 5, -1)},
        {"-1.5", make(-1, 15, -1)},     {"-2.5", make(-1, 25, -1)},
        {"2.51", make(1, 251, -2)},     {"2.49", make(1, 249, -2)},
        {"2.4999", make(1, 24999, -4)}, {"-2.51", make(-1, 251, -2)},
        {"-2.49", make(-1, 249, -2)},   {"2.500", make(1, 2500, -3)},
        {"2.5001", make(1, 25001, -4)}, {"3.5001", make(1, 35001, -4)},
        {"9.5", make(1, 95, -1)},       {"99.95", make(1, 9995, -2)},
        {"0.05", make(1, 5, -2)},       {"0.04", make(1, 4, -2)},
        {"0.0001", make(1, 1, -4)},     {"-0.0001", make(-1, 1, -4)},
        {"0.51", make(1, 51, -2)},
    };
    named_decimal const others[] = {
        {"15", make(1, 15, 0)},
        {"25", make(1, 25, 0)},
        {"100", make(1, 100, 0)},
        {"123e2", make(1, 123, 2)},
        {"2^128-1", make(1, all_ones, 0)},
        {"2^128-1e-5", make(1, all_ones, -5)},
        {"2^128-1e-39", make(1, all_ones, -39)},
        {"max", make(1, all_ones, 127)},
        {"1e-128", make(1, 1, -128)},
        {"5e-128", make(1, 5, -128)},
        {"0e-5", make(1, 0, -5)},
        {"nan", not_a_number()},
    };
    static const NSInteger scales[] = {0, -1, -2, 3, -38, 127, 128, -127, -128, -129};
    static const NSInteger extremes[] = {129,   255,   256,      32766,    SHRT_MAX,
                                         32768, -255,  -256,     SHRT_MIN, 65535,
                                         65536, 65537, LONG_MAX, LONG_MIN};
    NSDecimal const value = make(1, 12345, -3);

    for (size_t i = 0; i < sizeof(ties) / sizeof(ties[0]); i++)
        round_line(ties[i].name, &ties[i].value, 0);
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        for (size_t j = 0; j < sizeof(scales) / sizeof(scales[0]); j++)
            round_line(others[i].name, &others[i].value, scales[j]);
    }
    for (size_t i = 0; i < sizeof(extremes) / sizeof(extremes[0]); i++) {
        NSInteger const scale = extremes[i];

        round_line("12.345", &value, scale);
    }
    line_in_child(^{
      NSDecimal result;

      print_part("round case=12.345 scale=1 mode=4");
      poison(&result);
      NSDecimalRound(&result, &value, 1, (NSRoundingMode)4);
      print_part(" result=%s", spell(&result));
    });
}

static void probe_normalize(void)
{
    static NSRoundingMode const two_modes[] = {NSRoundPlain, NSRoundUp};
    struct {
        const char *name;
        NSDecimal one, two;
    } const rows[] = {
        {"same-exponent", make(1, 5, 0), make(1, 7, 0)},
        {"1-1.23", make(1, 1, 0), make(1, 123, -2)},
        {"1.23-1", make(1, 123, -2), make(1, 1, 0)},
        {"100-0.5", make(1, 100, 0), make(1, 5, -1)},
        {"-1-0.5", make(-1, 1, 0), make(1, 5, -1)},
        {"0-1.23", make(1, 0, 0), make(1, 123, -2)},
        {"1.23-0", make(1, 123, -2), make(1, 0, 0)},
        {"0e5-1.23", make(1, 0, 5), make(1, 123, -2)},
        {"0-0e5", make(1, 0, 0), make(1, 0, 5)},
        {"nan-1", not_a_number(), make(1, 1, -3)},
        {"1-nan", make(1, 1, 3), not_a_number()},
        {"nan-nan", not_a_number(), not_a_number()},
        {"1e38-1", make(1, 1, 38), make(1, 1, 0)},
        {"1e39-1", make(1, 1, 39), make(1, 1, 0)},
        {"1e40-7", make(1, 1, 40), make(1, 7, 0)},
        {"1e40-123456", make(1, 1, 40), make(1, 123456, 0)},
        {"9e38-15", make(1, 9, 38), make(1, 15, 0)},
        {"1e100-1", make(1, 1, 100), make(1, 1, 0)},
        {"1-1e100", make(1, 1, 0), make(1, 1, 100)},
        {"1e127-1e-128", make(1, 1, 127), make(1, 1, -128)},
        {"full-0.1", make(1, all_ones, 0), make(1, 1, -1)},
        {"full-0.05", make(1, all_ones, 0), make(1, 5, -2)},
        {"full-0.15", make(1, all_ones, 0), make(1, 15, -2)},
        {"0.1-full", make(1, 1, -1), make(1, all_ones, 0)},
        {"full-e3-12345", make(1, all_ones, 3), make(1, 12345, 0)},
        {"full-e3-12500", make(1, all_ones, 3), make(1, 12500, 0)},
        {"10^37-0.1234", make(1, ten_to(37), 0), make(1, 1234, -4)},
        {"3*10^37-0.12", make(1, 3 * ten_to(37), 0), make(1, 12, -2)},
        {"4*10^37-0.12", make(1, 4 * ten_to(37), 0), make(1, 12, -2)},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        for (size_t j = 0; j < 2; j++) {
            const char *const name = rows[i].name;
            NSDecimal const left = rows[i].one, right = rows[i].two;
            NSRoundingMode const mode = two_modes[j];

            line_in_child(^{
              NSDecimal one = left, two = right;
              NSCalculationError error;

              print_part("normalize case=%s mode=%s before=%s,%s", name,
                         mode == NSRoundPlain ? "plain" : "up", spell(&one), spell(&two));
              error = NSDecimalNormalize(&one, &two, mode);
              print_part(" after=%s,%s error=%lu", spell(&one), spell(&two), (unsigned long)error);
            });
        }
    }
}

static void in_each_mode(NSCalculationError (^body)(NSDecimal *, NSRoundingMode))
{
    char first[72] = "";

    for (size_t i = 0; i < 4; i++) {
        NSDecimal result;
        NSCalculationError error;
        char text[72];

        poison(&result);
        error = body(&result, modes[i]);
        snprintf(text, sizeof(text), "%lu/%s", (unsigned long)error, spell(&result));
        if (i == 0)
            strlcpy(first, text, sizeof(first));
        if (i == 0 || strcmp(first, text) != 0)
            print_part(" %s=%s", mode_names[i], text);
    }
}

static void operation_line(const char *name, size_t operation, const NSDecimal *left,
                           const NSDecimal *right)
{
    line_in_child(^{
      print_part("operation case=%s op=%s", name, operations[operation].name);
      in_each_mode(^(NSDecimal *result, NSRoundingMode mode) {
        return operations[operation].function(result, left, right, mode);
      });
    });
}

static void probe_operations(void)
{
    NSDecimal wide_zero = make(1, 0, 0);
    NSDecimal flagged = make(1, 100, 0);

    wide_zero._length = 2;
    flagged._isCompact = 1;
    struct {
        const char *name;
        NSDecimal left, right;
    } const rows[] = {
        {"1,1", make(1, 1, 0), make(1, 1, 0)},
        {"1.5,2.25", make(1, 15, -1), make(1, 225, -2)},
        {"-1.5,1.5", make(-1, 15, -1), make(1, 15, -1)},
        {"1.5,1.5", make(1, 15, -1), make(1, 15, -1)},
        {"1,3", make(1, 1, 0), make(1, 3, 0)},
        {"2,3", make(1, 2, 0), make(1, 3, 0)},
        {"-2,3", make(-1, 2, 0), make(1, 3, 0)},
        {"1,8", make(1, 1, 0), make(1, 8, 0)},
        {"10,2.50", make(1, 10, 0), make(1, 250, -2)},
        {"100,200", make(1, 100, 0), make(1, 200, 0)},
        {"100-flagged,200", flagged, make(1, 200, 0)},
        {"0,5", make(1, 0, 0), make(1, 5, 0)},
        {"0,-5", make(1, 0, 0), make(-1, 5, 0)},
        {"0e7,50", make(1, 0, 7), make(1, 50, 0)},
        {"50,0e7", make(1, 50, 0), make(1, 0, 7)},
        {"-5,0", make(-1, 5, 0), make(1, 0, 0)},
        {"0,0", make(1, 0, 0), make(1, 0, 0)},
        {"0e3,0e-3", make(1, 0, 3), make(1, 0, -3)},
        {"0-wide,5", wide_zero, make(1, 5, 0)},
        {"nan,5", not_a_number(), make(1, 5, 0)},
        {"5,nan", make(1, 5, 0), not_a_number()},
        {"nan,0", not_a_number(), make(1, 0, 0)},
        {"0,nan", make(1, 0, 0), not_a_number()},
        {"nan,nan", not_a_number(), not_a_number()},
        {"1e127,1e-128", make(1, 1, 127), make(1, 1, -128)},
        {"1e-128,1e127", make(1, 1, -128), make(1, 1, 127)},
        {"1e127,-1e-128", make(1, 1, 127), make(-1, 1, -128)},
        {"max,max", make(1, all_ones, 127), make(1, all_ones, 127)},
        {"max,-max", make(1, all_ones, 127), make(-1, all_ones, 127)},
        {"max,1e127", make(1, all_ones, 127), make(1, 1, 127)},
        {"-max,1e127", make(-1, all_ones, 127), make(1, 1, 127)},
        {"max,4e127", make(1, all_ones, 127), make(1, 4, 127)},
        {"max,10", make(1, all_ones, 127), make(1, 10, 0)},
        {"max,2", make(1, all_ones, 127), make(1, 2, 0)},
        {"max,0.5", make(1, all_ones, 127), make(1, 5, -1)},
        {"max,-0.1", make(1, all_ones, 127), make(-1, 1, -1)},
        {"1e-128,1e-128", make(1, 1, -128), make(1, 1, -128)},
        {"3e-128,1e-128", make(1, 3, -128), make(1, 1, -128)},
        {"1e-128,10", make(1, 1, -128), make(1, 10, 0)},
        {"15e-128,0.1", make(1, 15, -128), make(1, 1, -1)},
        {"5e-128,0.1", make(1, 5, -128), make(1, 1, -1)},
        {"20e-128,0.1", make(1, 20, -128), make(1, 1, -1)},
        {"1e-100,1e-28", make(1, 1, -100), make(1, 1, -28)},
        {"1e-100,1e-29", make(1, 1, -100), make(1, 1, -29)},
        {"1e-128,3", make(1, 1, -128), make(1, 3, 0)},
        {"1e-100,3", make(1, 1, -100), make(1, 3, 0)},
        {"1e-90,3", make(1, 1, -90), make(1, 3, 0)},
        {"1e100,1e27", make(1, 1, 100), make(1, 1, 27)},
        {"1e100,1e28", make(1, 1, 100), make(1, 1, 28)},
        {"1e100,1e-28", make(1, 1, 100), make(1, 1, -28)},
        {"1e100,1e-65", make(1, 1, 100), make(1, 1, -65)},
        {"1e100,1e-66", make(1, 1, 100), make(1, 1, -66)},
        {"1e64,1e64", make(1, 1, 64), make(1, 1, 64)},
        {"full,1", make(1, all_ones, 0), make(1, 1, 0)},
        {"full,-1", make(1, all_ones, 0), make(-1, 1, 0)},
        {"-full,-1", make(-1, all_ones, 0), make(-1, 1, 0)},
        {"full-5,5", make(1, all_ones - 5, 0), make(1, 5, 0)},
        {"full,0.4", make(1, all_ones, 0), make(1, 4, -1)},
        {"full,0.5", make(1, all_ones, 0), make(1, 5, -1)},
        {"full,0.6", make(1, all_ones, 0), make(1, 6, -1)},
        {"full,-0.5", make(1, all_ones, 0), make(-1, 5, -1)},
        {"full,full", make(1, all_ones, 0), make(1, all_ones, 0)},
        {"full,-full", make(1, all_ones, 0), make(-1, all_ones, 0)},
        {"10^38-1,1", make(1, ten_to(38) - 1, 0), make(1, 1, 0)},
        {"10^38-1,10^38-1", make(1, ten_to(38) - 1, 0), make(1, ten_to(38) - 1, 0)},
        {"10^38-1,0.5", make(1, ten_to(38) - 1, 0), make(1, 5, -1)},
        {"2*10^38,0.5", make(1, 2 * ten_to(38), 0), make(1, 5, -1)},
        {"2*10^38+1,0.5", make(1, 2 * ten_to(38) + 1, 0), make(1, 5, -1)},
        {"2*10^38+1,-0.5", make(1, 2 * ten_to(38) + 1, 0), make(-1, 5, -1)},
        {"2*10^38+1,0.0001", make(1, 2 * ten_to(38) + 1, 0), make(1, 1, -4)},
        {"2^64,2^64", make(1, (uint128)1 << 64, 0), make(1, (uint128)1 << 64, 0)},
        {"2^64-1,2^64+1", make(1, ((uint128)1 << 64) - 1, 0), make(1, ((uint128)1 << 64) + 1, 0)},
        {"65536,65536", make(1, 65536, 0), make(1, 65536, 0)},
        {"1e38,1", make(1, 1, 38), make(1, 1, 0)},
        {"1e39,1", make(1, 1, 39), make(1, 1, 0)},
        {"1e40,1", make(1, 1, 40), make(1, 1, 0)},
        {"1e40,-1", make(1, 1, 40), make(-1, 1, 0)},
        {"1e39,5", make(1, 1, 39), make(1, 5, 0)},
        {"20,0.112314123094856724234234572", make(1, 20, 0),
         make(1, (uint128)112314123094856ULL * 1000000000000ULL + 724234234572ULL, -27)},
        {"1e19,3", make(1, 1, 19), make(1, 3, 0)},
        {"1e18,7", make(1, 1, 18), make(1, 7, 0)},
        {"1e60,7", make(1, 1, 60), make(1, 7, 0)},
        {"1,full", make(1, 1, 0), make(1, all_ones, 0)},
        {"1e-89,full", make(1, 1, -89), make(1, all_ones, 0)},
        {"1e-100,full", make(1, 1, -100), make(1, all_ones, 0)},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        probe_note("operands", "case=%s left=%s right=%s", rows[i].name, spell(&rows[i].left),
                   spell(&rows[i].right));
        for (size_t j = 0; j < 4; j++)
            operation_line(rows[i].name, j, &rows[i].left, &rows[i].right);
    }
}

static void probe_alias(void)
{
    struct {
        NSDecimal left, right;
    } const rows[] = {
        {make(1, 15, -1), make(1, 225, -2)},
        {make(1, 100, 0), make(1, 7, 0)},
        {make(1, all_ones, 0), make(1, all_ones, -3)},
        {make(1, 1, 60), make(-1, 7, 0)},
        {make(1, 0, 0), make(1, 5, 2)},
        {make(1, 5, 0), not_a_number()},
        {make(1, 5, 0), make(1, 0, 0)},
    };

    for (size_t i = 0; i < 4; i++) {
        int left_same = 1, right_same = 1, both_same = 1, untouched = 1;

        for (size_t j = 0; j < sizeof(rows) / sizeof(rows[0]); j++) {
            NSDecimal apart, left = rows[j].left, right = rows[j].right;
            NSCalculationError const error =
                operations[i].function(&apart, &left, &right, NSRoundPlain);

            untouched &= memcmp(&left, &rows[j].left, sizeof(left)) == 0 &&
                         memcmp(&right, &rows[j].right, sizeof(right)) == 0;
            left_same &= operations[i].function(&left, &left, &right, NSRoundPlain) == error &&
                         strcmp(spell(&left), spell(&apart)) == 0;
            left = rows[j].left;
            right_same &= operations[i].function(&right, &left, &right, NSRoundPlain) == error &&
                          strcmp(spell(&right), spell(&apart)) == 0;
            NSDecimal const square = rows[j].left;
            NSCalculationError const square_error =
                operations[i].function(&apart, &square, &square, NSRoundPlain);
            both_same &=
                operations[i].function(&left, &left, &left, NSRoundPlain) == square_error &&
                strcmp(spell(&left), spell(&apart)) == 0;
        }
        probe_note("alias",
                   "op=%s operands-unchanged=%d result-is-left=%d result-is-right=%d "
                   "result-is-both=%d",
                   operations[i].name, untouched, left_same, right_same, both_same);
    }
    NSDecimal value = make(1, 12345, -3), apart;
    NSDecimalRound(&apart, &value, 1, NSRoundPlain);
    NSDecimalRound(&value, &value, 1, NSRoundPlain);
    probe_note("alias", "op=round apart=%s same=%s", spell(&apart), spell(&value));
    value = make(1, 12345, -3);
    NSDecimalPower(&apart, &value, 7, NSRoundPlain);
    NSDecimalPower(&value, &value, 7, NSRoundPlain);
    probe_note("alias", "op=power apart=%s same=%s", spell(&apart), spell(&value));
    value = make(1, 100, -3);
    NSDecimalMultiplyByPowerOf10(&apart, &value, 7, NSRoundPlain);
    NSDecimalMultiplyByPowerOf10(&value, &value, 7, NSRoundPlain);
    probe_note("alias", "op=power-of-10 apart=%s same=%s", spell(&apart), spell(&value));
    NSDecimalCopy(&value, &value);
    probe_note("alias", "op=copy same=%s", spell(&value));
}

static void power_line(const char *name, const NSDecimal *value, NSUInteger power)
{
    line_in_child(^{
      print_part("power case=%s value=%s power=%lu", name, spell(value), (unsigned long)power);
      in_each_mode(^(NSDecimal *result, NSRoundingMode mode) {
        return NSDecimalPower(result, value, power, mode);
      });
    });
}

static void probe_power(void)
{
    named_decimal const rows[] = {
        {"0", make(1, 0, 0)},           {"1", make(1, 1, 0)},     {"-1", make(-1, 1, 0)},
        {"2", make(1, 2, 0)},           {"-2", make(-1, 2, 0)},   {"10", make(1, 10, 0)},
        {"0.1", make(1, 1, -1)},        {"1.1", make(1, 11, -1)}, {"-1.1", make(-1, 11, -1)},
        {"0.3", make(1, 3, -1)},        {"100", make(1, 100, 0)}, {"nan", not_a_number()},
        {"full", make(1, all_ones, 0)},
    };
    static const NSUInteger powers[] = {0, 1, 2, 3, 7, 40, 127, 128, 129, 200, 1000};

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        for (size_t j = 0; j < sizeof(powers) / sizeof(powers[0]); j++)
            power_line(rows[i].name, &rows[i].value, powers[j]);
    }
    for (size_t i = 1; i < 3; i++) {
        power_line(rows[i].name, &rows[i].value, NSUIntegerMax);
        power_line(rows[i].name, &rows[i].value, (NSUInteger)1 << 63);
    }
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        if (i == 1 || i == 2)
            continue;
        power_line(rows[i].name, &rows[i].value, NSUIntegerMax);
        power_line(rows[i].name, &rows[i].value, NSUIntegerMax - 2);
    }
}

static void probe_power_of_10(void)
{
    struct {
        const char *name;
        NSDecimal value;
        short power;
    } const rows[] = {
        {"5", make(1, 5, 0), 0},           {"100", make(1, 100, 0), 0},
        {"5", make(1, 5, 0), 3},           {"100", make(1, 100, 0), 3},
        {"-5", make(-1, 5, 0), -3},        {"5", make(1, 5, 0), 127},
        {"5", make(1, 5, 0), 128},         {"-5", make(-1, 5, 0), 128},
        {"5", make(1, 5, 0), -128},        {"5", make(1, 5, 0), -129},
        {"-5", make(-1, 5, 0), -129},      {"10", make(1, 10, 0), -129},
        {"10", make(1, 10, 0), 127},       {"5e100", make(1, 5, 100), 28},
        {"5e-100", make(1, 5, -100), 227}, {"5e-100", make(1, 5, -100), 228},
        {"5", make(1, 5, 0), 256},         {"5", make(1, 5, 0), SHRT_MAX},
        {"5", make(1, 5, 0), SHRT_MIN},    {"5e100", make(1, 5, 100), SHRT_MAX},
        {"0", make(1, 0, 0), 5},           {"0", make(1, 0, 0), 200},
        {"0", make(1, 0, 0), -200},        {"0e5", make(1, 0, 5), 5},
        {"nan", not_a_number(), 5},        {"nan", not_a_number(), 200},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        const char *const name = rows[i].name;
        const NSDecimal *const value = &rows[i].value;
        short const power = rows[i].power;

        line_in_child(^{
          print_part("power-of-10 case=%s value=%s power=%d", name, spell(value), power);
          in_each_mode(^(NSDecimal *result, NSRoundingMode mode) {
            return NSDecimalMultiplyByPowerOf10(result, value, power, mode);
          });
        });
    }
}

static void probe_strings(void)
{
    NSDecimal wide_zero = make(1, 0, 0), wide_five = make(1, 5, -1);

    wide_zero._length = 2;
    wide_five._length = 3;
    named_decimal const rows[] = {
        {"0", make(1, 0, 0)},
        {"0e5", make(1, 0, 5)},
        {"0e-5", make(1, 0, -5)},
        {"0-wide", wide_zero},
        {"nan", not_a_number()},
        {"1", make(1, 1, 0)},
        {"-1", make(-1, 1, 0)},
        {"100", make(1, 100, 0)},
        {"1e2", make(1, 1, 2)},
        {"1.50", make(1, 150, -2)},
        {"0.5-wide", wide_five},
        {"-0.05", make(-1, 5, -2)},
        {"123.456", make(1, 123456, -3)},
        {"1234567.5", make(1, 12345675, -1)},
        {"full", make(1, all_ones, 0)},
        {"full-e-20", make(1, all_ones, -20)},
        {"full-e-39", make(1, all_ones, -39)},
        {"full-e-40", make(1, all_ones, -40)},
        {"max", make(1, all_ones, 127)},
        {"min", make(-1, all_ones, 127)},
        {"1e127", make(1, 1, 127)},
        {"1e-128", make(1, 1, -128)},
        {"-1e-128", make(-1, 1, -128)},
    };
    struct {
        const char *name;
        id locale;
    } const locales[] = {
        {"dictionary-comma", @{NSLocaleDecimalSeparator : @","}},
        {"dictionary-long", @{NSLocaleDecimalSeparator : @"<sep>"}},
        {"dictionary-empty-separator", @{NSLocaleDecimalSeparator : @""}},
        {"dictionary-empty", @{}},
        {"en_US_POSIX", [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"]},
        {"de_DE", [NSLocale localeWithLocaleIdentifier:@"de_DE"]},
        {"ar_EG", [NSLocale localeWithLocaleIdentifier:@"ar_EG"]},
    };
    NSDecimal const value = make(-1, 12345675, -1);

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
        probe_note("string", "case=%s value=%s text=%s", rows[i].name, spell(&rows[i].value),
                   [NSDecimalString(&rows[i].value, nil) UTF8String]);
    for (size_t i = 0; i < sizeof(locales) / sizeof(locales[0]); i++)
        probe_note("string-locale", "locale=%s text=%s", locales[i].name,
                   [NSDecimalString(&value, locales[i].locale) UTF8String]);
    NSString *const wrong_locale = in_child(^{
      return NSDecimalString(&value, @"de_DE");
    });
    NSString *const wrong_separator = in_child(^{
      return NSDecimalString(&value, @{NSLocaleDecimalSeparator : @5});
    });
    NSString *const nan_locale = in_child(^{
      NSDecimal const none = not_a_number();
      return NSDecimalString(&none, [NSLocale localeWithLocaleIdentifier:@"de_DE"]);
    });
    probe_note("string-locale", "locale=a-string text=%s", [wrong_locale UTF8String]);
    probe_note("string-locale", "locale=number-separator text=%s", [wrong_separator UTF8String]);
    probe_note("string-locale", "locale=de_DE-nan text=%s", [nan_locale UTF8String]);
}

static uint64_t state = 0x9e3779b97f4a7c15ULL;

static uint64_t next_random(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static NSDecimal random_decimal(int spread)
{
    unsigned const bits = 1 + (unsigned)(next_random() % 128);
    uint128 mantissa = ((uint128)next_random() << 64) | next_random();
    int const exponent = (int)(next_random() % (unsigned)(2 * spread + 1)) - spread;

    mantissa >>= next_random() % 3 == 0 ? 0 : 128 - bits;
    return make((next_random() & 1) != 0 ? 1 : -1, mantissa, exponent);
}

static void probe_random(void)
{
    static NSRoundingMode const table[][2] = {
        {NSRoundPlain, NSRoundUp}, {NSRoundPlain, NSRoundDown}, {NSRoundPlain, NSRoundBankers}};

    for (int i = 0; i < 220; i++) {
        int const spread = i < 70 ? 3 : i < 160 ? 25 : 127;
        NSDecimal const left = random_decimal(spread), right = random_decimal(spread);

        for (int j = 0; j < 2; j++) {
            NSRoundingMode const mode = table[i % 3][j];

            line_in_child(^{
              print_part("random %d %s %s %s", i, mode_names[mode], spell(&left), spell(&right));
              for (size_t k = 0; k < 4; k++) {
                  NSDecimal result;
                  NSCalculationError error;

                  poison(&result);
                  error = operations[k].function(&result, &left, &right, mode);
                  print_part(" %lu/%s", (unsigned long)error, spell(&result));
              }
            });
        }
    }
}

static void probe_random_unary(void)
{
    for (int i = 0; i < 80; i++) {
        NSDecimal const one = random_decimal(20), two = random_decimal(20);
        NSRoundingMode const mode = modes[i % 4];
        NSInteger const scale = (NSInteger)(next_random() % 41) - 20;
        NSUInteger const power = next_random() % 9;

        line_in_child(^{
          NSDecimal left = one, right = two, result;
          NSCalculationError error;

          print_part("random-more %d %s %s %s", i, mode_names[mode], spell(&one), spell(&two));
          print_part(" compare=%ld", (long)NSDecimalCompare(&one, &two));
          error = NSDecimalNormalize(&left, &right, mode);
          print_part(" normalize=%lu/%s,%s", (unsigned long)error, spell(&left), spell(&right));
          poison(&result);
          NSDecimalRound(&result, &one, scale, mode);
          print_part(" round(%ld)=%s", (long)scale, spell(&result));
          poison(&result);
          error = NSDecimalPower(&result, &one, power, mode);
          print_part(" power(%lu)=%lu/%s", (unsigned long)power, (unsigned long)error,
                     spell(&result));
        });
    }
}

static void allow_classes_to_initialize_after_fork(char **argv)
{
    static const char *const setting = "OBJC_DISABLE_INITIALIZE_FORK_SAFETY";

    if (getenv(setting) != NULL)
        return;
    must(setenv(setting, "YES", 1) == 0, "setenv");
    execv(argv[0], argv);
    must(0, "execv");
}

int main(int argc, char **argv)
{
    allow_classes_to_initialize_after_fork(argv);
    probe_enter(argc, argv);
    @autoreleasepool {
        probe_layout();
        probe_raw();
        probe_compact();
        probe_compare();
        probe_round();
        probe_normalize();
        probe_operations();
        probe_alias();
        probe_power();
        probe_power_of_10();
        probe_strings();
        probe_random();
        probe_random_unary();
    }
    return 0;
}
