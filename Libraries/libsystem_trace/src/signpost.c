/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * Signposts (Docs/spec/os-signpost.md, ADR-557). A signpost is written as one
 * line of text to the place the log handle's messages go. Its arguments arrive
 * encoded by the compiler, so they are decoded here against the format; the
 * layout is in the spec. Every read of the buffer is checked against its size.
 */

#include <os/log.h>
#include <os/signpost.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "trace.h"

/* One line, NUL included. libplatform's transport refuses a longer message than
 * its own buffer, so a long signpost is cut, not lost. */
#define SIGNPOST_LINE_MAX 1024

/* The high half of an encoded argument's first byte. */
enum {
    ITEM_SCALAR = 0,
    ITEM_COUNT = 1,
    ITEM_STRING = 2,
    ITEM_DATA = 3,
    ITEM_OBJECT = 4,
    ITEM_WIDE_STRING = 5,
    ITEM_ERRNO = 6,
    ITEM_MASK = 7,
};
#define ITEM_PRIVATE 0x1

struct line {
    char text[SIGNPOST_LINE_MAX];
    size_t length;
};

struct items {
    const uint8_t *next;
    const uint8_t *end;
};

struct item {
    uint8_t kind;
    uint8_t flags;
    uint8_t size;
    const uint8_t *data;
};

/* One conversion of the format. A width or precision below zero is absent. */
struct conversion {
    char flags[8];
    char length[3];
    char type;
    int width;
    int precision;
    bool width_argument;
    bool precision_argument;
};

static void line_grow(struct line *line, int added)
{
    size_t room = sizeof(line->text) - line->length;

    if (added > 0) {
        line->length += (size_t)added < room ? (size_t)added : room - 1;
    }
}

#define line_print(line, ...)                                                                      \
    line_grow((line), snprintf((line)->text + (line)->length,                                      \
                               sizeof((line)->text) - (line)->length, __VA_ARGS__))

static void line_add(struct line *line, const char *text, size_t length)
{
    size_t room = sizeof(line->text) - line->length - 1;

    if (length > room) {
        length = room;
    }
    memcpy(line->text + line->length, text, length);
    line->length += length;
    line->text[line->length] = '\0';
}

static bool item_next(struct items *items, struct item *item)
{
    if (items->end - items->next < 2) {
        return false;
    }
    item->kind = items->next[0] >> 4;
    item->flags = items->next[0] & 0xf;
    item->size = items->next[1];
    item->data = items->next + 2;
    if (items->end - item->data < item->size) {
        return false;
    }
    items->next = item->data + item->size;
    return true;
}

/* A mask only names how a private value is hashed; the value follows it. */
static bool item_value(struct items *items, struct item *item)
{
    do {
        if (!item_next(items, item)) {
            return false;
        }
    } while (item->kind == ITEM_MASK);
    return true;
}

static bool item_int(const struct item *item, int *value)
{
    if (item->size != sizeof(*value)) {
        return false;
    }
    memcpy(value, item->data, sizeof(*value));
    return true;
}

static bool item_pointer(const struct item *item, const void **value)
{
    if (item->size != sizeof(*value)) {
        return false;
    }
    memcpy(value, item->data, sizeof(*value));
    return true;
}

static int parse_number(const char **at)
{
    int value = 0;

    while (**at >= '0' && **at <= '9') {
        if (value < SIGNPOST_LINE_MAX) {
            value = value * 10 + (**at - '0');
        }
        (*at)++;
    }
    return value;
}

/* Reads the conversion after a '%'; returns the byte behind it, or NULL if the
 * format ends inside it. */
static const char *parse_conversion(const char *at, struct conversion *conversion)
{
    size_t flags = 0;
    size_t length = 0;

    memset(conversion, 0, sizeof(*conversion));
    conversion->width = conversion->precision = -1;
    if (*at == '{') {
        at = strchr(at, '}');
        if (at == NULL) {
            return NULL;
        }
        at++;
    }
    while (*at != '\0' && strchr("-+ #0'", *at) != NULL) {
        if (strchr(conversion->flags, *at) == NULL && flags < sizeof(conversion->flags) - 1) {
            conversion->flags[flags++] = *at;
        }
        at++;
    }
    if (*at == '*') {
        conversion->width_argument = true;
        at++;
    }
    else if (*at >= '0' && *at <= '9') {
        conversion->width = parse_number(&at);
    }
    if (*at == '.') {
        at++;
        if (*at == '*') {
            conversion->precision_argument = true;
            at++;
        }
        else {
            conversion->precision = parse_number(&at);
        }
    }
    while (*at != '\0' && strchr("hlqjztL", *at) != NULL) {
        if (length < sizeof(conversion->length) - 1) {
            conversion->length[length++] = *at;
        }
        at++;
    }
    conversion->type = *at;
    return *at == '\0' ? NULL : at + 1;
}

