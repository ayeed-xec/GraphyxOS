/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSMethodSignatureParse.c without Foundation: what it reads out of good type strings, the
 * status and place it gives for bad ones, that deep and huge ones end with a status instead of
 * a crash, and that nothing stays allocated after a failure, a running out of memory included.
 *
 * The parser is built with calloc and free named check_calloc and check_free, so this file
 * counts what is live and can make any allocation fail.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "NSMethodSignatureParse.h"

static unsigned long checks, failures;

static void check(bool passed, const char *name, const char *what)
{
    checks++;
    if (passed)
        return;
    failures++;
    if (failures <= 20)
        printf("FAIL [%.80s]: %s\n", name, what);
}

static long live_allocations;
static unsigned long allocations;
/* The allocation with this number fails; 0 for none. */
static unsigned long failing_allocation;

void *check_calloc(size_t count, size_t size);
void check_free(void *memory);

void *check_calloc(size_t count, size_t size)
{
    allocations++;
    if (allocations == failing_allocation)
        return NULL;
    void *const memory = (calloc)(count, size);
    if (memory != NULL)
        live_allocations++;
    return memory;
}

void check_free(void *memory)
{
    if (memory != NULL)
        live_allocations--;
    (free)(memory);
}

struct good {
    const char *types;
    size_t count;
    const char *ret;
    size_t ret_size;
    /* The argument texts with a space between them. */
    const char *args;
    bool oneway;
    bool callable;
};

static const struct good good_cases[] = {
    {"v", 0, "v", 0, "", false, true},
    {"v@:", 2, "v", 0, "@ :", false, true},
    {"v16@0:8", 2, "v", 0, "@ :", false, true},
    {"v24@0:8@16", 3, "v", 0, "@ : @", false, true},
    {"@@:", 2, "@", 8, "@ :", false, true},
    {"c@:", 2, "c", 1, "@ :", false, true},
    {"s@:", 2, "s", 2, "@ :", false, true},
    {"i@:", 2, "i", 4, "@ :", false, true},
    {"l@:", 2, "l", 4, "@ :", false, true},
    {"q@:", 2, "q", 8, "@ :", false, true},
    {"t@:", 2, "t", 16, "@ :", false, true},
    {"f@:", 2, "f", 4, "@ :", false, true},
    {"d@:", 2, "d", 8, "@ :", false, true},
    {"D@:", 2, "D", sizeof(long double), "@ :", false, true},
    {"B@:", 2, "B", 1, "@ :", false, true},
    {"*@:", 2, "*", 8, "@ :", false, true},
    {"#@:", 2, "#", 8, "@ :", false, true},
    {":@:", 2, ":", 8, "@ :", false, true},
    {"v@:^v", 3, "v", 0, "@ : ^v", false, true},
    {"v@:^?", 3, "v", 0, "@ : ^?", false, true},
    {"v@:^^^v", 3, "v", 0, "@ : ^^^v", false, true},
    {"v@:r^i", 3, "v", 0, "@ : r^i", false, true},
    {"r*@:r*", 3, "r*", 8, "@ : r*", false, true},
    {"Vv@:", 2, "Vv", 0, "@ :", true, true},
    {"Vv16@0:8", 2, "Vv", 0, "@ :", true, true},
    {"v@:Vv", 3, "v", 0, "@ : Vv", false, true},
    {"Vi@:", 2, "Vi", 4, "@ :", false, true},
    {"v@:o^@", 3, "v", 0, "@ : o^@", false, true},
    {"v@:+8i", 3, "v", 0, "@ : i", false, true},
    {"v@:r", 2, "v", 0, "@ :", false, true},
    {"v@:@\"NSString\"", 3, "v", 0, "@ : @\"NSString\"", false, true},
    {"@\"NSArray\"@:@?<v@?>", 3, "@\"NSArray\"", 8, "@ : @?<v@?>", false, true},
    {"{P=ii}@:", 2, "{P=ii}", 8, "@ :", false, true},
    {"{P=\"x\"i\"y\"i}@:", 2, "{P}", 8, "@ :", false, true},
    {"{P=\"x\"}@:", 2, "{P}", 0, "@ :", false, false},
    {"{=ii}@:", 2, "{=ii}", 8, "@ :", false, true},
    {"{ii}@:", 2, "{}", 8, "@ :", false, true},
    {"v@:{P}", 3, "v", 0, "@ : {}", false, false},
    {"v@:^{P}", 3, "v", 0, "@ : ^{P}", false, true},
    {"v@:{P=}", 3, "v", 0, "@ : {P=}", false, true},
    {"{B=b3b5i}@:", 2, "{B}", 0, "@ :", false, false},
    {"v@:{B=b3}q", 4, "v", 0, "@ : {B} q", false, false},
    {"v@:{a={B=b3}q}", 3, "v", 0, "@ : {a}", false, false},
    {"v@:{a={b}i}", 3, "v", 0, "@ : {a}", false, false},
    {"v@:^{B=b3}q", 4, "v", 0, "@ : ^{B=b3} q", false, true},
    {"{N={C=ci}[2{D=ds}]}@:q", 3, "{N={C=ci}[2{D=ds}]}", 40, "@ : q", false, true},
    {"{R={O=dd}{S=dd}}@:q", 3, "{R={O=dd}{S=dd}}", 32, "@ : q", false, true},
    {"v@:{F=ffff}", 3, "v", 0, "@ : {F=ffff}", false, true},
    {"v@:{L=qqqqq}", 3, "v", 0, "@ : {L=qqqqq}", false, true},
    {"{C=cic}@:", 2, "{C=cic}", 12, "@ :", false, true},
    {"v@:r{T=qqqq}", 3, "v", 0, "@ : r{T=qqqq}", false, true},
    {"v@:[4i]", 3, "v", 0, "@ : [4i]", false, true},
    {"v@:[65536c]", 3, "v", 0, "@ : [65536c]", false, true},
    {"v@:{A=[2q]}i", 4, "v", 0, "@ : {A=[2q]} i", false, true},
    {"v@:{A=[70000c]}", 3, "v", 0, "@ : {A}", false, true},
    {"v@:^[99999999c]", 3, "v", 0, "@ : ^[99999999c]", false, true},
    /* Nine qualifiers: all of them stay in the text, and the last one still counts. */
    {"rrrrrrrrr@@:", 2, "rrrrrrrrr@", 8, "@ :", false, true},
    {"rrrrrrrrr{P=ii}@:", 2, "rrrrrrrrr{P=ii}", 8, "@ :", false, true},
    {"rrrrrrrrVv@:", 2, "rrrrrrrrVv", 0, "@ :", true, true},
};

