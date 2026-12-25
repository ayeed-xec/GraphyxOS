// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * XML property lists (Apple's PropertyList-1.0 DTD): a reader and a writer.
 *
 * The reader takes UTF-8: an optional byte-order mark, XML declaration,
 * comments and DOCTYPE, then one <plist> element holding one object. Element
 * content is parsed the way the DTD defines it: the five predefined entities,
 * decimal and hexadecimal character references and CDATA sections in text;
 * <integer> as a signed decimal or 0x hexadecimal 64-bit number; <real> with
 * "nan" and "[+-]infinity"; <date> as ISO 8601 UTC to the second; <data> as
 * base64 with white space anywhere. A dictionary naming a key twice is
 * refused: Apple's parsers keep one of the two values, and which one is not
 * something a build should depend on.
 *
 * The writer produces what Apple's does for "plutil -convert xml1": the same
 * header, tab indentation, dictionary keys sorted by UTF-16 code unit, empty
 * containers as <dict/> and <array/>, and base64 wrapped to 76 columns
 * counting a tab as eight.
 */

#include "plist.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Deep enough for any real document, shallow enough for the C stack. */
#define MAX_DEPTH 512

struct reader {
    const uint8_t *start;
    const uint8_t *at;
    const uint8_t *end;
};

struct tag {
    const uint8_t *name;
    size_t name_size;
    bool closing; /* </name> */
    bool empty;   /* <name/> */
};

static size_t line_of(const struct reader *r, const uint8_t *where)
{
    size_t line = 1;
    for (const uint8_t *p = r->start; p < where; p++) {
        if (*p == '\n') {
            line++;
        }
    }
    return line;
}

#define xml_fail(r, ...) xml_fail_at(r, (r)->at, __VA_ARGS__)

