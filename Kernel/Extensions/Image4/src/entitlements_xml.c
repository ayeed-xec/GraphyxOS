/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
//
// Bounds-checked reader for the XML entitlements blob (entitlements_xml.h).
// Every limit is a hard refusal, and the key table that refuses duplicate keys
// is a fixed open-addressed hash table, so a dictionary of 256 keys parses in
// linear time. The one allocation is of a fixed size: the table and the key in
// hand are 3 KiB, too much for a kernel stack of 16 KiB.

#if defined(KERNEL)
#include <IOKit/IOLib.h>
#else
#include <stdlib.h>
#endif
#include <string.h>

#include "../include/entitlements_xml.h"

#define ENT_BLOB_MAGIC 0xfade7171u
#define ENT_BLOB_HEADER 8u
#define ENT_INTEGER_MAX 32u
#define ENT_HASH_SLOTS (ENTITLEMENTS_MAX_KEYS * 2u)
#define ENT_HASH_MASK (ENT_HASH_SLOTS - 1u)
#define ENT_SEEN_OFFSET_BITS 14u
#define ENT_SEEN_OFFSET_MASK ((1u << ENT_SEEN_OFFSET_BITS) - 1u)

enum text_charset { TEXT_PLAIN, TEXT_REAL, TEXT_DATE, TEXT_BASE64 };

struct scan {
    const char *p;
    const char *end;
};

/* One limits block per parse: the key table is shared by every dictionary in
 * the document (total keys are bounded by ENTITLEMENTS_MAX_KEYS) and entries
 * carry the dictionary's scope id, so sibling dictionaries do not collide. */
struct limits {
    const char *origin;
    const char *end;
    size_t depth;
    size_t keys;
    size_t nodes;
    size_t unseen; /* inside a value the walk does not enter */
    entitlements_visit_t visit;
    void *context;
    char key[ENTITLEMENTS_MAX_TEXT + 1];
    uint32_t seen[ENT_HASH_SLOTS];
};

#if defined(KERNEL)
static struct limits *limits_new(void)
{
    return IOMallocType(struct limits);
}

static void limits_free(struct limits *limits)
{
    IOFreeType(limits, struct limits);
}
#else
static struct limits *limits_new(void)
{
    return calloc(1, sizeof(struct limits));
}

static void limits_free(struct limits *limits)
{
    free(limits);
}
#endif

struct lookup {
    const char *name;
    size_t name_length;
    int found;
    struct entitlement_value *value;
};

static uint32_t load32_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int lit(const struct scan *s, const char *text)
{
    size_t n = strlen(text);

    return (size_t)(s->end - s->p) >= n && memcmp(s->p, text, n) == 0;
}

static int name_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-' || c == '.';
}

/* Skips whitespace and comments between elements. */
static int skip_space(struct scan *s)
{
    for (;;) {
        while (s->p < s->end && is_space(*s->p)) {
            s->p++;
        }
        if (!lit(s, "<!--")) {
            return ENTITLEMENTS_OK;
        }
        s->p += 4;
        while (s->p < s->end && !lit(s, "-->")) {
            s->p++;
        }
        if (s->p >= s->end) {
            return ENTITLEMENTS_INVALID;
        }
        s->p += 3;
    }
}

