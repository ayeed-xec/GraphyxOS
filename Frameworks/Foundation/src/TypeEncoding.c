/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "TypeEncoding.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * The grammar is that of "Type Encodings" in Apple's Objective-C Runtime Programming Guide, with
 * what clang adds: `t` and `T` for 128-bit integers, `D` for long double, `j` before the part of
 * a complex number, `A` for _Atomic, and the class or signature after an object or a block.
 *
 * An encoding leaves three things out, and no reader can get them back:
 *   - The declared type of a bit-field: `b3` is all there is of `char x : 3` and `int x : 3`,
 *     which make structs of different sizes. A value with one is refused; behind a pointer it
 *     does not matter.
 *   - The fields of a type that was not complete, `{name}`. The same holds.
 *   - The packed attribute. Such a struct counts as an ordinary one.
 */

/* Deeper than any type that a compiler writes, and a small part of a thread's stack. */
enum { NESTING_LIMIT = 128 };

struct reader {
    const char *next;
    const char *error;
    int depth;
};

static bool read_type(struct reader *reader, struct type_layout *layout);

static bool fail(struct reader *reader, const char *error)
{
    if (reader->error == NULL)
        reader->error = error;
    return false;
}

static bool accept(struct reader *reader, char character)
{
    if (*reader->next != character)
        return false;
    reader->next++;
    return true;
}

static bool is_digit(char character)
{
    return character >= '0' && character <= '9';
}

static bool read_count(struct reader *reader, size_t *count)
{
    size_t value = 0;

    if (!is_digit(*reader->next))
        return fail(reader, "a number is missing");
    for (; is_digit(*reader->next); reader->next++) {
        if (__builtin_mul_overflow(value, 10, &value) ||
            __builtin_add_overflow(value, (size_t)(*reader->next - '0'), &value))
            return fail(reader, "a number is too large");
    }
    *count = value;
    return true;
}

/* A name in quotes: the class of an object, or a field of an instance variable's struct. */
static bool skip_quoted(struct reader *reader)
{
    if (!accept(reader, '"'))
        return true;
    while (*reader->next != '\0' && *reader->next != '"')
        reader->next++;
    return accept(reader, '"') || fail(reader, "a quote has no end");
}

/* The name of a struct or a union. That of a C++ template has types of its own in <>. */
static bool skip_name(struct reader *reader, char close)
{
    size_t open = 0;

    for (; *reader->next != '\0'; reader->next++) {
        char const character = *reader->next;

        if (character == '<')
            open++;
        else if (character == '>' && open > 0)
            open--;
        else if (open == 0 && (character == '=' || character == close))
            return true;
    }
    return fail(reader, "an aggregate has no end");
}

/* No object of C is larger than PTRDIFF_MAX. */
static bool add_size(struct reader *reader, size_t *size, size_t more)
{
    if (__builtin_add_overflow(*size, more, size) || *size > PTRDIFF_MAX)
        return fail(reader, "the type is too large");
    return true;
}

static bool round_up(struct reader *reader, size_t *size, size_t alignment)
{
    return add_size(reader, size, -*size & (alignment - 1));
}

/* With no layout to fill in, the type is behind a pointer and may be incomplete. */
static bool read_aggregate(struct reader *reader, char close, struct type_layout *layout)
{
    struct type_layout whole = {0, 1};

    if (!skip_name(reader, close))
        return false;
    if (accept(reader, close))
        return layout == NULL || fail(reader, "an incomplete type has no size");
    reader->next++;
    while (!accept(reader, close)) {
        struct type_layout field = {0, 1};

        if (*reader->next == '\0')
            return fail(reader, "an aggregate has no end");
        if (!skip_quoted(reader) || !read_type(reader, layout != NULL ? &field : NULL))
            return false;
        if (field.alignment > whole.alignment)
            whole.alignment = field.alignment;
        if (close == ')') {
            if (field.size > whole.size)
                whole.size = field.size;
        }
        else if (!round_up(reader, &whole.size, field.alignment) ||
                 !add_size(reader, &whole.size, field.size)) {
            return false;
        }
    }
    if (!round_up(reader, &whole.size, whole.alignment))
        return false;
    if (layout != NULL)
        *layout = whole;
    return true;
}

static bool read_array(struct reader *reader, struct type_layout *layout)
{
    size_t count;

    if (!read_count(reader, &count) || !read_type(reader, layout))
        return false;
    if (!accept(reader, ']'))
        return fail(reader, "an array has no end");
    if (layout != NULL &&
        (__builtin_mul_overflow(layout->size, count, &layout->size) || layout->size > PTRDIFF_MAX))
        return fail(reader, "the type is too large");
    return true;
}

