/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The kinds of a type for the frame layout. GPR is one or two integer registers, FPR one
   vector register or the 1 to 4 registers of a homogeneous float aggregate, ARRAY takes no
   register in Foundation's frame and VOID has no size. */
enum sig_kind {
    SIG_VOID,
    SIG_GPR,
    SIG_FPR,
    SIG_STRUCT,
    SIG_ARRAY,
};

struct sig_buf {
    char *text;
    size_t length;
    size_t capacity;
};

struct sig_type {
    char *text;
    char *key;
    size_t size;
    size_t align;
    enum sig_kind kind;
    int regs;
    size_t spill;
    char code;
    char mods[8];
    size_t nmods;
    bool incomplete;
    bool is_block;
    bool overflow;
    char *class_name;
    struct sig_type **fields;
    size_t *field_offsets;
    size_t nfields;
    int hfa;
    char hfa_base;
};

struct sig_place {
    long offset;
    long size;
    long adjust;
    bool on_stack;
};

struct sig_data {
    struct sig_type ret;
    struct sig_type *args;
    size_t count;
    size_t frame;
    bool oneway;
    struct sig_place ret_place;
};

struct sig_parser {
    const char *whole;
    const char *p;
};

static void sig_buf_addn(struct sig_buf *buf, const char *text, size_t length)
{
    if (buf->length + length + 1 > buf->capacity) {
        size_t capacity = buf->capacity ? buf->capacity : 32;
        while (capacity < buf->length + length + 1)
            capacity *= 2;
        char *const grown = realloc(buf->text, capacity);
        if (grown == NULL)
            abort();
        buf->text = grown;
        buf->capacity = capacity;
    }
    memcpy(buf->text + buf->length, text, length);
    buf->length += length;
    buf->text[buf->length] = '\0';
}

static void sig_buf_add(struct sig_buf *buf, const char *text)
{
    sig_buf_addn(buf, text, strlen(text));
}

static void sig_buf_addc(struct sig_buf *buf, char character)
{
    sig_buf_addn(buf, &character, 1);
}

static void sig_buf_addrange(struct sig_buf *buf, const char *start, const char *end)
{
    sig_buf_addn(buf, start, (size_t)(end - start));
}

static void raise_size_unsupported(const char *pos, char character)
{
    _NSRaise(NSInvalidArgumentException,
             @"NSGetSizeAndAlignment(): unsupported type encoding spec '%c' at '%s' in '%s'",
             character, pos, pos);
}

static void raise_size_malformed(const char *pos, const char *what)
{
    _NSRaise(NSInvalidArgumentException,
             @"NSGetSizeAndAlignment(): malformed %s spec at '%s' in '%s'", what, pos, pos);
}

static void raise_top_unsupported(const char *pos, char character)
{
    if (pos[1] == '\0') {
        _NSRaise(NSInvalidArgumentException,
                 @"+[NSMethodSignature signatureWithObjCTypes:]: unsupported type encoding "
                 @"spec '%c'",
                 character);
    }
    _NSRaise(NSInvalidArgumentException,
             @"+[NSMethodSignature signatureWithObjCTypes:]: unsupported type encoding spec "
             @"'%c' in '%s'",
             character, pos);
}

static void raise_top_return(const char *spec, size_t length)
{
    char *const text = malloc(length + 1);
    if (text == NULL)
        abort();
    memcpy(text, spec, length);
    text[length] = '\0';
    _NSRaise(NSInvalidArgumentException,
             @"+[NSMethodSignature signatureWithObjCTypes:]: unsupported return type encoding "
             @"spec '%s'",
             text);
}

static void raise_top_array(const char *spec, size_t length)
{
    char *const text = malloc(length + 1);
    if (text == NULL)
        abort();
    memcpy(text, spec, length);
    text[length] = '\0';
    _NSRaise(NSInvalidArgumentException,
             @"+[NSMethodSignature signatureWithObjCTypes:]: array too small or too large in "
             @"spec '%s'",
             text);
}

