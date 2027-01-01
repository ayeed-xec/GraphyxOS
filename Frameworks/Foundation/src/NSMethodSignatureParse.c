/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "NSMethodSignatureParse.h"

#include "LibSystem.h"
#include <stdint.h>

/*
 * Everything a parse makes is taken from a few large pieces that are freed together. A string
 * that turns out to be wrong half way then needs no walk over what was built so far, and a
 * good one costs one allocation in the common case instead of several per type.
 */
struct sig_chunk {
    struct sig_chunk *next;
    size_t used;
    size_t capacity;
};

#define CHUNK_ALIGNMENT ((size_t)16)
#define CHUNK_HEADER ((sizeof(struct sig_chunk) + CHUNK_ALIGNMENT - 1) & ~(CHUNK_ALIGNMENT - 1))
/* The first piece is sized from the string so that it is the only one for the strings that
   methods have: a type and its text for each character that is not a digit, which is one more
   than the number of arguments when no type is longer than a character. */
#define CHUNK_PER_TYPE (sizeof(struct sig_type) + 16)
#define CHUNK_MOST_TYPES ((size_t)128)

static struct sig_chunk *chunk_create(struct sig_chunk *next, size_t capacity)
{
    struct sig_chunk *chunk;

    if (capacity > SIZE_MAX - CHUNK_HEADER)
        return NULL;
    /* Zeroed here, once, so that what is taken from the piece needs no clearing. */
    chunk = calloc(1, CHUNK_HEADER + capacity);
    if (chunk == NULL)
        return NULL;
    chunk->next = next;
    chunk->capacity = capacity;
    return chunk;
}

static void *chunk_take(struct sig_chunk **chunks, size_t size)
{
    struct sig_chunk *chunk = *chunks;
    void *memory;

    if (size > SIZE_MAX - CHUNK_ALIGNMENT)
        return NULL;
    size = (size + CHUNK_ALIGNMENT - 1) & ~(CHUNK_ALIGNMENT - 1);
    if (chunk->capacity - chunk->used < size) {
        /* Twice the last piece, so that a long string takes few of them. */
        size_t capacity = chunk->capacity <= SIZE_MAX / 2 ? chunk->capacity * 2 : size;

        if (capacity < size)
            capacity = size;
        chunk = chunk_create(chunk, capacity);
        if (chunk == NULL)
            return NULL;
        *chunks = chunk;
    }
    memory = (char *)chunk + CHUNK_HEADER + chunk->used;
    chunk->used += size;
    return memory;
}

void *sig_parsed_allocate(struct sig_parsed *parsed, size_t size)
{
    return chunk_take(&parsed->chunks, size);
}

void sig_parsed_free(struct sig_parsed *parsed)
{
    struct sig_chunk *chunk;

    if (parsed == NULL)
        return;
    /* `parsed` itself is in the oldest piece, so it is not read after the first free. */
    chunk = parsed->chunks;
    while (chunk != NULL) {
        struct sig_chunk *const next = chunk->next;
        free(chunk);
        chunk = next;
    }
}

struct sig_parser {
    const char *whole;
    const char *p;
    struct sig_parsed *parsed;
    struct sig_error *error;
    unsigned depth;
};

static bool fail(struct sig_parser *ps, enum sig_status status, const char *at, size_t length,
                 char character, const char *what)
{
    ps->error->status = status;
    ps->error->at = (size_t)(at - ps->whole);
    ps->error->length = length;
    ps->error->character = character;
    ps->error->what = what;
    return false;
}

static bool fail_memory(struct sig_parser *ps)
{
    return fail(ps, SIG_NO_MEMORY, ps->whole, 0, 0, NULL);
}

static bool fail_size_malformed(struct sig_parser *ps, const char *at, const char *what)
{
    return fail(ps, SIG_SIZE_MALFORMED, at, 0, 0, what);
}

static bool fail_top_unsupported(struct sig_parser *ps, const char *at, char character)
{
    return fail(ps, SIG_TOP_UNSUPPORTED, at, 0, character, NULL);
}

/* A terminated copy of `length` bytes, with `front_length` bytes of `front` before them. */
static char *copy_text(struct sig_parser *ps, const char *front, size_t front_length,
                       const char *text, size_t length)
{
    char *copy;

    if (front_length > SIZE_MAX - 1 || length > SIZE_MAX - 1 - front_length)
        return NULL;
    copy = sig_parsed_allocate(ps->parsed, front_length + length + 1);
    if (copy == NULL)
        return NULL;
    if (front_length > 0)
        memcpy(copy, front, front_length);
    if (length > 0)
        memcpy(copy + front_length, text, length);
    copy[front_length + length] = '\0';
    return copy;
}

