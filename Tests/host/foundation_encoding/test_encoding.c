/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The reader of type encodings against types that it makes up. Each random type is written as an
 * encoding, and its layout worked out beside it; then the text is damaged and read again from a
 * block of memory that ends with it, so that ASan sees a read past the end.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "TypeEncoding.h"

static uint64_t state;

/* xorshift64: the same types on every run with one seed. */
static uint64_t next_random(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static size_t below(size_t limit)
{
    return (size_t)(next_random() % limit);
}

struct text {
    char characters[1 << 16];
    size_t length;
};

static void put(struct text *text, const char *more)
{
    size_t const length = strlen(more);

    if (text->length + length >= sizeof(text->characters))
        abort();
    memcpy(text->characters + text->length, more, length + 1);
    text->length += length;
}

static const struct {
    const char *encoding;
    size_t size, alignment;
} scalars[] = {
    {"c", 1, 1},
    {"C", 1, 1},
    {"B", 1, 1},
    {"s", 2, 2},
    {"S", 2, 2},
    {"i", 4, 4},
    {"I", 4, 4},
    {"l", 4, 4},
    {"L", 4, 4},
    {"q", 8, 8},
    {"Q", 8, 8},
    {"f", 4, 4},
    {"d", 8, 8},
    {"t", 16, 16},
    {"T", 16, 16},
    {"D", sizeof(long double), _Alignof(long double)},
    {"jf", 8, 4},
    {"jd", 16, 8},
    {"*", 8, 8},
    {"#", 8, 8},
    {":", 8, 8},
    {"@", 8, 8},
    {"@\"NSString\"", 8, 8},
    {"@?", 8, 8},
    {"@?<v@?i>", 8, 8},
    {"^v", 8, 8},
    {"^?", 8, 8},
    {"^{opaque}", 8, 8},
    {"^{bits=b3b29}", 8, 8},
    {"^^{?=\"next\"^{?}[4(?=b1i)]}", 8, 8},
};

static size_t round_up(size_t size, size_t alignment)
{
    return (size + alignment - 1) / alignment * alignment;
}

static struct type_layout make_type(struct text *text, int depth)
{
    struct type_layout whole = {0, 1};
    size_t const kind = depth > 5 ? 0 : below(8);
    size_t count;
    char number[24];
    static const char *const names[] = {"?", "point", "pair<int, a<char>>", "_x1"};

    if (below(6) == 0)
        put(text, below(2) == 0 ? "r" : "A");
    switch (kind) {
    case 5:
        count = below(7);
        snprintf(number, sizeof(number), "[%zu", count);
        put(text, number);
        whole = make_type(text, depth + 1);
        put(text, "]");
        whole.size *= count;
        return whole;
    case 6:
    case 7: {
        bool const named = below(3) == 0;

        put(text, kind == 6 ? "{" : "(");
        put(text, names[below(4)]);
        put(text, "=");
        count = below(6);
        for (size_t i = 0; i < count; i++) {
            struct type_layout field;

            if (named)
                put(text, "\"field\"");
            field = make_type(text, depth + 1);
            if (field.alignment > whole.alignment)
                whole.alignment = field.alignment;
            if (kind == 6)
                whole.size = round_up(whole.size, field.alignment) + field.size;
            else if (field.size > whole.size)
                whole.size = field.size;
        }
        put(text, kind == 6 ? "}" : ")");
        whole.size = round_up(whole.size, whole.alignment);
        return whole;
    }
    default:
        count = below(sizeof(scalars) / sizeof(scalars[0]));
        put(text, scalars[count].encoding);
        return (struct type_layout){scalars[count].size, scalars[count].alignment};
    }
}

/* Reads from a block that is just as long as the text, and checks what every answer has to be. */
static const char *read_exact(const char *text, size_t length, struct type_layout *layout,
                              size_t *read)
{
    char *const copy = malloc(length + 1);
    const char *error = NULL, *end;

    if (copy == NULL)
        abort();
    memcpy(copy, text, length);
    copy[length] = '\0';
    end = type_encoding_read(copy, layout, &error);
    if ((end == NULL) != (error != NULL))
        abort();
    if (end != NULL) {
        *read = (size_t)(end - copy);
        if (*read == 0 || *read > strlen(copy) || layout->size > PTRDIFF_MAX ||
            layout->alignment == 0 || (layout->alignment & (layout->alignment - 1)) != 0 ||
            layout->alignment > 16 || layout->size % layout->alignment != 0) {
            printf("foundation_encoding: %s gives size %zu alignment %zu\n", copy, layout->size,
                   layout->alignment);
            abort();
        }
    }
    free(copy);
    return error;
}

int main(int argc, char **argv)
{
    static const char alphabet[] = "cCsSiIlLqQtTfdDB*@#:^?vjb[]{}()=\"<>0123456789rnNoORVA x\x80";
    static struct text text;
    size_t const rounds = argc > 1 ? strtoull(argv[1], NULL, 10) : 200000;
    size_t refused = 0;

    for (size_t round = 0; round < rounds; round++) {
        struct type_layout right, layout;
        const char *error;
        size_t read = 0;

        state = (round + 1) * 0x9E3779B97F4A7C15ULL;
        text.length = 0;
        right = make_type(&text, 0);
        error = read_exact(text.characters, text.length, &layout, &read);
        if (error != NULL || read != text.length || layout.size != right.size ||
            layout.alignment != right.alignment) {
            printf("foundation_encoding: round %zu: %s: %s, size %zu not %zu\n", round,
                   text.characters, error != NULL ? error : "read", layout.size, right.size);
            return 1;
        }
        for (int damage = 0; damage < 8; damage++) {
            size_t const at = below(text.length);

            if (below(4) == 0)
                text.length = at + 1;
            else
                text.characters[at] = alphabet[below(sizeof(alphabet) - 1)];
            refused += read_exact(text.characters, text.length, &layout, &read) != NULL;
        }
    }
    if (rounds > 0 && refused == 0)
        return 1;
    printf("foundation_encoding: %zu types and %zu damaged ones, 0 failed\n", rounds, 8 * rounds);
    return 0;
}