/* "%<flags>*.*<length><type>": a width of 0 and a precision below 0 mean none. */
static void conversion_format(const struct conversion *conversion, const char *length, char type,
                              char out[24])
{
    snprintf(out, 24, "%%%s*.*%s%c", conversion->flags, length, type);
}

static void print_integer(struct line *line, const struct conversion *conversion, int width,
                          const struct item *item)
{
    char format[24];
    long long wide;
    int value;

    if (item->size == sizeof(wide)) {
        memcpy(&wide, item->data, sizeof(wide));
        conversion_format(conversion, "ll", conversion->type, format);
        line_print(line, format, width, conversion->precision, wide);
    }
    else if (item_int(item, &value)) {
        const char *length = conversion->length[0] == 'h' ? conversion->length : "";

        conversion_format(conversion, length, conversion->type, format);
        line_print(line, format, width, conversion->precision, value);
    }
    else {
        line_print(line, "<?>");
    }
}

static void print_float(struct line *line, const struct conversion *conversion, int width,
                        const struct item *item)
{
    char format[24];
    double value;
    long double wide;

    if (conversion->length[0] == 'L' && item->size == sizeof(wide)) {
        memcpy(&wide, item->data, sizeof(wide));
        conversion_format(conversion, "L", conversion->type, format);
        line_print(line, format, width, conversion->precision, wide);
    }
    else if (item->size == sizeof(value)) {
        memcpy(&value, item->data, sizeof(value));
        conversion_format(conversion, "", conversion->type, format);
        line_print(line, format, width, conversion->precision, value);
    }
    else {
        line_print(line, "<?>");
    }
}

static void print_data(struct line *line, const uint8_t *bytes, int count)
{
    for (int i = 0; bytes != NULL && i < count; i++) {
        if (line->length == sizeof(line->text) - 1) {
            return;
        }
        line_print(line, "%02x", bytes[i]);
    }
}

static void print_item(struct line *line, const struct conversion *conversion, int width,
                       const struct item *item, int saved_errno)
{
    char format[24];
    const void *pointer = NULL;
    int value;

    if (item->flags & ITEM_PRIVATE) {
        line_print(line, "<private>");
        return;
    }
    if (item->kind == ITEM_ERRNO || conversion->type == 'm') {
        value = saved_errno;
        (void)item_int(item, &value);
        line_print(line, "%s", strerror(value));
        return;
    }
    switch (item->kind) {
    case ITEM_STRING:
    case ITEM_WIDE_STRING:
    case ITEM_DATA:
    case ITEM_OBJECT:
        if (!item_pointer(item, &pointer)) {
            line_print(line, "<?>");
        }
        else if (item->kind == ITEM_DATA) {
            print_data(line, pointer, conversion->precision);
        }
        else if (item->kind == ITEM_OBJECT) {
            line_print(line, "<object %p>", pointer);
        }
        else if (pointer == NULL) {
            line_print(line, "(null)");
        }
        else {
            /* The compiler calls "%ls" a string too; only its length says wide. */
            bool wide = item->kind == ITEM_WIDE_STRING || conversion->length[0] == 'l';

            conversion_format(conversion, wide ? "l" : "", 's', format);
            line_print(line, format, width, conversion->precision, pointer);
        }
        return;
    default:
        break;
    }
    switch (conversion->type) {
    case 'd':
    case 'i':
    case 'o':
    case 'u':
    case 'x':
    case 'X':
        print_integer(line, conversion, width, item);
        break;
    case 'D':
    case 'O':
    case 'U': {
        struct conversion lower = *conversion;

        lower.type = (char)(conversion->type - 'A' + 'a');
        print_integer(line, &lower, width, item);
        break;
    }
    case 'a':
    case 'A':
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G':
        print_float(line, conversion, width, item);
        break;
    case 'c':
    case 'C':
        if (item_int(item, &value)) {
            bool wide = conversion->type == 'C' || conversion->length[0] == 'l';

            conversion_format(conversion, wide ? "l" : "", 'c', format);
            line_print(line, format, width, -1, value);
        }
        break;
    case 'p':
        if (item_pointer(item, &pointer)) {
            line_print(line, "%*p", width, pointer);
        }
        break;
    default:
        line_print(line, "<?>");
        break;
    }
}