struct bad {
    const char *types;
    enum sig_status status;
    size_t at;
    size_t length;
    char character;
    const char *what;
};

static const struct bad bad_cases[] = {
    {"r", SIG_TOP_UNSUPPORTED, 0, 0, 'r', NULL},
    {"^", SIG_TOP_UNSUPPORTED, 0, 0, '^', NULL},
    {"v@:^", SIG_TOP_UNSUPPORTED, 3, 0, '^', NULL},
    {"v@:^r", SIG_TOP_UNSUPPORTED, 4, 0, 'r', NULL},
    {"v@:\"x\"", SIG_TOP_UNSUPPORTED, 3, 0, '"', NULL},
    {"v@:(u=i)", SIG_TOP_UNSUPPORTED, 3, 0, '(', NULL},
    {"v@:16(u=i)", SIG_TOP_UNSUPPORTED, 3, 0, '(', NULL},
    {"v@:{a=(u=i)}", SIG_TOP_UNSUPPORTED, 6, 0, '(', NULL},
    {"v@:(u=i", SIG_SIZE_MALFORMED, 3, 0, 0, "union"},
    {"v@:^(u=i", SIG_SIZE_MALFORMED, 4, 0, 0, "union"},
    {"v@:x", SIG_SIZE_UNSUPPORTED, 3, 0, 'x', NULL},
    {"v@:{a=ix}", SIG_SIZE_UNSUPPORTED, 7, 0, 'x', NULL},
    {"v@:{a=i", SIG_SIZE_MALFORMED, 3, 0, 0, "struct"},
    {"v@:{a", SIG_SIZE_MALFORMED, 3, 0, 0, "struct"},
    {"v@:{a=b}", SIG_SIZE_MALFORMED, 3, 0, 0, "struct"},
    {"v@:{a=\"x", SIG_SIZE_MALFORMED, 3, 0, 0, "struct"},
    /* A member name as the last thing in the string: the reader must stop at the end. */
    {"v@:{a=\"x\"", SIG_SIZE_MALFORMED, 3, 0, 0, "struct"},
    {"v@:{a=i\"x\"", SIG_SIZE_MALFORMED, 3, 0, 0, "struct"},
    {"v@:[2i", SIG_SIZE_MALFORMED, 3, 0, 0, "array"},
    {"v@:[]", SIG_SIZE_MALFORMED, 3, 0, 0, "array"},
    {"v@:[2]", SIG_SIZE_MALFORMED, 3, 0, 0, "array"},
    {"v@:[2ii]", SIG_SIZE_MALFORMED, 3, 0, 0, "array"},
    {"v@:@\"NSString", SIG_SIZE_MALFORMED, 3, 0, 0, "extended class info"},
    {"v@:@?<v@?", SIG_SIZE_MALFORMED, 3, 0, 0, "extended block"},
    {"[2i]@:", SIG_TOP_RETURN, 0, 4, 0, NULL},
    {"r[2[3i]]@:", SIG_TOP_RETURN, 0, 8, 0, NULL},
    {"v@:[0i]", SIG_TOP_ARRAY, 3, 4, 0, NULL},
    {"v@:[65537c]q", SIG_TOP_ARRAY, 3, 8, 0, NULL},
    /* Counts and sizes that are not numbers of the machine. */
    {"v@:[99999999999999999999999999c]", SIG_ARRAY_COUNT, 3, 0, 0, NULL},
    {"v@:^[18446744073709551616c]", SIG_ARRAY_COUNT, 4, 0, 0, NULL},
    {"v@:{a=[9223372036854775807c][9223372036854775807c][2c]}", SIG_STRUCT_SIZE, 3, 0, 0, NULL},
    {"v@:{a=[9223372036854775807c]q}", SIG_STRUCT_SIZE, 3, 0, 0, NULL},
    {"v@:^{a=[4611686018427387904c][4611686018427387904c]}", SIG_STRUCT_SIZE, 4, 0, 0, NULL},
};

