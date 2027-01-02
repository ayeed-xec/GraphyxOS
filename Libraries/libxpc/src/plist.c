// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * xpc_create_from_plist(): property lists as XPC objects, in the XML format of
 * Apple's public DTD and the binary format "bplist00" its published
 * CoreFoundation describes. The input may come from anybody: every offset and
 * length is checked, nesting is bounded, and the number of objects made is
 * bounded by the input's size, however often a binary list refers to one.
 */

#include <errno.h>
#include <stdio.h>
#include <time.h>
#include <xpc/private.h>

#include "internal.h"

#define PLIST_DEPTH_MAX 128
/* Seconds between 1970 and 2001, where a binary date counts from. */
#define EPOCH_2001 978307200

/* A date in the unit xpc_date_create() takes; false if it does not fit. The
 * whole seconds stay whole: as nanoseconds they are past a double's digits. */
static bool date_from_seconds(double seconds_since_2001, xpc_object_t *out)
{
    int64_t whole;
    int64_t nanoseconds;

    if (!(seconds_since_2001 > -9.2e9 && seconds_since_2001 < 9.2e9)) {
        return false;
    }
    whole = (int64_t)seconds_since_2001;
    nanoseconds = whole * 1000000000 + (int64_t)((seconds_since_2001 - (double)whole) * 1e9);
    *out = xpc_date_create(nanoseconds);
    return *out != NULL;
}

/* ---- XML ---------------------------------------------------------------- */

struct xml {
    const char *next;
    const char *end;
};

struct text {
    char *bytes;
    size_t length;
    size_t capacity;
};

static bool text_append(struct text *text, const char *bytes, size_t length)
{
    if (text->capacity - text->length <= length) {
        size_t capacity = (text->length + length + 1) * 2;
        char *grown = realloc(text->bytes, capacity);

        if (grown == NULL) {
            return false;
        }
        text->bytes = grown;
        text->capacity = capacity;
    }
    if (length != 0) {
        memcpy(text->bytes + text->length, bytes, length);
    }
    text->length += length;
    text->bytes[text->length] = '\0';
    return true;
}

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool xml_accept(struct xml *xml, const char *literal)
{
    size_t length = strlen(literal);

    if ((size_t)(xml->end - xml->next) < length || memcmp(xml->next, literal, length) != 0) {
        return false;
    }
    xml->next += length;
    return true;
}

/* Moves past the next `literal`; false if there is none. */
static bool xml_skip_past(struct xml *xml, const char *literal)
{
    size_t length = strlen(literal);

    for (; (size_t)(xml->end - xml->next) >= length; xml->next++) {
        if (memcmp(xml->next, literal, length) == 0) {
            xml->next += length;
            return true;
        }
    }
    return false;
}

/* <!DOCTYPE ...>, with the declarations it may hold in brackets. */
static bool xml_skip_doctype(struct xml *xml)
{
    int depth = 0;
    char quote = '\0';

    for (; xml->next < xml->end; xml->next++) {
        char c = *xml->next;

        if (quote != '\0') {
            quote = c == quote ? '\0' : quote;
        }
        else if (c == '"' || c == '\'') {
            quote = c;
        }
        else if (c == '[') {
            depth++;
        }
        else if (c == ']') {
            depth--;
        }
        else if (c == '>' && depth <= 0) {
            xml->next++;
            return true;
        }
    }
    return false;
}

/* Moves past what carries no value between elements. */
static bool xml_skip_misc(struct xml *xml)
{
    for (;;) {
        while (xml->next < xml->end && is_space(*xml->next)) {
            xml->next++;
        }
        if (xml_accept(xml, "<!--")) {
            if (!xml_skip_past(xml, "-->")) {
                return false;
            }
        }
        else if (xml_accept(xml, "<?")) {
            if (!xml_skip_past(xml, "?>")) {
                return false;
            }
        }
        else if (xml_accept(xml, "<!DOCTYPE")) {
            if (!xml_skip_doctype(xml)) {
                return false;
            }
        }
        else {
            return true;
        }
    }
}

struct tag {
    const char *name;
    size_t length;
    bool closing;
    bool empty;
};

static bool tag_is(const struct tag *tag, const char *name)
{
    return tag->length == strlen(name) && memcmp(tag->name, name, tag->length) == 0;
}