/* The text of a type that is kept as it was written, from `start` to where the reader is. */
static bool keep_written_text(struct sig_parser *ps, struct sig_type *out, const char *start)
{
    const size_t length = (size_t)(ps->p - start);
    char *const text = copy_text(ps, NULL, 0, start, length);

    if (text == NULL)
        return fail_memory(ps);
    out->text = text;
    out->text_length = length;
    return true;
}

/* The end of the array, union or struct that starts at `start`, for an error text. */
static const char *sig_spec_end(const char *start)
{
    char const open = *start;
    char const close = open == '[' ? ']' : open == '(' ? ')' : '}';
    size_t depth = 0;
    const char *p = start + 1;

    while (*p != '\0') {
        if (*p == open)
            depth++;
        else if (*p == close) {
            if (depth == 0)
                return p + 1;
            depth--;
        }
        p++;
    }
    return p;
}

static bool is_qualifier(char character)
{
    return character == 'r' || character == 'n' || character == 'N' || character == 'o' ||
           character == 'O' || character == 'R' || character == 'V';
}

static bool is_digit(char character)
{
    return character >= '0' && character <= '9';
}

/* A scalar's size, alignment and register kind. */
static bool scalar_lookup(char code, size_t *size, size_t *align, enum sig_kind *kind)
{
    *kind = SIG_GPR;
    switch (code) {
    case 'c':
    case 'C':
    case 'B':
        *size = 1;
        *align = 1;
        break;
    case 's':
    case 'S':
        *size = 2;
        *align = 2;
        break;
    case 'i':
    case 'I':
    case 'l':
    case 'L':
        *size = 4;
        *align = 4;
        break;
    case 'q':
    case 'Q':
        *size = 8;
        *align = 8;
        break;
    case 't':
    case 'T':
        *size = 16;
        *align = 16;
        break;
    case 'f':
        *size = 4;
        *align = 4;
        *kind = SIG_FPR;
        break;
    case 'd':
        *size = 8;
        *align = 8;
        *kind = SIG_FPR;
        break;
    case 'D':
        *size = sizeof(long double);
        *align = _Alignof(long double);
        *kind = SIG_FPR;
        break;
    case '*':
    case '#':
    case ':':
        *size = 8;
        *align = 8;
        break;
    case 'v':
        *size = 0;
        *align = 1;
        *kind = SIG_VOID;
        break;
    default:
        return false;
    }
    return true;
}

static bool parse_type(struct sig_parser *ps, struct sig_type *out, bool top_level);

/* The text after a pointer: it may be an unknown type (`^?`) or a union, which have no size. */
static bool parse_pointee(struct sig_parser *ps, struct sig_type *out)
{
    struct sig_type *inner;

    if (*ps->p == '?') {
        ps->p++;
        return true;
    }
    if (*ps->p == '(') {
        const char *const start = ps->p;
        size_t depth = 0;
        while (*ps->p != '\0') {
            if (*ps->p == '(')
                depth++;
            else if (*ps->p == ')') {
                depth--;
                ps->p++;
                if (depth == 0)
                    return true;
                continue;
            }
            ps->p++;
        }
        return fail_size_malformed(ps, start, "union");
    }
    inner = sig_parsed_allocate(ps->parsed, sizeof(*inner));
    out->fields = sig_parsed_allocate(ps->parsed, sizeof(*out->fields));
    out->field_offsets = sig_parsed_allocate(ps->parsed, sizeof(*out->field_offsets));
    if (inner == NULL || out->fields == NULL || out->field_offsets == NULL)
        return fail_memory(ps);
    if (!parse_type(ps, inner, false))
        return false;
    out->fields[0] = inner;
    out->field_offsets[0] = 0;
    out->nfields = 1;
    return true;
}