/* The end of the array, union or struct that starts at `start`, for an error text. */
static const char *sig_spec_end(const char *start)
{
    char const open = *start;
    char const close = open == '[' ? ']' : open == '(' ? ')' : '}';
    int depth = 0;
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

/* A scalar's size, alignment, register kind and length in a register slot. */
static bool scalar_lookup(char code, struct sig_type *out)
{
    int regs = 1;
    enum sig_kind kind = SIG_GPR;

    switch (code) {
    case 'c':
    case 'C':
    case 'B':
        out->size = 1;
        out->align = 1;
        break;
    case 's':
    case 'S':
        out->size = 2;
        out->align = 2;
        break;
    case 'i':
    case 'I':
    case 'l':
    case 'L':
        out->size = 4;
        out->align = 4;
        break;
    case 'q':
    case 'Q':
        out->size = 8;
        out->align = 8;
        break;
    case 't':
    case 'T':
        out->size = 16;
        out->align = 16;
        regs = 2;
        break;
    case 'f':
        out->size = 4;
        out->align = 4;
        kind = SIG_FPR;
        break;
    case 'd':
        out->size = 8;
        out->align = 8;
        kind = SIG_FPR;
        break;
    case 'D':
        out->size = sizeof(long double);
        out->align = _Alignof(long double);
        kind = SIG_FPR;
        break;
    case '*':
    case '#':
    case ':':
        out->size = 8;
        out->align = 8;
        break;
    case 'v':
        out->size = 0;
        out->align = 1;
        kind = SIG_VOID;
        regs = 0;
        break;
    default:
        return false;
    }
    out->kind = kind;
    out->regs = regs;
    out->spill = out->size;
    return true;
}

static void parse_type(struct sig_parser *ps, struct sig_type *out, bool top_level);

/* The text after a pointer: it may be an unknown type (`^?`) or a union, which have no size. */
static void parse_pointee(struct sig_parser *ps)
{
    struct sig_type inner;

    if (*ps->p == '?') {
        ps->p++;
        return;
    }
    if (*ps->p == '(') {
        const char *const start = ps->p;
        int depth = 0;
        while (*ps->p != '\0') {
            if (*ps->p == '(')
                depth++;
            else if (*ps->p == ')') {
                depth--;
                ps->p++;
                if (depth == 0)
                    return;
                continue;
            }
            ps->p++;
        }
        raise_size_malformed(start, "union");
    }
    parse_type(ps, &inner, false);
    free(inner.text);
    free(inner.key);
    free(inner.class_name);
    for (size_t i = 0; i < inner.nfields; i++) {
        free(inner.fields[i]->text);
        free(inner.fields[i]->key);
        free(inner.fields[i]->class_name);
        free(inner.fields[i]);
    }
    free(inner.fields);
    free(inner.field_offsets);
}

static void parse_object(struct sig_parser *ps, struct sig_type *out, const char *start)
{
    bool quoted = false;

    ps->p++;
    if (*ps->p == '"') {
        const char *const open = ps->p;
        ps->p++;
        const char *const name = ps->p;
        while (*ps->p != '\0' && *ps->p != '"')
            ps->p++;
        if (*ps->p == '\0')
            raise_size_malformed(start, "extended class info");
        const size_t length = (size_t)(ps->p - name);
        out->class_name = malloc(length + 1);
        if (out->class_name == NULL)
            abort();
        memcpy(out->class_name, name, length);
        out->class_name[length] = '\0';
        (void)open;
        ps->p++;
        quoted = true;
    }
    else if (*ps->p == '?') {
        ps->p++;
        out->is_block = true;
        if (*ps->p == '<') {
            int depth = 0;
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
                raise_size_malformed(start, "extended block");
        }
    }
    out->size = 8;
    out->align = 8;
    out->kind = SIG_GPR;
    out->regs = 1;
    out->spill = 8;
    struct sig_buf key = {0};
    sig_buf_addn(&key, out->mods, out->nmods);
    if (quoted)
        sig_buf_addc(&key, '@');
    else
        sig_buf_addrange(&key, start + out->nmods, ps->p);
    out->key = key.text;
}

/* Layout of C fields: natural alignment, then the struct aligned to its own alignment. */
static void struct_align_field(size_t *size, size_t *align, size_t field_size, size_t field_align)
{
    if (field_align > 1)
        *size = (*size + field_align - 1) & ~(field_align - 1);
    if (field_align > *align)
        *align = field_align;
    *size += field_size;
}

/* A struct written without `=` holds its fields where its name would be. macOS keeps the text
   as `{}` but still lays the fields out, and gives 0 when one of them is not a type. */
static bool tolerant_struct_layout(const char *p, const char *end, size_t *out_size,
                                   size_t *out_align)
{
    size_t size = 0;
    size_t align = 1;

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
                int depth = 0;
                while (p < end) {
                    if (*p == '{')
                        depth++;
                    else if (*p == '}') {
                        depth--;
                        if (depth == 0) {
                            p++;
                            break;
                        }
                    }
                    p++;
                }
                if (depth != 0)
                    return false;
            }
            else {
                struct sig_type ignored;
                if (!scalar_lookup(*p, &ignored))
                    return false;
                p++;
            }
            struct_align_field(&size, &align, 8, 8);
            continue;
        }
        if (*p == '{') {
            const char *const open = p;
            int depth = 0;
            while (p < end) {
                if (*p == '{')
                    depth++;
                else if (*p == '}') {
                    depth--;
                    if (depth == 0) {
                        p++;
                        break;
                    }
                }
                p++;
            }
            if (depth != 0)
                return false;
            const char *inner = open + 1;
            const char *const close = p - 1;
            const char *eq = inner;
            while (eq < close && *eq != '=')
                eq++;
            const char *const fields = eq < close ? eq + 1 : inner;
            size_t child_size;
            size_t child_align;
            if (!tolerant_struct_layout(fields, close, &child_size, &child_align))
                return false;
            struct_align_field(&size, &align, child_size, child_align);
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
            struct_align_field(&size, &align, 8, 8);
            continue;
        }
        if (is_digit(*p)) {
            p++;
            continue;
        }
        struct sig_type scalar;
        memset(&scalar, 0, sizeof(scalar));
        if (!scalar_lookup(*p, &scalar))
            return false;
        p++;
        struct_align_field(&size, &align, scalar.size, scalar.align);
    }
    if (align > 1)
        size = (size + align - 1) & ~(align - 1);
    *out_size = size;
    *out_align = align;
    return true;
}

