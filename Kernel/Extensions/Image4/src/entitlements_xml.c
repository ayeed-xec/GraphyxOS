/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// Bounds-checked reader for the XML entitlements blob (entitlements_xml.h).
// The grammar is the property list subset entitlements use: an optional XML
// declaration and plist DOCTYPE, an optional <plist> wrapper, and one <dict>
// of <key> and value elements (<true/>, <false/>, <string>, <integer>,
// <dict>, <array>). Comments and entity references are refused. Duplicate
// keys, more than GRAP_ENTITLEMENT_MAX_KEYS keys, more than
// GRAP_ENTITLEMENT_MAX_NODES elements, nesting deeper than
// GRAP_ENTITLEMENT_MAX_DEPTH or text longer than GRAP_ENTITLEMENT_MAX_TEXT
// are refused.

#include "../include/entitlements_xml.h"

#include <string.h>

#define ENT_BLOB_MAGIC 0xfade7171u
#define ENT_BLOB_HEADER 8u
#define ENT_INTEGER_MAX 32u

struct scan {
    const char *p;
    const char *end;
};

struct lookup {
    const char *name;
    size_t name_length;
    int wanted;
    int found;
    struct grap_entitlement_value *value;
};

struct limits {
    unsigned depth;
    unsigned nodes;
    unsigned keys;
};

static int have(const struct scan *s, size_t count)
{
    return count <= (size_t)(s->end - s->p);
}

static int at(const struct scan *s, const char *text, size_t length)
{
    return have(s, length) && memcmp(s->p, text, length) == 0;
}

static int lit(const struct scan *s, const char *text)
{
    return at(s, text, strlen(text));
}

static int eat_lit(struct scan *s, const char *text)
{
    size_t length = strlen(text);

    if (!at(s, text, length)) {
        return 0;
    }
    s->p += length;
    return 1;
}

static int is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int name_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
           c == ':' || c == '-' || c == '.';
}

static int skip_space(struct scan *s)
{
    for (;;) {
        while (s->p < s->end && is_space(*s->p)) {
            s->p++;
        }
        if (!lit(s, "<!--")) {
            return GRAP_ENTITLEMENTS_OK;
        }
        s->p += 4;
        for (;;) {
            if (!have(s, 3)) {
                return GRAP_ENTITLEMENTS_INVALID;
            }
            if (at(s, "-->", 3)) {
                s->p += 3;
                break;
            }
            s->p++;
        }
    }
}

/* Reads a tag or attribute name at *s; returns its length or 0. */
static size_t read_name(struct scan *s, const char **start)
{
    *start = s->p;
    while (s->p < s->end && name_char(*s->p)) {
        s->p++;
    }
    return (size_t)(s->p - *start);
}

/* After a tag name: attributes, then '>' or "/>". */
static int read_tag_tail(struct scan *s, int *self_close)
{
    *self_close = 0;
    for (;;) {
        if (skip_space(s) != GRAP_ENTITLEMENTS_OK) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        if (eat_lit(s, "/>")) {
            *self_close = 1;
            return GRAP_ENTITLEMENTS_OK;
        }
        if (eat_lit(s, ">")) {
            return GRAP_ENTITLEMENTS_OK;
        }
        const char *attribute;

        if (read_name(s, &attribute) == 0 || skip_space(s) != GRAP_ENTITLEMENTS_OK ||
            !eat_lit(s, "=") || skip_space(s) != GRAP_ENTITLEMENTS_OK || !have(s, 1) ||
            (*s->p != '"' && *s->p != '\'')) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        char quote = *s->p++;

        while (s->p < s->end && *s->p != quote) {
            if (*s->p == '<') {
                return GRAP_ENTITLEMENTS_INVALID;
            }
            s->p++;
        }
        if (s->p == s->end) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        s->p++;
    }
}

/* Reads '<name ...>' or '<name/>', reporting 1 when self-closing. */
static int open_tag(struct scan *s, const char *name, size_t length, int *self_close)
{
    const char *start;
    size_t got;

    if (!have(s, 1) || s->p[0] != '<' || (have(s, 2) && s->p[1] == '/')) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    s->p++;
    got = read_name(s, &start);
    if (got != length || memcmp(start, name, length) != 0) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    return read_tag_tail(s, self_close);
}

static int close_tag(struct scan *s, const char *name, size_t length)
{
    if (skip_space(s) != GRAP_ENTITLEMENTS_OK || !eat_lit(s, "</") || !at(s, name, length)) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    s->p += length;
    if (skip_space(s) != GRAP_ENTITLEMENTS_OK || !eat_lit(s, ">")) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    return GRAP_ENTITLEMENTS_OK;
}