static bool parse_object(struct sig_parser *ps, struct sig_type *out, const char *start)
{
    bool quoted = false;

    ps->p++;
    if (*ps->p == '"') {
        ps->p++;
        const char *const name = ps->p;
        while (*ps->p != '\0' && *ps->p != '"')
            ps->p++;
        if (*ps->p == '\0')
            return fail_size_malformed(ps, start, "extended class info");
        out->class_name = copy_text(ps, NULL, 0, name, (size_t)(ps->p - name));
        if (out->class_name == NULL)
            return fail_memory(ps);
        ps->p++;
        quoted = true;
    }
    else if (*ps->p == '?') {
        ps->p++;
        out->is_block = true;
        if (*ps->p == '<') {
            size_t depth = 0;
            while (*ps->p != '\0') {
                if (*ps->p == '<')
                    depth++;
                else if (*ps->p == '>') {
                    depth--;
                    if (depth == 0) {
                        ps->p++;
                        break;
                    }
                }
                ps->p++;
            }
            if (depth != 0)
                return fail_size_malformed(ps, start, "extended block");
        }
    }
    out->size = 8;
    out->align = 8;
    out->kind = SIG_GPR;
    if (!keep_written_text(ps, out, start))
        return false;
    /* Two objects are the same type whatever class the string names for them. */
    if (quoted) {
        out->key = copy_text(ps, out->mods, out->nmods, "@", 1);
        if (out->key == NULL)
            return fail_memory(ps);
    }
    else {
        out->key = out->text;
    }
    return true;
}

/* Layout of C fields: natural alignment, then the struct aligned to its own alignment. False
   when the size does not fit. */
static bool struct_align_field(size_t *size, size_t *align, size_t field_size, size_t field_align)
{
    size_t offset = *size;

    if (field_align > 1) {
        if (offset > SIG_MOST_SIZE)
            return false;
        offset = (offset + field_align - 1) & ~(field_align - 1);
    }
    if (offset > SIG_MOST_SIZE || field_size > SIG_MOST_SIZE - offset)
        return false;
    if (field_align > *align)
        *align = field_align;
    *size = offset + field_size;
    return true;
}

/* The end of the braces that open at `p`, or NULL when they do not close before `end`. */
static const char *skip_braces(const char *p, const char *end)
{
    size_t depth = 0;

    while (p < end) {
        if (*p == '{')
            depth++;
        else if (*p == '}') {
            depth--;
            if (depth == 0)
                return p + 1;
        }
        p++;
    }
    return NULL;
}

/* A struct written without `=` holds its fields where its name would be. macOS keeps the text
   as `{}` but still lays the fields out, and gives 0 when one of them is not a type. The sizes
   cannot overflow here: every character adds 16 bytes at most. */
static bool tolerant_struct_layout(const char *p, const char *end, unsigned depth, size_t *out_size,
                                   size_t *out_align)
{
    size_t size = 0;
    size_t align = 1;
    size_t scalar_size;
    size_t scalar_align;
    enum sig_kind scalar_kind;

    if (depth > SIG_MOST_DEPTH)
        return false;
    while (p < end) {
        if (*p == '"') {
            p++;
            while (p < end && *p != '"')
                p++;
            if (p >= end)
                return false;
            p++;
            continue;
        }
        if (*p == 'b')
            return false;
        if (is_qualifier(*p)) {
            p++;
            continue;
        }
        if (*p == '^') {
            while (p < end && *p == '^')
                p++;
            if (p >= end)
                return false;
            if (*p == '?') {
                p++;
            }
            else if (*p == '{') {
                p = skip_braces(p, end);
                if (p == NULL)
                    return false;
            }
            else {
                if (!scalar_lookup(*p, &scalar_size, &scalar_align, &scalar_kind))
                    return false;
                p++;
            }
            (void)struct_align_field(&size, &align, 8, 8);
            continue;
        }
        if (*p == '{') {
            const char *const open = p;
            p = skip_braces(p, end);
            if (p == NULL)
                return false;
            const char *inner = open + 1;
            const char *const close = p - 1;
            const char *eq = inner;
            while (eq < close && *eq != '=')
                eq++;
            const char *const fields = eq < close ? eq + 1 : inner;
            size_t child_size;
            size_t child_align;
            if (!tolerant_struct_layout(fields, close, depth + 1, &child_size, &child_align))
                return false;
            (void)struct_align_field(&size, &align, child_size, child_align);
            continue;
        }
        if (*p == '@' || *p == '*' || *p == '#' || *p == ':') {
            if (*p == '@') {
                p++;
                if (p < end && *p == '"') {
                    p++;
                    while (p < end && *p != '"')
                        p++;
                    if (p >= end)
                        return false;
                    p++;
                }
            }
            else {
                p++;
            }
            (void)struct_align_field(&size, &align, 8, 8);
            continue;
        }
        if (is_digit(*p)) {
            p++;
            continue;
        }
        if (!scalar_lookup(*p, &scalar_size, &scalar_align, &scalar_kind))
            return false;
        p++;
        (void)struct_align_field(&size, &align, scalar_size, scalar_align);
    }
    if (align > 1)
        size = (size + align - 1) & ~(align - 1);
    *out_size = size;
    *out_align = align;
    return true;
}

