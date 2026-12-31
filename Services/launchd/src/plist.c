/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Bounded property list reader (XML and bplist00) and XML writer for launchd.
 * Every count, length and offset read from the input is checked before use;
 * nesting, node counts, string lengths and the sum of all strings are capped so
 * a hostile plist cannot exhaust memory. Every allocation failure returns NULL and frees
 * what was built so far.
 */

#include "launchd.h"

#include <errno.h>
#include <float.h>
#include <stdio.h>
#include <string.h>

/*
 * A binary plist can name one string thousands of times. An XML one cannot reach
 * this: its text is in the file, once more as base64 at most.
 */
#define MAX_TEXT_BYTES (4u * MAX_PLIST_BYTES)

const char plist_no_memory[] = "out of memory";

struct reader {
    const struct alloc *mem;
    const unsigned char *bytes;
    size_t length;
    size_t pos;
    size_t nodes;
    size_t text; /* bytes of strings and data so far */
    int depth;
    const char **why;
};

static void fail(struct reader *r, const char *why)
{
    if (r->why != NULL && *r->why == NULL) {
        *r->why = why;
    }
}

static void *mem_alloc(const struct alloc *mem, size_t size)
{
    if (size == 0) {
        size = 1;
    }
    return mem->alloc(mem->ctx, size);
}

static bool count_text(struct reader *r, size_t bytes)
{
    if (bytes > MAX_TEXT_BYTES - r->text) {
        fail(r, "too much text");
        return false;
    }
    r->text += bytes;
    return true;
}

static struct plist *plist_new(struct reader *r, enum plist_type type)
{
    struct plist *p;

    if (r->nodes >= MAX_PLIST_NODES) {
        fail(r, "too many nodes");
        return NULL;
    }
    p = mem_alloc(r->mem, sizeof(*p));
    if (p == NULL) {
        fail(r, plist_no_memory);
        return NULL;
    }
    memset(p, 0, sizeof(*p));
    p->type = type;
    r->nodes++;
    return p;
}

void plist_free(const struct alloc *mem, struct plist *p)
{
    size_t i;

    if (p == NULL) {
        return;
    }
    switch (p->type) {
    case PLIST_DICT:
        for (i = 0; i < p->u.dict.count; i++) {
            mem->free(mem->ctx, p->u.dict.keys[i]);
            plist_free(mem, p->u.dict.values[i]);
        }
        mem->free(mem->ctx, p->u.dict.keys);
        mem->free(mem->ctx, p->u.dict.values);
        break;
    case PLIST_ARRAY:
        for (i = 0; i < p->u.array.count; i++) {
            plist_free(mem, p->u.array.items[i]);
        }
        mem->free(mem->ctx, p->u.array.items);
        break;
    case PLIST_STRING:
        mem->free(mem->ctx, p->u.string.bytes);
        break;
    case PLIST_DATA:
        mem->free(mem->ctx, p->u.data.bytes);
        break;
    case PLIST_INTEGER:
    case PLIST_REAL:
    case PLIST_BOOL:
    case PLIST_DATE:
        break;
    }
    mem->free(mem->ctx, p);
}

const struct plist *plist_dict_get(const struct plist *dict, const char *key)
{
    size_t i;

    if (dict == NULL || dict->type != PLIST_DICT) {
        return NULL;
    }
    for (i = 0; i < dict->u.dict.count; i++) {
        if (strcmp(dict->u.dict.keys[i], key) == 0) {
            return dict->u.dict.values[i];
        }
    }
    return NULL;
}

/* ---- XML text buffer ---- */

struct text {
    char *bytes;
    size_t len;
    size_t cap;
    bool failed;
};

static bool text_reserve(struct reader *r, struct text *t, size_t extra)
{
    size_t want, cap;
    char *bytes;

    if (t->failed) {
        return false;
    }
    if (extra > MAX_STRING - t->len) {
        fail(r, "string too long");
        t->failed = true;
        return false;
    }
    want = t->len + extra + 1;
    if (want <= t->cap) {
        return true;
    }
    cap = t->cap == 0 ? 64 : t->cap;
    while (cap < want) {
        if (cap > MAX_STRING) {
            cap = MAX_STRING + 1;
            break;
        }
        cap *= 2;
    }
    bytes = r->mem->realloc(r->mem->ctx, t->bytes, cap);
    if (bytes == NULL) {
        fail(r, plist_no_memory);
        t->failed = true;
        return false;
    }
    t->bytes = bytes;
    t->cap = cap;
    return true;
}

static bool text_append(struct reader *r, struct text *t, const char *bytes, size_t len)
{
    if (!text_reserve(r, t, len)) {
        return false;
    }
    if (!count_text(r, len)) {
        t->failed = true;
        return false;
    }
    memcpy(t->bytes + t->len, bytes, len);
    t->len += len;
    t->bytes[t->len] = '\0';
    return true;
}

static bool text_append_codepoint(struct reader *r, struct text *t, uint32_t cp)
{
    char out[4];
    size_t n;

    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        fail(r, "bad character reference");
        t->failed = true;
        return false;
    }
    if (cp < 0x80) {
        out[0] = (char)cp;
        n = 1;
    }
    else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    }
    else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    }
    else {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    return text_append(r, t, out, n);
}

static char *text_take(struct reader *r, struct text *t)
{
    char *out;

    if (t->failed) {
        r->mem->free(r->mem->ctx, t->bytes);
        return NULL;
    }
    if (t->bytes == NULL) {
        out = mem_alloc(r->mem, 1);
        if (out == NULL) {
            fail(r, plist_no_memory);
            return NULL;
        }
        out[0] = '\0';
        return out;
    }
    return t->bytes;
}

/* ---- XML lexical helpers ---- */

static bool xml_starts(struct reader *r, const char *literal)
{
    size_t n = strlen(literal);

    if (n > r->length - r->pos) {
        return false;
    }
    return memcmp(r->bytes + r->pos, literal, n) == 0;
}

static bool xml_skip_past(struct reader *r, const char *literal)
{
    size_t n = strlen(literal);
    size_t i;

    for (i = r->pos; i + n <= r->length; i++) {
        if (memcmp(r->bytes + i, literal, n) == 0) {
            r->pos = i + n;
            return true;
        }
    }
    return false;
}

static bool xml_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static void xml_skip_space(struct reader *r)
{
    while (r->pos < r->length && xml_space(r->bytes[r->pos])) {
        r->pos++;
    }
}