/* Reads element text up to the next '<'. Entity references and control
 * bytes other than whitespace are refused. */
static int read_text(struct scan *s, const char **text, size_t *length)
{
    const char *start = s->p;

    while (s->p < s->end && *s->p != '<') {
        unsigned char c = (unsigned char)*s->p;

        if (c == '&' || (c < 0x20 && c != '\t' && c != '\r' && c != '\n') || c == 0x7f) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        if ((size_t)(s->p - start) >= GRAP_ENTITLEMENT_MAX_TEXT) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        s->p++;
    }
    *text = start;
    *length = (size_t)(s->p - start);
    return GRAP_ENTITLEMENTS_OK;
}

static int parse_key(struct scan *s, const char **key, size_t *key_length)
{
    int self_close;

    if (open_tag(s, "key", 3, &self_close) != GRAP_ENTITLEMENTS_OK || self_close) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (read_text(s, key, key_length) != GRAP_ENTITLEMENTS_OK || *key_length == 0) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    return close_tag(s, "key", 3);
}

static int skip_value(struct scan *s, unsigned depth);

/* Structurally skips one already validated value element inside [first, end). */
static int skip_value(struct scan *s, unsigned depth)
{
    const char *start;
    size_t length;
    int self_close;

    if (depth > GRAP_ENTITLEMENT_MAX_DEPTH || !have(s, 1) || s->p[0] != '<' ||
        (have(s, 2) && s->p[1] == '/')) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    s->p++;
    length = read_name(s, &start);
    if (length == 0 || read_tag_tail(s, &self_close) != GRAP_ENTITLEMENTS_OK) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (length == 4 && memcmp(start, "true", 4) == 0) {
        return self_close ? GRAP_ENTITLEMENTS_OK : GRAP_ENTITLEMENTS_INVALID;
    }
    if (length == 5 && memcmp(start, "false", 5) == 0) {
        return self_close ? GRAP_ENTITLEMENTS_OK : GRAP_ENTITLEMENTS_INVALID;
    }
    if (self_close) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (length == 6 && memcmp(start, "string", 6) == 0) {
        while (s->p < s->end && *s->p != '<') {
            s->p++;
        }
        return close_tag(s, "string", 6);
    }
    if (length == 7 && memcmp(start, "integer", 7) == 0) {
        while (s->p < s->end && *s->p != '<') {
            s->p++;
        }
        return close_tag(s, "integer", 7);
    }
    if (length == 4 && memcmp(start, "dict", 4) == 0) {
        if (depth >= GRAP_ENTITLEMENT_MAX_DEPTH) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        for (;;) {
            const char *key;
            size_t key_length;

            if (skip_space(s) != GRAP_ENTITLEMENTS_OK) {
                return GRAP_ENTITLEMENTS_INVALID;
            }
            if (eat_lit(s, "</dict>")) {
                return GRAP_ENTITLEMENTS_OK;
            }
            if (parse_key(s, &key, &key_length) != GRAP_ENTITLEMENTS_OK ||
                skip_space(s) != GRAP_ENTITLEMENTS_OK ||
                skip_value(s, depth + 1) != GRAP_ENTITLEMENTS_OK) {
                return GRAP_ENTITLEMENTS_INVALID;
            }
        }
    }
    if (length == 5 && memcmp(start, "array", 5) == 0) {
        if (depth >= GRAP_ENTITLEMENT_MAX_DEPTH) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        for (;;) {
            if (skip_space(s) != GRAP_ENTITLEMENTS_OK) {
                return GRAP_ENTITLEMENTS_INVALID;
            }
            if (eat_lit(s, "</array>")) {
                return GRAP_ENTITLEMENTS_OK;
            }
            if (skip_value(s, depth + 1) != GRAP_ENTITLEMENTS_OK) {
                return GRAP_ENTITLEMENTS_INVALID;
            }
        }
    }
    return GRAP_ENTITLEMENTS_INVALID;
}

static int parse_value(struct scan *s, struct limits *limits, int top, struct lookup *lookup,
                       struct grap_entitlement_value *value);

/* Reports 1 when key already appears among the entries in [first, key_start),
 * 0 when it does not, -1 on a malformed prefix. */