__attribute__((noreturn, format(printf, 3, 4))) static void
xml_fail_at(const struct reader *r, const uint8_t *where, const char *format, ...)
{
    char message[256];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    plist_fail("line %zu: %s", line_of(r, where), message);
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool starts_with(const struct reader *r, const char *text)
{
    size_t size = strlen(text);
    return (size_t)(r->end - r->at) >= size && memcmp(r->at, text, size) == 0;
}

/* Moves past the next occurrence of `text`, or fails naming `what`. */
static void skip_past(struct reader *r, const char *text, const char *what)
{
    const uint8_t *from = r->at;
    size_t size = strlen(text);
    while ((size_t)(r->end - r->at) >= size) {
        if (memcmp(r->at, text, size) == 0) {
            r->at += size;
            return;
        }
        r->at++;
    }
    xml_fail_at(r, from, "unterminated %s", what);
}

static void skip_doctype(struct reader *r)
{
    const uint8_t *from = r->at;
    int brackets = 0;
    while (r->at < r->end) {
        uint8_t c = *r->at++;
        if (c == '"' || c == '\'') {
            while (r->at < r->end && *r->at != c) {
                r->at++;
            }
            if (r->at == r->end) {
                break;
            }
            r->at++;
        }
        else if (c == '[') {
            brackets++;
        }
        else if (c == ']') {
            brackets--;
        }
        else if (c == '>' && brackets <= 0) {
            return;
        }
    }
    xml_fail_at(r, from, "unterminated DOCTYPE");
}

/* White space, comments and processing instructions; a DOCTYPE too where the
 * prolog allows one. */
static void skip_misc(struct reader *r, bool prolog)
{
    for (;;) {
        while (r->at < r->end && is_space(*r->at)) {
            r->at++;
        }
        if (starts_with(r, "<!--")) {
            skip_past(r, "-->", "comment");
        }
        else if (starts_with(r, "<?")) {
            skip_past(r, "?>", "processing instruction");
        }
        else if (prolog && starts_with(r, "<!DOCTYPE")) {
            skip_doctype(r);
        }
        else {
            return;
        }
    }
}

static bool is_name_char(uint8_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-' || c == '.' || c == ':';
}

static struct tag read_tag(struct reader *r)
{
    struct tag tag = {0};
    const uint8_t *from = r->at;
    if (r->at == r->end) {
        xml_fail(r, "unexpected end of file");
    }
    if (*r->at != '<') {
        xml_fail(r, "expected an element, found text");
    }
    r->at++;
    if (r->at < r->end && *r->at == '/') {
        tag.closing = true;
        r->at++;
    }
    tag.name = r->at;
    while (r->at < r->end && is_name_char(*r->at)) {
        r->at++;
    }
    tag.name_size = (size_t)(r->at - tag.name);
    if (tag.name_size == 0) {
        xml_fail_at(r, from, "malformed tag");
    }
    /* Attributes: only <plist version="1.0"> has one, and it changes nothing,
     * so they are checked for form and dropped. */
    for (;;) {
        while (r->at < r->end && is_space(*r->at)) {
            r->at++;
        }
        if (r->at == r->end) {
            xml_fail_at(r, from, "unterminated tag");
        }
        if (*r->at == '>') {
            r->at++;
            return tag;
        }
        if (*r->at == '/' && !tag.closing && r->end - r->at >= 2 && r->at[1] == '>') {
            r->at += 2;
            tag.empty = true;
            return tag;
        }
        if (tag.closing || !is_name_char(*r->at)) {
            xml_fail_at(r, from, "malformed tag");
        }
        while (r->at < r->end && is_name_char(*r->at)) {
            r->at++;
        }
        while (r->at < r->end && is_space(*r->at)) {
            r->at++;
        }
        if (r->at == r->end || *r->at != '=') {
            xml_fail_at(r, from, "malformed attribute");
        }
        r->at++;
        while (r->at < r->end && is_space(*r->at)) {
            r->at++;
        }
        if (r->at == r->end || (*r->at != '"' && *r->at != '\'')) {
            xml_fail_at(r, from, "malformed attribute");
        }
        uint8_t quote = *r->at++;
        while (r->at < r->end && *r->at != quote) {
            r->at++;
        }
        if (r->at == r->end) {
            xml_fail_at(r, from, "unterminated attribute");
        }
        r->at++;
    }
}

static bool tag_is(const struct tag *tag, const char *name)
{
    return strlen(name) == tag->name_size && memcmp(tag->name, name, tag->name_size) == 0;
}

static void put_utf8(struct buffer *out, uint32_t code)
{
    if (code < 0x80) {
        buffer_put_byte(out, (uint8_t)code);
    }
    else if (code < 0x800) {
        buffer_put_byte(out, (uint8_t)(0xc0 | (code >> 6)));
        buffer_put_byte(out, (uint8_t)(0x80 | (code & 0x3f)));
    }
    else if (code < 0x10000) {
        buffer_put_byte(out, (uint8_t)(0xe0 | (code >> 12)));
        buffer_put_byte(out, (uint8_t)(0x80 | ((code >> 6) & 0x3f)));
        buffer_put_byte(out, (uint8_t)(0x80 | (code & 0x3f)));
    }
    else {
        buffer_put_byte(out, (uint8_t)(0xf0 | (code >> 18)));
        buffer_put_byte(out, (uint8_t)(0x80 | ((code >> 12) & 0x3f)));
        buffer_put_byte(out, (uint8_t)(0x80 | ((code >> 6) & 0x3f)));
        buffer_put_byte(out, (uint8_t)(0x80 | (code & 0x3f)));
    }
}

/* At '&': appends what the reference stands for. */
static void read_reference(struct reader *r, struct buffer *out)
{
    static const struct {
        const char *text;
        char character;
    } entities[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''},
    };
    for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); i++) {
        if (starts_with(r, entities[i].text)) {
            buffer_put_byte(out, (uint8_t)entities[i].character);
            r->at += strlen(entities[i].text);
            return;
        }
    }
    if (!starts_with(r, "&#")) {
        xml_fail(r, "unknown entity");
    }
    const uint8_t *from = r->at;
    r->at += 2;
    unsigned base = 10;
    if (r->at < r->end && *r->at == 'x') {
        base = 16;
        r->at++;
    }
    uint32_t code = 0;
    size_t digits = 0;
    for (; r->at < r->end && *r->at != ';'; r->at++, digits++) {
        uint8_t c = *r->at;
        unsigned digit;
        if (c >= '0' && c <= '9') {
            digit = (unsigned)(c - '0');
        }
        else if (base == 16 && c >= 'a' && c <= 'f') {
            digit = (unsigned)(c - 'a') + 10;
        }
        else if (base == 16 && c >= 'A' && c <= 'F') {
            digit = (unsigned)(c - 'A') + 10;
        }
        else {
            xml_fail_at(r, from, "malformed character reference");
        }
        code = code * base + digit;
        if (code > 0x10ffff) {
            xml_fail_at(r, from, "character reference out of range");
        }
    }
    if (r->at == r->end || digits == 0) {
        xml_fail_at(r, from, "malformed character reference");
    }
    r->at++;
    if (code == 0 || (code >= 0xd800 && code <= 0xdfff)) {
        xml_fail_at(r, from, "character reference out of range");
    }
    put_utf8(out, code);
}