/* Reads '<name ...>' or '<name/>' (no attributes); opens the element. */
static int open_tag(struct scan *s, char *name, size_t name_size, size_t *name_length,
                    int *self_close)
{
    size_t n = 0;

    if (s->p >= s->end || *s->p != '<') {
        return ENTITLEMENTS_INVALID;
    }
    s->p++;
    while (s->p < s->end && name_char(*s->p)) {
        if (n + 1 >= name_size) {
            return ENTITLEMENTS_INVALID;
        }
        name[n++] = *s->p++;
    }
    if (n == 0) {
        return ENTITLEMENTS_INVALID;
    }
    name[n] = '\0';
    for (;;) {
        while (s->p < s->end && is_space(*s->p)) {
            s->p++;
        }
        if (s->p >= s->end) {
            return ENTITLEMENTS_INVALID;
        }
        if (*s->p == '>') {
            s->p++;
            *self_close = 0;
            *name_length = n;
            return ENTITLEMENTS_OK;
        }
        if (*s->p == '/' && s->p + 1 < s->end && s->p[1] == '>') {
            s->p += 2;
            *self_close = 1;
            *name_length = n;
            return ENTITLEMENTS_OK;
        }
        /* An attribute such as plist's version="1.0"; its value carries no '<'. */
        if (!name_char(*s->p)) {
            return ENTITLEMENTS_INVALID;
        }
        while (s->p < s->end && name_char(*s->p)) {
            s->p++;
        }
        while (s->p < s->end && is_space(*s->p)) {
            s->p++;
        }
        if (s->p >= s->end || *s->p != '=') {
            return ENTITLEMENTS_INVALID;
        }
        s->p++;
        while (s->p < s->end && is_space(*s->p)) {
            s->p++;
        }
        if (s->p >= s->end || (*s->p != '"' && *s->p != '\'')) {
            return ENTITLEMENTS_INVALID;
        }
        {
            char quote = *s->p++;

            while (s->p < s->end && *s->p != quote) {
                if (*s->p == '<') {
                    return ENTITLEMENTS_INVALID;
                }
                s->p++;
            }
            if (s->p >= s->end) {
                return ENTITLEMENTS_INVALID;
            }
            s->p++;
        }
    }
}