/* Room for one more member: the two lists grow to twice their length when they are full. */
static bool reserve_field(struct sig_parser *ps, struct sig_type ***fields, size_t **offsets,
                          size_t count, size_t *capacity)
{
    struct sig_type **grown;
    size_t *grown_offsets;
    size_t wanted;

    if (count < *capacity)
        return true;
    wanted = *capacity == 0 ? 4 : *capacity * 2;
    if (wanted > SIZE_MAX / sizeof(*grown) / 2)
        return false;
    grown = sig_parsed_allocate(ps->parsed, wanted * sizeof(*grown));
    grown_offsets = sig_parsed_allocate(ps->parsed, wanted * sizeof(*grown_offsets));
    if (grown == NULL || grown_offsets == NULL)
        return false;
    if (count > 0) {
        memcpy(grown, *fields, count * sizeof(*grown));
        memcpy(grown_offsets, *offsets, count * sizeof(*grown_offsets));
    }
    *fields = grown;
    *offsets = grown_offsets;
    *capacity = wanted;
    return true;
}

/* A homogeneous float aggregate: 1 to 4 float or double members, nested ones included. */
static void find_float_aggregate(struct sig_type *out)
{
    int hfa = 0;
    bool homogeneous = out->nfields > 0;
    char base = 0;

    for (size_t i = 0; i < out->nfields && homogeneous; i++) {
        const struct sig_type *const field = out->fields[i];
        char field_base = 0;
        if (field->code == 'f' || field->code == 'd') {
            field_base = field->code;
            hfa += 1;
        }
        else if (field->code == '{' && field->hfa > 0) {
            field_base = field->hfa_base;
            hfa += field->hfa;
        }
        else {
            homogeneous = false;
            break;
        }
        if (base == 0)
            base = field_base;
        else if (base != field_base)
            homogeneous = false;
        /* More than four is no such aggregate; stop before the count can overflow. */
        if (hfa > 4)
            homogeneous = false;
    }
    if (homogeneous && hfa >= 1 && hfa <= 4) {
        out->hfa = hfa;
        out->hfa_base = base;
    }
}