static bool xml_skip_doctype(struct reader *r)
{
    int brackets = 0;
    bool quote = false;

    r->pos += 2; /* "<!" */
    while (r->pos < r->length) {
        unsigned char c = r->bytes[r->pos++];

        if (quote) {
            if (c == '"' || c == '\'') {
                quote = false;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = true;
        }
        else if (c == '[') {
            brackets++;
        }
        else if (c == ']') {
            if (brackets > 0) {
                brackets--;
            }
        }
        else if (c == '>' && brackets == 0) {
            return true;
        }
    }
    return false;
}

/* Skips whitespace, comments, processing instructions and DOCTYPE. */
static bool xml_skip_misc(struct reader *r)
{
    for (;;) {
        xml_skip_space(r);
        if (r->pos + 4 <= r->length && memcmp(r->bytes + r->pos, "<!--", 4) == 0) {
            r->pos += 4;
            if (!xml_skip_past(r, "-->")) {
                fail(r, "unterminated comment");
                return false;
            }
        }
        else if (xml_starts(r, "<?")) {
            if (!xml_skip_past(r, "?>")) {
                fail(r, "unterminated processing instruction");
                return false;
            }
        }
        else if (xml_starts(r, "<!DOCTYPE")) {
            if (!xml_skip_doctype(r)) {
                fail(r, "unterminated doctype");
                return false;
            }
        }
        else {
            return true;
        }
    }
}

struct tag {
    char name[32];
    bool closing;
    bool empty;
    size_t body; /* first byte after '>' */
};

static bool xml_tag(struct reader *r, struct tag *tag)
{
    size_t n = 0;
    bool quote = false;

    memset(tag, 0, sizeof(*tag));
    if (r->pos >= r->length || r->bytes[r->pos] != '<') {
        fail(r, "expected tag");
        return false;
    }
    r->pos++;
    if (r->pos < r->length && r->bytes[r->pos] == '/') {
        tag->closing = true;
        r->pos++;
    }
    while (r->pos < r->length) {
        unsigned char c = r->bytes[r->pos];

        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-' || c == ':') {
            if (n + 1 >= sizeof(tag->name)) {
                fail(r, "tag name too long");
                return false;
            }
            tag->name[n++] = (char)c;
            r->pos++;
            continue;
        }
        break;
    }
    if (n == 0) {
        fail(r, "empty tag name");
        return false;
    }
    tag->name[n] = '\0';
    /* Attributes: skip until '>' or '/>', respecting quotes. */
    for (;;) {
        while (r->pos < r->length && r->bytes[r->pos] != '>' && r->bytes[r->pos] != '/') {
            unsigned char c = r->bytes[r->pos++];

            if (c == '"' || c == '\'') {
                quote = true;
                while (r->pos < r->length && r->bytes[r->pos] != c) {
                    r->pos++;
                }
                if (r->pos >= r->length) {
                    fail(r, "unterminated attribute");
                    return false;
                }
                r->pos++;
                quote = false;
            }
            else if (c == '<') {
                fail(r, "bad attribute");
                return false;
            }
        }
        (void)quote;
        if (r->pos >= r->length) {
            fail(r, "unterminated tag");
            return false;
        }
        if (r->bytes[r->pos] == '/') {
            if (tag->closing || r->pos + 1 >= r->length || r->bytes[r->pos + 1] != '>') {
                fail(r, "unexpected '/'");
                return false;
            }
            tag->empty = true;
            r->pos += 2;
            tag->body = r->pos;
            return true;
        }
        r->pos++;
        tag->body = r->pos;
        return true;
    }
}

/* Reads character data up to the matching close tag, decoding entities. */
static bool xml_text(struct reader *r, const char *name, struct text *t)
{
    for (;;) {
        unsigned char c;

        if (r->pos >= r->length) {
            fail(r, "unterminated text");
            return false;
        }
        c = r->bytes[r->pos];
        if (c == '<') {
            struct tag close;

            if (r->pos + 1 < r->length && r->bytes[r->pos + 1] == '/') {
                if (!xml_tag(r, &close) || !close.closing || strcmp(close.name, name) != 0) {
                    fail(r, "mismatched closing tag");
                    return false;
                }
                return true;
            }
            if (r->pos + 1 < r->length &&
                (r->bytes[r->pos + 1] == '!' || r->bytes[r->pos + 1] == '?')) {
                size_t before = r->pos;

                if (!xml_skip_misc(r)) {
                    return false;
                }
                if (r->pos == before) {
                    fail(r, "unexpected markup in text");
                    return false;
                }
                continue;
            }
            fail(r, "unexpected markup in text");
            return false;
        }
        if (c == '&') {
            uint32_t cp = 0;
            size_t digits = 0;

            r->pos++;
            if (r->pos < r->length && r->bytes[r->pos] == '#') {
                int base = 10;

                r->pos++;
                if (r->pos < r->length && r->bytes[r->pos] == 'x') {
                    base = 16;
                    r->pos++;
                }
                while (r->pos < r->length && r->bytes[r->pos] != ';') {
                    unsigned char d = r->bytes[r->pos++];
                    unsigned v;

                    if (d >= '0' && d <= '9') {
                        v = (unsigned)(d - '0');
                    }
                    else if (base == 16 && d >= 'a' && d <= 'f') {
                        v = (unsigned)(d - 'a' + 10);
                    }
                    else if (base == 16 && d >= 'A' && d <= 'F') {
                        v = (unsigned)(d - 'A' + 10);
                    }
                    else {
                        fail(r, "bad character reference");
                        return false;
                    }
                    if (digits >= 7 || cp > 0x10FFFF) {
                        fail(r, "character reference too large");
                        return false;
                    }
                    cp = cp * (uint32_t)base + v;
                    digits++;
                }
                if (r->pos >= r->length || digits == 0) {
                    fail(r, "bad character reference");
                    return false;
                }
                r->pos++;
                if (!text_append_codepoint(r, t, cp)) {
                    return false;
                }
                continue;
            }
            if (xml_starts(r, "amp;")) {
                r->pos += 4;
                if (!text_append(r, t, "&", 1))
                    return false;
            }
            else if (xml_starts(r, "lt;")) {
                r->pos += 3;
                if (!text_append(r, t, "<", 1))
                    return false;
            }
            else if (xml_starts(r, "gt;")) {
                r->pos += 3;
                if (!text_append(r, t, ">", 1))
                    return false;
            }
            else if (xml_starts(r, "quot;")) {
                r->pos += 5;
                if (!text_append(r, t, "\"", 1))
                    return false;
            }
            else if (xml_starts(r, "apos;")) {
                r->pos += 5;
                if (!text_append(r, t, "'", 1))
                    return false;
            }
            else {
                fail(r, "unknown entity");
                return false;
            }
            continue;
        }
        {
            size_t start = r->pos;

            while (r->pos < r->length && r->bytes[r->pos] != '<' && r->bytes[r->pos] != '&') {
                if (r->bytes[r->pos] == '\0') {
                    fail(r, "NUL in text");
                    return false;
                }
                r->pos++;
            }
            if (!text_append(r, t, (const char *)r->bytes + start, r->pos - start)) {
                return false;
            }
        }
    }
}