static bool xml_tag(struct xml *xml, struct tag *tag)
{
    char quote = '\0';

    memset(tag, 0, sizeof(*tag));
    if (!xml_accept(xml, "<")) {
        return false;
    }
    tag->closing = xml_accept(xml, "/");
    tag->name = xml->next;
    while (xml->next < xml->end && !is_space(*xml->next) && *xml->next != '>' &&
           *xml->next != '/') {
        xml->next++;
    }
    tag->length = (size_t)(xml->next - tag->name);
    /* Attributes mean nothing here. */
    for (; xml->next < xml->end; xml->next++) {
        char c = *xml->next;

        if (quote != '\0') {
            quote = c == quote ? '\0' : quote;
        }
        else if (c == '"' || c == '\'') {
            quote = c;
        }
        else if (c == '>') {
            tag->empty = !tag->closing && xml->next[-1] == '/';
            xml->next++;
            return tag->length != 0;
        }
    }
    return false;
}

static bool xml_close(struct xml *xml, const char *name)
{
    struct tag tag;

    return xml_tag(xml, &tag) && tag.closing && tag_is(&tag, name);
}

static bool text_append_scalar(struct text *text, uint32_t scalar)
{
    char bytes[4];
    size_t length;

    if (scalar == 0 || scalar > 0x10ffff || (scalar >= 0xd800 && scalar < 0xe000)) {
        return false;
    }
    if (scalar < 0x80) {
        bytes[0] = (char)scalar;
        length = 1;
    }
    else if (scalar < 0x800) {
        bytes[0] = (char)(0xc0 | scalar >> 6);
        bytes[1] = (char)(0x80 | (scalar & 0x3f));
        length = 2;
    }
    else if (scalar < 0x10000) {
        bytes[0] = (char)(0xe0 | scalar >> 12);
        bytes[1] = (char)(0x80 | (scalar >> 6 & 0x3f));
        bytes[2] = (char)(0x80 | (scalar & 0x3f));
        length = 3;
    }
    else {
        bytes[0] = (char)(0xf0 | scalar >> 18);
        bytes[1] = (char)(0x80 | (scalar >> 12 & 0x3f));
        bytes[2] = (char)(0x80 | (scalar >> 6 & 0x3f));
        bytes[3] = (char)(0x80 | (scalar & 0x3f));
        length = 4;
    }
    return text_append(text, bytes, length);
}

/* A character reference, from after its '&' to past its ';'. */
static bool xml_reference(struct xml *xml, struct text *text)
{
    static const struct {
        const char *name;
        char character;
    } named[] = {{"lt;", '<'}, {"gt;", '>'}, {"amp;", '&'}, {"apos;", '\''}, {"quot;", '"'}};
    uint32_t scalar = 0;
    uint32_t base = 10;
    int digits = 0;

    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++) {
        if (xml_accept(xml, named[i].name)) {
            return text_append(text, &named[i].character, 1);
        }
    }
    if (!xml_accept(xml, "#")) {
        return false;
    }
    if (xml_accept(xml, "x")) {
        base = 16;
    }
    for (; xml->next < xml->end && *xml->next != ';'; xml->next++, digits++) {
        char c = *xml->next;
        uint32_t digit = c >= '0' && c <= '9'                 ? (uint32_t)(c - '0')
                         : base == 16 && c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10)
                         : base == 16 && c >= 'A' && c <= 'F' ? (uint32_t)(c - 'A' + 10)
                                                              : 16;

        if (digit >= base || scalar > 0x10ffff) {
            return false;
        }
        scalar = scalar * base + digit;
    }
    return digits != 0 && xml_accept(xml, ";") && text_append_scalar(text, scalar);
}

/* An element's text, up to its closing tag, which it takes as well. */
static bool xml_text(struct xml *xml, const char *name, struct text *text)
{
    if (!text_append(text, "", 0)) {
        return false;
    }
    for (;;) {
        const char *start = xml->next;

        while (xml->next < xml->end && *xml->next != '<' && *xml->next != '&') {
            if (*xml->next == '\0') {
                return false;
            }
            xml->next++;
        }
        if (!text_append(text, start, (size_t)(xml->next - start))) {
            return false;
        }
        if (xml_accept(xml, "&")) {
            if (!xml_reference(xml, text)) {
                return false;
            }
        }
        else if (xml_accept(xml, "<![CDATA[")) {
            start = xml->next;
            if (!xml_skip_past(xml, "]]>") ||
                memchr(start, '\0', (size_t)(xml->next - start)) != NULL ||
                !text_append(text, start, (size_t)(xml->next - start) - 3)) {
                return false;
            }
        }
        else if (xml_accept(xml, "<!--")) {
            if (!xml_skip_past(xml, "-->")) {
                return false;
            }
        }
        else {
            return xml_close(xml, name);
        }
    }
}