/* Writes format to line with the encoded arguments. Stops at the first argument
 * that is missing or does not fit in the buffer, and says so. */
static void print_format(struct line *line, const char *format, const uint8_t *buf, uint32_t size,
                         int saved_errno)
{
    struct items items = {buf, buf};

    /* A summary byte and the number of arguments come first. */
    if (buf != NULL && size >= 2) {
        items.next = buf + 2;
        items.end = buf + size;
    }
    while (*format != '\0') {
        struct conversion conversion;
        struct item item;
        size_t plain = strcspn(format, "%");
        int width = 0;

        line_add(line, format, plain);
        format += plain;
        if (*format == '\0') {
            break;
        }
        format++;
        if (*format == '%') {
            line_add(line, "%", 1);
            format++;
            continue;
        }
        format = parse_conversion(format, &conversion);
        if (format == NULL) {
            break;
        }
        if (conversion.width > 0) {
            width = conversion.width;
        }
        if (conversion.width_argument && (!item_value(&items, &item) || !item_int(&item, &width))) {
            line_print(line, "<?>");
            break;
        }
        if (!item_value(&items, &item)) {
            line_print(line, "<?>");
            break;
        }
        /* The precision of a string or of data is a count, also when it is a
         * constant in the format; of a number, only when it is an argument. */
        if (item.kind == ITEM_COUNT || conversion.precision_argument) {
            if (!item_int(&item, &conversion.precision) || !item_value(&items, &item)) {
                line_print(line, "<?>");
                break;
            }
        }
        print_item(line, &conversion, width, &item, saved_errno);
    }
}

TRACE_EXPORT bool os_signpost_enabled(os_log_t log)
{
    return os_log_type_enabled(log, OS_LOG_TYPE_DEBUG);
}

TRACE_EXPORT os_signpost_id_t os_signpost_id_generate(os_log_t log)
{
    static _Atomic(uint64_t) last;
    os_signpost_id_t spid;

    if (!os_signpost_enabled(log)) {
        return OS_SIGNPOST_ID_NULL;
    }
    /* Counting from 1 reaches none of the three reserved values in practice. */
    spid = __c11_atomic_fetch_add(&last, 1, __ATOMIC_RELAXED) + 1;
    return spid;
}

TRACE_EXPORT os_signpost_id_t os_signpost_id_make_with_pointer(os_log_t log, const void *ptr)
{
    if (!os_signpost_enabled(log)) {
        return OS_SIGNPOST_ID_NULL;
    }
    return (os_signpost_id_t)(uintptr_t)ptr;
}

TRACE_EXPORT void _os_signpost_emit_with_name_impl(void *dso, os_log_t log, os_signpost_type_t type,
                                                   os_signpost_id_t spid, const char *name,
                                                   const char *format, uint8_t *buf, uint32_t size)
{
    static const char *const kinds[] = {"event", "begin", "end"};
    const int saved_errno = errno;
    const unsigned kind = type & OS_SIGNPOST_TYPE_MASK;
    struct line line;

    (void)dso;
    if (!os_signpost_enabled(log) || name == NULL || spid == OS_SIGNPOST_ID_NULL ||
        spid == OS_SIGNPOST_ID_INVALID || kind >= sizeof(kinds) / sizeof(kinds[0])) {
        return;
    }
    line.length = 0;
    line.text[0] = '\0';
    line_print(&line, "signpost %s %s id=0x%llx", kinds[kind], name, (unsigned long long)spid);
    if (format != NULL && format[0] != '\0') {
        line_add(&line, ": ", 2);
        print_format(&line, format, buf, size, saved_errno);
    }
    trace_send(log, OS_LOG_TYPE_DEBUG, line.text);
    errno = saved_errno;
}
