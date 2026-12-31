/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include "NSMethodSignaturePrivate.h"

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
    bool has_bitfield;
    struct sig_type *element;
    size_t count;
};

struct sig_data {
    struct sig_type ret;
    struct sig_type *args;
    size_t count;
    size_t frame;
    bool oneway;
    struct ns_sig_arg ret_info;
    struct ns_sig_arg *arg_infos;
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
static void parse_pointee(struct sig_parser *ps, struct sig_type *out)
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
    out->fields = calloc(1, sizeof(*out->fields));
    out->field_offsets = calloc(1, sizeof(*out->field_offsets));
    out->fields[0] = malloc(sizeof(struct sig_type));
    if (out->fields == NULL || out->field_offsets == NULL || out->fields[0] == NULL)
        abort();
    *out->fields[0] = inner;
    out->field_offsets[0] = 0;
    out->nfields = 1;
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

/* A struct or array text as macOS keeps it: the qualifiers in front of the type stay part
   of its encoding. */
static char *sig_text_with_mods(const struct sig_type *type, const char *text)
{
    const size_t length = strlen(text);
    char *const full = malloc(type->nmods + length + 1);

    if (full == NULL)
        abort();
    memcpy(full, type->mods, type->nmods);
    memcpy(full + type->nmods, text, length + 1);
    return full;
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
        out->text = sig_text_with_mods(out, "{}");
        out->key = strdup(out->text);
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
        if (field->has_bitfield)
            bitfield = true;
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
    out->has_bitfield = bitfield || broken;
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
    out->text = sig_text_with_mods(out, text.text);
    free(text.text);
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
    out->element = malloc(sizeof(element));
    if (out->element == NULL)
        abort();
    *out->element = element;
    out->count = count;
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
        parse_pointee(ps, out);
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
        /* Apple reports the offset digits that precede the union, as part of the spec. */
        const char *at = ps->p;
        while (at > ps->whole && at[-1] >= '0' && at[-1] <= '9')
            at--;
        raise_top_unsupported(at, '(');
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
    if (type->element != NULL) {
        free_type(type->element);
        free(type->element);
    }
    memset(type, 0, sizeof(*type));
}

static void free_data(struct sig_data *data)
{
    free_type(&data->ret);
    for (size_t i = 0; i < data->count; i++)
        free_type(&data->args[i]);
    free(data->args);
    free(data->arg_infos);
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

/* The frame macOS lays out: x0-x7 at 0..56, the struct return pointer x8 at 64, q0-q7 at
   80..192, and stack arguments from the first 16-byte boundary after that, 224. */
#define SIG_STACK_BASE 224

static struct ns_sig_place zero_place(void)
{
    struct ns_sig_place place;

    memset(&place, 0, sizeof(place));
    place.slot = NS_SIG_SLOT_NONE;
    return place;
}

/* The stack alignment of a value of this type, capped at 16 bytes. */
static size_t stack_alignment(const struct sig_type *type)
{
    if (type->align > 16)
        return 16;
    return type->align < 1 ? 1 : type->align;
}

static struct ns_sig_place place_stack(const struct sig_type *type, size_t *stack)
{
    struct ns_sig_place place = zero_place();

    *stack = align_up(*stack, stack_alignment(type));
    place.slot = NS_SIG_SLOT_STACK;
    place.offset = SIG_STACK_BASE + (long)*stack;
    place.size = (long)type->size;
    *stack += type->size;
    return place;
}

/* An aggregate that does not fit in registers is passed as a pointer to a copy. */
static bool type_is_byref(const struct sig_type *type)
{
    return type->kind == SIG_STRUCT && type->size > 16;
}

/* An aggregate of one kind of floating value: float or double members, up to four of them. */
static bool type_is_hfa(const struct sig_type *type)
{
    return type->kind == SIG_FPR && type->code == '{' && type->hfa > 0;
}

static struct ns_sig_place place_argument(const struct sig_type *type, int *gpr, int *fpr,
                                          size_t *stack, bool *indirect)
{
    struct ns_sig_place place = zero_place();

    *indirect = false;
    if (type->kind == SIG_VOID || type->kind == SIG_ARRAY)
        return place;
    if (type->kind == SIG_STRUCT && type->size == 0) {
        /* An empty, bitfield-only or incomplete struct takes a zero-size floating slot. */
        place.slot = NS_SIG_SLOT_FPR;
        place.offset = 80 + (long)*fpr * 16;
        return place;
    }
    if (type_is_byref(type)) {
        *indirect = true;
        if (*gpr + 1 <= 8) {
            place.slot = NS_SIG_SLOT_GPR;
            place.offset = *gpr * 8;
            place.size = 8;
            *gpr += 1;
        }
        else {
            *stack = align_up(*stack, stack_alignment(type));
            place.slot = NS_SIG_SLOT_STACK;
            place.offset = SIG_STACK_BASE + (long)*stack;
            place.size = 8;
            *stack += 8;
            *gpr = 8;
        }
        place.indirect = true;
        return place;
    }
    if (type->kind == SIG_FPR) {
        /* Floating scalars and homogeneous float aggregates, unless the eight vector
           registers cannot hold them all; then the value goes on the stack in memory order
           and the vector bank closes for later arguments (AAPCS64). */
        if (*fpr + type->regs <= 8) {
            place.slot = NS_SIG_SLOT_FPR;
            place.offset = 80 + (long)*fpr * 16;
            place.size = (long)type->regs * 16;
            place.adjust = type->hfa == 0 ? (long)type->size - place.size : 0;
            *fpr += type->regs;
        }
        else {
            place = place_stack(type, stack);
            *fpr = 8;
        }
        return place;
    }
    /* Integer class: scalars, pointers and non-homogeneous structs. Once one of these goes
       to the stack the integer register bank closes; the vector bank stays open. */
    if (type->regs > 0 && *gpr + type->regs <= 8) {
        place.slot = NS_SIG_SLOT_GPR;
        place.offset = (long)*gpr * 8;
        place.size = (long)type->regs * 8;
        place.adjust = (long)type->size - place.size;
        *gpr += type->regs;
    }
    else {
        place = place_stack(type, stack);
        *gpr = 8;
    }
    return place;
}

static struct ns_sig_place place_return(const struct sig_type *type, bool *indirect)
{
    struct ns_sig_place place = zero_place();

    *indirect = false;
    if (type->kind == SIG_VOID || type->kind == SIG_ARRAY)
        return place;
    if (type->kind == SIG_STRUCT && type->size == 0) {
        place.slot = NS_SIG_SLOT_FPR;
        place.offset = 80;
        return place;
    }
    if (type_is_byref(type)) {
        /* Written through the caller's buffer in x8. */
        *indirect = true;
        place.indirect = true;
        return place;
    }
    if (type->kind == SIG_FPR) {
        place.slot = NS_SIG_SLOT_FPR;
        place.offset = 80;
        if (type->hfa > 0) {
            place.size = (long)type->hfa * 16;
        }
        else {
            place.size = (long)type->regs * 16;
            place.adjust = (long)type->size - place.size;
        }
        return place;
    }
    place.slot = NS_SIG_SLOT_GPR;
    place.offset = 0;
    if (type->kind == SIG_STRUCT) {
        place.size = (long)type->size;
    }
    else {
        place.size = 8;
        place.adjust = (long)type->size - 8;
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
- (const struct ns_sig_arg *)_returnInfo;
- (const struct ns_sig_arg *)_argumentInfoAtIndex:(unsigned long)index;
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
    data->oneway =
        data->ret.code == 'v' && data->ret.nmods > 0 && strchr(data->ret.mods, 'V') != NULL;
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
    bool indirect = false;

    memset(&data->ret_info, 0, sizeof(data->ret_info));
    data->ret_info.place = place_return(&data->ret, &indirect);
    data->ret_info.size = data->ret.size;
    data->ret_info.code = data->ret.code;
    data->ret_info.object = data->ret.code == '@';
    data->ret_info.block = data->ret.code == '@' && data->ret.is_block;
    data->ret_info.cstring = data->ret.code == '*';
    data->ret_info.hfa = type_is_hfa(&data->ret);
    if (data->ret_info.hfa) {
        data->ret_info.units = (unsigned short)data->ret.hfa;
        data->ret_info.unit_size = data->ret.hfa_base == 'f' ? 4 : 8;
    }
    data->ret_info.unknown = data->ret.code == '{' && data->ret.size == 0;
    if (data->count > 0) {
        data->arg_infos = calloc(data->count, sizeof(*data->arg_infos));
        if (data->arg_infos == NULL)
            abort();
    }
    for (size_t i = 0; i < data->count; i++) {
        struct sig_type *const arg = &data->args[i];
        struct ns_sig_arg *const info = &data->arg_infos[i];

        info->place = place_argument(arg, &gpr, &fpr, &stack, &indirect);
        info->size = arg->size;
        info->code = arg->code;
        info->object = arg->code == '@';
        info->block = arg->code == '@' && arg->is_block;
        info->cstring = arg->code == '*';
        /* An aggregate on the stack is ordinary memory, not vector slots. */
        info->hfa = type_is_hfa(arg) && info->place.slot == NS_SIG_SLOT_FPR;
        if (info->hfa) {
            info->units = (unsigned short)arg->hfa;
            info->unit_size = arg->hfa_base == 'f' ? 4 : 8;
        }
        info->unknown = arg->code == '{' && arg->size == 0;
    }
    data->frame = data->count == 0 ? 0 : SIG_STACK_BASE + align_up(stack, 8);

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
    if (!types_equal(&_data->ret, &other->_data->ret) || _data->count != other->_data->count)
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

- (const struct ns_sig_arg *)_returnInfo
{
    return &_data->ret_info;
}

- (const struct ns_sig_arg *)_argumentInfoAtIndex:(unsigned long)index
{
    return &_data->arg_infos[index];
}

/* How a type is placed for the debug description, as macOS prints it. */
enum sig_print_mode {
    SIG_PRINT_PLACE,   /* in a register or on the stack */
    SIG_PRINT_HFA,     /* member slots of a homogeneous float aggregate in vector registers */
    SIG_PRINT_MEMORY,  /* inside an indirect struct: frame is the memory offset and size */
    SIG_PRINT_POINTER, /* below an explicit pointer: zero frames, memory offsets only */
    SIG_PRINT_INDIRECT /* the struct behind a byref argument or return value */
};

struct sig_print_pos {
    struct ns_sig_place place;
    size_t memory;
};

static NSString *sig_pad(size_t indent)
{
    return [@"" stringByPaddingToLength:indent withString:@" " startingAtIndex:0];
}

static void append_flags(NSMutableString *text, NSString *pad, const struct sig_type *type,
                         bool pointer_flag)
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
    else if (code == '[') {
        [flags addObject:@"isArray"];
    }
    if (pointer_flag)
        [flags addObject:@"isPointer"];
    [text appendFormat:@"%@flags {%@}\n", pad, [flags componentsJoinedByString:@", "]];
}

static void append_modifiers(NSMutableString *text, NSString *pad, const struct sig_type *type)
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
    [text appendFormat:@"%@modifiers {%@}\n", pad, [modifiers componentsJoinedByString:@", "]];
}

static void append_type(NSMutableString *text, const struct sig_type *type,
                        enum sig_print_mode mode, struct sig_print_pos pos, size_t indent,
                        bool pointer_flag)
{
    NSString *const pad = sig_pad(indent);
    long offset = 0;
    long size = 0;
    long adjust = 0;

    switch (mode) {
    case SIG_PRINT_PLACE:
    case SIG_PRINT_HFA:
        offset = pos.place.offset;
        size = pos.place.size;
        adjust = pos.place.adjust;
        break;
    case SIG_PRINT_MEMORY:
        offset = (long)pos.memory;
        size = (long)type->size;
        break;
    case SIG_PRINT_POINTER:
    case SIG_PRINT_INDIRECT:
    default:
        break;
    }

    /* macOS leaves the pointer flag off a pointer to void; every other pointer carries it. */
    const bool is_pointer =
        pointer_flag ||
        (type->code == '^' && !(type->nfields > 0 && type->fields[0]->kind == SIG_VOID));

    [text appendFormat:@"%@type encoding (%c) '%s'\n", pad, type->code, type->text];
    append_flags(text, pad, type, is_pointer);
    append_modifiers(text, pad, type);
    [text
        appendFormat:@"%@frame {offset = %ld, offset adjust = 0, size = %ld, size adjust = %ld}\n",
                     pad, offset, size, adjust];
    [text appendFormat:@"%@memory {offset = %zu, size = %zu}\n", pad, pos.memory, type->size];
    if (type->class_name != NULL)
        [text appendFormat:@"%@    class '%s'\n", pad, type->class_name];

    if (type->code == '^') {
        if (type->nfields > 0 && type->fields[0]->kind != SIG_VOID) {
            struct sig_print_pos const child = {{0, 0, 0, 0, false}, 0};
            append_type(text, type->fields[0], SIG_PRINT_POINTER, child, indent + 4,
                        type->fields[0]->code == '[');
        }
        return;
    }
    if (type->code == '[') {
        for (size_t i = 0; i < type->count; i++) {
            struct sig_print_pos child = pos;
            const size_t step = i * type->element->size;
            child.memory = pos.memory + step;
            if (mode == SIG_PRINT_PLACE) {
                child.place.offset = pos.place.offset + (long)step;
                child.place.size = (long)type->element->size;
                child.place.adjust = 0;
                append_type(text, type->element, SIG_PRINT_PLACE, child, indent + 4, false);
            }
            else if (mode == SIG_PRINT_MEMORY) {
                append_type(text, type->element, SIG_PRINT_MEMORY, child, indent + 4, false);
            }
            else {
                append_type(text, type->element, SIG_PRINT_POINTER, child, indent + 4, false);
            }
        }
        return;
    }
    /* A struct of size zero has unknown contents (empty, or only bitfields); macOS prints no
       children for it. */
    if (type->code != '{' || type->nfields == 0 || type->size == 0)
        return;

    if (mode == SIG_PRINT_HFA) {
        size_t unit = 0;
        for (size_t i = 0; i < type->nfields; i++) {
            const struct sig_type *const field = type->fields[i];
            struct sig_print_pos child = pos;
            size_t units = 1;

            child.memory = pos.memory + type->field_offsets[i];
            child.place.offset = pos.place.offset + (long)(unit * 16);
            child.place.adjust = 0;
            if (field->code == '{') {
                units = field->hfa > 0 ? (size_t)field->hfa : 0;
                child.place.size = (long)units * 16;
                append_type(text, field, SIG_PRINT_HFA, child, indent + 4, false);
            }
            else {
                child.place.size = 16;
                child.place.adjust = (long)field->size - 16;
                append_type(text, field, SIG_PRINT_PLACE, child, indent + 4, false);
            }
            unit += units;
        }
        return;
    }
    for (size_t i = 0; i < type->nfields; i++) {
        const struct sig_type *const field = type->fields[i];
        struct sig_print_pos child = pos;
        const size_t step = type->field_offsets[i];

        child.memory = pos.memory + step;
        if (mode == SIG_PRINT_MEMORY) {
            append_type(text, field, SIG_PRINT_MEMORY, child, indent + 4, false);
        }
        else if (mode == SIG_PRINT_POINTER) {
            append_type(text, field, SIG_PRINT_POINTER, child, indent + 4, false);
        }
        else {
            child.place.offset = pos.place.offset + (long)step;
            child.place.size = (long)field->size;
            child.place.adjust = 0;
            append_type(text, field, SIG_PRINT_PLACE, child, indent + 4, false);
        }
    }
}

/* Prints the return value or one argument at `indent`. A struct passed or returned by
   reference prints as an `out` pointer to the struct. */
static void append_value(NSMutableString *text, const struct sig_type *type,
                         const struct ns_sig_arg *info, size_t indent)
{
    struct sig_print_pos pos;

    memset(&pos, 0, sizeof(pos));
    pos.place = info->place;
    if (info->place.indirect && info->place.slot != NS_SIG_SLOT_NONE) {
        NSString *const pad = sig_pad(indent);
        const struct sig_print_pos child = {{0, 0, 0, 0, false}, 0};

        [text appendFormat:@"%@type encoding (^) '^%s'\n", pad, type->text];
        [text appendFormat:@"%@flags {isPointer}\n", pad];
        [text appendFormat:@"%@modifiers {out}\n", pad];
        [text
            appendFormat:@"%@frame {offset = %ld, offset adjust = 0, size = 8, size adjust = 0}\n",
                         pad, info->place.offset];
        [text appendFormat:@"%@memory {offset = 0, size = 8}\n", pad];
        append_type(text, type, SIG_PRINT_INDIRECT, child, indent + 4, false);
        return;
    }
    if (info->place.indirect) {
        append_type(text, type, SIG_PRINT_INDIRECT, pos, indent, false);
        return;
    }
    append_type(text, type, info->hfa ? SIG_PRINT_HFA : SIG_PRINT_PLACE, pos, indent, false);
}

- (NSString *)debugDescription
{
    NSMutableString *const text = [NSMutableString string];

    [text appendFormat:@"<NSMethodSignature: %p>\n", (void *)self];
    [text appendFormat:@"    number of arguments = %lu\n", (unsigned long)_data->count];
    [text appendFormat:@"    frame size = %lu\n", (unsigned long)_data->frame];
    [text appendString:@"    is special struct return? NO\n"];

    [text appendString:@"    return value: -------- -------- -------- --------\n"];
    append_value(text, &_data->ret, &_data->ret_info, 8);
    for (size_t i = 0; i < _data->count; i++) {
        [text appendFormat:@"    argument %lu: -------- -------- -------- --------\n",
                           (unsigned long)i];
        append_value(text, &_data->args[i], &_data->arg_infos[i], 8);
    }
    return text;
}

@end

const struct ns_sig_arg *_NSMethodSignatureReturnInfo(NSMethodSignature *signature)
{
    return [signature _returnInfo];
}

const struct ns_sig_arg *_NSMethodSignatureArgumentInfo(NSMethodSignature *signature,
                                                        unsigned long index)
{
    return [signature _argumentInfoAtIndex:index];
}