/* The text of a leaf element, up to and including its closing tag. */
static struct buffer read_text(struct reader *r, const struct tag *open)
{
    struct buffer text = {0};
    const uint8_t *from = r->at;
    for (;;) {
        if (r->at == r->end) {
            xml_fail_at(r, from, "unterminated <%.*s>", (int)open->name_size, open->name);
        }
        if (*r->at == '&') {
            read_reference(r, &text);
        }
        else if (starts_with(r, "<![CDATA[")) {
            const uint8_t *data = r->at + 9;
            skip_past(r, "]]>", "CDATA section");
            buffer_put(&text, data, (size_t)(r->at - 3 - data));
        }
        else if (starts_with(r, "<!--")) {
            skip_past(r, "-->", "comment");
        }
        else if (*r->at == '<') {
            const uint8_t *where = r->at;
            struct tag close = read_tag(r);
            if (!close.closing || close.name_size != open->name_size ||
                memcmp(close.name, open->name, open->name_size) != 0) {
                xml_fail_at(r, where, "expected </%.*s>", (int)open->name_size, open->name);
            }
            buffer_put_byte(&text, 0);
            text.size--;
            return text;
        }
        else {
            buffer_put_byte(&text, *r->at++);
        }
    }
}

/* The text without white space at either end, NUL-terminated in place. */
static char *trimmed(struct buffer *text)
{
    size_t from = 0;
    size_t to = text->size;
    while (from < to && is_space(text->data[from])) {
        from++;
    }
    while (to > from && is_space(text->data[to - 1])) {
        to--;
    }
    text->data[to] = 0;
    return (char *)text->data + from;
}

static int64_t parse_integer(const struct reader *r, const uint8_t *where, const char *text)
{
    const char *digits = text;
    bool negative = false;
    if (*digits == '-' || *digits == '+') {
        negative = *digits == '-';
        digits++;
    }
    unsigned base = 10;
    if (digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) {
        base = 16;
        digits += 2;
    }
    if (*digits == '\0') {
        xml_fail_at(r, where, "<integer> holds no number");
    }
    uint64_t value = 0;
    for (; *digits != '\0'; digits++) {
        char c = *digits;
        unsigned digit;
        if (c >= '0' && c <= '9') {
            digit = (unsigned)(c - '0');
        }
        else if (base == 16 && c >= 'a' && c <= 'f') {
            digit = (unsigned)(c - 'a') + 10;
        }
        else if (base == 16 && c >= 'A' && c <= 'F') {
            digit = (unsigned)(c - 'A') + 10;
        }
        else {
            xml_fail_at(r, where, "<integer> holds \"%s\", not a number", text);
        }
        if (value > (UINT64_MAX - digit) / base) {
            xml_fail_at(r, where, "<integer> %s does not fit 64 bits", text);
        }
        value = value * base + digit;
    }
    uint64_t limit = negative ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    if (value > limit) {
        xml_fail_at(r, where, "<integer> %s does not fit 64 bits", text);
    }
    return negative ? (int64_t)(0 - value) : (int64_t)value;
}