static bool parse_integer_digits(const char *s, size_t len, int64_t *out)
{
    size_t i = 0;
    bool neg = false;
    uint64_t limit, v = 0;

    while (i < len && xml_space((unsigned char)s[i]))
        i++;
    while (len > i && xml_space((unsigned char)s[len - 1]))
        len--;
    if (i >= len) {
        return false;
    }
    if (s[i] == '-' || s[i] == '+') {
        neg = s[i] == '-';
        i++;
    }
    if (i >= len) {
        return false;
    }
    limit = neg ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
    for (; i < len; i++) {
        unsigned d;

        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
        d = (unsigned)(s[i] - '0');
        if (v > (limit - d) / 10) {
            return false;
        }
        v = v * 10 + d;
    }
    if (neg) {
        *out = v == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)v;
    }
    else {
        *out = (int64_t)v;
    }
    return true;
}

static bool parse_real_digits(const char *s, size_t len, double *out)
{
    size_t i = 0;
    bool neg = false;
    double value = 0.0;
    int digits = 0;
    int exponent = 0;
    bool frac = false;
    int frac_digits = 0;
    bool exp_neg = false;
    int exp_value = 0;

    while (i < len && xml_space((unsigned char)s[i]))
        i++;
    while (len > i && xml_space((unsigned char)s[len - 1]))
        len--;
    if (i >= len) {
        return false;
    }
    if (s[i] == '-' || s[i] == '+') {
        neg = s[i] == '-';
        i++;
    }
    for (; i < len; i++) {
        char c = s[i];

        if (c >= '0' && c <= '9') {
            if (digits < 19) {
                value = value * 10.0 + (double)(c - '0');
            }
            else {
                exponent++;
            }
            digits++;
            if (frac) {
                frac_digits++;
            }
        }
        else if (c == '.' && !frac) {
            frac = true;
        }
        else if (c == 'e' || c == 'E') {
            i++;
            break;
        }
        else {
            return false;
        }
    }
    if (i < len) {
        if (s[i] == '-' || s[i] == '+') {
            exp_neg = s[i] == '-';
            i++;
        }
        if (i >= len) {
            return false;
        }
        for (; i < len; i++) {
            if (s[i] < '0' || s[i] > '9' || exp_value > 10000) {
                return false;
            }
            exp_value = exp_value * 10 + (s[i] - '0');
        }
    }
    if (digits == 0) {
        return false;
    }
    {
        int e = (exp_neg ? -exp_value : exp_value) - frac_digits + exponent;

        /* Some 700 steps reach 0 or infinity from anywhere, whatever the exponent says. */
        while (e > 0 && value != 0.0 && value <= DBL_MAX) {
            value *= 10.0;
            e--;
        }
        while (e < 0 && value != 0.0) {
            value /= 10.0;
            e++;
        }
    }
    if (value != value || value > DBL_MAX) {
        return false;
    }
    *out = neg ? -value : value;
    return true;
}

static int base64_value(unsigned char c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+')
        return 62;
    if (c == '/')
        return 63;
    return -1;
}

static bool base64_decode(struct reader *r, const char *s, size_t len, unsigned char **out,
                          size_t *out_len)
{
    unsigned char *bytes;
    size_t cap = len / 4 * 3 + 3, n = 0, i = 0;
    unsigned acc = 0;
    int bits = 0;
    bool pad = false;

    bytes = mem_alloc(r->mem, cap);
    if (bytes == NULL) {
        fail(r, plist_no_memory);
        return false;
    }
    while (i < len) {
        unsigned char c = (unsigned char)s[i++];
        int v;

        if (xml_space(c)) {
            continue;
        }
        if (c == '=') {
            pad = true;
            continue;
        }
        if (pad) {
            fail(r, "data after padding");
            r->mem->free(r->mem->ctx, bytes);
            return false;
        }
        v = base64_value(c);
        if (v < 0) {
            fail(r, "bad base64");
            r->mem->free(r->mem->ctx, bytes);
            return false;
        }
        acc = (acc << 6) | (unsigned)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes[n++] = (unsigned char)((acc >> bits) & 0xFF);
        }
    }
    if (bits >= 6) {
        fail(r, "truncated base64");
        r->mem->free(r->mem->ctx, bytes);
        return false;
    }
    *out = bytes;
    *out_len = n;
    return true;
}

static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    int64_t era, yoe, doy, doe;

    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? (int64_t)-3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static bool date_parse(const char *s, size_t len, double *out)
{
    int64_t year = 0, seconds;
    unsigned mo = 0, d = 0, h = 0, mi = 0, se = 0;
    size_t i = 0;

    while (len > 0 && xml_space((unsigned char)*s)) {
        s++;
        len--;
    }
    while (len > 0 && xml_space((unsigned char)s[len - 1])) {
        len--;
    }
    /* YYYY-MM-DDTHH:MM:SSZ */
    if (len != 20 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':' ||
        s[19] != 'Z') {
        return false;
    }
    for (i = 0; i < 20; i++) {
        if (i == 4 || i == 7 || i == 10 || i == 13 || i == 16 || i == 19) {
            continue;
        }
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
    }
    for (i = 0; i < 4; i++)
        year = year * 10 + (s[i] - '0');
    mo = (unsigned)((s[5] - '0') * 10 + (s[6] - '0'));
    d = (unsigned)((s[8] - '0') * 10 + (s[9] - '0'));
    h = (unsigned)((s[11] - '0') * 10 + (s[12] - '0'));
    mi = (unsigned)((s[14] - '0') * 10 + (s[15] - '0'));
    se = (unsigned)((s[17] - '0') * 10 + (s[18] - '0'));
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60 || year < 1970 ||
        year > 9999) {
        return false;
    }
    seconds = days_from_civil(year, mo, d) * 86400 + h * 3600 + mi * 60 + (se == 60 ? 59 : se) -
              978307200;
    *out = (double)seconds;
    return true;
}

/* ---- XML value parser ---- */

static struct plist *xml_value(struct reader *r);

static struct plist *xml_string_value(struct reader *r, struct tag *open)
{
    struct text t = {0};
    struct plist *p;