/* Cuts white space off both ends, in place. */
static char *text_trim(struct text *text)
{
    char *start = text->bytes;

    while (text->length != 0 && is_space(text->bytes[text->length - 1])) {
        text->bytes[--text->length] = '\0';
    }
    while (is_space(*start)) {
        start++;
    }
    return start;
}

static bool integer_parse(const char *digits, xpc_object_t *out)
{
    bool negative = *digits == '-';
    uint64_t value = 0;
    uint64_t base = 10;

    if (*digits == '-' || *digits == '+') {
        digits++;
    }
    if (digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) {
        base = 16;
        digits += 2;
    }
    if (*digits == '\0') {
        return false;
    }
    for (; *digits != '\0'; digits++) {
        char c = *digits;
        uint64_t digit = c >= '0' && c <= '9'   ? (uint64_t)(c - '0')
                         : c >= 'a' && c <= 'f' ? (uint64_t)(c - 'a' + 10)
                         : c >= 'A' && c <= 'F' ? (uint64_t)(c - 'A' + 10)
                                                : 16;

        if (digit >= base || __builtin_mul_overflow(value, base, &value) ||
            __builtin_add_overflow(value, digit, &value)) {
            return false;
        }
    }
    if (negative) {
        if (value > (uint64_t)INT64_MAX + 1) {
            return false;
        }
        *out = xpc_int64_create((int64_t)(0 - value));
    }
    else if (value > INT64_MAX) {
        *out = xpc_uint64_create(value);
    }
    else {
        *out = xpc_int64_create((int64_t)value);
    }
    return *out != NULL;
}

/* A decimal number, whatever the locale's decimal point is: exact digits to a
 * scaled integer would lose precision, so the point is put in its place. */
static bool real_parse(char *digits, xpc_object_t *out)
{
    int error;
    char point[8];
    char *dot = strchr(digits, '.');
    char *end = NULL;
    double value;

    if (*digits == '\0') {
        return false;
    }
    if (dot != NULL && snprintf(point, sizeof(point), "%.1f", 0.5) >= 3 && point[1] != '.' &&
        point[2] == '5') {
        *dot = point[1];
    }
    /* ERANGE must not hide from the caller that some allocation failed. */
    error = errno;
    value = strtod(digits, &end);
    errno = error;
    if (*end != '\0') {
        return false;
    }
    *out = xpc_double_create(value);
    return *out != NULL;
}

/* Days from 1970-01-01 in the Gregorian calendar, for years from 0. */
static int64_t days_from_date(int64_t year, int month, int day)
{
    int64_t shifted = year - (month <= 2);
    int64_t era = shifted / 400 - (shifted < 0);
    int64_t of_era = shifted - era * 400;
    int64_t of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;

    return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
}

static bool date_parse(const char *text, xpc_object_t *out)
{
    static const int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    static const char shape[] = "dddd-dd-ddTdd:dd:ddZ";
    int fields[6] = {0};
    int field = 0;
    int longest;
    int64_t days;

    for (size_t i = 0; i < sizeof(shape); i++) {
        if (shape[i] == 'd') {
            if (text[i] < '0' || text[i] > '9') {
                return false;
            }
            fields[field] = fields[field] * 10 + (text[i] - '0');
        }
        else {
            if (text[i] != shape[i]) {
                return false;
            }
            field++;
        }
        if (field == 6) {
            break;
        }
    }
    if (strlen(text) != sizeof(shape) - 1 || fields[1] < 1 || fields[1] > 12) {
        return false;
    }
    longest = lengths[fields[1] - 1];
    if (fields[1] == 2 && fields[0] % 4 == 0 && (fields[0] % 100 != 0 || fields[0] % 400 == 0)) {
        longest = 29;
    }
    if (fields[2] < 1 || fields[2] > longest || fields[3] > 23 || fields[4] > 59 ||
        fields[5] > 60) {
        return false;
    }
    days = days_from_date(fields[0], fields[1], fields[2]);
    return date_from_seconds(
        (double)(days * 86400 + fields[3] * 3600 + fields[4] * 60 + fields[5] - EPOCH_2001), out);
}