static bool parse_struct(struct sig_parser *ps, struct sig_type *out, const char *start)
{
    const char *name_start;
    size_t name_length;
    bool collapse = false;
    bool bitfield = false;
    bool broken = false;
    bool incomplete_field = false;
    size_t size = 0;
    size_t align = 1;
    struct sig_type **fields = NULL;
    size_t *offsets = NULL;
    size_t nfields = 0;
    size_t capacity = 0;
    size_t fields_length = 0;

    ps->p++;
    name_start = ps->p;
    {
        size_t depth = 0;
        while (*ps->p != '\0') {
            if (*ps->p == '<' || *ps->p == '{' || *ps->p == '[' || *ps->p == '(')
                depth++;
            else if (*ps->p == '>' || *ps->p == ']' || *ps->p == ')') {
                if (depth > 0)
                    depth--;
            }
            else if (*ps->p == '}') {
                if (depth == 0)
                    break;
                depth--;
            }
            else if (depth == 0 && *ps->p == '=')
                break;
            ps->p++;
        }
        if (*ps->p == '\0')
            return fail_size_malformed(ps, start, "struct");
    }
    name_length = (size_t)(ps->p - name_start);
    if (*ps->p == '}') {
        (void)tolerant_struct_layout(name_start, ps->p, 0, &size, &align);
        ps->p++;
        /* The qualifiers in front of the type stay part of its encoding. */
        out->text = copy_text(ps, out->mods, out->nmods, "{}", 2);
        if (out->text == NULL)
            return fail_memory(ps);
        out->text_length = out->nmods + 2;
        out->key = out->text;
        out->size = size;
        out->align = align;
        out->kind = SIG_STRUCT;
        out->incomplete = true;
        for (const char *c = name_start; c < ps->p - 1 && !out->has_float; c++)
            out->has_float = *c == 'f' || *c == 'd' || *c == 'D';
        return true;
    }
    ps->p++;
    for (;;) {
        if (*ps->p == '\0')
            return fail_size_malformed(ps, start, "struct");
        if (*ps->p == '}')
            break;
        if (*ps->p == '"') {
            collapse = true;
            ps->p++;
            while (*ps->p != '\0' && *ps->p != '"')
                ps->p++;
            if (*ps->p == '\0')
                return fail_size_malformed(ps, start, "struct");
            ps->p++;
            /* A name with no type after it. The string must still close the struct. */
            if (*ps->p == '\0')
                return fail_size_malformed(ps, start, "struct");
            if (*ps->p == '}') {
                broken = true;
                break;
            }
        }
        if (*ps->p == 'b') {
            bitfield = true;
            ps->p++;
            if (!is_digit(*ps->p))
                return fail_size_malformed(ps, start, "struct");
            while (is_digit(*ps->p))
                ps->p++;
            continue;
        }
        if (!reserve_field(ps, &fields, &offsets, nfields, &capacity))
            return fail_memory(ps);
        struct sig_type *const field = sig_parsed_allocate(ps->parsed, sizeof(*field));
        if (field == NULL)
            return fail_memory(ps);
        if (!parse_type(ps, field, false))
            return false;
        if (field->has_bitfield)
            bitfield = true;
        /* The member starts where struct_align_field puts it: at its own alignment. */
        size_t offset = size;
        if (field->align > 1 && offset <= SIG_MOST_SIZE)
            offset = (offset + field->align - 1) & ~(field->align - 1);
        offsets[nfields] = offset;
        if (!struct_align_field(&size, &align, field->size, field->align))
            return fail(ps, SIG_STRUCT_SIZE, start, 0, 0, NULL);
        if (field->kind == SIG_STRUCT && field->incomplete)
            incomplete_field = true;
        if (field->overflow)
            collapse = true;
        if (field->text_length > SIZE_MAX - fields_length)
            return fail_memory(ps);
        fields_length += field->text_length;
        fields[nfields++] = field;
    }
    ps->p++;
    if (bitfield || broken)
        size = 0;
    else if (align > 1) {
        size = (size + align - 1) & ~(align - 1);
        if (size > SIG_MOST_SIZE)
            return fail(ps, SIG_STRUCT_SIZE, start, 0, 0, NULL);
    }
    out->fields = fields;
    out->field_offsets = offsets;
    out->nfields = nfields;
    out->size = size;
    out->align = align;
    out->kind = SIG_STRUCT;
    out->code = '{';
    out->incomplete = false;
    out->has_bitfield = bitfield || broken;

    /* The text: qualifiers, `{`, the name, and `=` with the members unless one of them made
       macOS drop them all. */
    const bool whole = !(collapse || bitfield || incomplete_field || broken);
    size_t length = out->nmods;
    if (name_length > SIZE_MAX - length - 3)
        return fail_memory(ps);
    length += 1 + name_length + 1;
    if (whole) {
        if (fields_length > SIZE_MAX - length - 2)
            return fail_memory(ps);
        length += 1 + fields_length;
    }
    char *const text = sig_parsed_allocate(ps->parsed, length + 1);
    if (text == NULL)
        return fail_memory(ps);
    char *to = text;
    if (out->nmods > 0)
        memcpy(to, out->mods, out->nmods);
    to += out->nmods;
    *to++ = '{';
    if (name_length > 0)
        memcpy(to, name_start, name_length);
    to += name_length;
    if (whole) {
        *to++ = '=';
        for (size_t i = 0; i < nfields; i++) {
            if (fields[i]->text_length > 0)
                memcpy(to, fields[i]->text, fields[i]->text_length);
            to += fields[i]->text_length;
        }
    }
    *to++ = '}';
    *to = '\0';
    out->text = text;
    out->text_length = length;
    out->key = text;

    if (whole)
        find_float_aggregate(out);
    if (out->hfa > 0)
        out->kind = SIG_FPR;
    return true;
}