static void parse_struct(struct sig_parser *ps, struct sig_type *out, const char *start)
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
    struct sig_buf values = {0};

    ps->p++;
    name_start = ps->p;
    {
        int depth = 0;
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
            raise_size_malformed(start, "struct");
    }
    name_length = (size_t)(ps->p - name_start);
    if (*ps->p == '}') {
        size_t size = 0;
        size_t align = 1;
        (void)tolerant_struct_layout(name_start, ps->p, &size, &align);
        ps->p++;
        out->text = strdup("{}");
        out->key = strdup("{}");
        out->size = size;
        out->align = align;
        out->kind = SIG_STRUCT;
        out->incomplete = true;
        out->hfa = 0;
        if (size == 0) {
            out->regs = 0;
            out->spill = 0;
        }
        else if (size <= 16) {
            out->regs = (int)((size + 7) / 8);
            out->spill = size;
        }
        else {
            out->regs = 1;
            out->spill = 8;
        }
        return;
    }
    ps->p++;
    for (;;) {
        if (*ps->p == '\0')
            raise_size_malformed(start, "struct");
        if (*ps->p == '}')
            break;
        if (*ps->p == '"') {
            collapse = true;
            ps->p++;
            while (*ps->p != '\0' && *ps->p != '"')
                ps->p++;
            if (*ps->p == '\0')
                raise_size_malformed(start, "struct");
            ps->p++;
            if (*ps->p == '}' || *ps->p == '\0') {
                broken = true;
                break;
            }
        }
        if (*ps->p == 'b') {
            bitfield = true;
            ps->p++;
            if (!is_digit(*ps->p))
                raise_size_malformed(start, "struct");
            while (is_digit(*ps->p))
                ps->p++;
            continue;
        }
        struct sig_type *const field = calloc(1, sizeof(*field));
        if (field == NULL)
            abort();
        parse_type(ps, field, false);
        struct sig_type **const grown = realloc(fields, (nfields + 1) * sizeof(*fields));
        if (grown == NULL)
            abort();
        fields = grown;
        size_t *const grown_offsets = realloc(offsets, (nfields + 1) * sizeof(*offsets));
        if (grown_offsets == NULL)
            abort();
        offsets = grown_offsets;
        size_t offset = size;
        if (field->align > 1)
            offset = (offset + field->align - 1) & ~(field->align - 1);
        offsets[nfields] = offset;
        size = offset;
        struct_align_field(&size, &align, field->size, field->align);
        if (field->kind == SIG_STRUCT && field->incomplete)
            incomplete_field = true;
        if (field->overflow)
            collapse = true;
        if (collapse || incomplete_field || bitfield) {
            /* The fields are not copied. */
        }
        else {
            sig_buf_add(&values, field->text);
        }
        fields[nfields++] = field;
    }
    ps->p++;
    if (bitfield || broken)
        size = 0;
    else if (align > 1)
        size = (size + align - 1) & ~(align - 1);
    out->fields = fields;
    out->field_offsets = offsets;
    out->nfields = nfields;
    out->size = size;
    out->align = align;
    out->kind = SIG_STRUCT;
    out->code = '{';
    out->incomplete = false;
    (void)values;

    struct sig_buf text = {0};
    sig_buf_addc(&text, '{');
    sig_buf_addn(&text, name_start, name_length);
    if (!(collapse || bitfield || incomplete_field || broken)) {
        sig_buf_addc(&text, '=');
        for (size_t i = 0; i < nfields; i++)
            sig_buf_add(&text, fields[i]->text);
    }
    sig_buf_addc(&text, '}');
    out->text = text.text;
    out->key = strdup(out->text);
    if (out->key == NULL)
        abort();

    /* A homogeneous float aggregate: 1 to 4 float or double members, nested ones included. */
    if (!(bitfield || broken || collapse || incomplete_field)) {
        int hfa = 0;
        bool homogeneous = nfields > 0;
        char base = 0;
        for (size_t i = 0; i < nfields && homogeneous; i++) {
            const struct sig_type *const field = fields[i];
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
        }
        if (homogeneous && hfa >= 1 && hfa <= 4) {
            out->hfa = hfa;
            out->hfa_base = base;
        }
    }
    if (out->hfa > 0) {
        out->kind = SIG_FPR;
        out->regs = out->hfa;
        out->spill = out->size;
    }
    else if (out->size == 0) {
        out->kind = SIG_STRUCT;
        out->regs = 0;
        out->spill = 0;
    }
    else if (out->size <= 16) {
        out->kind = SIG_STRUCT;
        out->regs = (int)((out->size + 7) / 8);
        out->spill = out->size;
    }
    else {
        /* Larger structs go by reference in one integer register. */
        out->kind = SIG_STRUCT;
        out->regs = 1;
        out->spill = 8;
    }
}