    if (open->empty) {
        p = plist_new(r, PLIST_STRING);
        if (p == NULL)
            return NULL;
        p->u.string.bytes = mem_alloc(r->mem, 1);
        if (p->u.string.bytes == NULL) {
            fail(r, plist_no_memory);
            plist_free(r->mem, p);
            return NULL;
        }
        p->u.string.bytes[0] = '\0';
        p->u.string.len = 0;
        return p;
    }
    if (!xml_text(r, open->name, &t)) {
        r->mem->free(r->mem->ctx, t.bytes);
        return NULL;
    }
    p = plist_new(r, PLIST_STRING);
    if (p == NULL) {
        r->mem->free(r->mem->ctx, t.bytes);
        return NULL;
    }
    p->u.string.bytes = text_take(r, &t);
    if (p->u.string.bytes == NULL) {
        p->u.string.bytes = NULL;
        plist_free(r->mem, p);
        return NULL;
    }
    p->u.string.len = t.len;
    return p;
}

static bool xml_typed_text(struct reader *r, struct tag *open, struct text *t)
{
    if (open->empty) {
        return text_append(r, t, "", 0);
    }
    return xml_text(r, open->name, t);
}

static uint64_t hash_string(const char *s)
{
    uint64_t h = 1469598103934665603ull;

    while (*s != '\0') {
        h ^= (unsigned char)*s++;
        h *= 1099511628211ull;
    }
    return h;
}

/* hashes[i] is the hash of keys[i], so that no key is read again for each new one. */
static bool keys_duplicate(char *const *keys, const uint64_t *hashes, size_t count, const char *key,
                           uint64_t hash)
{
    size_t i;

    for (i = 0; i < count; i++) {
        if (hashes[i] == hash && strcmp(keys[i], key) == 0) {
            return true;
        }
    }
    return false;
}

static struct plist *xml_value(struct reader *r)
{
    struct tag open;
    struct plist *p = NULL;