static int key_seen(const char *first, const char *key_start, const char *key, size_t key_length)
{
    struct scan prefix = {first, key_start};

    while (prefix.p < prefix.end) {
        const char *seen;
        size_t seen_length;

        if (skip_space(&prefix) != GRAP_ENTITLEMENTS_OK || prefix.p == prefix.end) {
            return prefix.p == prefix.end && skip_space(&prefix) == GRAP_ENTITLEMENTS_OK ? 0 : -1;
        }
        if (parse_key(&prefix, &seen, &seen_length) != GRAP_ENTITLEMENTS_OK) {
            return -1;
        }
        if (seen_length == key_length && memcmp(seen, key, key_length) == 0) {
            return 1;
        }
        if (skip_space(&prefix) != GRAP_ENTITLEMENTS_OK ||
            skip_value(&prefix, 0) != GRAP_ENTITLEMENTS_OK) {
            return -1;
        }
    }
    return 0;
}

static int parse_dict_body(struct scan *s, struct limits *limits, int top, struct lookup *lookup)
{
    const char *first = s->p;

    for (;;) {
        const char *key_start;
        const char *key;
        size_t key_length;

        if (skip_space(s) != GRAP_ENTITLEMENTS_OK) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        if (lit(s, "</dict>")) {
            return GRAP_ENTITLEMENTS_OK;
        }
        key_start = s->p;
        if (parse_key(s, &key, &key_length) != GRAP_ENTITLEMENTS_OK) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        if (++limits->keys > GRAP_ENTITLEMENT_MAX_KEYS) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        int seen = key_seen(first, key_start, key, key_length);

        if (seen != 0) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        if (skip_space(s) != GRAP_ENTITLEMENTS_OK) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        int selected = top && lookup != NULL && lookup->wanted &&
                       key_length == lookup->name_length &&
                       memcmp(key, lookup->name, key_length) == 0;

        if (parse_value(s, limits, 0, selected ? lookup : NULL, selected ? lookup->value : NULL) !=
            GRAP_ENTITLEMENTS_OK) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        if (selected) {
            lookup->found = 1;
        }
    }
}

static int parse_value(struct scan *s, struct limits *limits, int top, struct lookup *lookup,
                       struct grap_entitlement_value *value)
{
    const char *start;
    size_t length;
    int self_close;
    struct grap_entitlement_value ignored;

    if (!have(s, 1) || s->p[0] != '<' || (have(s, 2) && s->p[1] == '/')) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (++limits->nodes > GRAP_ENTITLEMENT_MAX_NODES) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    s->p++;
    length = read_name(s, &start);
    if (length == 0 || read_tag_tail(s, &self_close) != GRAP_ENTITLEMENTS_OK) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (value == NULL) {
        value = &ignored;
    }
    value->kind = GRAP_ENTITLEMENT_OTHER;
    value->string = NULL;
    value->length = 0;
    if (length == 4 && memcmp(start, "true", 4) == 0) {
        if (!self_close) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        value->kind = GRAP_ENTITLEMENT_TRUE;
        return GRAP_ENTITLEMENTS_OK;
    }
    if (length == 5 && memcmp(start, "false", 5) == 0) {
        if (!self_close) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        value->kind = GRAP_ENTITLEMENT_FALSE;
        return GRAP_ENTITLEMENTS_OK;
    }
    if (self_close) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (length == 6 && memcmp(start, "string", 6) == 0) {
        if (read_text(s, &value->string, &value->length) != GRAP_ENTITLEMENTS_OK) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        value->kind = GRAP_ENTITLEMENT_STRING;
        return close_tag(s, "string", 6);
    }
    if (length == 4 && memcmp(start, "dict", 4) == 0) {
        if (limits->depth >= GRAP_ENTITLEMENT_MAX_DEPTH) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        limits->depth++;
        int result = parse_dict_body(s, limits, top, lookup);

        limits->depth--;
        if (result != GRAP_ENTITLEMENTS_OK) {
            return result;
        }
        return close_tag(s, "dict", 4);
    }
    if (length == 5 && memcmp(start, "array", 5) == 0) {
        if (limits->depth >= GRAP_ENTITLEMENT_MAX_DEPTH) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        limits->depth++;
        for (;;) {
            if (skip_space(s) != GRAP_ENTITLEMENTS_OK) {
                limits->depth--;
                return GRAP_ENTITLEMENTS_INVALID;
            }
            if (eat_lit(s, "</array>")) {
                break;
            }
            if (parse_value(s, limits, 0, NULL, NULL) != GRAP_ENTITLEMENTS_OK) {
                limits->depth--;
                return GRAP_ENTITLEMENTS_INVALID;
            }
        }
        limits->depth--;
        return GRAP_ENTITLEMENTS_OK;
    }
    if (length == 7 && memcmp(start, "integer", 7) == 0) {
        const char *text;
        size_t text_length;
        size_t digits;

        if (read_text(s, &text, &text_length) != GRAP_ENTITLEMENTS_OK || text_length == 0 ||
            text_length > ENT_INTEGER_MAX) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        digits = (text[0] == '-') ? 1 : 0;
        if (digits == text_length) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        for (; digits < text_length; digits++) {
            if (text[digits] < '0' || text[digits] > '9') {
                return GRAP_ENTITLEMENTS_INVALID;
            }
        }
        return close_tag(s, "integer", 7);
    }
    return GRAP_ENTITLEMENTS_INVALID;
}