static void parse_array(struct sig_parser *ps, struct sig_type *out, const char *start,
                        bool top_level)
{
    size_t count = 0;
    bool any = false;

    ps->p++;
    if (*ps->p == ']' || *ps->p == '\0')
        raise_size_malformed(start, "array");
    while (is_digit(*ps->p)) {
        const size_t digit = (size_t)(*ps->p - '0');
        any = true;
        if (count > (SIZE_MAX - digit) / 10) {
            _NSRaise(NSInvalidArgumentException,
                     @"NSGetSizeAndAlignment(): malformed array spec at '%s' in '%s' -- size "
                     @"is too large",
                     start, start);
        }
        count = count * 10 + digit;
        ps->p++;
    }
    (void)any;
    if (!top_level && (count < 1 || count > 65536))
        out->overflow = true;
    if (top_level && (count < 1 || count > 65536)) {
        const char *const end = sig_spec_end(start);
        raise_top_array(start, (size_t)(end - start));
    }
    if (*ps->p == ']' || *ps->p == '\0')
        raise_size_malformed(start, "array");
    struct sig_type element;
    memset(&element, 0, sizeof(element));
    parse_type(ps, &element, false);
    if (*ps->p != ']')
        raise_size_malformed(start, "array");
    ps->p++;
    out->size = count >= 1 && element.size <= SIZE_MAX / count ? count * element.size : 0;
    out->align = element.align;
    out->kind = SIG_ARRAY;
    out->regs = 0;
    out->spill = 0;
    free(element.text);
    free(element.key);
    free(element.class_name);
    for (size_t i = 0; i < element.nfields; i++) {
        free(element.fields[i]->text);
        free(element.fields[i]->key);
        free(element.fields[i]->class_name);
        free(element.fields[i]);
    }
    free(element.fields);
    free(element.field_offsets);
}