    if (!xml_skip_misc(r) || r->depth >= MAX_PLIST_DEPTH) {
        fail(r, r->depth >= MAX_PLIST_DEPTH ? "too deep" : "bad xml");
        return NULL;
    }
    if (!xml_tag(r, &open) || open.closing) {
        fail(r, "expected opening tag");
        return NULL;
    }
    if (strcmp(open.name, "dict") == 0) {
        size_t cap = 0, count = 0;
        char **keys = NULL;
        struct plist **values = NULL;
        uint64_t *hashes = NULL;
        bool closed = open.empty;

        while (!closed) {
            struct tag key_tag;
            struct text key_text = {0};
            struct plist *value;
            char *key;
            uint64_t hash;

            if (!xml_skip_misc(r) || !xml_tag(r, &key_tag))
                goto dict_fail;
            if (key_tag.closing && strcmp(key_tag.name, "dict") == 0) {
                closed = true;
                break;
            }
            if (strcmp(key_tag.name, "key") != 0 || key_tag.closing) {
                fail(r, "expected key");
                goto dict_fail;
            }
            if (!xml_typed_text(r, &key_tag, &key_text)) {
                r->mem->free(r->mem->ctx, key_text.bytes);
                goto dict_fail;
            }
            key = text_take(r, &key_text);
            if (key == NULL)
                goto dict_fail;
            if (count >= MAX_PLIST_COUNT) {
                fail(r, "too many dict entries");
                r->mem->free(r->mem->ctx, key);
                goto dict_fail;
            }
            hash = hash_string(key);
            if (keys_duplicate(keys, hashes, count, key, hash)) {
                fail(r, "duplicate dict key");
                r->mem->free(r->mem->ctx, key);
                goto dict_fail;
            }
            if (count == cap) {
                size_t ncap = cap == 0 ? 8 : cap * 2;
                char **nk;
                struct plist **nv;
                uint64_t *nh;

                nk = r->mem->realloc(r->mem->ctx, keys, ncap * sizeof(*nk));
                if (nk == NULL) {
                    fail(r, plist_no_memory);
                    r->mem->free(r->mem->ctx, key);
                    goto dict_fail;
                }
                keys = nk;
                nv = r->mem->realloc(r->mem->ctx, values, ncap * sizeof(*nv));
                if (nv == NULL) {
                    fail(r, plist_no_memory);
                    r->mem->free(r->mem->ctx, key);
                    goto dict_fail;
                }
                values = nv;
                nh = r->mem->realloc(r->mem->ctx, hashes, ncap * sizeof(*nh));
                if (nh == NULL) {
                    fail(r, plist_no_memory);
                    r->mem->free(r->mem->ctx, key);
                    goto dict_fail;
                }
                hashes = nh;
                cap = ncap;
            }
            keys[count] = key;
            hashes[count] = hash;
            values[count] = NULL;
            count++;
            r->depth++;
            value = xml_value(r);
            r->depth--;
            if (value == NULL)
                goto dict_fail;
            values[count - 1] = value;
        }
        p = plist_new(r, PLIST_DICT);
        if (p == NULL)
            goto dict_fail;
        p->u.dict.keys = keys;
        p->u.dict.values = values;
        p->u.dict.count = count;
        r->mem->free(r->mem->ctx, hashes);
        return p;
    dict_fail: {
        size_t i;

        for (i = 0; i < count; i++) {
            r->mem->free(r->mem->ctx, keys[i]);
            plist_free(r->mem, values[i]);
        }
        r->mem->free(r->mem->ctx, keys);
        r->mem->free(r->mem->ctx, values);
        r->mem->free(r->mem->ctx, hashes);
        return NULL;
    }
    }
    if (strcmp(open.name, "array") == 0) {
        size_t cap = 0, count = 0;
        struct plist **items = NULL;
        bool closed = open.empty;

        while (!closed) {
            struct plist *item;

            if (!xml_skip_misc(r))
                goto array_fail;
            if (r->pos + 2 <= r->length && memcmp(r->bytes + r->pos, "</", 2) == 0) {
                struct tag close;

                if (!xml_tag(r, &close) || strcmp(close.name, "array") != 0) {
                    fail(r, "mismatched closing tag");
                    goto array_fail;
                }
                closed = true;
                break;
            }
            if (count >= MAX_PLIST_COUNT) {
                fail(r, "too many array entries");
                goto array_fail;
            }
            r->depth++;
            item = xml_value(r);
            r->depth--;
            if (item == NULL)
                goto array_fail;
            if (count == cap) {
                size_t ncap = cap == 0 ? 8 : cap * 2;
                struct plist **ni;

                ni = r->mem->realloc(r->mem->ctx, items, ncap * sizeof(*ni));
                if (ni == NULL) {
                    fail(r, plist_no_memory);
                    plist_free(r->mem, item);
                    goto array_fail;
                }
                items = ni;
                cap = ncap;
            }
            items[count++] = item;
        }
        p = plist_new(r, PLIST_ARRAY);
        if (p == NULL)
            goto array_fail;
        p->u.array.items = items;
        p->u.array.count = count;
        return p;
    array_fail: {
        size_t i;

        for (i = 0; i < count; i++) {
            plist_free(r->mem, items[i]);
        }
        r->mem->free(r->mem->ctx, items);
        return NULL;
    }
    }
    if (strcmp(open.name, "string") == 0) {
        return xml_string_value(r, &open);
    }
    if (strcmp(open.name, "key") == 0) {
        fail(r, "key outside dict");
        return NULL;
    }
    if (strcmp(open.name, "true") == 0 || strcmp(open.name, "false") == 0) {
        struct text t = {0};

        if (!xml_typed_text(r, &open, &t)) {
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        if (t.len != 0) {
            fail(r, "boolean with text");
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        r->mem->free(r->mem->ctx, t.bytes);
        p = plist_new(r, PLIST_BOOL);
        if (p == NULL)
            return NULL;
        p->u.boolean = open.name[0] == 't';
        return p;
    }
    if (strcmp(open.name, "integer") == 0) {
        struct text t = {0};
        int64_t v;

        if (!xml_typed_text(r, &open, &t)) {
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        if (t.bytes == NULL && !text_append(r, &t, "", 0)) {
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        if (!parse_integer_digits(t.bytes == NULL ? "" : t.bytes, t.len, &v)) {
            fail(r, "bad integer");
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        r->mem->free(r->mem->ctx, t.bytes);
        p = plist_new(r, PLIST_INTEGER);
        if (p == NULL)
            return NULL;
        p->u.integer = v;
        return p;
    }
    if (strcmp(open.name, "real") == 0) {
        struct text t = {0};
        double v;

        if (!xml_typed_text(r, &open, &t)) {
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        if (!parse_real_digits(t.bytes == NULL ? "" : t.bytes, t.len, &v)) {
            fail(r, "bad real");
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        r->mem->free(r->mem->ctx, t.bytes);
        p = plist_new(r, PLIST_REAL);
        if (p == NULL)
            return NULL;
        p->u.real = v;
        return p;
    }
    if (strcmp(open.name, "date") == 0) {
        struct text t = {0};
        double v;

        if (!xml_typed_text(r, &open, &t)) {
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        if (!date_parse(t.bytes == NULL ? "" : t.bytes, t.len, &v)) {
            fail(r, "bad date");
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        r->mem->free(r->mem->ctx, t.bytes);
        p = plist_new(r, PLIST_DATE);
        if (p == NULL)
            return NULL;
        p->u.date = v;
        return p;
    }
    if (strcmp(open.name, "data") == 0) {
        struct text t = {0};
        unsigned char *bytes = NULL;
        size_t n = 0;

        if (!xml_typed_text(r, &open, &t)) {
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        if (!base64_decode(r, t.bytes == NULL ? "" : t.bytes, t.len, &bytes, &n)) {
            r->mem->free(r->mem->ctx, t.bytes);
            return NULL;
        }
        r->mem->free(r->mem->ctx, t.bytes);
        p = plist_new(r, PLIST_DATA);
        if (p == NULL) {
            r->mem->free(r->mem->ctx, bytes);
            return NULL;
        }
        p->u.data.bytes = bytes;
        p->u.data.len = n;
        return p;
    }
    fail(r, "unknown plist element");
    return NULL;
}

static struct plist *parse_xml(struct reader *r)
{
    struct tag open;
    struct plist *p;

    if (r->length >= 3 && r->bytes[0] == 0xEF && r->bytes[1] == 0xBB && r->bytes[2] == 0xBF) {
        r->pos = 3;
    }
    if (!xml_skip_misc(r) || !xml_tag(r, &open)) {
        fail(r, "no plist element");
        return NULL;
    }
    if (open.closing || strcmp(open.name, "plist") != 0) {
        fail(r, "root element is not plist");
        return NULL;
    }
    if (open.empty) {
        fail(r, "empty plist");
        return NULL;
    }
    r->depth = 1;
    p = xml_value(r);
    r->depth = 0;
    if (p == NULL) {
        return NULL;
    }
    if (!xml_skip_misc(r) || !xml_tag(r, &open) || !open.closing ||
        strcmp(open.name, "plist") != 0) {
        fail(r, "plist not closed");
        plist_free(r->mem, p);
        return NULL;
    }
    if (!xml_skip_misc(r) || r->pos != r->length) {
        fail(r, "trailing data");
        plist_free(r->mem, p);
        return NULL;
    }
    return p;
}

/* ---- binary property list (bplist00) ---- */

struct bplist {
    struct reader *r;
    size_t count;
    size_t top;
    size_t offset_table;
    size_t offset_size;
    size_t ref_size;
};

static uint64_t be_uint(const unsigned char *p, size_t n)
{
    uint64_t v = 0;
    size_t i;

    for (i = 0; i < n; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}

static bool bplist_offset_at(struct bplist *b, size_t index, size_t *out)
{
    size_t at = b->offset_table + index * b->offset_size;
    uint64_t off;

    if (index >= b->count || at + b->offset_size > b->r->length - 32) {
        fail(b->r, "bad offset table entry");
        return false;
    }
    off = be_uint(b->r->bytes + at, b->offset_size);
    if (off >= b->offset_table || off >= b->r->length - 32) {
        fail(b->r, "object offset out of range");
        return false;
    }
    *out = (size_t)off;
    return true;
}

static bool bplist_ref_at(struct bplist *b, size_t at, size_t *out)
{
    if (at > b->r->length || b->ref_size > b->r->length - at) {
        fail(b->r, "truncated object reference");
        return false;
    }
    *out = (size_t)be_uint(b->r->bytes + at, b->ref_size);
    if (*out >= b->count) {
        fail(b->r, "object reference out of range");
        return false;
    }
    return true;
}

static struct plist *bplist_object(struct bplist *b, size_t index);

static bool bplist_integer_object(struct bplist *b, size_t at, uint64_t *count)
{
    size_t avail = b->r->length - 32 - at;
    size_t size;

    if (avail < 1) {
        fail(b->r, "truncated object");
        return false;
    }
    if ((b->r->bytes[at] & 0x0F) != 0x0F) {
        *count = b->r->bytes[at] & 0x0F;
        return true;
    }
    if (avail < 2 || (b->r->bytes[at + 1] & 0xF0) != 0x10) {
        fail(b->r, "bad extended count");
        return false;
    }
    size = (size_t)1u << (b->r->bytes[at + 1] & 0x0F);
    if (size > 4 || avail < 2 + size) {
        fail(b->r, "bad extended count width");
        return false;
    }
    *count = be_uint(b->r->bytes + at + 2, size);
    return true;
}

static size_t bplist_count_size(struct bplist *b, size_t at, uint64_t count)
{
    if ((b->r->bytes[at] & 0x0F) == 0x0F) {
        size_t size = (size_t)1u << (b->r->bytes[at + 1] & 0x0F);

        return 2 + size;
    }
    (void)count;
    return 1;
}

static struct plist *bplist_object(struct bplist *b, size_t index)
{
    struct reader *r = b->r;
    size_t at, avail;
    unsigned char marker;
    struct plist *p = NULL;

    if (r->depth >= MAX_PLIST_DEPTH) {
        fail(r, "too deep");
        return NULL;
    }
    if (!bplist_offset_at(b, index, &at)) {
        return NULL;
    }
    avail = r->length - 32 - at;
    if (avail < 1) {
        fail(r, "truncated object");
        return NULL;
    }
    marker = r->bytes[at];
    r->depth++;
    switch (marker & 0xF0) {
    case 0x00:
        if (marker == 0x08 || marker == 0x09) {
            p = plist_new(r, PLIST_BOOL);
            if (p != NULL)
                p->u.boolean = marker == 0x09;
        }
        else {
            fail(r, "unsupported null object");
        }
        break;
    case 0x10: {
        size_t size = (size_t)1u << (marker & 0x0F);

        if ((marker & 0x0F) > 3 || avail < 1 + size) {
            fail(r, "bad integer object");
            break;
        }
        p = plist_new(r, PLIST_INTEGER);
        if (p == NULL)
            break;
        if (size == 8) {
            p->u.integer = (int64_t)be_uint(r->bytes + at + 1, 8);
        }
        else {
            p->u.integer = (int64_t)be_uint(r->bytes + at + 1, size);
        }
        break;
    }
    case 0x20: {
        size_t size = (size_t)1u << (marker & 0x0F);

        if ((marker != 0x22 && marker != 0x23) || avail < 1 + size) {
            fail(r, "bad real object");
            break;
        }
        p = plist_new(r, PLIST_REAL);
        if (p == NULL)
            break;
        if (size == 4) {
            uint32_t bits = (uint32_t)be_uint(r->bytes + at + 1, 4);
            float f;

            memcpy(&f, &bits, sizeof(f));
            p->u.real = (double)f;
        }
        else {
            uint64_t bits = be_uint(r->bytes + at + 1, 8);
            double d;

            memcpy(&d, &bits, sizeof(d));
            p->u.real = d;
        }
        break;
    }
    case 0x30:
        if (marker != 0x33 || avail < 9) {
            fail(r, "bad date object");
            break;
        }
        {
            uint64_t bits = be_uint(r->bytes + at + 1, 8);
            double d;

            memcpy(&d, &bits, sizeof(d));
            p = plist_new(r, PLIST_DATE);
            if (p != NULL)
                p->u.date = d;
        }
        break;
    case 0x40:
    case 0x50:
    case 0x60: {
        uint64_t count;
        size_t header, i;

        if (!bplist_integer_object(b, at, &count))
            break;
        if (count > MAX_STRING) {
            fail(r, "bad string or data length");
            break;
        }
        header = bplist_count_size(b, at, count);
        if (header > avail) {
            fail(r, "truncated object header");
            break;
        }
        if (marker < 0x50) {
            if (count > avail - header) {
                fail(r, "truncated data object");
                break;
            }
            if (!count_text(r, (size_t)count))
                break;
            p = plist_new(r, PLIST_DATA);
            if (p == NULL)
                break;
            p->u.data.bytes = mem_alloc(r->mem, (size_t)count);
            if (p->u.data.bytes == NULL) {
                fail(r, plist_no_memory);
                plist_free(r->mem, p);
                p = NULL;
                break;
            }
            memcpy(p->u.data.bytes, r->bytes + at + header, (size_t)count);
            p->u.data.len = (size_t)count;
            break;
        }
        p = plist_new(r, PLIST_STRING);
        if (p == NULL)
            break;
        if (marker < 0x60) {
            if (count > avail - header) {
                fail(r, "truncated ascii string");
                plist_free(r->mem, p);
                p = NULL;
                break;
            }
            if (!count_text(r, (size_t)count)) {
                plist_free(r->mem, p);
                p = NULL;
                break;
            }
            for (i = 0; i < count; i++) {
                if (r->bytes[at + header + i] == 0) {
                    fail(r, "NUL in string");
                    break;
                }
            }
            if (i != count) {
                plist_free(r->mem, p);
                p = NULL;
                break;
            }
            p->u.string.bytes = mem_alloc(r->mem, (size_t)count + 1);
            if (p->u.string.bytes == NULL) {
                fail(r, plist_no_memory);
                plist_free(r->mem, p);
                p = NULL;
                break;
            }
            memcpy(p->u.string.bytes, r->bytes + at + header, (size_t)count);
            p->u.string.bytes[count] = '\0';
            p->u.string.len = (size_t)count;
        }
        else {
            struct text t = {0};
            bool ok = true;

            if (count > (avail - header) / 2) {
                fail(r, "truncated utf-16 string");
                plist_free(r->mem, p);
                p = NULL;
                break;
            }
            for (i = 0; i < count && ok; i++) {
                uint32_t cp = (uint32_t)be_uint(r->bytes + at + header + i * 2, 2);

                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t lo;

                    if (i + 1 >= count) {
                        fail(r, "lone surrogate");
                        ok = false;
                        break;
                    }
                    lo = (uint32_t)be_uint(r->bytes + at + header + (i + 1) * 2, 2);
                    if (lo < 0xDC00 || lo > 0xDFFF) {
                        fail(r, "bad surrogate pair");
                        ok = false;
                        break;
                    }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i++;
                }
                else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    fail(r, "lone surrogate");
                    ok = false;
                    break;
                }
                ok = text_append_codepoint(r, &t, cp);
            }
            if (!ok) {
                r->mem->free(r->mem->ctx, t.bytes);
                plist_free(r->mem, p);
                p = NULL;
                break;
            }
            p->u.string.bytes = text_take(r, &t);
            if (p->u.string.bytes == NULL) {
                plist_free(r->mem, p);
                p = NULL;
                break;
            }
            p->u.string.len = t.len;
        }
        break;
    }
    case 0x80: {
        size_t size = (size_t)1u + (marker & 0x0F);

        if (size > 8 || avail < 1 + size) {
            fail(r, "bad uid object");
            break;
        }
        p = plist_new(r, PLIST_INTEGER);
        if (p != NULL)
            p->u.integer = (int64_t)be_uint(r->bytes + at + 1, size);
        break;
    }
    case 0xA0:
    case 0xC0: {
        uint64_t count;
        size_t header, i;

        if (!bplist_integer_object(b, at, &count))
            break;
        if (count > MAX_PLIST_COUNT) {
            fail(r, "too many array entries");
            break;
        }
        header = bplist_count_size(b, at, count);
        if (count > (avail - header) / b->ref_size) {
            fail(r, "truncated array");
            break;
        }
        p = plist_new(r, PLIST_ARRAY);
        if (p == NULL)
            break;
        p->u.array.items = mem_alloc(r->mem, (size_t)count * sizeof(*p->u.array.items));
        if (p->u.array.items == NULL) {
            fail(r, plist_no_memory);
            plist_free(r->mem, p);
            p = NULL;
            break;
        }
        for (i = 0; i < count; i++) {
            size_t ref;
            struct plist *item;

            p->u.array.items[i] = NULL;
            if (!bplist_ref_at(b, at + header + i * b->ref_size, &ref))
                break;
            item = bplist_object(b, ref);
            if (item == NULL)
                break;
            p->u.array.items[i] = item;
            p->u.array.count++;
        }
        if (i != count) {
            plist_free(r->mem, p);
            p = NULL;
        }
        break;
    }
    case 0xD0: {
        uint64_t count;
        uint64_t *hashes = NULL;
        size_t header, i;

        if (!bplist_integer_object(b, at, &count))
            break;
        if (count > MAX_PLIST_COUNT) {
            fail(r, "too many dict entries");
            break;
        }
        header = bplist_count_size(b, at, count);
        if (count > (avail - header) / (2 * b->ref_size)) {
            fail(r, "truncated dict");
            break;
        }
        p = plist_new(r, PLIST_DICT);
        if (p == NULL)
            break;
        if (count > 0) {
            p->u.dict.keys = mem_alloc(r->mem, (size_t)count * sizeof(*p->u.dict.keys));
            p->u.dict.values = mem_alloc(r->mem, (size_t)count * sizeof(*p->u.dict.values));
            hashes = mem_alloc(r->mem, (size_t)count * sizeof(*hashes));
            if (p->u.dict.keys == NULL || p->u.dict.values == NULL || hashes == NULL) {
                fail(r, plist_no_memory);
                r->mem->free(r->mem->ctx, hashes);
                plist_free(r->mem, p);
                p = NULL;
                break;
            }
            memset(p->u.dict.keys, 0, (size_t)count * sizeof(*p->u.dict.keys));
            memset(p->u.dict.values, 0, (size_t)count * sizeof(*p->u.dict.values));
        }
        for (i = 0; i < count; i++) {
            size_t kref, vref;
            struct plist *key, *value;

            if (!bplist_ref_at(b, at + header + i * b->ref_size, &kref))
                break;
            key = bplist_object(b, kref);
            if (key == NULL)
                break;
            if (key->type != PLIST_STRING) {
                plist_free(r->mem, key);
                fail(r, "dict key is not a string");
                break;
            }
            hashes[i] = hash_string(key->u.string.bytes);
            if (keys_duplicate(p->u.dict.keys, hashes, i, key->u.string.bytes, hashes[i])) {
                plist_free(r->mem, key);
                fail(r, "duplicate dict key");
                break;
            }
            p->u.dict.keys[i] = key->u.string.bytes;
            key->u.string.bytes = NULL;
            plist_free(r->mem, key);
            p->u.dict.values[i] = NULL;
            p->u.dict.count = i + 1;
            if (!bplist_ref_at(b, at + header + (count + i) * b->ref_size, &vref))
                break;
            value = bplist_object(b, vref);
            if (value == NULL)
                break;
            p->u.dict.values[i] = value;
        }
        r->mem->free(r->mem->ctx, hashes);
        if (i != count) {
            plist_free(r->mem, p);
            p = NULL;
            break;
        }
        break;
    }
    default:
        fail(r, "unknown object marker");
        break;
    }
    r->depth--;
    return p;
}

static struct plist *parse_binary(struct reader *r)
{
    struct bplist b;
    const unsigned char *trailer;
    uint64_t count, top, table;

    if (r->length < 8 + 32 + 1) {
        fail(r, "binary plist too short");
        return NULL;
    }
    trailer = r->bytes + r->length - 32;
    b.r = r;
    b.offset_size = trailer[6];
    b.ref_size = trailer[7];
    count = be_uint(trailer + 8, 8);
    top = be_uint(trailer + 16, 8);
    table = be_uint(trailer + 24, 8);
    if ((b.offset_size != 1 && b.offset_size != 2 && b.offset_size != 4 && b.offset_size != 8) ||
        (b.ref_size != 1 && b.ref_size != 2 && b.ref_size != 4)) {
        fail(r, "bad trailer widths");
        return NULL;
    }
    if (count == 0 || count > MAX_PLIST_NODES || top >= count) {
        fail(r, "bad object count");
        return NULL;
    }
    if (table < 8 || table > r->length - 32 || count > (r->length - 32 - table) / b.offset_size) {
        fail(r, "bad offset table");
        return NULL;
    }
    b.count = (size_t)count;
    b.top = (size_t)top;
    b.offset_table = (size_t)table;
    return bplist_object(&b, b.top);
}

/* ---- entry points ---- */

struct plist *plist_parse(const struct alloc *mem, const unsigned char *bytes, size_t length,
                          const char **why)
{
    struct reader r;
    const char *reason = NULL;
    struct plist *result;

    if (why != NULL) {
        *why = NULL;
    }
    if (mem == NULL || bytes == NULL || length == 0) {
        if (why != NULL)
            *why = "empty input";
        return NULL;
    }
    if (length > MAX_PLIST_BYTES) {
        if (why != NULL)
            *why = "plist larger than 1 MiB";
        return NULL;
    }
    memset(&r, 0, sizeof(r));
    r.mem = mem;
    r.bytes = bytes;
    r.length = length;
    r.why = &reason;
    result = length >= 8 && memcmp(bytes, "bplist00", 8) == 0 ? parse_binary(&r) : parse_xml(&r);
    if (result == NULL && why != NULL) {
        *why = reason == NULL ? "bad plist" : reason;
    }
    return result;
}

/* ---- XML writer ---- */

struct writer {
    const struct alloc *mem;
    char *bytes;
    size_t len;
    size_t cap;
    bool failed;
    size_t nodes;
};

static void writer_append(struct writer *w, const char *s, size_t n)
{
    if (w->failed) {
        return;
    }
    if (n > MAX_WRITE_BYTES - w->len) {
        w->failed = true;
        return;
    }
    if (w->len + n + 1 > w->cap) {
        size_t cap = w->cap == 0 ? 256 : w->cap;
        char *nb;

        while (cap < w->len + n + 1) {
            if (cap > MAX_WRITE_BYTES) {
                cap = MAX_WRITE_BYTES + 1;
                break;
            }
            cap *= 2;
        }
        nb = w->mem->realloc(w->mem->ctx, w->bytes, cap);
        if (nb == NULL) {
            w->failed = true;
            return;
        }
        w->bytes = nb;
        w->cap = cap;
    }
    memcpy(w->bytes + w->len, s, n);
    w->len += n;
    w->bytes[w->len] = '\0';
}

static void writer_string(struct writer *w, const char *s)
{
    writer_append(w, s, strlen(s));
}

static void writer_escape(struct writer *w, const char *s, size_t len)
{
    size_t i, start = 0;

    for (i = 0; i < len; i++) {
        const char *rep = NULL;

        if (s[i] == '&')
            rep = "&amp;";
        else if (s[i] == '<')
            rep = "&lt;";
        else if (s[i] == '>')
            rep = "&gt;";
        if (rep != NULL) {
            writer_append(w, s + start, i - start);
            writer_string(w, rep);
            start = i + 1;
        }
    }
    writer_append(w, s + start, len - start);
}

static void writer_indent(struct writer *w, int depth)
{
    int i;

    for (i = 0; i < depth; i++) {
        writer_string(w, "    ");
    }
}

static void writer_value(struct writer *w, const struct plist *p, int depth)
{
    size_t i;

    if (w->failed) {
        return;
    }
    if (w->nodes++ >= MAX_PLIST_NODES) {
        w->failed = true;
        return;
    }
    switch (p->type) {
    case PLIST_DICT:
        if (p->u.dict.count == 0) {
            writer_string(w, "<dict/>\n");
            return;
        }
        writer_string(w, "<dict>\n");
        for (i = 0; i < p->u.dict.count; i++) {
            writer_indent(w, depth + 1);
            writer_string(w, "<key>");
            writer_escape(w, p->u.dict.keys[i], strlen(p->u.dict.keys[i]));
            writer_string(w, "</key>\n");
            writer_indent(w, depth + 1);
            writer_value(w, p->u.dict.values[i], depth + 1);
        }
        writer_indent(w, depth);
        writer_string(w, "</dict>\n");
        break;
    case PLIST_ARRAY:
        if (p->u.array.count == 0) {
            writer_string(w, "<array/>\n");
            return;
        }
        writer_string(w, "<array>\n");
        for (i = 0; i < p->u.array.count; i++) {
            writer_indent(w, depth + 1);
            writer_value(w, p->u.array.items[i], depth + 1);
        }
        writer_indent(w, depth);
        writer_string(w, "</array>\n");
        break;
    case PLIST_STRING:
        writer_string(w, "<string>");
        writer_escape(w, p->u.string.bytes, p->u.string.len);
        writer_string(w, "</string>\n");
        break;
    case PLIST_INTEGER: {
        char buf[32];

        snprintf(buf, sizeof(buf), "%lld", (long long)p->u.integer);
        writer_string(w, "<integer>");
        writer_string(w, buf);
        writer_string(w, "</integer>\n");
        break;
    }
    case PLIST_REAL: {
        char buf[64];
        double v = p->u.real;

        if (v != v || v > DBL_MAX || v < -DBL_MAX) {
            w->failed = true;
            return;
        }
        snprintf(buf, sizeof(buf), "%.17g", v);
        writer_string(w, "<real>");
        writer_string(w, buf);
        writer_string(w, "</real>\n");
        break;
    }
    case PLIST_BOOL:
        writer_string(w, p->u.boolean ? "<true/>\n" : "<false/>\n");
        break;
    case PLIST_DATA: {
        static const char alphabet[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        size_t n = p->u.data.len;

        writer_string(w, "<data>");
        for (i = 0; i < n; i += 3) {
            unsigned v = (unsigned)p->u.data.bytes[i] << 16;
            size_t rem = n - i;
            char quad[5];

            if (rem > 1)
                v |= (unsigned)p->u.data.bytes[i + 1] << 8;
            if (rem > 2)
                v |= (unsigned)p->u.data.bytes[i + 2];
            quad[0] = alphabet[(v >> 18) & 63];
            quad[1] = alphabet[(v >> 12) & 63];
            quad[2] = rem > 1 ? alphabet[(v >> 6) & 63] : '=';
            quad[3] = rem > 2 ? alphabet[v & 63] : '=';
            quad[4] = '\0';
            writer_string(w, quad);
        }
        writer_string(w, "</data>\n");
        break;
    }
    case PLIST_DATE: {
        /* Seconds from 2001-01-01 to 1970-01-01 and to 10000-01-01: the years written.
         * A binary list holds any double, NaN too, so test it before the conversion. */
        static const double first = -978307200.0;
        static const double end = 252423993600.0;
        long long secs, days, z, era, doe, yoe, y, doy, mp;
        unsigned mo, d, rem;
        char buf[96];

        if (!(p->u.date >= first && p->u.date < end)) {
            w->failed = true;
            return;
        }
        secs = (long long)p->u.date;
        if ((double)secs > p->u.date) {
            secs--;
        }
        secs += 978307200;
        days = secs / 86400;
        rem = (unsigned)(secs % 86400);

        z = days + 719468;
        era = (z >= 0 ? z : z - 146096) / 146097;
        doe = z - era * 146097;
        yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        y = yoe + era * 400;
        doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        mp = (5 * doy + 2) / 153;
        d = (unsigned)(doy - (153 * mp + 2) / 5 + 1);
        mo = (unsigned)(mp < 10 ? mp + 3 : mp - 9);
        if (mo <= 2)
            y++;
        snprintf(buf, sizeof(buf), "<date>%04lld-%02u-%02uT%02u:%02u:%02uZ</date>\n", y, mo, d,
                 rem / 3600, (rem / 60) % 60, rem % 60);
        writer_string(w, buf);
        break;
    }
    }
}

char *plist_write_xml(const struct alloc *mem, const struct plist *p, size_t *length)
{
    struct writer w;
    static const char header[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                                 "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                                 "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                                 "<plist version=\"1.0\">\n";

    if (length != NULL) {
        *length = 0;
    }
    if (mem == NULL || p == NULL) {
        return NULL;
    }
    memset(&w, 0, sizeof(w));
    w.mem = mem;
    writer_string(&w, header);
    writer_value(&w, p, 0);
    writer_string(&w, "</plist>\n");
    if (w.failed) {
        mem->free(mem->ctx, w.bytes);
        return NULL;
    }
    if (length != NULL) {
        *length = w.len;
    }
    return w.bytes;
}