static bool same_text(const char *a, const char *b)
{
    return (a == NULL) == (b == NULL) && (a == NULL || strcmp(a, b) == 0);
}

static void check_good(const struct good *expected)
{
    struct sig_error error;
    struct sig_parsed *const parsed = sig_parse(expected->types, &error);
    char args[512] = "";

    check(parsed != NULL, expected->types, "a good string was refused");
    if (parsed == NULL)
        return;
    check(error.status == SIG_OK, expected->types, "a status with a result");
    check(strcmp(parsed->types, expected->types) == 0 &&
              parsed->types_length == strlen(expected->types),
          expected->types, "the copy of the string");
    check(parsed->count == expected->count, expected->types, "number of arguments");
    check(strcmp(parsed->ret.text, expected->ret) == 0, expected->types, "return type");
    check(parsed->ret.size == expected->ret_size, expected->types, "return size");
    for (size_t i = 0; i < parsed->count; i++) {
        if (i > 0)
            strncat(args, " ", sizeof(args) - strlen(args) - 1);
        strncat(args, parsed->args[i].text, sizeof(args) - strlen(args) - 1);
        check(strlen(parsed->args[i].text) == parsed->args[i].text_length, expected->types,
              "length of an argument's text");
    }
    check(strcmp(args, expected->args) == 0, expected->types, "argument types");
    check(parsed->oneway == expected->oneway, expected->types, "oneway");
    check(parsed->callable == expected->callable, expected->types, "callable");
    sig_parsed_free(parsed);
    check(live_allocations == 0, expected->types, "memory left after a good string");
}

static void check_bad(const struct bad *expected)
{
    struct sig_error error;
    struct sig_parsed *const parsed = sig_parse(expected->types, &error);

    check(parsed == NULL, expected->types, "a bad string was read");
    if (parsed != NULL) {
        sig_parsed_free(parsed);
        return;
    }
    check(error.status == expected->status, expected->types, "status");
    check(error.at == expected->at, expected->types, "place");
    check(error.length == expected->length, expected->types, "length");
    check(error.character == expected->character, expected->types, "character");
    check(same_text(error.what, expected->what), expected->types, "what is malformed");
    check(live_allocations == 0, expected->types, "memory left after a bad string");
}

/* `head`, `count` times `piece`, then `tail`. */
static char *repeated(const char *head, const char *piece, size_t count, const char *tail)
{
    const size_t head_length = strlen(head);
    const size_t piece_length = strlen(piece);
    char *const text = (malloc)(head_length + piece_length * count + strlen(tail) + 1);

    if (text == NULL)
        abort();
    memcpy(text, head, head_length);
    for (size_t i = 0; i < count; i++)
        memcpy(text + head_length + i * piece_length, piece, piece_length);
    strcpy(text + head_length + piece_length * count, tail);
    return text;
}