static int parse_document(const char *xml, size_t length, struct lookup *lookup)
{
    struct scan s = {xml, xml + length};
    struct limits limits = {0, 0, 0};
    int self_close;
    int wrapped = 0;

    if (lit(&s, "<?xml")) {
        int closed = 0;

        s.p += 5;
        while (s.p < s.end) {
            if (eat_lit(&s, "?>")) {
                closed = 1;
                break;
            }
            if (*s.p == '<') {
                return GRAP_ENTITLEMENTS_INVALID;
            }
            s.p++;
        }
        if (!closed) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
    }
    if (skip_space(&s) != GRAP_ENTITLEMENTS_OK) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (lit(&s, "<!DOCTYPE")) {
        int closed = 0;

        s.p += 9;
        while (s.p < s.end) {
            if (*s.p == '[') {
                return GRAP_ENTITLEMENTS_INVALID;
            }
            if (*s.p == '>') {
                s.p++;
                closed = 1;
                break;
            }
            s.p++;
        }
        if (!closed) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
    }
    if (skip_space(&s) != GRAP_ENTITLEMENTS_OK) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (lit(&s, "<plist")) {
        if (open_tag(&s, "plist", 5, &self_close) != GRAP_ENTITLEMENTS_OK || self_close ||
            skip_space(&s) != GRAP_ENTITLEMENTS_OK) {
            return GRAP_ENTITLEMENTS_INVALID;
        }
        wrapped = 1;
    }
    if (open_tag(&s, "dict", 4, &self_close) != GRAP_ENTITLEMENTS_OK || self_close) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    limits.nodes = 1;
    limits.depth = 1;
    if (parse_dict_body(&s, &limits, 1, lookup) != GRAP_ENTITLEMENTS_OK ||
        close_tag(&s, "dict", 4) != GRAP_ENTITLEMENTS_OK) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (wrapped && close_tag(&s, "plist", 5) != GRAP_ENTITLEMENTS_OK) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (skip_space(&s) != GRAP_ENTITLEMENTS_OK || s.p != s.end) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    return GRAP_ENTITLEMENTS_OK;
}

static uint32_t load32_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int parse_blob(const void *blob, size_t blob_length, struct lookup *lookup)
{
    const uint8_t *bytes = blob;
    uint32_t magic;
    uint32_t total;

    if (bytes == NULL || blob_length < ENT_BLOB_HEADER || blob_length > GRAP_ENTITLEMENT_MAX_BLOB) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    magic = load32_be(bytes);
    total = load32_be(bytes + 4);
    if (magic != ENT_BLOB_MAGIC || total < ENT_BLOB_HEADER + 1 || total > blob_length ||
        total > GRAP_ENTITLEMENT_MAX_BLOB) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    return parse_document((const char *)bytes + ENT_BLOB_HEADER, (size_t)total - ENT_BLOB_HEADER,
                          lookup);
}

int grap_entitlements_blob_parse(const void *blob, size_t blob_length)
{
    return parse_blob(blob, blob_length, NULL);
}

int grap_entitlements_lookup(const void *blob, size_t blob_length, const char *name,
                             struct grap_entitlement_value *out)
{
    struct grap_entitlement_value ignored;
    struct lookup lookup = {0, 0, 0, 0, NULL};

    if (name == NULL) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    lookup.name = name;
    lookup.name_length = strlen(name);
    lookup.wanted = lookup.name_length > 0 && lookup.name_length <= GRAP_ENTITLEMENT_MAX_TEXT;
    lookup.value = out != NULL ? out : &ignored;
    int result = parse_blob(blob, blob_length, lookup.wanted ? &lookup : NULL);

    if (result != GRAP_ENTITLEMENTS_OK) {
        return GRAP_ENTITLEMENTS_INVALID;
    }
    if (!lookup.wanted || !lookup.found) {
        return GRAP_ENTITLEMENTS_ABSENT;
    }
    return GRAP_ENTITLEMENTS_OK;
}