static bool parse_array(struct sig_parser *ps, struct sig_type *out, const char *start,
                        bool top_level)
{
    size_t count = 0;
    struct sig_type *element;

    ps->p++;
    if (*ps->p == ']' || *ps->p == '\0')
        return fail_size_malformed(ps, start, "array");
    while (is_digit(*ps->p)) {
        const size_t digit = (size_t)(*ps->p - '0');
        if (count > (SIZE_MAX - digit) / 10)
            return fail(ps, SIG_ARRAY_COUNT, start, 0, 0, NULL);
        count = count * 10 + digit;
        ps->p++;
    }
    if (!top_level && (count < 1 || count > 65536))
        out->overflow = true;
    if (top_level && (count < 1 || count > 65536)) {
        const char *const end = sig_spec_end(start);
        return fail(ps, SIG_TOP_ARRAY, start, (size_t)(end - start), 0, NULL);
    }
    if (*ps->p == ']' || *ps->p == '\0')
        return fail_size_malformed(ps, start, "array");
    element = sig_parsed_allocate(ps->parsed, sizeof(*element));
    if (element == NULL)
        return fail_memory(ps);
    if (!parse_type(ps, element, false))
        return false;
    if (*ps->p != ']')
        return fail_size_malformed(ps, start, "array");
    ps->p++;
    /* An array that does not fit has no size; a struct cannot then count it as small. */
    out->size = count >= 1 && element->size <= SIG_MOST_SIZE / count ? count * element->size : 0;
    out->align = element->align;
    out->kind = SIG_ARRAY;
    out->element = element;
    out->count = count;
    return true;
}

static bool parse_type_body(struct sig_parser *ps, struct sig_type *out, bool top_level)
{
    const char *const start = ps->p;
    char character;

    memset(out, 0, sizeof(*out));
    out->align = 1;
    out->mods = start;
    while (is_qualifier(*ps->p)) {
        out->nmods++;
        ps->p++;
    }
    character = *ps->p;
    out->code = character;
    if (character == '\0')
        return fail_top_unsupported(ps, start, *start);
    if (character == '^') {
        const char *const caret = ps->p;
        ps->p++;
        if (*ps->p == '\0')
            return fail_top_unsupported(ps, caret, '^');
        if (!parse_pointee(ps, out) || !keep_written_text(ps, out, start))
            return false;
        out->key = out->text;
        out->size = 8;
        out->align = 8;
        out->kind = SIG_GPR;
        return true;
    }
    if (character == '@')
        return parse_object(ps, out, start);
    if (character == '{')
        return parse_struct(ps, out, start);
    if (character == '[') {
        if (!parse_array(ps, out, start, top_level) || !keep_written_text(ps, out, start))
            return false;
        out->key = out->text;
        return true;
    }
    if (character == '(') {
        const char *scan = ps->p + 1;
        size_t depth = 1;
        while (*scan != '\0' && depth > 0) {
            if (*scan == '(')
                depth++;
            else if (*scan == ')')
                depth--;
            scan++;
        }
        if (depth != 0)
            return fail_size_malformed(ps, ps->p, "union");
        /* Apple reports the offset digits that precede the union, as part of the spec. */
        const char *at = ps->p;
        while (at > ps->whole && is_digit(at[-1]))
            at--;
        return fail_top_unsupported(ps, at, '(');
    }
    if (!scalar_lookup(character, &out->size, &out->align, &out->kind))
        return fail(ps, SIG_SIZE_UNSUPPORTED, ps->p, 0, character, NULL);
    ps->p++;
    if (!keep_written_text(ps, out, start))
        return false;
    out->key = out->text;
    return true;
}

static bool parse_type(struct sig_parser *ps, struct sig_type *out, bool top_level)
{
    bool read;

    if (ps->depth >= SIG_MOST_DEPTH)
        return fail(ps, SIG_TOO_DEEP, ps->p, 0, 0, NULL);
    ps->depth++;
    read = parse_type_body(ps, out, top_level);
    ps->depth--;
    return read;
}

/* After some qualifiers: the return value or an argument, with the checks macOS makes before
   it asks for the size. */
static bool parse_top_type(struct sig_parser *ps, struct sig_type *out, bool is_return)
{
    const char *q = ps->p;

    while (is_qualifier(*q))
        q++;
    if (*q == '\0')
        return fail_top_unsupported(ps, ps->p, *ps->p);
    if (is_return && *q == '[') {
        const char *const end = sig_spec_end(q);
        return fail(ps, SIG_TOP_RETURN, ps->p, (size_t)(end - ps->p), 0, NULL);
    }
    if (*q == '"')
        return fail_top_unsupported(ps, q, '"');
    if (is_digit(*q))
        return fail_top_unsupported(ps, q, *q);
    return parse_type(ps, out, true);
}

