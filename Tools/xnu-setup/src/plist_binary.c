// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Binary property lists, format "bplist00": a reader and a writer.
 *
 * The file is: the eight bytes "bplist00"; the objects, each a marker byte
 * (type in the high four bits, a size or count in the low four) and its
 * payload; a table of the objects' file offsets; and a 32-byte trailer
 * giving the width of an offset, the width of an object reference, the
 * number of objects, the number of the top object and the offset of the
 * table. Every multi-byte number is big-endian.
 *
 *   0x00 null, 0x08 false, 0x09 true
 *   0x1n integer, 2^n bytes       0x2n real, 2^n bytes
 *   0x33 date, an 8-byte real     0x4n data, n bytes
 *   0x5n ASCII string, n bytes    0x6n UTF-16BE string, n code units
 *   0x8n UID, n+1 bytes           0xAn array, n object references
 *   0xDn dictionary, n key references then n value references
 *
 * A count of fifteen or more is written as n = 15 followed by an integer
 * object holding it.
 *
 * The writer numbers objects as Apple's does: the container first, then (for
 * a dictionary) all its keys and then all its values, depth first, and every
 * string, number, date and data value written once however often it occurs.
 * Its one freedom is the order of a dictionary's keys, which Apple takes
 * from a hash table: ours is the order of the input, so the same input gives
 * the same bytes everywhere.
 */

#include "plist.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define HEADER "bplist00"
#define HEADER_SIZE 8
#define TRAILER_SIZE 32
#define MAX_DEPTH 512

bool plist_is_binary(const uint8_t *data, size_t size)
{
    return size >= HEADER_SIZE && memcmp(data, "bplist", 6) == 0;
}

/* ---- reader ---- */

struct reader {
    const uint8_t *data;
    uint64_t size;
    uint64_t objects;
    uint64_t table;
    unsigned offset_width;
    unsigned ref_width;
    uint8_t *open;  /* per object: being read right now, to refuse cycles */
    uint64_t nodes; /* objects built, to refuse an exponential blow-up */
};

static uint64_t get_be(const uint8_t *bytes, unsigned width)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < width; i++) {
        value = (value << 8) | bytes[i];
    }
    return value;
}

static bool valid_width(uint64_t width)
{
    return width == 1 || width == 2 || width == 4 || width == 8;
}

/* A count in a marker's low four bits, or in the integer object after it.
 * Leaves *at behind the count. */
