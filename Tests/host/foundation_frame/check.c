/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * MethodFrame.c and NSInvocationTrampoline.c without Foundation.
 *
 * places: where the rules of each processor put the arguments of some functions, against
 * offsets worked out by hand from the two standards. This part runs on every host.
 *
 * calls: on a host whose C compiler follows the same standard as GRAPHYX does there (x86_64),
 * functions of this file are called through NSInvocationInvokeFrame with a frame filled by the
 * rules, and they call NSFoundationForwardHandler as if it were a function of their type. What
 * the compiler's own code then sees is the test: each argument, and the result, byte for byte.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MethodFrame.h"

static unsigned long checks, failures;

static void check(bool passed, const char *name, const char *what)
{
    checks++;
    if (passed)
        return;
    failures++;
    if (failures <= 20)
        printf("FAIL %s: %s\n", name, what);
}

/*
 * A value from a short text: c s i q are integers of 1, 2, 4 and 8 bytes, t one of 16, p a
 * pointer, f d floating, D long double, {...} a struct and [4f] an array.
 */
struct reader {
    const char *text;
    bool x86_64;
};

static size_t round_up(size_t value, size_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

static void read_type(struct reader *reader, struct frame_value *value, size_t base, size_t *size,
                      size_t *alignment)
{
    char const code = *reader->text++;
    enum frame_scalar_kind kind = FRAME_SCALAR_INTEGER;

    *alignment = 1;
    *size = 0;
    if (code == '{') {
        size_t offset = 0;
        while (*reader->text != '}') {
            size_t member, member_alignment;
            const char *const start = reader->text;
            struct reader probe = *reader;
            struct frame_value ignored = {0};

            read_type(&probe, &ignored, 0, &member, &member_alignment);
            offset = round_up(offset, member_alignment);
            reader->text = start;
            read_type(reader, value, base + offset, &member, &member_alignment);
            offset += member;
            if (member_alignment > *alignment)
                *alignment = member_alignment;
        }
        reader->text++;
        *size = round_up(offset, *alignment);
        return;
    }
    if (code == '[') {
        unsigned long const count = strtoul(reader->text, (char **)&reader->text, 10);
        const char *const element = reader->text;
        size_t member = 0;

        for (unsigned long i = 0; i < count; i++) {
            reader->text = element;
            read_type(reader, value, base + i * member, &member, alignment);
        }
        reader->text++;
        *size = count * member;
        return;
    }
    switch (code) {
    case 'c':
        *size = 1;
        break;
    case 's':
        *size = 2;
        break;
    case 'i':
        *size = 4;
        break;
    case 'q':
    case 'p':
        *size = 8;
        break;
    case 't':
        *size = 16;
        break;
    case 'f':
        *size = 4;
        kind = FRAME_SCALAR_FLOAT;
        break;
    case 'd':
        *size = 8;
        kind = FRAME_SCALAR_FLOAT;
        break;
    case 'D':
        *size = reader->x86_64 ? 16 : 8;
        kind = reader->x86_64 ? FRAME_SCALAR_X87 : FRAME_SCALAR_FLOAT;
        break;
    default:
        printf("check.c: no type '%c'\n", code);
        exit(2);
    }
    *alignment = *size;
    if (value->count < FRAME_MOST_SCALARS) {
        value->scalars[value->count].offset = (unsigned short)base;
        value->scalars[value->count].size = (unsigned char)*size;
        value->scalars[value->count].kind = (unsigned char)kind;
    }
    value->count++;
}

/* Reads one value, or gives false at the end of the text. 'v' is no value. */
static bool read_value(struct reader *reader, struct frame_value *value)
{
    size_t size, alignment;

    memset(value, 0, sizeof(*value));
    while (*reader->text == ' ')
        reader->text++;
    if (*reader->text == '\0')
        return false;
    if (*reader->text == 'v') {
        reader->text++;
        return true;
    }
    value->aggregate = *reader->text == '{';
    if (*reader->text == 'J') {
        /* _Complex long double: two long doubles that are not an aggregate. */
        reader->text++;
        for (unsigned i = 0; i < 2; i++) {
            value->scalars[i].offset = (unsigned short)(16 * i);
            value->scalars[i].size = reader->x86_64 ? 16 : 8;
            value->scalars[i].kind =
                (unsigned char)(reader->x86_64 ? FRAME_SCALAR_X87 : FRAME_SCALAR_FLOAT);
        }
        value->count = 2;
        value->size = reader->x86_64 ? 32 : 16;
        value->alignment = reader->x86_64 ? 16 : 8;
        return true;
    }
    read_type(reader, value, 0, &size, &alignment);
    value->size = size;
    value->alignment = alignment;
    if (size > FRAME_MOST_SCALARS)
        value->count = 0;
    return true;
}

enum { MOST_ARGUMENTS = 16 };

struct layout {
    const struct frame_rules *rules;
    struct frame_value result;
    struct frame_place result_place;
    struct frame_value arguments[MOST_ARGUMENTS];
    struct frame_place places[MOST_ARGUMENTS];
    unsigned count;
    size_t length;
    struct frame_state state;
};

/* `types` is the result and then the arguments. */
static void lay_out(struct layout *layout, const struct frame_rules *rules, const char *types)
{
    struct reader reader = {types, rules == &frame_rules_x86_64};

    memset(layout, 0, sizeof(*layout));
    layout->rules = rules;
    read_value(&reader, &layout->result);
    rules->begin(&layout->state, &layout->result, &layout->result_place);
    while (layout->count < MOST_ARGUMENTS &&
           read_value(&reader, &layout->arguments[layout->count])) {
        rules->argument(&layout->state, &layout->arguments[layout->count],
                        &layout->places[layout->count]);
        layout->count++;
    }
    layout->length = frame_length(rules, &layout->state);
}

/*
 * places. Each line: the types, then for the result and each argument the slot letter (G
 * general, V vector, S stack, N none, with * for the address of a copy or of the result) and
 * the offset, and the frame's length last.
 */
struct expectation {
    const struct frame_rules *rules;
    const char *types;
    const char *places;
};

#define ARM &frame_rules_arm64
#define X86 &frame_rules_x86_64

static const struct expectation expectations[] = {
    /* Integers fill x0-x7, then the stack at the size of each. */
    {ARM, "q pp qqqqqq c i s q", "G0 G0 G8 G16 G24 G32 G40 G48 G56 S224 S228 S232 S240 248"},
    /* Floating values fill q0-q7 on their own. */
    {ARM, "d pp ddddfddd f d", "V80 G0 G8 V80 V96 V112 V128 V144 V160 V176 V192 S224 S232 240"},
    /* Four floats are a homogeneous aggregate; five are 20 bytes, by address. */
    {ARM, "{ffff} pp {ffff} {fffff} {[3d]}", "V80 G0 G8 V80 G*16 V144 224"},
    {ARM, "{[2d]d[1d]} pp", "V80 G0 G8 224"},
    /* One that no longer fits closes the vector registers, and is on the stack as it is. */
    {ARM, "v pp dddddd {ddd} d f", "N0 G0 G8 V80 V96 V112 V128 V144 V160 S224 S248 S256 264"},
    /* 16 bytes in two registers; more by address; the result then through x8. */
    {ARM, "{qqq} pp {qq} {qqq} {ci}", "N*0 G0 G8 G16 G*32 G40 224"},
    /* A value aligned to 16 starts in an even register. */
    {ARM, "t pp i t", "G0 G0 G8 G16 G32 224"},
    {ARM, "v pp qqqqq t q", "N0 G0 G8 G16 G24 G32 G40 G48 S224 S240 248"},
    /* A small struct on the stack is words of 8 bytes; the registers are closed after it. */
    {ARM, "v pp qqqqqq c {i} i {qc} q",
     "N0 G0 G8 G16 G24 G32 G40 G48 G56 S224 S232 S240 S248 S264 272"},
    /* The address of a copy on the stack is a word. */
    {ARM, "v pp qqqqqq c {qqq}", "N0 G0 G8 G16 G24 G32 G40 G48 G56 S224 S*232 240"},
    /* long double is a double on arm64. */
    {ARM, "D pp D {DD}", "V80 G0 G8 V80 V96 224"},
    {ARM, "v", "N0 224"},

    /* Six integer registers, then words on the stack. */
    {X86, "q pp qqqq c i s q", "G0 G0 G8 G16 G24 G32 G40 S192 S200 S208 S216 224"},
    {X86, "d pp ddddfddd f d", "V64 G0 G8 V64 V80 V96 V112 V128 V144 V160 V176 S192 S200 208"},
    /* A result in memory takes rdi, so the receiver is in rsi. */
    {X86, "{qqq} pp q", "N*0 G8 G16 G24 192"},
    /* Each eightbyte by its own class; the place is that of the first. */
    {X86, "{dq} pp {qd} {ff} {fff} {cd} {if}", "V64 G0 G8 G16 V80 V96 G24 G32 192"},
    /* More than 16 bytes: on the stack, whatever is in it. */
    {X86, "v pp {ddd} q {qqq}", "N0 G0 G8 S192 G16 S216 240"},
    /* One that does not fit in what is left is on the stack, and the registers stay free. */
    {X86, "v pp qqq {qq} q t q", "N0 G0 G8 G16 G24 G32 S192 G40 S208 S224 232"},
    {X86, "v pp ddddddd {dd} d d", "N0 G0 G8 V64 V80 V96 V112 V128 V144 V160 S192 V176 S208 216"},
    /* long double: on the stack at 16 bytes, and back in st0. */
    {X86, "D pp q D q D", "N0 G0 G8 G16 S192 G24 S208 224"},
    /* A complex long double comes back in st0 and st1; a struct of two long doubles is more
       than two eightbytes, so it is in memory, and a struct of one is the long double. */
    {X86, "J pp", "N0 G0 G8 192"},
    {X86, "{DD} pp", "N*0 G8 G16 192"},
    {X86, "{D} pp", "N0 G0 G8 192"},
    {X86, "t pp t t", "G0 G0 G8 G16 G32 192"},
    {X86, "v", "N0 192"},
};

static void describe(const struct layout *layout, char *text, size_t room)
{
    size_t used = 0;

    for (unsigned i = 0; i <= layout->count; i++) {
        const struct frame_place *const place =
            i == 0 ? &layout->result_place : &layout->places[i - 1];
        used += (size_t)snprintf(text + used, room - used, "%c%s%ld ", "NGVS"[place->slot],
                                 place -> indirect ? "*" : "", place->offset);
    }
    snprintf(text + used, room - used, "%zu", layout->length);
}

static void check_places(void)
{
    char text[512], what[1200];

    for (size_t i = 0; i < sizeof(expectations) / sizeof(expectations[0]); i++) {
        struct layout layout;

        lay_out(&layout, expectations[i].rules, expectations[i].types);
        describe(&layout, text, sizeof(text));
        snprintf(what, sizeof(what), "%s\n  expected %s\n  found    %s",
                 expectations[i].rules == ARM ? "arm64" : "x86_64", expectations[i].places, text);
        check(strcmp(text, expectations[i].places) == 0, expectations[i].types, what);
    }
}

#if defined(__x86_64__) && !defined(_WIN32)
#define NATIVE_CALLS 1

extern void NSInvocationInvokeFrame(void *frame, void (*function)(void), size_t stack_bytes,
                                    void *result, unsigned long x87);
extern void NSFoundationForwardHandler(void);
extern void NSFoundationForwardHandlerStret(void);

/* What the function under test saw, one argument after another, and what it answers. */
static unsigned char seen[1024];
static size_t seen_length;

#define SEE(argument)                                                                              \
    do {                                                                                           \
        memcpy(seen + seen_length, &(argument), sizeof(argument));                                 \
        seen_length += sizeof(argument);                                                           \
    } while (0)

/* The bytes of argument `index`, or of the result at -1. A long double has to be a number. */
static void fill(void *bytes, const struct frame_value *value, int index)
{
    unsigned char *const out = bytes;

    memset(out, 0, value->size);
    if (value->count == 0 || value->count > FRAME_MOST_SCALARS) {
        for (size_t i = 0; i < value->size; i++)
            out[i] = (unsigned char)(0x41 + index * 29 + (int)i * 7);
        return;
    }
    for (unsigned s = 0; s < value->count; s++) {
        const struct frame_scalar *const scalar = &value->scalars[s];
        if (scalar->kind == FRAME_SCALAR_X87) {
            long double const number = 1.5L * (index + 3) + s;
            memcpy(out + scalar->offset, &number, 10);
            continue;
        }
        for (unsigned i = 0; i < scalar->size; i++)
            out[scalar->offset + i] = (unsigned char)(0x81 + index * 29 + (int)s * 13 + (int)i * 7);
    }
}

/* Equal where the value has scalars; what is between them is not passed. */
static bool same(const void *left, const void *right, const struct frame_value *value)
{
    const unsigned char *const a = left, *const b = right;

    if (value->count == 0 || value->count > FRAME_MOST_SCALARS)
        return memcmp(a, b, value->size) == 0;
    for (unsigned s = 0; s < value->count; s++) {
        const struct frame_scalar *const scalar = &value->scalars[s];
        size_t const size = scalar->kind == FRAME_SCALAR_X87 ? 10 : scalar->size;
        if (memcmp(a + scalar->offset, b + scalar->offset, size) != 0)
            return false;
    }
    return true;
}

struct pair_dq {
    double d;
    long q;
};
struct pair_qd {
    long q;
    double d;
};
struct floats3 {
    float f[3];
};
struct char_double {
    char c;
    double d;
};
struct int_float {
    int i;
    float f;
};
struct three {
    long a, b, c;
};
struct doubles2 {
    double a, b;
};
struct longs2 {
    long a, b;
};
struct small {
    short s;
    char c;
};

static const struct layout *current;

#define ANSWER(type)                                                                               \
    do {                                                                                           \
        type answer;                                                                               \
        fill(&answer, &current->result, -1);                                                       \
        return answer;                                                                             \
    } while (0)

static void f_void(void)
{
    seen[seen_length++] = 1;
}

static long f_longs(long a, long b, long c, long d, long e, long f, char g, int h, short i, long j)
{
    SEE(a);
    SEE(b);
    SEE(c);
    SEE(d);
    SEE(e);
    SEE(f);
    SEE(g);
    SEE(h);
    SEE(i);
    SEE(j);
    ANSWER(long);
}

static double f_doubles(double a, double b, double c, double d, float e, double f, double g,
                        double h, float i, double j)
{
    SEE(a);
    SEE(b);
    SEE(c);
    SEE(d);
    SEE(e);
    SEE(f);
    SEE(g);
    SEE(h);
    SEE(i);
    SEE(j);
    ANSWER(double);
}

static float f_float(float a, int b, double c, char d)
{
    SEE(a);
    SEE(b);
    SEE(c);
    SEE(d);
    ANSWER(float);
}

static struct pair_dq f_classes(long a, struct pair_qd b, struct floats3 c, struct char_double d,
                                struct int_float e, struct small f)
{
    SEE(a);
    SEE(b);
    SEE(c);
    SEE(d);
    SEE(e);
    SEE(f);
    ANSWER(struct pair_dq);
}

static struct pair_qd f_pair(struct pair_dq a)
{
    SEE(a);
    ANSWER(struct pair_qd);
}

static struct three f_memory(long a, struct three b, long c, struct doubles2 d)
{
    SEE(a);
    SEE(b);
    SEE(c);
    SEE(d);
    ANSWER(struct three);
}

static struct floats3 f_left_over(long a, long b, long c, long d, struct longs2 e, long f,
                                  __int128 g, long h)
{
    SEE(a);
    SEE(b);
    SEE(c);
    SEE(d);
    SEE(e);
    SEE(f);
    SEE(g);
    SEE(h);
    ANSWER(struct floats3);
}

static struct doubles2 f_vectors_left(double a, double b, double c, double d, double e, double f,
                                      double g, struct doubles2 h, double i, double j)
{
    SEE(a);
    SEE(b);
    SEE(c);
    SEE(d);
    SEE(e);
    SEE(f);
    SEE(g);
    SEE(h);
    SEE(i);
    SEE(j);
    ANSWER(struct doubles2);
}

static long double f_long_double(long a, long double b, long c, long double d)
{
    SEE(a);
    SEE(b);
    SEE(c);
    SEE(d);
    ANSWER(long double);
}

static __int128 f_wide(__int128 a, __int128 b)
{
    SEE(a);
    SEE(b);
    ANSWER(__int128);
}

static struct small f_small(struct small a, struct int_float b)
{
    SEE(a);
    SEE(b);
    ANSWER(struct small);
}

static _Complex long double f_complex(double a)
{
    SEE(a);
    ANSWER(_Complex long double);
}

/* How the forwarding handler is called for each function: as a function of its own type. */
#define HANDLER(stret)                                                                             \
    ((void (*)(void))((stret) ? NSFoundationForwardHandlerStret : NSFoundationForwardHandler))

static unsigned char sent[1024];
static unsigned char answered[64];

#define ARGUMENT(type, index) (*(type *)(void *)(sent + offsets[index]))
static size_t offsets[MOST_ARGUMENTS];

static void send_void(void (*handler)(void))
{
    handler();
}

static void send_longs(void (*handler)(void))
{
    long const r = ((long (*)(long, long, long, long, long, long, char, int, short, long))handler)(
        ARGUMENT(long, 0), ARGUMENT(long, 1), ARGUMENT(long, 2), ARGUMENT(long, 3),
        ARGUMENT(long, 4), ARGUMENT(long, 5), ARGUMENT(char, 6), ARGUMENT(int, 7),
        ARGUMENT(short, 8), ARGUMENT(long, 9));
    memcpy(answered, &r, sizeof(r));
}

static void send_doubles(void (*handler)(void))
{
    double const r = ((double (*)(double, double, double, double, float, double, double, double,
                                  float, double))handler)(
        ARGUMENT(double, 0), ARGUMENT(double, 1), ARGUMENT(double, 2), ARGUMENT(double, 3),
        ARGUMENT(float, 4), ARGUMENT(double, 5), ARGUMENT(double, 6), ARGUMENT(double, 7),
        ARGUMENT(float, 8), ARGUMENT(double, 9));
    memcpy(answered, &r, sizeof(r));
}

static void send_float(void (*handler)(void))
{
    float const r = ((float (*)(float, int, double, char))handler)(
        ARGUMENT(float, 0), ARGUMENT(int, 1), ARGUMENT(double, 2), ARGUMENT(char, 3));
    memcpy(answered, &r, sizeof(r));
}

static void send_classes(void (*handler)(void))
{
    struct pair_dq const r =
        ((struct pair_dq(*)(long, struct pair_qd, struct floats3, struct char_double,
                            struct int_float, struct small))handler)(
            ARGUMENT(long, 0), ARGUMENT(struct pair_qd, 1), ARGUMENT(struct floats3, 2),
            ARGUMENT(struct char_double, 3), ARGUMENT(struct int_float, 4),
            ARGUMENT(struct small, 5));
    memcpy(answered, &r, sizeof(r));
}

static void send_pair(void (*handler)(void))
{
    struct pair_qd const r =
        ((struct pair_qd(*)(struct pair_dq))handler)(ARGUMENT(struct pair_dq, 0));
    memcpy(answered, &r, sizeof(r));
}

static long f_mixed(long a, struct pair_dq b, long c, long d)
{
    SEE(a);
    SEE(b);
    SEE(c);
    SEE(d);
    ANSWER(long);
}

struct long_doubles2 {
    long double a, b;
};

static struct long_doubles2 f_long_doubles(long a)
{
    SEE(a);
    ANSWER(struct long_doubles2);
}

static void send_memory(void (*handler)(void))
{
    struct three const r = ((struct three(*)(long, struct three, long, struct doubles2))handler)(
        ARGUMENT(long, 0), ARGUMENT(struct three, 1), ARGUMENT(long, 2),
        ARGUMENT(struct doubles2, 3));
    memcpy(answered, &r, sizeof(r));
}

static void send_left_over(void (*handler)(void))
{
    struct floats3 const r =
        ((struct floats3(*)(long, long, long, long, struct longs2, long, __int128, long))handler)(
            ARGUMENT(long, 0), ARGUMENT(long, 1), ARGUMENT(long, 2), ARGUMENT(long, 3),
            ARGUMENT(struct longs2, 4), ARGUMENT(long, 5), ARGUMENT(__int128, 6),
            ARGUMENT(long, 7));
    memcpy(answered, &r, sizeof(r));
}

static void send_vectors_left(void (*handler)(void))
{
    struct doubles2 const r =
        ((struct doubles2(*)(double, double, double, double, double, double, double,
                             struct doubles2, double, double))handler)(
            ARGUMENT(double, 0), ARGUMENT(double, 1), ARGUMENT(double, 2), ARGUMENT(double, 3),
            ARGUMENT(double, 4), ARGUMENT(double, 5), ARGUMENT(double, 6),
            ARGUMENT(struct doubles2, 7), ARGUMENT(double, 8), ARGUMENT(double, 9));
    memcpy(answered, &r, sizeof(r));
}

static void send_long_double(void (*handler)(void))
{
    long double const r = ((long double (*)(long, long double, long, long double))handler)(
        ARGUMENT(long, 0), ARGUMENT(long double, 1), ARGUMENT(long, 2), ARGUMENT(long double, 3));
    memcpy(answered, &r, sizeof(r));
}

static void send_wide(void (*handler)(void))
{
    __int128 const r =
        ((__int128 (*)(__int128, __int128))handler)(ARGUMENT(__int128, 0), ARGUMENT(__int128, 1));
    memcpy(answered, &r, sizeof(r));
}

static void send_small(void (*handler)(void))
{
    struct small const r = ((struct small(*)(struct small, struct int_float))handler)(
        ARGUMENT(struct small, 0), ARGUMENT(struct int_float, 1));
    memcpy(answered, &r, sizeof(r));
}

static void send_complex(void (*handler)(void))
{
    _Complex long double const r = ((_Complex long double (*)(double))handler)(ARGUMENT(double, 0));
    memcpy(answered, &r, sizeof(r));
}

static void send_mixed(void (*handler)(void))
{
    long const r = ((long (*)(long, struct pair_dq, long, long))handler)(
        ARGUMENT(long, 0), ARGUMENT(struct pair_dq, 1), ARGUMENT(long, 2), ARGUMENT(long, 3));
    memcpy(answered, &r, sizeof(r));
}

static void send_long_doubles(void (*handler)(void))
{
    struct long_doubles2 const r = ((struct long_doubles2(*)(long))handler)(ARGUMENT(long, 0));
    memcpy(answered, &r, sizeof(r));
}

struct call {
    const char *name;
    const char *types;
    void (*function)(void);
    void (*send)(void (*handler)(void));
};

#define CALL(name, types)                                                                          \
    {                                                                                              \
        #name, types, (void (*)(void))f_##name, send_##name                                        \
    }

static const struct call calls[] = {
    CALL(void, "v"),
    CALL(longs, "q qqqqqq c i s q"),
    CALL(doubles, "d ddddfddd f d"),
    CALL(float, "f f i d c"),
    CALL(classes, "{dq} q {qd} {[3f]} {cd} {if} {sc}"),
    CALL(pair, "{qd} {dq}"),
    CALL(memory, "{qqq} q {qqq} q {dd}"),
    CALL(left_over, "{[3f]} qqqq {qq} q t q"),
    CALL(vectors_left, "{dd} ddddddd {dd} d d"),
    CALL(long_double, "D q D q D"),
    CALL(wide, "t t t"),
    CALL(small, "{sc} {sc} {if}"),
    CALL(complex, "J d"),
    CALL(mixed, "q q {dq} q q"),
    CALL(long_doubles, "{DD} q"),
};

/* Reads or writes a value of a frame by its place. */
static void frame_copy(unsigned char *frame, unsigned char *stack, const struct frame_rules *rules,
                       const struct frame_place *place, const struct frame_value *value,
                       void *bytes, bool write)
{
    unsigned char *const data = bytes;

    if (place->slot == FRAME_SLOT_STACK) {
        unsigned char *const at = stack + ((size_t)place->offset - rules->stack_base);
        if (write)
            memcpy(at, data, value->size);
        else
            memcpy(data, at, value->size);
        return;
    }
    if (write)
        frame_write_pieces(frame, place, data);
    else
        frame_read_pieces(frame, place, data);
}

static unsigned vectors_in_use(const struct layout *layout)
{
    return layout->state.vector;
}

/* The C half of the forwarding handler, as this test has it. */
static bool forward_to_function;
static unsigned long forward_stret;
static const struct call *forward_call;

void *NSFoundationForward(void *frame_bytes, void *stack_bytes, unsigned long stret);
void *NSFoundationForward(void *frame_bytes, void *stack_bytes, unsigned long stret)
{
    unsigned char *const frame = frame_bytes;
    const struct layout *const layout = current;
    const struct frame_rules *const rules = layout->rules;
    unsigned char *const result = frame + rules->handler_result;
    unsigned char answer[64];

    forward_stret = stret;
    if (forward_to_function)
        return (void *)forward_call->function;
    for (unsigned i = 0; i < layout->count; i++) {
        frame_copy(frame, stack_bytes, rules, &layout->places[i], &layout->arguments[i],
                   seen + seen_length, false);
        seen_length += layout->arguments[i].size;
    }
    if (layout->result.size == 0)
        return NULL;
    fill(answer, &layout->result, -1);
    if (layout->result_place.indirect) {
        void *address;
        memcpy(&address, frame + rules->result_address, sizeof(address));
        memcpy(address, answer, layout->result.size);
        memcpy(result, &address, sizeof(address));
        return NULL;
    }
    frame_write_pieces(result, &layout->result_place, answer);
    frame[56] = layout->result_place.x87;
    return NULL;
}

static void check_seen(const struct call *call, const struct layout *layout, const char *how)
{
    char what[160];
    size_t at = 0;

    for (unsigned i = 0; i < layout->count; i++) {
        snprintf(what, sizeof(what), "%s: argument %u arrived changed", how, i);
        check(same(seen + at, sent + offsets[i], &layout->arguments[i]), call->name, what);
        at += layout->arguments[i].size;
    }
    snprintf(what, sizeof(what), "%s: %zu bytes of arguments arrived, not %zu", how, seen_length,
             layout->count == 0 && call->function == (void (*)(void))f_void ? (size_t)1 : at);
    if (call->function == (void (*)(void))f_void && !forward_call)
        check(seen_length == 1, call->name, what);
    else if (layout->count > 0)
        check(seen_length == at, call->name, what);
}

static void check_calls(void)
{
    const struct frame_rules *const rules = frame_rules_native();

    for (size_t c = 0; c < sizeof(calls) / sizeof(calls[0]); c++) {
        const struct call *const call = &calls[c];
        struct layout layout;
        _Alignas(16) unsigned char frame[1024];
        _Alignas(16) unsigned char registers[FRAME_RESULT_BYTES];
        unsigned char expected[64], found[64], memory[64];
        size_t at = 0, stack_bytes;

        lay_out(&layout, rules, call->types);
        current = &layout;
        for (unsigned i = 0; i < layout.count; i++) {
            at = round_up(at, 16);
            offsets[i] = at;
            fill(sent + at, &layout.arguments[i], (int)i);
            at += layout.arguments[i].size;
        }
        fill(expected, &layout.result, -1);

        /* A call through the frame. */
        memset(frame, 0, sizeof(frame));
        memset(registers, 0xee, sizeof(registers));
        memset(memory, 0, sizeof(memory));
        /* Last argument first, as -setArgument:atIndex: may be sent in any order: writing one
           must leave the registers of the others alone. */
        for (unsigned i = layout.count; i-- > 0;)
            frame_copy(frame, frame + rules->stack_base, rules, &layout.places[i],
                       &layout.arguments[i], sent + offsets[i], true);
        if (layout.result_place.indirect) {
            void *const address = memory;
            memcpy(frame + rules->result_address, &address, sizeof(address));
        }
        frame[rules->vector_count] = (unsigned char)vectors_in_use(&layout);
        stack_bytes = layout.length - rules->stack_base;
        seen_length = 0;
        forward_call = NULL;
        NSInvocationInvokeFrame(frame, call->function, stack_bytes, registers,
                                layout.result_place.x87);
        check_seen(call, &layout, "invoke");
        memset(found, 0, sizeof(found));
        if (layout.result_place.indirect) {
            void *address;
            memcpy(&address, registers, sizeof(address));
            check(address == (void *)memory, call->name, "invoke: rax is not the result's address");
            memcpy(found, memory, layout.result.size);
        }
        else {
            frame_read_pieces(registers, &layout.result_place, found);
        }
        check(layout.result.size == 0 || same(found, expected, &layout.result), call->name,
              "invoke: the result is not what the function gave");

        /* A message that nothing implements: the handler's frame, and its answer. */
        for (int to_function = 0; to_function < 2; to_function++) {
            seen_length = 0;
            forward_call = call;
            forward_to_function = to_function != 0;
            forward_stret = 99;
            memset(answered, 0, sizeof(answered));
            call->send(HANDLER(layout.result_place.indirect));
            check(forward_stret == (layout.result_place.indirect ? 1UL : 0UL), call->name,
                  "forward: the handler named the wrong kind of result");
            check_seen(call, &layout, to_function ? "forward to a function" : "forward");
            check(layout.result.size == 0 || same(answered, expected, &layout.result), call->name,
                  to_function ? "forward to a function: the result came back changed"
                              : "forward: the result came back changed");
        }
        forward_call = NULL;
    }
}
#else
#define NATIVE_CALLS 0
#endif

/* Sizes that a type string can name and no stack holds: the count of stack bytes must not wrap,
   and the state says that no frame may be made. */
static void check_long_stacks(void)
{
    static const struct frame_rules *const both[] = {ARM, X86};
    static const size_t sizes[] = {(size_t)1 << 62, SIZE_MAX - 7, SIZE_MAX, FRAME_MOST_STACK + 1};

    for (size_t r = 0; r < 2; r++) {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
            struct frame_state state;
            struct frame_value value, none;
            struct frame_place place;

            memset(&none, 0, sizeof(none));
            memset(&value, 0, sizeof(value));
            /* A floating scalar, which arm64 puts on the stack by value once the vector
               registers are taken; x86_64 puts anything of this size there. */
            value.size = sizes[s];
            value.alignment = 8;
            value.count = 1;
            value.scalars[0].size = 8;
            value.scalars[0].kind = FRAME_SCALAR_FLOAT;
            both[r]->begin(&state, &none, &place);
            state.vector = 8;
            for (unsigned i = 0; i < 6; i++)
                both[r]->argument(&state, &value, &place);
            /* arm64 passes the address of a copy, so nothing of this size is on its stack. */
            if (both[r] == X86)
                check(state.too_long, "long stack", "the state does not say that it is too long");
            else
                check(place.indirect && !state.too_long, "long stack",
                      "arm64 did not pass the address of a copy");
            check(state.stack <= FRAME_MOST_STACK, "long stack", "the count of bytes wrapped");
            check(frame_length(both[r], &state) <= both[r]->stack_base + FRAME_MOST_STACK,
                  "long stack", "the frame's length wrapped");
        }
    }
}

int main(void)
{
    check_places();
    check_long_stacks();
#if NATIVE_CALLS
    check_calls();
#else
    printf("foundation_frame: PARTIAL SKIP calls: this host's C compiler does not follow a "
           "standard that GRAPHYX has\n");
#endif
    printf("%lu checks\n", checks);
    printf("foundation_frame: %zu layouts, %lu failed\n",
           sizeof(expectations) / sizeof(expectations[0]), failures);
    return failures == 0 ? 0 : 1;
}