static void parse_type(struct sig_parser *ps, struct sig_type *out, bool top_level)
{
    const char *const start = ps->p;
    char character;

    memset(out, 0, sizeof(*out));
    out->align = 1;
    while (is_qualifier(*ps->p)) {
        if (out->nmods < sizeof(out->mods))
            out->mods[out->nmods++] = *ps->p;
        ps->p++;
    }
    character = *ps->p;
    out->code = character;
    if (character == '\0')
        raise_top_unsupported(start, *start);
    if (character == '^') {
        const char *const caret = ps->p;
        ps->p++;
        if (*ps->p == '\0')
            raise_top_unsupported(caret, '^');
        parse_pointee(ps);
        out->text = strndup(start, (size_t)(ps->p - start));
        out->key = strdup(out->text);
        if (out->text == NULL || out->key == NULL)
            abort();
        out->size = 8;
        out->align = 8;
        out->kind = SIG_GPR;
        out->regs = 1;
        out->spill = 8;
        return;
    }
    if (character == '@') {
        parse_object(ps, out, start);
        out->text = strndup(start, (size_t)(ps->p - start));
        if (out->text == NULL)
            abort();
        return;
    }
    if (character == '{') {
        parse_struct(ps, out, start);
        return;
    }
    if (character == '[') {
        parse_array(ps, out, start, top_level);
        out->text = strndup(start, (size_t)(ps->p - start));
        out->key = strdup(out->text);
        if (out->text == NULL || out->key == NULL)
            abort();
        return;
    }
    if (character == '(') {
        const char *scan = ps->p + 1;
        int depth = 1;
        while (*scan != '\0' && depth > 0) {
            if (*scan == '(')
                depth++;
            else if (*scan == ')')
                depth--;
            scan++;
        }
        if (depth != 0)
            raise_size_malformed(ps->p, "union");
        raise_top_unsupported(ps->p, '(');
    }
    ps->p++;
    if (!scalar_lookup(character, out)) {
        ps->p--;
        raise_size_unsupported(ps->p, character);
    }
    out->code = character;
    out->text = strndup(start, (size_t)(ps->p - start));
    out->key = strdup(out->text);
    if (out->text == NULL || out->key == NULL)
        abort();
}

static void free_type(struct sig_type *type)
{
    free(type->text);
    free(type->key);
    free(type->class_name);
    for (size_t i = 0; i < type->nfields; i++) {
        free_type(type->fields[i]);
        free(type->fields[i]);
    }
    free(type->fields);
    free(type->field_offsets);
    memset(type, 0, sizeof(*type));
}

static void free_data(struct sig_data *data)
{
    free_type(&data->ret);
    for (size_t i = 0; i < data->count; i++)
        free_type(&data->args[i]);
    free(data->args);
    free(data);
}

/* After some qualifiers: the return value or an argument, with the checks macOS makes before
   it asks for the size. */
static void parse_top_type(struct sig_parser *ps, struct sig_type *out, bool is_return)
{
    const char *q = ps->p;
    while (is_qualifier(*q))
        q++;
    if (*q == '\0')
        raise_top_unsupported(ps->p, *ps->p);
    if (is_return && *q == '[') {
        const char *const end = sig_spec_end(q);
        raise_top_return(ps->p, (size_t)(end - ps->p));
    }
    if (*q == '"')
        raise_top_unsupported(q, '"');
    if (is_digit(*q))
        raise_top_unsupported(q, *q);
    parse_type(ps, out, true);
}