static uint64_t read_count(const struct reader *r, uint64_t *at, uint8_t marker)
{
    uint64_t count = marker & 0x0f;
    if (count != 0x0f) {
        return count;
    }
    if (*at >= r->table) {
        plist_fail("binary property list: truncated object");
    }
    uint8_t size_marker = r->data[*at];
    if ((size_marker & 0xf0) != 0x10 || (size_marker & 0x0f) > 3) {
        plist_fail("binary property list: malformed object size");
    }
    unsigned width = 1u << (size_marker & 0x0f);
    if (r->table - *at - 1 < width) {
        plist_fail("binary property list: truncated object");
    }
    count = get_be(r->data + *at + 1, width);
    *at += 1 + width;
    return count;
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

static struct plist *read_object(struct reader *r, uint64_t number, unsigned depth)
{
    if (number >= r->objects) {
        plist_fail("binary property list: reference to object %llu of %llu",
                   (unsigned long long)number, (unsigned long long)r->objects);
    }
    if (depth >= MAX_DEPTH) {
        plist_fail("binary property list: nested more than %d levels deep", MAX_DEPTH);
    }
    if (r->open[number] != 0) {
        plist_fail("binary property list: object %llu contains itself", (unsigned long long)number);
    }
    /* Objects may be shared, so a small file can describe a huge tree: stop
     * well before memory does. */
    if (++r->nodes > (1u << 24)) {
        plist_fail("binary property list: more than %u objects after expansion", 1u << 24);
    }
    uint64_t at = get_be(r->data + r->table + number * r->offset_width, r->offset_width);
    if (at < HEADER_SIZE || at >= r->table) {
        plist_fail("binary property list: object %llu lies outside the object area",
                   (unsigned long long)number);
    }
    uint8_t marker = r->data[at++];
    uint64_t left = r->table - at;
    struct plist *node;
    switch (marker & 0xf0) {
    case 0x00:
        if (marker != 0x08 && marker != 0x09) {
            plist_fail("binary property list: object of unsupported type 0x%02x", marker);
        }
        node = plist_new(PLIST_BOOL);
        node->integer = marker == 0x09;
        return node;
    case 0x10: {
        unsigned width = 1u << (marker & 0x0f);
        if (width > 16 || left < width) {
            plist_fail("binary property list: malformed integer");
        }
        node = plist_new(PLIST_INTEGER);
        if (width == 16) {
            /* Sixteen bytes carry a 64-bit value sign-extended. */
            uint64_t high = get_be(r->data + at, 8);
            uint64_t low = get_be(r->data + at + 8, 8);
            if (!((high == 0 && low <= (uint64_t)INT64_MAX) ||
                  (high == UINT64_MAX && low > (uint64_t)INT64_MAX))) {
                plist_fail("binary property list: integer does not fit 64 bits");
            }
            node->integer = (int64_t)low;
        }
        else {
            /* One, two and four bytes are unsigned; eight are signed. */
            node->integer = (int64_t)get_be(r->data + at, width);
        }
        return node;
    }
    case 0x20: {
        unsigned width = 1u << (marker & 0x0f);
        if ((width != 4 && width != 8) || left < width) {
            plist_fail("binary property list: malformed real");
        }
        node = plist_new(PLIST_REAL);
        if (width == 4) {
            uint32_t bits = (uint32_t)get_be(r->data + at, 4);
            float value;
            memcpy(&value, &bits, sizeof(value));
            node->real = (double)value;
        }
        else {
            uint64_t bits = get_be(r->data + at, 8);
            memcpy(&node->real, &bits, sizeof(node->real));
        }
        return node;
    }
    case 0x30: {
        if (marker != 0x33 || left < 8) {
            plist_fail("binary property list: malformed date");
        }
        uint64_t bits = get_be(r->data + at, 8);
        node = plist_new(PLIST_DATE);
        memcpy(&node->real, &bits, sizeof(node->real));
        return node;
    }
    case 0x40:
    case 0x50: {
        uint64_t count = read_count(r, &at, marker);
        if (count > r->table - at) {
            plist_fail("binary property list: truncated object");
        }
        bool string = (marker & 0xf0) == 0x50;
        node = plist_new(string ? PLIST_STRING : PLIST_DATA);
        node->bytes = plist_alloc((size_t)count + 1);
        memcpy(node->bytes, r->data + at, (size_t)count);
        node->size = (size_t)count;
        if (string) {
            for (size_t i = 0; i < node->size; i++) {
                if (node->bytes[i] == 0 || node->bytes[i] >= 0x80) {
                    plist_fail("binary property list: ASCII string holds byte 0x%02x",
                               node->bytes[i]);
                }
            }
        }
        return node;
    }
    case 0x60: {
        uint64_t count = read_count(r, &at, marker);
        if (count > (r->table - at) / 2) {
            plist_fail("binary property list: truncated object");
        }
        struct buffer text = {0};
        for (uint64_t i = 0; i < count; i++) {
            uint32_t unit = (uint32_t)get_be(r->data + at + 2 * i, 2);
            if (unit >= 0xd800 && unit <= 0xdbff && i + 1 < count) {
                uint32_t low = (uint32_t)get_be(r->data + at + 2 * i + 2, 2);
                if (low >= 0xdc00 && low <= 0xdfff) {
                    unit = 0x10000 + ((unit - 0xd800) << 10) + (low - 0xdc00);
                    i++;
                }
            }
            if (unit == 0 || (unit >= 0xd800 && unit <= 0xdfff)) {
                plist_fail("binary property list: string is not valid UTF-16");
            }
            put_utf8(&text, unit);
        }
        buffer_put_byte(&text, 0);
        node = plist_new(PLIST_STRING);
        node->bytes = text.data;
        node->size = text.size - 1;
        return node;
    }
    case 0x80: {
        /* A keyed-archiver UID. XML has no such type; Apple's converter
         * writes it as the dictionary { CF$UID = n }, and so does this. */
        unsigned width = (marker & 0x0fu) + 1;
        if (width > 8 || left < width) {
            plist_fail("binary property list: malformed UID");
        }
        struct plist *key = plist_new(PLIST_STRING);
        key->bytes = plist_alloc(7);
        memcpy(key->bytes, "CF$UID", 6);
        key->size = 6;
        struct plist *value = plist_new(PLIST_INTEGER);
        uint64_t uid = get_be(r->data + at, width);
        if (uid > (uint64_t)INT64_MAX) {
            plist_fail("binary property list: UID does not fit 63 bits");
        }
        value->integer = (int64_t)uid;
        node = plist_new(PLIST_DICT);
        plist_append(node, key);
        plist_append(node, value);
        return node;
    }
    case 0xa0:
    case 0xd0: {
        bool dict = (marker & 0xf0) == 0xd0;
        uint64_t count = read_count(r, &at, marker);
        uint64_t refs = dict ? 2 : 1;
        if (count > (r->table - at) / r->ref_width / refs) {
            plist_fail("binary property list: truncated object");
        }
        node = plist_new(dict ? PLIST_DICT : PLIST_ARRAY);
        r->open[number] = 1;
        for (uint64_t i = 0; i < count; i++) {
            const uint8_t *ref = r->data + at + i * r->ref_width;
            struct plist *item = read_object(r, get_be(ref, r->ref_width), depth + 1);
            if (dict) {
                if (item->kind != PLIST_STRING) {
                    plist_fail("binary property list: dictionary key is not a string");
                }
                if (plist_lookup(node, (const char *)item->bytes, item->size) != NULL) {
                    plist_fail("binary property list: key \"%s\" appears twice in one dictionary",
                               item->bytes);
                }
                plist_append(node, item);
                ref += count * r->ref_width;
                plist_append(node, read_object(r, get_be(ref, r->ref_width), depth + 1));
            }
            else {
                plist_append(node, item);
            }
        }
        r->open[number] = 0;
        return node;
    }
    default:
        plist_fail("binary property list: object of unsupported type 0x%02x", marker);
    }
}

struct plist *plist_read_binary(const uint8_t *data, size_t size)
{
    if (size < HEADER_SIZE + 1 + TRAILER_SIZE) {
        plist_fail("binary property list: truncated file");
    }
    if (memcmp(data, HEADER, HEADER_SIZE) != 0) {
        plist_fail("binary property list: unsupported version \"%.2s\"", (const char *)data + 6);
    }
    const uint8_t *trailer = data + size - TRAILER_SIZE;
    struct reader r = {0};
    r.data = data;
    r.size = size;
    r.offset_width = trailer[6];
    r.ref_width = trailer[7];
    r.objects = get_be(trailer + 8, 8);
    uint64_t top = get_be(trailer + 16, 8);
    r.table = get_be(trailer + 24, 8);
    uint64_t trailer_at = size - TRAILER_SIZE;
    if (!valid_width(r.offset_width) || !valid_width(r.ref_width)) {
        plist_fail("binary property list: malformed trailer");
    }
    if (r.table < HEADER_SIZE + 1 || r.table > trailer_at || r.objects == 0 ||
        r.objects > (trailer_at - r.table) / r.offset_width || top >= r.objects) {
        plist_fail("binary property list: malformed trailer");
    }
    r.open = plist_alloc((size_t)r.objects);
    struct plist *root = read_object(&r, top, 0);
    free(r.open);
    return root;
}

/* ---- writer ---- */

struct writer {
    struct plist **objects; /* in file order */
    size_t count;
    size_t capacity;
    struct plist **table; /* open-addressing set of the values written once */
    size_t table_size;    /* a power of two */
    size_t table_used;
};

static uint64_t hash_bytes(uint64_t hash, const void *data, size_t size)
{
    const uint8_t *bytes = data;
    for (size_t i = 0; i < size; i++) {
        hash = (hash ^ bytes[i]) * 0x100000001b3u;
    }
    return hash;
}

static uint64_t hash_value(const struct plist *node)
{
    uint64_t hash = 0xcbf29ce484222325u;
    uint8_t kind = (uint8_t)node->kind;
    hash = hash_bytes(hash, &kind, 1);
    switch (node->kind) {
    case PLIST_STRING:
    case PLIST_DATA:
        return hash_bytes(hash, node->bytes, node->size);
    case PLIST_INTEGER:
    case PLIST_BOOL:
        return hash_bytes(hash, &node->integer, sizeof(node->integer));
    default:
        return hash_bytes(hash, &node->real, sizeof(node->real));
    }
}

/* Equal as the file would store them: an integer 1 and a real 1.0 differ,
 * and reals are equal when their bits are. */
static bool same_value(const struct plist *a, const struct plist *b)
{
    if (a->kind != b->kind) {
        return false;
    }
    switch (a->kind) {
    case PLIST_STRING:
    case PLIST_DATA:
        return a->size == b->size && memcmp(a->bytes, b->bytes, a->size) == 0;
    case PLIST_INTEGER:
    case PLIST_BOOL:
        return a->integer == b->integer;
    default:
        return memcmp(&a->real, &b->real, sizeof(a->real)) == 0;
    }
}

static void table_insert(struct writer *w, struct plist *node)
{
    size_t slot = (size_t)hash_value(node) & (w->table_size - 1);
    while (w->table[slot] != NULL) {
        slot = (slot + 1) & (w->table_size - 1);
    }
    w->table[slot] = node;
}

static struct plist *table_find(const struct writer *w, const struct plist *node)
{
    if (w->table_size == 0) {
        return NULL;
    }
    size_t slot = (size_t)hash_value(node) & (w->table_size - 1);
    while (w->table[slot] != NULL) {
        if (same_value(w->table[slot], node)) {
            return w->table[slot];
        }
        slot = (slot + 1) & (w->table_size - 1);
    }
    return NULL;
}

static void add_object(struct writer *w, struct plist *node)
{
    if (w->count == w->capacity) {
        size_t capacity = w->capacity == 0 ? 256 : w->capacity * 2;
        w->objects = plist_realloc(w->objects, capacity * sizeof(*w->objects));
        w->capacity = capacity;
    }
    node->ref = w->count;
    w->objects[w->count++] = node;
}

static void number_objects(struct writer *w, struct plist *node)
{
    if (node->kind == PLIST_DICT || node->kind == PLIST_ARRAY) {
        add_object(w, node);
        if (node->kind == PLIST_DICT) {
            for (size_t i = 0; i < node->count; i += 2) {
                number_objects(w, node->items[i]);
            }
            for (size_t i = 1; i < node->count; i += 2) {
                number_objects(w, node->items[i]);
            }
        }
        else {
            for (size_t i = 0; i < node->count; i++) {
                number_objects(w, node->items[i]);
            }
        }
        return;
    }
    const struct plist *seen = table_find(w, node);
    if (seen != NULL) {
        node->ref = seen->ref;
        return;
    }
    add_object(w, node);
    if ((w->table_used + 1) * 2 > w->table_size) {
        size_t old_size = w->table_size;
        struct plist **old = w->table;
        w->table_size = old_size == 0 ? 1024 : old_size * 2;
        w->table = plist_alloc(w->table_size * sizeof(*w->table));
        for (size_t i = 0; i < old_size; i++) {
            if (old[i] != NULL) {
                table_insert(w, old[i]);
            }
        }
        free(old);
    }
    table_insert(w, node);
    w->table_used++;
}

static void put_be(struct buffer *out, uint64_t value, unsigned width)
{
    uint8_t bytes[8];
    for (unsigned i = 0; i < width; i++) {
        bytes[i] = (uint8_t)(value >> (8 * (width - 1 - i)));
    }
    buffer_put(out, bytes, width);
}

/* The narrowest of 1, 2, 4 and 8 bytes that holds the value. */
static unsigned width_of(uint64_t value)
{
    return value <= 0xff ? 1 : value <= 0xffff ? 2 : value <= 0xffffffffu ? 4 : 8;
}

/* An integer object. Non-negative values take the narrowest width, which the
 * format reads back as unsigned; negative ones always take eight bytes. */
static void put_integer(struct buffer *out, int64_t value)
{
    unsigned width = value < 0 ? 8 : width_of((uint64_t)value);
    unsigned log2 = width == 1 ? 0 : width == 2 ? 1 : width == 4 ? 2 : 3;
    buffer_put_byte(out, (uint8_t)(0x10 | log2));
    put_be(out, (uint64_t)value, width);
}

static void put_marker(struct buffer *out, uint8_t type, uint64_t count)
{
    if (count < 15) {
        buffer_put_byte(out, (uint8_t)(type | count));
    }
    else {
        if (count > (uint64_t)INT64_MAX) {
            plist_fail("object too large for a binary property list");
        }
        buffer_put_byte(out, (uint8_t)(type | 0x0f));
        put_integer(out, (int64_t)count);
    }
}

static void put_string(struct buffer *out, const struct plist *node)
{
    bool ascii = true;
    for (size_t i = 0; i < node->size; i++) {
        if (node->bytes[i] >= 0x80) {
            ascii = false;
            break;
        }
    }
    if (ascii) {
        put_marker(out, 0x50, node->size);
        buffer_put(out, node->bytes, node->size);
        return;
    }
    /* UTF-8 (checked when it was read) to UTF-16BE. */
    struct buffer units = {0};
    size_t i = 0;
    while (i < node->size) {
        uint8_t lead = node->bytes[i];
        size_t length = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        uint32_t code = length == 1   ? lead
                        : length == 2 ? lead & 0x1fu
                        : length == 3 ? lead & 0x0fu
                                      : lead & 0x07u;
        for (size_t k = 1; k < length; k++) {
            code = (code << 6) | (node->bytes[i + k] & 0x3fu);
        }
        i += length;
        if (code >= 0x10000) {
            code -= 0x10000;
            put_be(&units, 0xd800 + (code >> 10), 2);
            put_be(&units, 0xdc00 + (code & 0x3ff), 2);
        }
        else {
            put_be(&units, code, 2);
        }
    }
    put_marker(out, 0x60, units.size / 2);
    buffer_put(out, units.data, units.size);
    free(units.data);
}

void plist_write_binary(struct plist *root, struct buffer *out)
{
    struct writer w = {0};
    number_objects(&w, root);
    unsigned ref_width = width_of(w.count);
    uint64_t *offsets = plist_alloc(w.count * sizeof(*offsets));

    buffer_put(out, HEADER, HEADER_SIZE);
    for (size_t n = 0; n < w.count; n++) {
        const struct plist *node = w.objects[n];
        uint64_t bits;
        offsets[n] = out->size;
        switch (node->kind) {
        case PLIST_DICT:
            put_marker(out, 0xd0, node->count / 2);
            for (size_t i = 0; i < node->count; i += 2) {
                put_be(out, node->items[i]->ref, ref_width);
            }
            for (size_t i = 1; i < node->count; i += 2) {
                put_be(out, node->items[i]->ref, ref_width);
            }
            break;
        case PLIST_ARRAY:
            put_marker(out, 0xa0, node->count);
            for (size_t i = 0; i < node->count; i++) {
                put_be(out, node->items[i]->ref, ref_width);
            }
            break;
        case PLIST_STRING:
            put_string(out, node);
            break;
        case PLIST_INTEGER:
            put_integer(out, node->integer);
            break;
        case PLIST_REAL:
        case PLIST_DATE:
            memcpy(&bits, &node->real, sizeof(bits));
            buffer_put_byte(out, node->kind == PLIST_REAL ? 0x23 : 0x33);
            put_be(out, bits, 8);
            break;
        case PLIST_BOOL:
            buffer_put_byte(out, node->integer != 0 ? 0x09 : 0x08);
            break;
        case PLIST_DATA:
            put_marker(out, 0x40, node->size);
            buffer_put(out, node->bytes, node->size);
            break;
        }
    }

    uint64_t table = out->size;
    unsigned offset_width = width_of(table);
    for (size_t n = 0; n < w.count; n++) {
        put_be(out, offsets[n], offset_width);
    }
    static const uint8_t unused[6] = {0}; /* five unused bytes and the sort version */
    buffer_put(out, unused, sizeof(unused));
    buffer_put_byte(out, (uint8_t)offset_width);
    buffer_put_byte(out, (uint8_t)ref_width);
    put_be(out, w.count, 8);
    put_be(out, root->ref, 8);
    put_be(out, table, 8);

    free(offsets);
    free(w.objects);
    free(w.table);
}