static int close_tag(struct scan *s, const char *name)
{
    size_t n = strlen(name);

    if (!lit(s, "</")) {
        return ENTITLEMENTS_INVALID;
    }
    s->p += 2;
    if ((size_t)(s->end - s->p) < n || memcmp(s->p, name, n) != 0) {
        return ENTITLEMENTS_INVALID;
    }
    s->p += n;
    while (s->p < s->end && is_space(*s->p)) {
        s->p++;
    }
    if (s->p >= s->end || *s->p != '>') {
        return ENTITLEMENTS_INVALID;
    }
    s->p++;
    return ENTITLEMENTS_OK;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static int xml_char(uint32_t cp)
{
    return cp == 0x9u || cp == 0xau || cp == 0xdu || (cp >= 0x20u && cp <= 0xd7ffu) ||
           (cp >= 0xe000u && cp <= 0xfffdu) || (cp >= 0x10000u && cp <= 0x10ffffu);
}

static int utf8_encode(uint32_t cp, unsigned char out[4])
{
    if (cp < 0x80u) {
        out[0] = (unsigned char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (unsigned char)(0xc0u | (cp >> 6));
        out[1] = (unsigned char)(0x80u | (cp & 0x3fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (unsigned char)(0xe0u | (cp >> 12));
        out[1] = (unsigned char)(0x80u | ((cp >> 6) & 0x3fu));
        out[2] = (unsigned char)(0x80u | (cp & 0x3fu));
        return 3;
    }
    out[0] = (unsigned char)(0xf0u | (cp >> 18));
    out[1] = (unsigned char)(0x80u | ((cp >> 12) & 0x3fu));
    out[2] = (unsigned char)(0x80u | ((cp >> 6) & 0x3fu));
    out[3] = (unsigned char)(0x80u | (cp & 0x3fu));
    return 4;
}

/* Decodes one text unit at *pp: a raw XML character, or a predefined or
 * numeric character reference. Returns 1..4 bytes written to out, or -1. */
static int decode_unit(const char **pp, const char *end, unsigned char out[4])
{
    const char *p = *pp;
    const char *q;
    const char *semi;
    unsigned char c;
    size_t max = 0;
    uint32_t cp = 0;
    size_t i;

    if (p >= end) {
        return -1;
    }
    c = (unsigned char)*p;
    if (c != '&') {
        if ((c < 0x20u && c != '\t' && c != '\n' && c != '\r') || c == 0x7fu || c == '<') {
            return -1;
        }
        out[0] = c;
        *pp = p + 1;
        return 1;
    }
    q = p + 1;
    while (q + max < end && max < 12 && q[max] != ';' && q[max] != '<' && q[max] != '&') {
        max++;
    }
    if (q + max >= end || q[max] != ';' || max == 0) {
        return -1;
    }
    semi = q + max;
    if (max == 3 && memcmp(q, "amp", 3) == 0) {
        out[0] = '&';
        *pp = semi + 1;
        return 1;
    }
    if (max == 2 && memcmp(q, "lt", 2) == 0) {
        out[0] = '<';
        *pp = semi + 1;
        return 1;
    }
    if (max == 2 && memcmp(q, "gt", 2) == 0) {
        out[0] = '>';
        *pp = semi + 1;
        return 1;
    }
    if (max == 4 && memcmp(q, "quot", 4) == 0) {
        out[0] = '"';
        *pp = semi + 1;
        return 1;
    }
    if (max == 4 && memcmp(q, "apos", 4) == 0) {
        out[0] = '\'';
        *pp = semi + 1;
        return 1;
    }
    if (q[0] != '#') {
        return -1;
    }
    i = 1;
    if (i < max && (q[i] == 'x' || q[i] == 'X')) {
        size_t digits = 0;

        for (i++; i < max; i++) {
            int v = hex_value(q[i]);

            if (v < 0 || cp > 0x10ffffu) {
                return -1;
            }
            cp = (cp << 4) | (uint32_t)v;
            digits++;
        }
        if (digits == 0) {
            return -1;
        }
    }
    else {
        size_t digits = 0;

        for (; i < max; i++) {
            if (q[i] < '0' || q[i] > '9' || cp > 0x10ffffu) {
                return -1;
            }
            cp = cp * 10u + (uint32_t)(q[i] - '0');
            digits++;
        }
        if (digits == 0) {
            return -1;
        }
    }
    if (!xml_char(cp)) {
        return -1;
    }
    *pp = semi + 1;
    return utf8_encode(cp, out);
}

static int text_char_allowed(enum text_charset charset, unsigned char c)
{
    switch (charset) {
    case TEXT_PLAIN:
        return 1;
    case TEXT_REAL:
        return (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.' || c == 'e' || c == 'E';
    case TEXT_DATE:
        return (c >= '0' && c <= '9') || c == '-' || c == ':' || c == '.' || c == 'T' || c == 'Z' ||
               c == '+';
    case TEXT_BASE64:
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
               c == '+' || c == '/' || c == '=' || is_space((char)c);
    }
    return 0;
}

/* Reads decoded character data up to '<'. out may be NULL to validate only. */
/* Tells the walk, if this parse is one, what was met. */
static int tell(const struct limits *limits, enum entitlement_event event, const char *text,
                size_t length)
{
    if (limits->visit == NULL || limits->unseen != 0) {
        return ENTITLEMENTS_OK;
    }
    return limits->visit(limits->context, event, text, length);
}

static int read_text(struct scan *s, char *out, size_t capacity, size_t *length,
                     enum text_charset charset)
{
    size_t n = 0;

    while (s->p < s->end && *s->p != '<') {
        unsigned char unit[4];
        int got = decode_unit(&s->p, s->end, unit);
        int i;

        if (got < 0) {
            return ENTITLEMENTS_INVALID;
        }
        for (i = 0; i < got; i++) {
            if (!text_char_allowed(charset, unit[i])) {
                return ENTITLEMENTS_INVALID;
            }
            if (n >= ENTITLEMENTS_MAX_TEXT || (out != NULL && n >= capacity)) {
                return ENTITLEMENTS_INVALID;
            }
            if (out != NULL) {
                out[n] = (char)unit[i];
            }
            n++;
        }
    }
    if (s->p >= s->end) {
        return ENTITLEMENTS_INVALID;
    }
    *length = n;
    return ENTITLEMENTS_OK;
}

/* Compares the raw key text at raw (ending at '<') with a decoded key. */
static int text_equals(const char *raw, const char *end, const char *want, size_t want_length)
{
    const char *p = raw;
    size_t at = 0;

    while (p < end && *p != '<') {
        unsigned char unit[4];
        int got = decode_unit(&p, end, unit);
        int i;

        if (got < 0) {
            return 0;
        }
        for (i = 0; i < got; i++) {
            if (at >= want_length || (unsigned char)want[at] != unit[i]) {
                return 0;
            }
            at++;
        }
    }
    return at == want_length;
}

static uint32_t text_hash(const char *text, size_t length)
{
    uint32_t hash = 2166136261u;
    size_t i;

    for (i = 0; i < length; i++) {
        hash ^= (uint8_t)text[i];
        hash *= 16777619u;
    }
    return hash;
}

/* Returns 1 when key is a duplicate in this dictionary scope, 0 when it was
 * inserted, -1 when the offset cannot be encoded. */
static int key_seen(struct limits *limits, uint32_t scope, size_t offset, const char *key,
                    size_t length)
{
    uint32_t at = text_hash(key, length) & ENT_HASH_MASK;
    uint32_t packed;

    if (offset + 1u > ENT_SEEN_OFFSET_MASK) {
        return -1;
    }
    packed = (scope << ENT_SEEN_OFFSET_BITS) | (uint32_t)(offset + 1u);
    for (;;) {
        uint32_t entry = limits->seen[at];

        if (entry == 0) {
            limits->seen[at] = packed;
            return 0;
        }
        if ((entry >> ENT_SEEN_OFFSET_BITS) == scope) {
            const char *raw = limits->origin + (entry & ENT_SEEN_OFFSET_MASK) - 1u;

            if (text_equals(raw, limits->end, key, length)) {
                return 1;
            }
        }
        at = (at + 1u) & ENT_HASH_MASK;
    }
}

static int parse_value(struct scan *s, struct limits *limits, struct entitlement_value *value);

static int parse_dict_body(struct scan *s, struct limits *limits, int top, struct lookup *lookup,
                           uint32_t scope)
{
    for (;;) {
        char name[8];
        size_t name_length = 0;
        size_t length = 0;
        const char *raw;
        int self_close = 0;
        int match = 0;
        int ok;

        if (skip_space(s) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        if (lit(s, "</")) {
            return ENTITLEMENTS_OK;
        }
        if (s->p >= s->end || limits->keys >= ENTITLEMENTS_MAX_KEYS) {
            return ENTITLEMENTS_INVALID;
        }
        ok = open_tag(s, name, sizeof(name), &name_length, &self_close);
        if (ok != ENTITLEMENTS_OK || self_close || name_length != 3 ||
            memcmp(name, "key", 3) != 0) {
            return ENTITLEMENTS_INVALID;
        }
        raw = s->p;
        ok = read_text(s, limits->key, ENTITLEMENTS_MAX_TEXT, &length, TEXT_PLAIN);
        if (ok != ENTITLEMENTS_OK || length == 0) {
            return ENTITLEMENTS_INVALID;
        }
        if (close_tag(s, "key") != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        limits->key[length] = '\0';
        limits->keys++;
        if (key_seen(limits, scope, (size_t)(raw - limits->origin), limits->key, length) != 0) {
            return ENTITLEMENTS_INVALID;
        }
        if (top && lookup != NULL && lookup->name_length == length &&
            memcmp(limits->key, lookup->name, length) == 0) {
            match = 1;
        }
        if (top && tell(limits, ENTITLEMENT_EVENT_KEY, limits->key, length) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        if (skip_space(s) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        ok = parse_value(s, limits, match ? lookup->value : NULL);
        if (ok != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        if (match) {
            lookup->found = 1;
        }
    }
}

static int parse_root(struct scan *s, struct limits *limits, struct lookup *lookup)
{
    char name[16];
    size_t name_length = 0;
    int self_close = 0;
    int ok;

    if (++limits->nodes > ENTITLEMENTS_MAX_NODES) {
        return ENTITLEMENTS_INVALID;
    }
    ok = open_tag(s, name, sizeof(name), &name_length, &self_close);
    if (ok != ENTITLEMENTS_OK || name_length != 4 || memcmp(name, "dict", 4) != 0) {
        return ENTITLEMENTS_INVALID;
    }
    if (self_close) {
        return ENTITLEMENTS_OK;
    }
    if (limits->depth >= ENTITLEMENTS_MAX_DEPTH) {
        return ENTITLEMENTS_INVALID;
    }
    limits->depth++;
    ok = parse_dict_body(s, limits, 1, lookup, (uint32_t)limits->nodes);
    limits->depth--;
    if (ok != ENTITLEMENTS_OK) {
        return ENTITLEMENTS_INVALID;
    }
    return close_tag(s, "dict");
}

static int parse_boolean(struct scan *s, struct limits *limits, struct entitlement_value *value,
                         int self_close, enum entitlement_kind kind)
{
    size_t length = 0;

    if (!self_close) {
        if (read_text(s, NULL, 0, &length, TEXT_PLAIN) != ENTITLEMENTS_OK || length != 0) {
            return ENTITLEMENTS_INVALID;
        }
        if (close_tag(s, kind == ENTITLEMENT_KIND_TRUE ? "true" : "false") != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
    }
    if (value != NULL) {
        value->kind = kind;
    }
    return tell(limits,
                kind == ENTITLEMENT_KIND_TRUE ? ENTITLEMENT_EVENT_TRUE : ENTITLEMENT_EVENT_FALSE,
                NULL, 0);
}

static int parse_value(struct scan *s, struct limits *limits, struct entitlement_value *value)
{
    char name[16];
    size_t name_length = 0;
    int self_close = 0;
    int ok;

    if (++limits->nodes > ENTITLEMENTS_MAX_NODES) {
        return ENTITLEMENTS_INVALID;
    }
    if (value != NULL) {
        value->kind = ENTITLEMENT_KIND_OTHER;
        value->length = 0;
        value->text[0] = '\0';
    }
    if (s->p >= s->end) {
        return ENTITLEMENTS_INVALID;
    }
    ok = open_tag(s, name, sizeof(name), &name_length, &self_close);
    if (ok != ENTITLEMENTS_OK) {
        return ENTITLEMENTS_INVALID;
    }
    if (name_length == 4 && memcmp(name, "true", 4) == 0) {
        return parse_boolean(s, limits, value, self_close, ENTITLEMENT_KIND_TRUE);
    }
    if (name_length == 5 && memcmp(name, "false", 5) == 0) {
        return parse_boolean(s, limits, value, self_close, ENTITLEMENT_KIND_FALSE);
    }
    if (name_length == 6 && memcmp(name, "string", 6) == 0) {
        size_t length = 0;

        if (self_close) {
            if (value != NULL) {
                value->kind = ENTITLEMENT_KIND_STRING;
            }
            return tell(limits, ENTITLEMENT_EVENT_STRING, "", 0);
        }
        /* The key in hand is done with once its value is read. */
        ok = read_text(s, value != NULL ? value->text : limits->key, ENTITLEMENTS_MAX_TEXT, &length,
                       TEXT_PLAIN);
        if (ok != ENTITLEMENTS_OK ||
            tell(limits, ENTITLEMENT_EVENT_STRING, value != NULL ? value->text : limits->key,
                 length) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        if (value != NULL) {
            value->kind = ENTITLEMENT_KIND_STRING;
            value->length = length;
            value->text[length] = '\0';
        }
        return close_tag(s, "string");
    }
    if (name_length == 4 && memcmp(name, "dict", 4) == 0) {
        if (tell(limits, ENTITLEMENT_EVENT_OTHER, NULL, 0) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        if (self_close) {
            return ENTITLEMENTS_OK;
        }
        if (limits->depth >= ENTITLEMENTS_MAX_DEPTH) {
            return ENTITLEMENTS_INVALID;
        }
        limits->depth++;
        limits->unseen++;
        ok = parse_dict_body(s, limits, 0, NULL, (uint32_t)limits->nodes);
        limits->unseen--;
        limits->depth--;
        if (ok != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        return close_tag(s, "dict");
    }
    if (name_length == 5 && memcmp(name, "array", 5) == 0) {
        if (tell(limits, ENTITLEMENT_EVENT_ARRAY_BEGIN, NULL, 0) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        if (self_close) {
            return tell(limits, ENTITLEMENT_EVENT_ARRAY_END, NULL, 0);
        }
        if (limits->depth >= ENTITLEMENTS_MAX_DEPTH) {
            return ENTITLEMENTS_INVALID;
        }
        limits->depth++;
        for (;;) {
            if (skip_space(s) != ENTITLEMENTS_OK) {
                limits->depth--;
                return ENTITLEMENTS_INVALID;
            }
            if (lit(s, "</")) {
                break;
            }
            if (parse_value(s, limits, NULL) != ENTITLEMENTS_OK) {
                limits->depth--;
                return ENTITLEMENTS_INVALID;
            }
        }
        limits->depth--;
        if (close_tag(s, "array") != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        return tell(limits, ENTITLEMENT_EVENT_ARRAY_END, NULL, 0);
    }
    if (name_length == 4 && memcmp(name, "data", 4) == 0) {
        size_t length = 0;

        if (tell(limits, ENTITLEMENT_EVENT_OTHER, NULL, 0) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        if (self_close) {
            return ENTITLEMENTS_OK;
        }
        if (read_text(s, NULL, 0, &length, TEXT_BASE64) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        return close_tag(s, "data");
    }
    if (name_length == 4 && memcmp(name, "date", 4) == 0) {
        size_t length = 0;

        if (tell(limits, ENTITLEMENT_EVENT_OTHER, NULL, 0) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        if (self_close || read_text(s, NULL, 0, &length, TEXT_DATE) != ENTITLEMENTS_OK ||
            length == 0) {
            return ENTITLEMENTS_INVALID;
        }
        return close_tag(s, "date");
    }
    if (name_length == 4 && memcmp(name, "real", 4) == 0) {
        size_t length = 0;

        if (tell(limits, ENTITLEMENT_EVENT_OTHER, NULL, 0) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        if (self_close || read_text(s, NULL, 0, &length, TEXT_REAL) != ENTITLEMENTS_OK ||
            length == 0) {
            return ENTITLEMENTS_INVALID;
        }
        return close_tag(s, "real");
    }
    if (name_length == 7 && memcmp(name, "integer", 7) == 0) {
        char number[ENT_INTEGER_MAX + 1];
        size_t length = 0;
        size_t i;

        if (self_close ||
            read_text(s, number, ENT_INTEGER_MAX, &length, TEXT_PLAIN) != ENTITLEMENTS_OK ||
            length == 0) {
            return ENTITLEMENTS_INVALID;
        }
        i = (number[0] == '-') ? 1u : 0u;
        if (i >= length) {
            return ENTITLEMENTS_INVALID;
        }
        for (; i < length; i++) {
            if (number[i] < '0' || number[i] > '9') {
                return ENTITLEMENTS_INVALID;
            }
        }
        if (close_tag(s, "integer") != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        return tell(limits, ENTITLEMENT_EVENT_INTEGER, number, length);
    }
    return ENTITLEMENTS_INVALID;
}

/* Skips a processing instruction or declaration starting at '<?'. */
static int skip_pi(struct scan *s)
{
    s->p += 2;
    while (s->p + 1 < s->end) {
        if (s->p[0] == '?' && s->p[1] == '>') {
            s->p += 2;
            return ENTITLEMENTS_OK;
        }
        if (s->p[0] == '<') {
            return ENTITLEMENTS_INVALID;
        }
        s->p++;
    }
    return ENTITLEMENTS_INVALID;
}

/* Skips a DOCTYPE declaration; an internal subset is refused. */
static int skip_doctype(struct scan *s)
{
    char quote = 0;

    s->p += 9;
    while (s->p < s->end) {
        char c = *s->p++;

        if (quote != 0) {
            if (c == quote) {
                quote = 0;
            }
        }
        else if (c == '"' || c == '\'') {
            quote = c;
        }
        else if (c == '[' || c == '<') {
            return ENTITLEMENTS_INVALID;
        }
        else if (c == '>') {
            return ENTITLEMENTS_OK;
        }
    }
    return ENTITLEMENTS_INVALID;
}

static int parse_document(const char *xml, size_t length, struct limits *limits,
                          struct lookup *lookup)
{
    struct scan s = {xml, xml + length};
    char name[16];
    size_t name_length = 0;
    int self_close = 0;
    int wrapped = 0;
    int ok;

    limits->origin = xml;
    limits->end = xml + length;
    if (skip_space(&s) != ENTITLEMENTS_OK) {
        return ENTITLEMENTS_INVALID;
    }
    if (lit(&s, "<?")) {
        if (skip_pi(&s) != ENTITLEMENTS_OK || skip_space(&s) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
    }
    if (lit(&s, "<!DOCTYPE")) {
        if (skip_doctype(&s) != ENTITLEMENTS_OK || skip_space(&s) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
    }
    if (lit(&s, "<plist")) {
        ok = open_tag(&s, name, sizeof(name), &name_length, &self_close);
        if (ok != ENTITLEMENTS_OK || self_close || name_length != 5 ||
            memcmp(name, "plist", 5) != 0) {
            return ENTITLEMENTS_INVALID;
        }
        if (skip_space(&s) != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
        wrapped = 1;
    }
    ok = parse_root(&s, limits, lookup);
    if (ok != ENTITLEMENTS_OK) {
        return ENTITLEMENTS_INVALID;
    }
    if (wrapped) {
        if (skip_space(&s) != ENTITLEMENTS_OK || close_tag(&s, "plist") != ENTITLEMENTS_OK) {
            return ENTITLEMENTS_INVALID;
        }
    }
    if (skip_space(&s) != ENTITLEMENTS_OK || s.p != s.end) {
        return ENTITLEMENTS_INVALID;
    }
    return ENTITLEMENTS_OK;
}

static int parse_blob(const void *blob, size_t blob_length, struct lookup *lookup,
                      entitlements_visit_t visit, void *context)
{
    const uint8_t *bytes = (const uint8_t *)blob;
    struct limits *limits;
    uint32_t magic;
    uint32_t total;
    int result;

    if (bytes == NULL || blob_length < ENT_BLOB_HEADER || blob_length > ENTITLEMENTS_MAX_BLOB) {
        return ENTITLEMENTS_INVALID;
    }
    magic = load32_be(bytes);
    total = load32_be(bytes + 4);
    if (magic != ENT_BLOB_MAGIC || total < ENT_BLOB_HEADER + 1u || total > blob_length ||
        total > ENTITLEMENTS_MAX_BLOB) {
        return ENTITLEMENTS_INVALID;
    }
    limits = limits_new();
    if (limits == NULL) {
        return ENTITLEMENTS_INVALID;
    }
    limits->visit = visit;
    limits->context = context;
    result = parse_document((const char *)bytes + ENT_BLOB_HEADER, (size_t)total - ENT_BLOB_HEADER,
                            limits, lookup);
    limits_free(limits);
    return result;
}

int entitlements_blob_parse(const void *blob, size_t blob_length)
{
    return parse_blob(blob, blob_length, NULL, NULL, NULL);
}

int entitlements_walk(const void *blob, size_t blob_length, entitlements_visit_t visit,
                      void *context)
{
    if (visit == NULL) {
        return ENTITLEMENTS_INVALID;
    }
    return parse_blob(blob, blob_length, NULL, visit, context);
}

int entitlements_lookup(const void *blob, size_t blob_length, const char *name,
                        struct entitlement_value *out)
{
    struct lookup lookup;
    int result;

    if (name == NULL) {
        return ENTITLEMENTS_INVALID;
    }
    memset(&lookup, 0, sizeof(lookup));
    lookup.name = name;
    lookup.name_length = strlen(name);
    lookup.value = out;
    if (out != NULL) {
        out->kind = ENTITLEMENT_KIND_OTHER;
        out->length = 0;
        out->text[0] = '\0';
    }
    if (lookup.name_length == 0 || lookup.name_length > ENTITLEMENTS_MAX_TEXT) {
        return parse_blob(blob, blob_length, NULL, NULL, NULL) == ENTITLEMENTS_OK
                   ? ENTITLEMENTS_ABSENT
                   : ENTITLEMENTS_INVALID;
    }
    result = parse_blob(blob, blob_length, &lookup, NULL, NULL);
    if (result != ENTITLEMENTS_OK) {
        return ENTITLEMENTS_INVALID;
    }
    if (!lookup.found) {
        return ENTITLEMENTS_ABSENT;
    }
    return ENTITLEMENTS_OK;
}

int entitlements_string_equals(const void *blob, size_t blob_length, const char *name,
                               const char *value)
{
    struct entitlement_value found;
    size_t value_length;
    int result;

    if (name == NULL || value == NULL) {
        return ENTITLEMENTS_INVALID;
    }
    result = entitlements_lookup(blob, blob_length, name, &found);
    if (result != ENTITLEMENTS_OK) {
        return result;
    }
    if (found.kind != ENTITLEMENT_KIND_STRING) {
        return ENTITLEMENTS_ABSENT;
    }
    value_length = strlen(value);
    if (found.length != value_length || memcmp(found.text, value, value_length) != 0) {
        return ENTITLEMENTS_ABSENT;
    }
    return ENTITLEMENTS_OK;
}