static size_t align_up(size_t value, size_t alignment)
{
    if (alignment < 1)
        alignment = 1;
    return (value + alignment - 1) & ~(alignment - 1);
}

static struct sig_place place_argument(const struct sig_type *type, int *gpr, int *fpr,
                                       size_t *stack)
{
    struct sig_place place = {0, 0, 0, false};

    if (type->kind == SIG_VOID || type->kind == SIG_ARRAY)
        return place;
    if (type->kind == SIG_FPR) {
        if (*fpr + type->regs <= 8) {
            place.offset = 80 + *fpr * 16;
            place.size = type->regs * 16;
            place.adjust = (type->regs == 1 && type->hfa == 0) ? (long)type->size - place.size : 0;
            *fpr += type->regs;
        }
        else {
            *stack = align_up(*stack, type->align > 8 ? 8 : type->align);
            place.on_stack = true;
            place.offset = 64 + (long)*stack;
            place.size = (long)type->size;
            *stack += type->size;
        }
        return place;
    }
    /* Integer class: scalars, pointers and non-homogeneous structs. */
    if (*gpr + type->regs <= 8) {
        place.offset = *gpr * 8;
        if (type->kind == SIG_STRUCT) {
            place.size = type->regs * 8;
            if (type->size > 16)
                place.size = 8;
        }
        else {
            place.size = type->regs * 8;
            place.adjust = (long)type->size - place.size;
        }
        *gpr += type->regs;
    }
    else {
        size_t alignment = type->align > 8 ? 8 : type->align;
        *stack = align_up(*stack, alignment);
        place.on_stack = true;
        place.offset = 64 + (long)*stack;
        place.size = (long)(type->kind == SIG_STRUCT ? type->spill : type->size);
        *stack += (size_t)place.size;
    }
    return place;
}

static struct sig_place place_return(const struct sig_type *type)
{
    struct sig_place place = {0, 0, 0, false};
    static int zero = 0;
    static size_t zero_stack = 0;
    int gpr = zero;
    int fpr = zero;
    size_t stack = zero_stack;

    if (type->kind == SIG_VOID || type->kind == SIG_ARRAY)
        return place;
    place = place_argument(type, &gpr, &fpr, &stack);
    if (place.on_stack) {
        place.on_stack = false;
        place.offset = 0;
    }
    return place;
}

static bool types_equal(const struct sig_type *a, const struct sig_type *b)
{
    return strcmp(a->key, b->key) == 0;
}

@interface NSMethodSignature () {
    struct sig_data *_data;
}
- (instancetype)_initWithData:(struct sig_data *)data;
@end

@implementation NSMethodSignature

- (instancetype)init
{
    [self release];
    return nil;
}

- (instancetype)_initWithData:(struct sig_data *)data
{
    self = [super init];
    _data = data;
    return self;
}

- (void)dealloc
{
    if (_data != NULL)
        free_data(_data);
    [super dealloc];
}

+ (NSMethodSignature *)signatureWithObjCTypes:(const char *)types
{
    static NSMutableDictionary *cache;
    NSString *key;

    if (types == NULL || types[0] == '\0')
        return nil;
    key = [NSString stringWithUTF8String:types];
    @synchronized([NSMethodSignature class]) {
        if (cache == nil)
            cache = [[NSMutableDictionary alloc] init];
        NSMethodSignature *const found = key != nil ? [cache objectForKey:key] : nil;
        if (found != nil)
            return found;
    }

    struct sig_parser ps = {types, types};
    struct sig_data *const data = calloc(1, sizeof(*data));
    if (data == NULL)
        abort();
    parse_top_type(&ps, &data->ret, true);
    data->oneway = data->ret.code == 'v' && data->ret.nmods > 0 &&
                   strchr(data->ret.mods, 'V') != NULL;
    while (*ps.p != '\0') {
        while (is_digit(*ps.p) || (*ps.p == '+' && is_digit(ps.p[1]))) {
            if (*ps.p == '+')
                ps.p++;
            while (is_digit(*ps.p))
                ps.p++;
        }
        if (*ps.p == '\0')
            break;
        {
            /* A qualifier with no type after it ends the list; macOS drops it. */
            const char *q = ps.p;
            while (is_qualifier(*q))
                q++;
            if (*q == '\0')
                break;
        }
        struct sig_type *const grown = realloc(data->args, (data->count + 1) * sizeof(*grown));
        if (grown == NULL)
            abort();
        data->args = grown;
        memset(&data->args[data->count], 0, sizeof(struct sig_type));
        parse_top_type(&ps, &data->args[data->count], false);
        data->count++;
    }

    int gpr = 0;
    int fpr = 0;
    size_t stack = 0;
    data->ret_place = place_return(&data->ret);
    for (size_t i = 0; i < data->count; i++) {
        /* frameLength is computed in a pass below; placement only orders the register use. */
        (void)place_argument(&data->args[i], &gpr, &fpr, &stack);
    }
    data->frame = data->count == 0 ? 0 : 224 + align_up(stack, 8);

    NSMethodSignature *const signature = [[NSMethodSignature alloc] _initWithData:data];
    if (key != nil) {
        @synchronized([NSMethodSignature class]) {
            if (cache == nil)
                cache = [[NSMutableDictionary alloc] init];
            [cache setObject:signature forKey:key];
        }
    }
    return [signature autorelease];
}