static int base64_value(char c)
{
    return c >= 'A' && c <= 'Z'   ? c - 'A'
           : c >= 'a' && c <= 'z' ? c - 'a' + 26
           : c >= '0' && c <= '9' ? c - '0' + 52
           : c == '+'             ? 62
           : c == '/'             ? 63
                                  : -1;
}

/* Decodes in place: the output is never ahead of the input. */
static bool data_parse(struct text *text, xpc_object_t *out)
{
    unsigned char *bytes = (unsigned char *)text->bytes;
    size_t length = 0;
    uint32_t group = 0;
    int digits = 0;
    int padding = 0;

    for (size_t i = 0; i < text->length; i++) {
        char c = text->bytes[i];
        int value;

        if (is_space(c)) {
            continue;
        }
        if (c == '=') {
            padding++;
            continue;
        }
        value = base64_value(c);
        if (value < 0 || padding != 0) {
            return false;
        }
        group = group << 6 | (uint32_t)value;
        if (++digits == 4) {
            bytes[length++] = (unsigned char)(group >> 16);
            bytes[length++] = (unsigned char)(group >> 8);
            bytes[length++] = (unsigned char)group;
            digits = 0;
            group = 0;
        }
    }
    if (digits == 1 || padding > 2 || (padding != 0 && digits + padding != 4)) {
        return false;
    }
    if (digits >= 2) {
        group <<= 6 * (4 - digits);
        bytes[length++] = (unsigned char)(group >> 16);
        if (digits == 3) {
            bytes[length++] = (unsigned char)(group >> 8);
        }
    }
    *out = xpc_data_create(bytes, length);
    return *out != NULL;
}

static xpc_object_t xml_element(struct xml *xml, const struct tag *tag, int depth);

static xpc_object_t xml_array(struct xml *xml, int depth)
{
    xpc_object_t array = xpc_array_create(NULL, 0);
    struct tag tag;

    while (array != NULL && xml_skip_misc(xml) && xml_tag(xml, &tag)) {
        xpc_object_t value;

        if (tag.closing) {
            if (tag_is(&tag, "array")) {
                return array;
            }
            break;
        }
        value = xml_element(xml, &tag, depth + 1);
        if (value == NULL) {
            break;
        }
        xpc_array_append_value(array, value);
        xpc_release(value);
    }
    xpc_release(array);
    return NULL;
}

static xpc_object_t xml_dictionary(struct xml *xml, int depth)
{
    xpc_object_t dictionary = xpc_dictionary_create(NULL, NULL, 0);
    struct tag tag;

    while (dictionary != NULL && xml_skip_misc(xml) && xml_tag(xml, &tag)) {
        struct text key = {0};
        xpc_object_t value = NULL;

        if (tag.closing) {
            if (tag_is(&tag, "dict")) {
                return dictionary;
            }
            break;
        }
        if (tag_is(&tag, "key") &&
            (tag.empty ? text_append(&key, "", 0) : xml_text(xml, "key", &key)) &&
            xml_skip_misc(xml) && xml_tag(xml, &tag) && !tag.closing) {
            value = xml_element(xml, &tag, depth + 1);
        }
        if (value == NULL) {
            free(key.bytes);
            break;
        }
        xpc_dictionary_set_value(dictionary, key.bytes, value);
        xpc_release(value);
        free(key.bytes);
    }
    xpc_release(dictionary);
    return NULL;
}