/* After `@`: the class in quotes, or `?` for a block, with its signature in <> if it has one. */
static bool skip_object(struct reader *reader)
{
    size_t open = 0;

    if (!accept(reader, '?'))
        return skip_quoted(reader);
    if (*reader->next != '<')
        return true;
    do {
        if (*reader->next == '\0')
            return fail(reader, "the signature of a block has no end");
        if (*reader->next == '<')
            open++;
        else if (*reader->next == '>')
            open--;
        reader->next++;
    } while (open > 0);
    return true;
}

static bool is_scalar(char character, struct type_layout *layout)
{
#define SCALAR(code, type)                                                                         \
    case code:                                                                                     \
        *layout = (struct type_layout){sizeof(type), _Alignof(type)};                              \
        return true

    switch (character) {
        SCALAR('c', signed char);
        SCALAR('C', unsigned char);
        SCALAR('B', bool);
        SCALAR('s', short);
        SCALAR('S', unsigned short);
        SCALAR('i', int);
        SCALAR('I', unsigned int);
        /* A long is `q` where it has 64 bits; `l` is always the one of 32. */
        SCALAR('l', int32_t);
        SCALAR('L', uint32_t);
        SCALAR('q', long long);
        SCALAR('Q', unsigned long long);
        SCALAR('t', __int128);
        SCALAR('T', unsigned __int128);
        SCALAR('f', float);
        SCALAR('d', double);
        SCALAR('D', long double);
        SCALAR('*', char *);
        SCALAR('#', void *);
        SCALAR(':', void *);
    case 'v':
        *layout = (struct type_layout){0, 1};
        return true;
    default:
        return false;
    }
#undef SCALAR
}

/* The type after the qualifiers and pointers. */
static bool read_plain(struct reader *reader, struct type_layout *layout)
{
    struct type_layout scalar;
    char const code = *reader->next;
    size_t bits;

    if (code == '\0')
        return fail(reader, "a type is missing");
    reader->next++;
    if (is_scalar(code, &scalar)) {
        if (layout != NULL)
            *layout = scalar;
        return true;
    }
    switch (code) {
    case '@':
        if (layout != NULL)
            *layout = (struct type_layout){sizeof(void *), _Alignof(void *)};
        return skip_object(reader);
    case '[':
        return read_array(reader, layout);
    case '{':
        return read_aggregate(reader, '}', layout);
    case '(':
        return read_aggregate(reader, ')', layout);
    case 'b':
        return read_count(reader, &bits) &&
               (layout == NULL || fail(reader, "the encoding of a bit-field has no type"));
    case '?':
        return layout == NULL || fail(reader, "an unknown type has no size");
    case 'j':
        /* Two of the same type, one after the other. */
        if (!is_scalar(*reader->next, &scalar) || scalar.size == 0)
            return fail(reader, "a complex number has no type");
        reader->next++;
        if (layout != NULL)
            *layout = (struct type_layout){2 * scalar.size, scalar.alignment};
        return true;
    default:
        reader->next--;
        return fail(reader, "a character is not of an encoding");
    }
}

/* const, in, inout, out, bycopy, byref, oneway and _Atomic. */
static bool is_qualifier(char character)
{
    switch (character) {
    case 'r':
    case 'n':
    case 'N':
    case 'o':
    case 'O':
    case 'R':
    case 'V':
    case 'A':
        return true;
    default:
        return false;
    }
}

static bool read_type(struct reader *reader, struct type_layout *layout)
{
    bool read;

    /* A qualifier changes neither size nor alignment. A pointer's own come before it, and those of
       what it points to after. */
    for (;; reader->next++) {
        if (*reader->next == '^') {
            if (layout != NULL)
                *layout = (struct type_layout){sizeof(void *), _Alignof(void *)};
            layout = NULL;
        }
        else if (!is_qualifier(*reader->next)) {
            break;
        }
    }
    if (++reader->depth > NESTING_LIMIT)
        return fail(reader, "the type is nested too deeply");
    read = read_plain(reader, layout);
    reader->depth--;
    return read;
}

const char *type_encoding_read(const char *encoding, struct type_layout *layout, const char **error)
{
    struct reader reader = {.next = encoding};
    struct type_layout read = {0, 1};

    if (!read_type(&reader, &read)) {
        if (error != NULL)
            *error = reader.error;
        return NULL;
    }
    *layout = read;
    return reader.next;
}