- (NSUInteger)numberOfArguments
{
    return _data->count;
}

- (const char *)getArgumentTypeAtIndex:(NSUInteger)idx
{
    if (idx >= _data->count) {
        _NSRaise(NSInvalidArgumentException,
                 @"-[NSMethodSignature getArgumentTypeAtIndex:]: index (%lu) out of bounds "
                 @"[0, %ld]",
                 (unsigned long)idx, (long)_data->count - 1);
    }
    return _data->args[idx].text;
}

- (NSUInteger)frameLength
{
    return _data->frame;
}

- (BOOL)isOneway
{
    return _data->oneway ? YES : NO;
}

- (const char *)methodReturnType
{
    return _data->ret.text;
}

- (NSUInteger)methodReturnLength
{
    return _data->ret.size;
}

- (BOOL)isEqual:(id)object
{
    if (self == object)
        return YES;
    if (object == nil || ![object isKindOfClass:[NSMethodSignature class]])
        return NO;
    const NSMethodSignature *const other = object;
    if (!types_equal(&_data->ret, &other->_data->ret) ||
        _data->count != other->_data->count)
        return NO;
    for (size_t i = 0; i < _data->count; i++) {
        if (!types_equal(&_data->args[i], &other->_data->args[i]))
            return NO;
    }
    return YES;
}

- (NSUInteger)hash
{
    uint64_t hash = 1469598103934665603ULL;
    const char *parts[1 + 1];

    parts[0] = _data->ret.text;
    for (size_t i = 0; i <= _data->count; i++) {
        const char *text = i == 0 ? parts[0] : _data->args[i - 1].text;
        for (const char *p = text; *p != '\0'; p++) {
            hash ^= (unsigned char)*p;
            hash *= 1099511628211ULL;
        }
        hash ^= 0xff;
        hash *= 1099511628211ULL;
    }
    return (NSUInteger)hash;
}

- (NSString *)description
{
    return [NSString stringWithFormat:@"<NSMethodSignature: %p>", (void *)self];
}

/* Whether a placement belongs to a value in a register slot (frame size larger than the bytes
   the value uses), for scalars. */