/* The value of the element whose opening tag was just read, or NULL. */
static xpc_object_t xml_element(struct xml *xml, const struct tag *tag, int depth)
{
    static const char *const scalars[] = {"string", "integer", "real", "date", "data"};
    struct text text = {0};
    xpc_object_t value = NULL;
    size_t kind = 0;
    bool ok = false;

    if (depth > PLIST_DEPTH_MAX) {
        return NULL;
    }
    if (tag_is(tag, "dict")) {
        return tag->empty ? xpc_dictionary_create(NULL, NULL, 0) : xml_dictionary(xml, depth);
    }
    if (tag_is(tag, "array")) {
        return tag->empty ? xpc_array_create(NULL, 0) : xml_array(xml, depth);
    }
    if (tag_is(tag, "true") || tag_is(tag, "false")) {
        bool truth = tag_is(tag, "true");

        if (!tag->empty && !(xml_skip_misc(xml) && xml_close(xml, truth ? "true" : "false"))) {
            return NULL;
        }
        return xpc_bool_create(truth);
    }
    while (kind < 5 && !tag_is(tag, scalars[kind])) {
        kind++;
    }
    if (kind == 5 ||
        !(tag->empty ? text_append(&text, "", 0) : xml_text(xml, scalars[kind], &text))) {
        free(text.bytes);
        return NULL;
    }
    switch (kind) {
    case 0:
        value = xpc_string_create(text.bytes);
        ok = value != NULL;
        break;
    case 1:
        ok = integer_parse(text_trim(&text), &value);
        break;
    case 2:
        ok = real_parse(text_trim(&text), &value);
        break;
    case 3:
        ok = date_parse(text_trim(&text), &value);
        break;
    default:
        ok = data_parse(&text, &value);
        break;
    }
    free(text.bytes);
    return ok ? value : NULL;
}

static xpc_object_t xml_parse(const char *bytes, size_t length)
{
    struct xml xml = {bytes, bytes + length};
    struct tag tag;
    xpc_object_t value = NULL;
    bool wrapped;

    (void)xml_accept(&xml, "\xef\xbb\xbf");
    if (!xml_skip_misc(&xml) || !xml_tag(&xml, &tag) || tag.closing) {
        return NULL;
    }
    wrapped = tag_is(&tag, "plist");
    if (wrapped && (tag.empty || !xml_skip_misc(&xml) || !xml_tag(&xml, &tag) || tag.closing)) {
        return NULL;
    }
    value = xml_element(&xml, &tag, 0);
    if (value != NULL && wrapped && !(xml_skip_misc(&xml) && xml_close(&xml, "plist"))) {
        xpc_release(value);
        return NULL;
    }
    return value;
}

/* ---- Binary ------------------------------------------------------------- */

#define BINARY_MAGIC "bplist00"
#define BINARY_HEADER 8
#define BINARY_TRAILER 32

struct binary {
    const unsigned char *bytes;
    /* Where the objects end and the table of their offsets starts. */
    size_t table;
    size_t offset_size;
    size_t reference_size;
    uint64_t objects;
    /* Objects that may still be made. */
    uint64_t budget;
    /*
     * A value that is no container, by its number, once it is made. Such a value cannot be
     * changed, so every place that names it holds the one object: a list that names a long
     * string a thousand times takes the room of one string.
     */
    xpc_object_t *made;
    /* Bytes of keys that dictionaries may still copy. A dictionary has its own copy of a key. */
    uint64_t key_budget;
};

/* Keys of all dictionaries together, for each byte of the list. */
#define BINARY_KEY_FACTOR 16

static uint64_t big_endian(const unsigned char *bytes, size_t size)
{
    uint64_t value = 0;

    for (size_t i = 0; i < size; i++) {
        value = value << 8 | bytes[i];
    }
    return value;
}

/* The count in an object's first byte, or in the integer object after it.
 * Leaves `*at` at the contents, which hold `count` units of `unit` bytes. */
static bool binary_count(const struct binary *plist, size_t *at, size_t unit, size_t *count)
{
    uint64_t value = plist->bytes[*at] & 0x0f;

    (*at)++;
    if (value == 0x0f) {
        size_t size;

        if (*at >= plist->table || (plist->bytes[*at] & 0xf0) != 0x10 ||
            (plist->bytes[*at] & 0x0f) > 3) {
            return false;
        }
        size = (size_t)1 << (plist->bytes[*at] & 0x0f);
        (*at)++;
        if (size > plist->table - *at) {
            return false;
        }
        value = big_endian(plist->bytes + *at, size);
        *at += size;
    }
    if (value > (plist->table - *at) / unit) {
        return false;
    }
    *count = (size_t)value;
    return true;
}