/* Whether the string tells the size of everything the type holds by value. What is behind a
   pointer does not matter for a call. */
static bool size_is_known(const struct sig_type *type)
{
    if (type->code == '{') {
        /* A struct written without its name has the size of what follows the brace, and its
           members are not kept. macOS calls through one of integers (measured with `{ii}`), and
           integers are how it is passed here. With a floating member the registers depend on
           which letters are members, which no line settles (request R249): not called. */
        if (type->has_bitfield || (type->incomplete && (type->size == 0 || type->has_float)))
            return false;
        for (size_t i = 0; i < type->nfields; i++) {
            if (!size_is_known(type->fields[i]))
                return false;
        }
        return true;
    }
    if (type->code == '[')
        return size_is_known(type->element);
    return true;
}

/* `most` is how many arguments the string can hold at most, when that is a small number. */
static bool parse_arguments(struct sig_parser *ps, size_t most)
{
    struct sig_parsed *const parsed = ps->parsed;
    size_t capacity = 0;

    while (*ps->p != '\0') {
        while (is_digit(*ps->p) || (*ps->p == '+' && is_digit(ps->p[1]))) {
            if (*ps->p == '+')
                ps->p++;
            while (is_digit(*ps->p))
                ps->p++;
        }
        if (*ps->p == '\0')
            break;
        {
            /* A qualifier with no type after it ends the list; macOS drops it. */
            const char *q = ps->p;
            while (is_qualifier(*q))
                q++;
            if (*q == '\0')
                break;
        }
        if (parsed->count == capacity) {
            const size_t wanted = capacity > 0            ? capacity * 2
                                  : most > 1 && most <= 8 ? most - 1
                                                          : 8;
            struct sig_type *grown;

            if (wanted > SIZE_MAX / sizeof(*grown) / 2)
                return fail_memory(ps);
            grown = sig_parsed_allocate(parsed, wanted * sizeof(*grown));
            if (grown == NULL)
                return fail_memory(ps);
            if (parsed->count > 0)
                memcpy(grown, parsed->args, parsed->count * sizeof(*grown));
            parsed->args = grown;
            capacity = wanted;
        }
        if (!parse_top_type(ps, &parsed->args[parsed->count], false))
            return false;
        parsed->count++;
    }
    return true;
}

struct sig_parsed *sig_parse(const char *types, struct sig_error *error)
{
    size_t length = 0;
    size_t marks = 0;
    size_t first;
    struct sig_chunk *chunks;
    struct sig_parsed *parsed;
    struct sig_parser ps;
    char *copy;

    memset(error, 0, sizeof(*error));
    for (; types[length] != '\0'; length++) {
        if (!is_digit(types[length]) && marks < CHUNK_MOST_TYPES)
            marks++;
    }
    first = sizeof(*parsed) + SIG_ROOM_FOR_CALLER + marks * CHUNK_PER_TYPE + 64;
    if (length <= SIZE_MAX - first - 64)
        first += length;
    chunks = chunk_create(NULL, first);
    if (chunks == NULL) {
        error->status = SIG_NO_MEMORY;
        return NULL;
    }
    parsed = chunk_take(&chunks, sizeof(*parsed));
    parsed->chunks = chunks;

    ps.whole = types;
    ps.p = types;
    ps.parsed = parsed;
    ps.error = error;
    ps.depth = 0;

    /* The types are read from a copy that lives as long as what is made from it, so that
       they can point into it. Offsets in it are offsets in `types` as well. */
    copy = copy_text(&ps, NULL, 0, types, length);
    if (copy == NULL) {
        (void)fail_memory(&ps);
        sig_parsed_free(parsed);
        return NULL;
    }
    parsed->types = copy;
    parsed->types_length = length;
    ps.whole = copy;
    ps.p = copy;

    if (!parse_top_type(&ps, &parsed->ret, true) || !parse_arguments(&ps, marks)) {
        sig_parsed_free(parsed);
        return NULL;
    }
    parsed->oneway = false;
    if (parsed->ret.code == 'v') {
        for (size_t i = 0; i < parsed->ret.nmods; i++) {
            if (parsed->ret.mods[i] == 'V')
                parsed->oneway = true;
        }
    }
    parsed->callable = size_is_known(&parsed->ret);
    for (size_t i = 0; i < parsed->count && parsed->callable; i++)
        parsed->callable = size_is_known(&parsed->args[i]);
    return parsed;
}