- (void)_appendType:(const struct sig_type *)type
              place:(struct sig_place)place
        memoryOffset:(size_t)memoryOffset
              frame:(long)frameOffset
             indent:(size_t)indent
              to:(NSMutableString *)text
{
    NSString *const pad = [@"" stringByPaddingToLength:indent withString:@" " startingAtIndex:0];

    [text appendFormat:@"%@type encoding (%c) '%s'\n", pad, type->code, type->text];
    {
        NSMutableArray *const flags = [NSMutableArray array];
        const char code = type->code;
        if (code == '@') {
            [flags addObject:@"isObject"];
            if (type->is_block)
                [flags addObject:@"isBlock"];
        }
        else if (code == 'c' || code == 's' || code == 'i' || code == 'l' || code == 'q' ||
                 code == 't') {
            [flags addObject:@"isSigned"];
        }
        else if (code == 'C' || code == 'S' || code == 'I' || code == 'L' || code == 'Q' ||
                 code == 'T' || code == 'B') {
            [flags addObject:@"isUnsigned"];
        }
        else if (code == 'f' || code == 'd' || code == 'D') {
            [flags addObject:@"isFloat"];
        }
        else if (code == '*') {
            [flags addObject:@"isCString"];
        }
        else if (code == '{') {
            [flags addObject:@"isStruct"];
        }
        [text appendFormat:@"%@flags {%@}\n", pad, [flags componentsJoinedByString:@", "]];
    }
    {
        NSMutableArray *const modifiers = [NSMutableArray array];
        for (size_t i = 0; i < type->nmods; i++) {
            switch (type->mods[i]) {
            case 'r':
                [modifiers addObject:@"const"];
                break;
            case 'n':
                [modifiers addObject:@"in"];
                break;
            case 'N':
                [modifiers addObject:@"inout"];
                break;
            case 'o':
                [modifiers addObject:@"out"];
                break;
            case 'O':
                [modifiers addObject:@"bycopy"];
                break;
            case 'R':
                [modifiers addObject:@"byref"];
                break;
            case 'V':
                [modifiers addObject:@"oneway"];
                break;
            default:
                break;
            }
        }
        [text appendFormat:@"%@modifiers {%@}\n", pad,
                           [modifiers componentsJoinedByString:@", "]];
    }
    [text appendFormat:@"%@frame {offset = %ld, offset adjust = 0, size = %ld, size adjust = %ld}\n",
                       pad, place.offset, place.size, place.adjust];
    [text appendFormat:@"%@memory {offset = %zu, size = %zu}\n", pad, memoryOffset,
                       type->size];
    if (type->class_name != NULL)
        [text appendFormat:@"%@    class '%s'\n", pad, type->class_name];

    if (type->code == '{' && type->nfields > 0) {
        for (size_t i = 0; i < type->nfields; i++) {
            const struct sig_type *const field = type->fields[i];
            struct sig_place child;
            if (type->hfa > 0) {
                child.offset = place.offset + (long)(i * 16);
                child.size = 16;
                child.adjust =
                    (field->hfa == 0 && field->kind == SIG_FPR) ? (long)field->size - 16 : 0;
                if (field->hfa > 0) {
                    child.size = field->regs * 16;
                    child.adjust = 0;
                }
            }
            else {
                child.offset = place.offset + (long)type->field_offsets[i];
                child.size = (long)field->size;
                child.adjust = field->kind == SIG_STRUCT ? 0 : 0;
            }
            child.on_stack = false;
            [self _appendType:field
                        place:child
                  memoryOffset:memoryOffset + type->field_offsets[i]
                          frame:frameOffset
                        indent:indent + 4
                            to:text];
        }
    }
}

- (NSString *)debugDescription
{
    NSMutableString *const text = [NSMutableString string];

    [text appendFormat:@"<NSMethodSignature: %p>\n", (void *)self];
    [text appendFormat:@"    number of arguments = %lu\n", (unsigned long)_data->count];
    [text appendFormat:@"    frame size = %lu\n", (unsigned long)_data->frame];
    const bool special = _data->ret.kind == SIG_STRUCT && _data->ret.size > 16;
    [text appendFormat:@"    is special struct return? %@\n", special ? @"YES" : @"NO"];

    [text appendString:@"    return value: -------- -------- -------- --------\n"];
    [self _appendType:&_data->ret
                place:_data->ret_place
          memoryOffset:0
                frame:0
               indent:8
                   to:text];
    int gpr = 0;
    int fpr = 0;
    size_t stack = 0;
    for (size_t i = 0; i < _data->count; i++) {
        struct sig_place const place = place_argument(&_data->args[i], &gpr, &fpr, &stack);
        [text appendFormat:@"    argument %lu: -------- -------- -------- --------\n",
                           (unsigned long)i];
        [self _appendType:&_data->args[i]
                    place:place
              memoryOffset:0
                    frame:0
                   indent:8
                       to:text];
    }
    return text;
}

@end