/* A malloc'd C string from a string object, or NULL. */
static char *binary_string(const struct binary *plist, size_t at)
{
    struct text text = {0};
    unsigned char kind = plist->bytes[at] >> 4;
    size_t count;

    if ((kind != 5 && kind != 6 && kind != 7) ||
        !binary_count(plist, &at, kind == 6 ? 2 : 1, &count)) {
        return NULL;
    }
    if (kind != 6) {
        const char *bytes = (const char *)plist->bytes + at;

        if (count != 0 && memchr(bytes, '\0', count) != NULL) {
            return NULL;
        }
        return text_append(&text, bytes, count) ? text.bytes : NULL;
    }
    if (!text_append(&text, "", 0)) {
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        uint32_t scalar = (uint32_t)big_endian(plist->bytes + at + 2 * i, 2);

        if (scalar >= 0xd800 && scalar < 0xdc00 && i + 1 < count) {
            uint32_t low = (uint32_t)big_endian(plist->bytes + at + 2 * (i + 1), 2);

            if (low >= 0xdc00 && low < 0xe000) {
                scalar = 0x10000 + ((scalar - 0xd800) << 10) + (low - 0xdc00);
                i++;
            }
        }
        if (!text_append_scalar(&text, scalar)) {
            free(text.bytes);
            return NULL;
        }
    }
    return text.bytes;
}

/* The offset of the object a reference names. */
static bool binary_find(const struct binary *plist, uint64_t reference, size_t *at)
{
    uint64_t offset;

    if (reference >= plist->objects) {
        return false;
    }
    offset = big_endian(plist->bytes + plist->table + (size_t)reference * plist->offset_size,
                        plist->offset_size);
    if (offset < BINARY_HEADER || offset >= plist->table) {
        return false;
    }
    *at = (size_t)offset;
    return true;
}

static xpc_object_t binary_object(struct binary *plist, uint64_t reference, int depth);

static xpc_object_t binary_array(struct binary *plist, size_t at, int depth)
{
    xpc_object_t array;
    size_t count;

    if (!binary_count(plist, &at, plist->reference_size, &count)) {
        return NULL;
    }
    array = xpc_array_create(NULL, 0);
    for (size_t i = 0; array != NULL && i < count; i++) {
        xpc_object_t value = binary_object(
            plist, big_endian(plist->bytes + at + i * plist->reference_size, plist->reference_size),
            depth + 1);

        if (value == NULL) {
            xpc_release(array);
            return NULL;
        }
        xpc_array_append_value(array, value);
        xpc_release(value);
    }
    return array;
}

static xpc_object_t binary_dictionary(struct binary *plist, size_t at, int depth)
{
    xpc_object_t dictionary;
    size_t size = plist->reference_size;
    size_t count;

    if (!binary_count(plist, &at, 2 * size, &count)) {
        return NULL;
    }
    dictionary = xpc_dictionary_create(NULL, NULL, 0);
    for (size_t i = 0; dictionary != NULL && i < count; i++) {
        xpc_object_t value = NULL;
        char *key = NULL;
        size_t key_at;

        if (binary_find(plist, big_endian(plist->bytes + at + i * size, size), &key_at)) {
            key = binary_string(plist, key_at);
        }
        if (key != NULL) {
            size_t length = strlen(key) + 1;

            if (length <= plist->key_budget) {
                plist->key_budget -= length;
                value = binary_object(
                    plist, big_endian(plist->bytes + at + (count + i) * size, size), depth + 1);
            }
        }
        if (value == NULL) {
            free(key);
            xpc_release(dictionary);
            return NULL;
        }
        xpc_dictionary_set_value(dictionary, key, value);
        xpc_release(value);
        free(key);
    }
    return dictionary;
}

static bool binary_real(const struct binary *plist, size_t at, double *value)
{
    size_t size = (size_t)1 << (plist->bytes[at] & 0x0f);
    uint64_t bits;

    if ((size != 4 && size != 8) || size > plist->table - at - 1) {
        return false;
    }
    bits = big_endian(plist->bytes + at + 1, size);
    if (size == 4) {
        uint32_t narrow = (uint32_t)bits;
        float single;

        memcpy(&single, &narrow, sizeof(single));
        *value = (double)single;
    }
    else {
        memcpy(value, &bits, sizeof(*value));
    }
    return true;
}