static double parse_real(const struct reader *r, const uint8_t *where, const char *text)
{
    if (strcmp(text, "nan") == 0 || strcmp(text, "NaN") == 0) {
        return (double)NAN;
    }
    if (strcmp(text, "+infinity") == 0 || strcmp(text, "infinity") == 0 ||
        strcmp(text, "inf") == 0 || strcmp(text, "+inf") == 0) {
        return (double)INFINITY;
    }
    if (strcmp(text, "-infinity") == 0 || strcmp(text, "-inf") == 0) {
        return -(double)INFINITY;
    }
    /* strtod alone would also take hexadecimal floats and "nan(...)". */
    if (*text == '\0' || strspn(text, "+-0123456789.eE") != strlen(text)) {
        xml_fail_at(r, where, "<real> holds \"%s\", not a number", text);
    }
    char *end;
    errno = 0;
    double value = strtod(text, &end);
    if (*end != '\0' || end == text) {
        xml_fail_at(r, where, "<real> holds \"%s\", not a number", text);
    }
    return value;
}

static int64_t days_from_civil(int64_t year, unsigned month, unsigned day)
{
    year -= month <= 2 ? 1 : 0;
    int64_t era = (year >= 0 ? year : year - 399) / 400;
    int64_t year_of_era = year - era * 400;
    int64_t day_of_year = (153 * ((int64_t)month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

static double parse_date(const struct reader *r, const uint8_t *where, const char *text)
{
    /* YYYY-MM-DDTHH:MM:SSZ */
    static const char shape[] = "dddd-dd-ddTdd:dd:ddZ";
    unsigned field[6] = {0};
    size_t which = 0;
    if (strlen(text) != sizeof(shape) - 1) {
        xml_fail_at(r, where, "<date> holds \"%s\", not YYYY-MM-DDTHH:MM:SSZ", text);
    }
    for (size_t i = 0; shape[i] != '\0'; i++) {
        if (shape[i] == 'd') {
            if (text[i] < '0' || text[i] > '9') {
                xml_fail_at(r, where, "<date> holds \"%s\", not YYYY-MM-DDTHH:MM:SSZ", text);
            }
            field[which] = field[which] * 10 + (unsigned)(text[i] - '0');
        }
        else {
            if (text[i] != shape[i]) {
                xml_fail_at(r, where, "<date> holds \"%s\", not YYYY-MM-DDTHH:MM:SSZ", text);
            }
            which++;
        }
    }
    static const unsigned month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    unsigned year = field[0];
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (field[1] < 1 || field[1] > 12 || field[2] < 1 ||
        field[2] > month_days[field[1] - 1] + (leap && field[1] == 2 ? 1u : 0u) || field[3] > 23 ||
        field[4] > 59 || field[5] > 59) {
        xml_fail_at(r, where, "<date> %s is not a date", text);
    }
    int64_t days = days_from_civil(year, field[1], field[2]) - 11323;
    return (double)(days * 86400 + field[3] * 3600 + field[4] * 60 + field[5]);
}

static void parse_base64(const struct reader *r, const uint8_t *where, const struct buffer *text,
                         struct plist *node)
{
    struct buffer out = {0};
    uint32_t bits = 0;
    unsigned have = 0;
    unsigned padding = 0;
    for (size_t i = 0; i < text->size; i++) {
        uint8_t c = text->data[i];
        unsigned value;
        if (is_space(c)) {
            continue;
        }
        if (c == '=') {
            padding++;
            continue;
        }
        if (padding != 0) {
            xml_fail_at(r, where, "<data> has base64 text after its padding");
        }
        if (c >= 'A' && c <= 'Z') {
            value = (unsigned)(c - 'A');
        }
        else if (c >= 'a' && c <= 'z') {
            value = (unsigned)(c - 'a') + 26;
        }
        else if (c >= '0' && c <= '9') {
            value = (unsigned)(c - '0') + 52;
        }
        else if (c == '+') {
            value = 62;
        }
        else if (c == '/') {
            value = 63;
        }
        else {
            xml_fail_at(r, where, "<data> is not base64");
        }
        bits = (bits << 6) | value;
        have++;
        if (have == 4) {
            buffer_put_byte(&out, (uint8_t)(bits >> 16));
            buffer_put_byte(&out, (uint8_t)(bits >> 8));
            buffer_put_byte(&out, (uint8_t)bits);
            bits = 0;
            have = 0;
        }
    }
    /* A last group of two or three characters carries one or two bytes; its
     * unused low bits must be zero and its padding must complete the four. */
    if (have == 1 || (have == 0 && padding != 0) || (have != 0 && padding != 4 - have)) {
        xml_fail_at(r, where, "<data> is truncated base64");
    }
    if (have == 2) {
        if ((bits & 0xf) != 0) {
            xml_fail_at(r, where, "<data> is not canonical base64");
        }
        buffer_put_byte(&out, (uint8_t)(bits >> 4));
    }
    else if (have == 3) {
        if ((bits & 0x3) != 0) {
            xml_fail_at(r, where, "<data> is not canonical base64");
        }
        buffer_put_byte(&out, (uint8_t)(bits >> 10));
        buffer_put_byte(&out, (uint8_t)(bits >> 2));
    }
    node->bytes = out.data;
    node->size = out.size;
}

static struct plist *read_object(struct reader *r, const struct tag *open, const uint8_t *where,
                                 unsigned depth);

static struct plist *read_string(struct reader *r, const struct tag *open, const uint8_t *where)
{
    struct plist *node = plist_new(PLIST_STRING);
    if (open->empty) {
        node->bytes = plist_alloc(1);
        return node;
    }
    struct buffer text = read_text(r, open);
    char what[80];
    snprintf(what, sizeof(what), "line %zu: <%.*s>", line_of(r, where), (int)open->name_size,
             open->name);
    plist_check_utf8(text.data, text.size, what);
    node->bytes = text.data;
    node->size = text.size;
    return node;
}

static struct plist *read_container(struct reader *r, const struct tag *open, unsigned depth)
{
    bool dict = tag_is(open, "dict");
    struct plist *node = plist_new(dict ? PLIST_DICT : PLIST_ARRAY);
    if (open->empty) {
        return node;
    }
    if (depth >= MAX_DEPTH) {
        xml_fail(r, "nested more than %d levels deep", MAX_DEPTH);
    }
    for (;;) {
        skip_misc(r, false);
        const uint8_t *where = r->at;
        struct tag tag = read_tag(r);
        if (tag.closing) {
            if (tag.name_size != open->name_size ||
                memcmp(tag.name, open->name, open->name_size) != 0) {
                xml_fail_at(r, where, "expected </%.*s>", (int)open->name_size, open->name);
            }
            return node;
        }
        if (dict) {
            if (!tag_is(&tag, "key")) {
                xml_fail_at(r, where, "expected <key> in <dict>, found <%.*s>", (int)tag.name_size,
                            tag.name);
            }
            struct plist *key = read_string(r, &tag, where);
            if (plist_lookup(node, (const char *)key->bytes, key->size) != NULL) {
                xml_fail_at(r, where, "key \"%s\" appears twice in one <dict>", key->bytes);
            }
            skip_misc(r, false);
            const uint8_t *value_where = r->at;
            tag = read_tag(r);
            if (tag.closing) {
                xml_fail_at(r, value_where, "key \"%s\" has no value", key->bytes);
            }
            plist_append(node, key);
            plist_append(node, read_object(r, &tag, value_where, depth + 1));
        }
        else {
            plist_append(node, read_object(r, &tag, where, depth + 1));
        }
    }
}

static struct plist *read_object(struct reader *r, const struct tag *open, const uint8_t *where,
                                 unsigned depth)
{
    if (tag_is(open, "dict") || tag_is(open, "array")) {
        return read_container(r, open, depth);
    }
    if (tag_is(open, "string")) {
        return read_string(r, open, where);
    }
    if (tag_is(open, "true") || tag_is(open, "false")) {
        struct plist *node = plist_new(PLIST_BOOL);
        node->integer = tag_is(open, "true") ? 1 : 0;
        if (!open->empty) {
            struct buffer text = read_text(r, open);
            if (*trimmed(&text) != '\0') {
                xml_fail_at(r, where, "<%.*s> has content", (int)open->name_size, open->name);
            }
        }
        return node;
    }
    bool integer = tag_is(open, "integer");
    bool real = tag_is(open, "real");
    bool date = tag_is(open, "date");
    bool data = tag_is(open, "data");
    if (!integer && !real && !date && !data) {
        xml_fail_at(r, where, "unknown element <%.*s>", (int)open->name_size, open->name);
    }
    struct buffer text = {0};
    if (open->empty) {
        buffer_put_byte(&text, 0);
        text.size = 0;
    }
    else {
        text = read_text(r, open);
    }
    struct plist *node;
    if (data) {
        node = plist_new(PLIST_DATA);
        parse_base64(r, where, &text, node);
        return node;
    }
    for (size_t i = 0; i < text.size; i++) {
        if (text.data[i] == 0) {
            xml_fail_at(r, where, "<%.*s> contains a NUL character", (int)open->name_size,
                        open->name);
        }
    }
    const char *value = trimmed(&text);
    if (integer) {
        node = plist_new(PLIST_INTEGER);
        node->integer = parse_integer(r, where, value);
    }
    else if (real) {
        node = plist_new(PLIST_REAL);
        node->real = parse_real(r, where, value);
    }
    else {
        node = plist_new(PLIST_DATE);
        node->real = parse_date(r, where, value);
    }
    return node;
}

struct plist *plist_read_xml(const uint8_t *data, size_t size)
{
    struct reader r = {data, data, data + size};
    if (size >= 2 &&
        ((data[0] == 0xff && data[1] == 0xfe) || (data[0] == 0xfe && data[1] == 0xff))) {
        plist_fail("UTF-16 property lists are not supported; convert the file to UTF-8");
    }
    if (size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) {
        r.at += 3;
    }
    skip_misc(&r, true);
    if (r.at == r.end) {
        plist_fail("the file holds no property list");
    }
    const uint8_t *where = r.at;
    struct tag tag = read_tag(&r);
    if (tag.closing || !tag_is(&tag, "plist")) {
        xml_fail_at(&r, where, "expected <plist>, found <%s%.*s>", tag.closing ? "/" : "",
                    (int)tag.name_size, tag.name);
    }
    if (tag.empty) {
        xml_fail_at(&r, where, "<plist> holds no object");
    }
    skip_misc(&r, false);
    where = r.at;
    struct tag open = read_tag(&r);
    if (open.closing) {
        xml_fail_at(&r, where, "<plist> holds no object");
    }
    struct plist *root = read_object(&r, &open, where, 0);
    skip_misc(&r, false);
    where = r.at;
    tag = read_tag(&r);
    if (!tag.closing || !tag_is(&tag, "plist")) {
        xml_fail_at(&r, where, "expected </plist>: a property list holds one object");
    }
    skip_misc(&r, false);
    if (r.at != r.end) {
        xml_fail(&r, "text after </plist>");
    }
    return root;
}

/* ---- writer ---- */

static void put_indent(struct buffer *out, unsigned depth)
{
    for (unsigned i = 0; i < depth; i++) {
        buffer_put_byte(out, '\t');
    }
}

static void put_escaped(struct buffer *out, const uint8_t *bytes, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        switch (bytes[i]) {
        case '&':
            buffer_put_text(out, "&amp;");
            break;
        case '<':
            buffer_put_text(out, "&lt;");
            break;
        case '>':
            buffer_put_text(out, "&gt;");
            break;
        default:
            buffer_put_byte(out, bytes[i]);
        }
    }
}

/* Orders two UTF-8 strings as their UTF-16 forms compare unit by unit, which
 * is the order Apple's writer puts dictionary keys in. UTF-8 bytes already
 * compare in code-point order; UTF-16 differs from that only in putting the
 * surrogate pairs of U+10000 and above before U+E000..U+FFFF. */
static int compare_keys(const struct plist *a, const struct plist *b)
{
    size_t shared = a->size < b->size ? a->size : b->size;
    for (size_t i = 0; i < shared; i++) {
        uint8_t x = a->bytes[i];
        uint8_t y = b->bytes[i];
        if (x != y) {
            /* The first differing byte is a lead byte of both, or a
             * continuation byte of both. 0xEE and 0xEF lead U+E000..U+FFFF,
             * 0xF0 and above lead U+10000 and beyond. */
            bool x_high = x >= 0xee && x <= 0xef;
            bool y_high = y >= 0xee && y <= 0xef;
            if (x >= 0xf0 && y_high) {
                return -1;
            }
            if (y >= 0xf0 && x_high) {
                return 1;
            }
            return x < y ? -1 : 1;
        }
    }
    return a->size < b->size ? -1 : a->size > b->size ? 1 : 0;
}

static int compare_pairs(const void *left, const void *right)
{
    const struct plist *const *a = left;
    const struct plist *const *b = right;
    return compare_keys(a[0], b[0]);
}

static void write_object(const struct plist *node, unsigned depth, struct buffer *out)
{
    char text[32];
    put_indent(out, depth);
    switch (node->kind) {
    case PLIST_DICT: {
        if (node->count == 0) {
            buffer_put_text(out, "<dict/>\n");
            break;
        }
        size_t pairs = node->count / 2;
        struct plist **sorted = plist_alloc(node->count * sizeof(*sorted));
        memcpy(sorted, node->items, node->count * sizeof(*sorted));
        qsort(sorted, pairs, 2 * sizeof(*sorted), compare_pairs);
        buffer_put_text(out, "<dict>\n");
        for (size_t i = 0; i < pairs; i++) {
            put_indent(out, depth + 1);
            buffer_put_text(out, "<key>");
            put_escaped(out, sorted[2 * i]->bytes, sorted[2 * i]->size);
            buffer_put_text(out, "</key>\n");
            write_object(sorted[2 * i + 1], depth + 1, out);
        }
        free(sorted);
        put_indent(out, depth);
        buffer_put_text(out, "</dict>\n");
        break;
    }
    case PLIST_ARRAY:
        if (node->count == 0) {
            buffer_put_text(out, "<array/>\n");
            break;
        }
        buffer_put_text(out, "<array>\n");
        for (size_t i = 0; i < node->count; i++) {
            write_object(node->items[i], depth + 1, out);
        }
        put_indent(out, depth);
        buffer_put_text(out, "</array>\n");
        break;
    case PLIST_STRING:
        buffer_put_text(out, "<string>");
        put_escaped(out, node->bytes, node->size);
        buffer_put_text(out, "</string>\n");
        break;
    case PLIST_INTEGER:
        snprintf(text, sizeof(text), "%" PRId64, node->integer);
        buffer_put_text(out, "<integer>");
        buffer_put_text(out, text);
        buffer_put_text(out, "</integer>\n");
        break;
    case PLIST_REAL:
        buffer_put_text(out, "<real>");
        plist_format_real(node->real, out);
        buffer_put_text(out, "</real>\n");
        break;
    case PLIST_BOOL:
        buffer_put_text(out, node->integer != 0 ? "<true/>\n" : "<false/>\n");
        break;
    case PLIST_DATE:
        buffer_put_text(out, "<date>");
        plist_format_date(node->real, out);
        buffer_put_text(out, "</date>\n");
        break;
    case PLIST_DATA: {
        /* Lines of base64 at the element's own indentation, as long as fit
         * in 76 columns with a tab counted as eight. */
        struct buffer encoded = {0};
        plist_format_base64(node->bytes, node->size, &encoded);
        size_t width = depth * 8 < 76 - 4 ? 76 - depth * 8 : 4;
        width -= width % 4;
        buffer_put_text(out, "<data>\n");
        for (size_t i = 0; i < encoded.size; i += width) {
            size_t left = encoded.size - i;
            put_indent(out, depth);
            buffer_put(out, encoded.data + i, left < width ? left : width);
            buffer_put_byte(out, '\n');
        }
        free(encoded.data);
        put_indent(out, depth);
        buffer_put_text(out, "</data>\n");
        break;
    }
    }
}

void plist_write_xml(const struct plist *root, struct buffer *out)
{
    buffer_put_text(out, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                         "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                         "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                         "<plist version=\"1.0\">\n");
    write_object(root, 0, out);
    buffer_put_text(out, "</plist>\n");
}