static void check_status(const char *name, char *types, enum sig_status status)
{
    struct sig_error error;
    struct sig_parsed *const parsed = sig_parse(types, &error);

    if (status == SIG_OK) {
        check(parsed != NULL, name, "refused");
    }
    else {
        check(parsed == NULL, name, "read");
        check(error.status == status, name, "status");
    }
    sig_parsed_free(parsed);
    check(live_allocations == 0, name, "memory left");
    (free)(types);
}

static void check_deep(void)
{
    struct sig_error error;
    struct sig_parsed *parsed;
    char *types;

    /* An argument is level 1, so 255 pointers before a scalar are the deepest that is read. */
    check_status("255 pointers", repeated("v@:", "^", SIG_MOST_DEPTH - 1, "i"), SIG_OK);
    check_status("256 pointers", repeated("v@:", "^", SIG_MOST_DEPTH, "i"), SIG_TOO_DEEP);
    check_status("255 structs", repeated("v@:", "{a=", SIG_MOST_DEPTH - 1, "i"),
                 SIG_SIZE_MALFORMED);
    check_status("100000 pointers", repeated("v@:", "^", 100000, "i"), SIG_TOO_DEEP);
    check_status("100000 pointers as result", repeated("", "^", 100000, "i@:"), SIG_TOO_DEEP);
    check_status("100000 pointers, no type", repeated("v@:", "^", 100000, ""), SIG_TOO_DEEP);
    check_status("1000000 pointers", repeated("v@:", "^", 1000000, "v"), SIG_TOO_DEEP);
    check_status("100000 structs", repeated("v@:", "{a=", 100000, "i"), SIG_TOO_DEEP);
    check_status("100000 arrays", repeated("v@:", "[2", 100000, "i"), SIG_TOO_DEEP);
    check_status("100000 of each", repeated("v@:", "^{a=[2", 100000, "i"), SIG_TOO_DEEP);
    check_status("100000 pointers in a struct", repeated("v@:{a=", "^", 100000, "i}"),
                 SIG_TOO_DEEP);

    /* Braces in the place of a name are not read as types, and past the limit not laid out. */
    types = repeated("v@:", "{", 100000, "");
    {
        char *const whole = repeated(types, "}", 100000, "");
        parsed = sig_parse(whole, &error);
        check(parsed != NULL && parsed->count == 3 && parsed->args[2].size == 0 &&
                  strcmp(parsed->args[2].text, "{}") == 0 && !parsed->callable,
              "100000 braces as a name", "not a struct without a size");
        sig_parsed_free(parsed);
        (free)(whole);
    }
    (free)(types);

    /* A struct without its name has the size of what follows the brace. One of integers is
       called, as measured; one with a floating member is not: which letters are members is
       not known, and the registers depend on it. */
    parsed = sig_parse("v@:{dd}", &error);
    check(parsed != NULL && parsed->count == 3 && parsed->args[2].size == 16 && !parsed->callable,
          "v@:{dd}", "a struct without a name is callable");
    sig_parsed_free(parsed);
    parsed = sig_parse("v@:{if}", &error);
    check(parsed != NULL && parsed->args[2].size == 8 && !parsed->callable, "v@:{if}",
          "a struct without a name and with a float is callable");
    sig_parsed_free(parsed);
    parsed = sig_parse("v@:{qi}", &error);
    check(parsed != NULL && parsed->args[2].size == 16 && parsed->callable, "v@:{qi}",
          "a struct of integers without a name is not callable");
    sig_parsed_free(parsed);
    parsed = sig_parse("{dd}@:", &error);
    check(parsed != NULL && parsed->ret.size == 16 && !parsed->callable,
          "{dd}@:", "a result struct without a name is callable");
    sig_parsed_free(parsed);
    check_status("100000 unions behind a pointer", repeated("v@:^", "(", 100000, ""),
                 SIG_SIZE_MALFORMED);
    check_status("100000 block brackets", repeated("v@:@?", "<", 100000, ""), SIG_SIZE_MALFORMED);
    check(live_allocations == 0, "deep", "memory left");
}