static xpc_object_t binary_integer(const struct binary *plist, size_t at)
{
    size_t power = plist->bytes[at] & 0x0f;
    size_t size;
    uint64_t value;

    if (power > 4) {
        return NULL;
    }
    size = (size_t)1 << power;
    at++;
    if (size > plist->table - at) {
        return NULL;
    }
    if (size == 16) {
        uint64_t high = big_endian(plist->bytes + at, 8);

        value = big_endian(plist->bytes + at + 8, 8);
        if (high == 0) {
            return value > INT64_MAX ? xpc_uint64_create(value) : xpc_int64_create((int64_t)value);
        }
        return high == UINT64_MAX && value > INT64_MAX ? xpc_int64_create((int64_t)value) : NULL;
    }
    /* Only the eight-byte form carries a sign. */
    value = big_endian(plist->bytes + at, size);
    return xpc_int64_create((int64_t)value);
}

static xpc_object_t binary_object(struct binary *plist, uint64_t reference, int depth)
{
    xpc_object_t value = NULL;
    double real;
    size_t count;
    size_t at;
    char *string;

    if (depth > PLIST_DEPTH_MAX || plist->budget == 0 || !binary_find(plist, reference, &at)) {
        return NULL;
    }
    plist->budget--;
    if (plist->made[reference] != NULL) {
        return xpc_retain(plist->made[reference]);
    }
    switch (plist->bytes[at] >> 4) {
    case 0x0:
        value = plist->bytes[at] == 0x08   ? xpc_bool_create(false)
                : plist->bytes[at] == 0x09 ? xpc_bool_create(true)
                                           : NULL;
        break;
    case 0x1:
        value = binary_integer(plist, at);
        break;
    case 0x2:
        value = binary_real(plist, at, &real) ? xpc_double_create(real) : NULL;
        break;
    case 0x3:
        if (plist->bytes[at] != 0x33 || !binary_real(plist, at, &real) ||
            !date_from_seconds(real, &value)) {
            value = NULL;
        }
        break;
    case 0x4:
        value =
            binary_count(plist, &at, 1, &count) ? xpc_data_create(plist->bytes + at, count) : NULL;
        break;
    case 0x5:
    case 0x6:
    case 0x7:
        string = binary_string(plist, at);
        value = string != NULL ? xpc_string_create(string) : NULL;
        free(string);
        break;
    case 0xa:
        /* A container is made for each place that names it: its holder may change it. */
        return binary_array(plist, at, depth);
    case 0xd:
        return binary_dictionary(plist, at, depth);
    default:
        return NULL;
    }
    if (value != NULL) {
        plist->made[reference] = xpc_retain(value);
    }
    return value;
}

static xpc_object_t binary_parse(const unsigned char *bytes, size_t length)
{
    const unsigned char *trailer;
    struct binary plist = {.bytes = bytes};
    xpc_object_t top;
    uint64_t table;

    if (length < BINARY_HEADER + BINARY_TRAILER) {
        return NULL;
    }
    trailer = bytes + length - BINARY_TRAILER;
    plist.offset_size = trailer[6];
    plist.reference_size = trailer[7];
    plist.objects = big_endian(trailer + 8, 8);
    table = big_endian(trailer + 24, 8);
    if (plist.offset_size == 0 || plist.offset_size > 8 || plist.reference_size == 0 ||
        plist.reference_size > 8 || table < BINARY_HEADER || table > length - BINARY_TRAILER ||
        plist.objects > (length - BINARY_TRAILER - (size_t)table) / plist.offset_size) {
        return NULL;
    }
    plist.table = (size_t)table;
    /* A list written without sharing has fewer objects than bytes; sharing
     * that expands to more than this is an attack, not a property list. */
    plist.budget = (uint64_t)length * 4;
    plist.key_budget = (uint64_t)length * BINARY_KEY_FACTOR;
    /* No more objects than the table has offsets, which is fewer than the list has bytes. */
    plist.made = calloc((size_t)plist.objects + 1, sizeof(*plist.made));
    if (plist.made == NULL) {
        return NULL;
    }
    top = binary_object(&plist, big_endian(trailer + 16, 8), 0);
    for (uint64_t i = 0; i < plist.objects; i++) {
        xpc_release(plist.made[i]);
    }
    free(plist.made);
    return top;
}

xpc_object_t xpc_create_from_plist(const void *data, size_t length)
{
    if (data == NULL) {
        return NULL;
    }
    if (length >= BINARY_HEADER && memcmp(data, BINARY_MAGIC, BINARY_HEADER) == 0) {
        return binary_parse(data, length);
    }
    return xml_parse(data, length);
}