static void check_huge(void)
{
    struct sig_error error;
    struct sig_parsed *parsed;

    /* An array too large to exist has no size, and a struct does not take it for small. */
    parsed = sig_parse("v@:^[9223372036854775807q]", &error);
    check(parsed != NULL && parsed->args[2].size == 8 && parsed->args[2].fields[0]->size == 0 &&
              parsed->args[2].fields[0]->count == 9223372036854775807ULL,
          "huge array behind a pointer", "size of an array that cannot exist");
    sig_parsed_free(parsed);
    parsed = sig_parse("v@:^{a=[4611686018427387903c]}", &error);
    check(parsed != NULL && parsed->args[2].fields[0]->size == 4611686018427387903ULL,
          "largest struct", "a struct of half the address space less one");
    sig_parsed_free(parsed);

    /* A million arguments: the lists grow without a copy per argument. */
    {
        char *const types = repeated("", "i", 1000000, "");
        const unsigned long before = allocations;
        parsed = sig_parse(types, &error);
        check(parsed != NULL && parsed->count == 999999, "a million arguments", "count");
        check(allocations - before < 64, "a million arguments", "one allocation per argument");
        sig_parsed_free(parsed);
        (free)(types);
    }
    check(live_allocations == 0, "huge", "memory left");
}

static void check_allocations(void)
{
    static const char *const common[] = {"v@:", "v16@0:8", "v24@0:8@16", "@40@0:8@16q24^@32",
                                         "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8"};
    struct sig_error error;

    for (size_t i = 0; i < sizeof(common) / sizeof(common[0]); i++) {
        const unsigned long before = allocations;
        struct sig_parsed *const parsed = sig_parse(common[i], &error);
        /* Room for what the caller adds comes from the same piece. */
        void *const more = parsed != NULL ? sig_parsed_allocate(parsed, SIG_ROOM_FOR_CALLER) : NULL;
        check(parsed != NULL && more != NULL, common[i], "refused");
        check(allocations - before == 1, common[i], "more than one allocation");
        sig_parsed_free(parsed);
    }

    /* 100000 strings that are refused late, after members were read. */
    for (int i = 0; i < 100000; i++) {
        struct sig_parsed *const parsed = sig_parse("v@:{a=i{b=^{c=dd}[4q]}(u=i)}", &error);
        if (parsed != NULL || error.status != SIG_TOP_UNSUPPORTED || live_allocations != 0) {
            check(false, "100000 bad strings", "read, or memory left");
            sig_parsed_free(parsed);
            break;
        }
    }
    check(live_allocations == 0, "100000 bad strings", "memory left");
}

/* Every allocation of every case fails once: the result is no memory and nothing is left. */
static void check_no_memory(const char *types)
{
    for (unsigned long nth = 1;; nth++) {
        struct sig_error error;
        struct sig_parsed *parsed;
        const unsigned long before = allocations;

        failing_allocation = before + nth;
        parsed = sig_parse(types, &error);
        failing_allocation = 0;
        if (allocations - before < nth) {
            /* The parse ended before that allocation, in its own way. */
            sig_parsed_free(parsed);
            check(live_allocations == 0, types, "memory left");
            return;
        }
        check(parsed == NULL && error.status == SIG_NO_MEMORY, types,
              "no status for an allocation that failed");
        sig_parsed_free(parsed);
        check(live_allocations == 0, types, "memory left after an allocation failed");
        if (nth > 1000) {
            check(false, types, "more than 1000 allocations");
            return;
        }
    }
}

int main(void)
{
    const size_t good_count = sizeof(good_cases) / sizeof(good_cases[0]);
    const size_t bad_count = sizeof(bad_cases) / sizeof(bad_cases[0]);
    char *long_struct;

    for (size_t i = 0; i < good_count; i++)
        check_good(&good_cases[i]);
    for (size_t i = 0; i < bad_count; i++)
        check_bad(&bad_cases[i]);
    check_deep();
    check_huge();
    check_allocations();
    for (size_t i = 0; i < good_count; i++)
        check_no_memory(good_cases[i].types);
    for (size_t i = 0; i < bad_count; i++)
        check_no_memory(bad_cases[i].types);
    /* One that needs several pieces of memory. */
    long_struct = repeated("v@:", "{a=i^{b=dd}[4q]@\"NSString\"}", 2000, "");
    check_no_memory(long_struct);
    (free)(long_struct);

    printf("%lu checks\n", checks);
    printf("foundation_signature_parse: %zu strings, %lu failed\n", good_count + bad_count,
           failures);
    return failures == 0 ? 0 : 1;
}
