/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The `name` table, and the names of glyphs. */

#include <string.h>

#include "face.h"

enum {
    PLATFORM_UNICODE = 0,
    PLATFORM_MACINTOSH = 1,
    PLATFORM_WINDOWS = 3,
    NAME_RECORD_BYTES = 12,
    POST_HEADER_BYTES = 32,
    POST_ROMAN_NAMES = 258
};

/* ---- Text that is cut between characters ---- */

struct text {
    char *buffer;
    size_t size;    /* of the buffer */
    size_t length;  /* of the whole text */
    size_t written; /* of what fits */
    bool full, ended;
};

static struct text text_start(char *buffer, size_t size)
{
    return (struct text){.buffer = buffer, .size = buffer == NULL ? 0 : size};
}

static void text_add(struct text *text, const uint8_t *bytes, size_t count)
{
    text->length += count;
    if (text->full || text->size - text->written <= count) {
        /* Nothing after a character that did not fit, or the cut would be a hole. */
        text->full = true;
        return;
    }
    memcpy(text->buffer + text->written, bytes, count);
    text->written += count;
}

static void text_add_character(struct text *text, uint32_t c)
{
    uint8_t utf8[4];

    /* The text is a C string, so U+0000 is its end; some old fonts pad names with it. */
    text->ended = text->ended || c == 0;
    if (text->ended)
        return;

    if (c < 0x80) {
        utf8[0] = (uint8_t)c;
        text_add(text, utf8, 1);
    }
    else if (c < 0x800) {
        utf8[0] = (uint8_t)(0xC0 | c >> 6);
        utf8[1] = (uint8_t)(0x80 | (c & 63));
        text_add(text, utf8, 2);
    }
    else if (c < 0x10000) {
        utf8[0] = (uint8_t)(0xE0 | c >> 12);
        utf8[1] = (uint8_t)(0x80 | (c >> 6 & 63));
        utf8[2] = (uint8_t)(0x80 | (c & 63));
        text_add(text, utf8, 3);
    }
    else {
        utf8[0] = (uint8_t)(0xF0 | c >> 18);
        utf8[1] = (uint8_t)(0x80 | (c >> 12 & 63));
        utf8[2] = (uint8_t)(0x80 | (c >> 6 & 63));
        utf8[3] = (uint8_t)(0x80 | (c & 63));
        text_add(text, utf8, 4);
    }
}

static size_t text_end(struct text *text)
{
    if (text->size != 0)
        text->buffer[text->written] = '\0';
    return text->length;
}

/* ---- The name table ---- */

void names_open(font_face_t face)
{
    struct bytes table;
    uint32_t count, strings;

    if (!face_table(face, FONT_TAG('n', 'a', 'm', 'e'), &table) || !read_u16(table, 2, &count) ||
        !read_u16(table, 4, &strings) || !rest(table, strings, &face->name_strings))
        return;
    if (count > MAX_NAMES)
        count = MAX_NAMES;
    if (part(table, 6, (uint64_t)count * NAME_RECORD_BYTES, &face->name))
        face->name_count = count;
}

uint32_t font_face_name_count(font_face_t face)
{
    return face->name_count;
}

bool font_face_name_at(font_face_t face, uint32_t index, struct font_name *name)
{
    const uint64_t at = (uint64_t)index * NAME_RECORD_BYTES;
    uint32_t platform, encoding, language, id, length, offset;
    struct bytes string;

    if (index >= face->name_count || !read_u16(face->name, at, &platform) ||
        !read_u16(face->name, at + 2, &encoding) || !read_u16(face->name, at + 4, &language) ||
        !read_u16(face->name, at + 6, &id) || !read_u16(face->name, at + 8, &length) ||
        !read_u16(face->name, at + 10, &offset) ||
        !part(face->name_strings, offset, length, &string))
        return false;
    *name = (struct font_name){.platform = (uint16_t)platform,
                               .encoding = (uint16_t)encoding,
                               .language = (uint16_t)language,
                               .name = (uint16_t)id,
                               .bytes = string.at,
                               .length = length};
    return true;
}

static bool is_utf16(const struct font_name *name)
{
    return name->platform == PLATFORM_UNICODE ||
           (name->platform == PLATFORM_WINDOWS &&
            (name->encoding == 0 || name->encoding == 1 || name->encoding == 10));
}

/* How good a record is for an English reader; 0 when its encoding is not read. */
static uint32_t name_rank(const struct font_name *name)
{
    if (name->platform == PLATFORM_WINDOWS && is_utf16(name))
        return name->language == 0x0409 ? 6 : (name->language & 0x3FF) == 9 ? 5 : 1;
    if (name->platform == PLATFORM_UNICODE)
        return 4;
    if (name->platform == PLATFORM_MACINTOSH && name->encoding == 0)
        return name->language == 0 ? 3 : 1;
    return 0;
}

size_t font_face_copy_name(font_face_t face, uint16_t id, char *buffer, size_t size)
{
    struct text text = text_start(buffer, size);
    struct font_name name, best = {0};
    uint32_t best_rank = 0;

    for (uint32_t i = 0; i < face->name_count; i++) {
        if (!font_face_name_at(face, i, &name) || name.name != id || name.length == 0)
            continue;
        const uint32_t rank = name_rank(&name);
        if (rank > best_rank) {
            best_rank = rank;
            best = name;
        }
    }
    if (best_rank == 0)
        return text_end(&text);

    if (!is_utf16(&best)) {
        for (uint32_t i = 0; i < best.length; i++)
            text_add_character(&text, macintosh_roman(best.bytes[i]));
        return text_end(&text);
    }
    const struct bytes bytes = {best.bytes, best.length};
    uint32_t unit, low;
    for (uint64_t at = 0; read_u16(bytes, at, &unit); at += 2) {
        if (unit >= 0xD800 && unit <= 0xDBFF && read_u16(bytes, at + 2, &low) && low >= 0xDC00 &&
            low <= 0xDFFF) {
            unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
            at += 2;
        }
        else if (unit >= 0xD800 && unit <= 0xDFFF) {
            unit = 0xFFFD; /* half of a pair */
        }
        text_add_character(&text, unit);
    }
    return text_end(&text);
}

/* ---- The names of glyphs ---- */

/* Walks the Pascal strings of a `post` format 2. */
struct post_names {
    struct bytes strings;
    uint64_t at;
    uint32_t next;
};

static bool post_next(struct post_names *names, struct bytes *name)
{
    uint32_t length;

    if (!read_u8(names->strings, names->at, &length) ||
        !part(names->strings, names->at + 1, length, name))
        return false;
    names->at += 1 + (uint64_t)length;
    names->next++;
    return true;
}

/* The format, the number of glyphs it names, and the strings of format 2. */
static uint32_t post_open(font_face_t face, uint32_t *count, struct post_names *names)
{
    uint32_t version;

    *names = (struct post_names){0};
    if (!read_u32(face->post, 0, &version))
        return 0;
    if (version == 0x00010000) {
        *count = POST_ROMAN_NAMES;
        return 1;
    }
    if (version != 0x00020000 || !read_u16(face->post, POST_HEADER_BYTES, count) ||
        !rest(face->post, POST_HEADER_BYTES + 2 + (uint64_t)*count * 2, &names->strings))
        return 0;
    return 2;
}

static struct bytes bytes_of(const char *text)
{
    return (struct bytes){(const uint8_t *)text, strlen(text)};
}

/* Mark i is string i * MARK_STEP. */
static void post_mark(font_face_t face, struct marks *marks)
{
    struct post_names names;
    struct bytes name;
    uint32_t count;

    if (post_open(face, &count, &names) != 2)
        return;
    while (names.next < 65536 - POST_ROMAN_NAMES) {
        if (names.next % MARK_STEP == 0) {
            marks->at[marks->count].offset = (uint32_t)names.at;
            marks->at[marks->count++].first = names.next;
        }
        if (!post_next(&names, &name))
            return;
    }
}

static bool post_name(font_face_t face, uint32_t glyph, struct bytes *name)
{
    struct post_names names;
    uint32_t count, index = glyph;
    const uint32_t format = post_open(face, &count, &names);

    if (format == 0 || glyph >= count)
        return false;
    if (format == 2 && !read_u16(face->post, POST_HEADER_BYTES + 2 + (uint64_t)glyph * 2, &index))
        return false;
    if (index < POST_ROMAN_NAMES) {
        *name = bytes_of(macintosh_glyph_name(index));
        return true;
    }
    index -= POST_ROMAN_NAMES;
    const struct marks *const marks = marks_get(face, &face->post_marks, post_mark);
    if (marks == NULL || index / MARK_STEP >= marks->count)
        return false; /* the strings end before this one */
    names.at = marks->at[index / MARK_STEP].offset;
    names.next = marks->at[index / MARK_STEP].first;
    do {
        if (!post_next(&names, name))
            return false;
    } while (names.next <= index);
    return true;
}

/* The names of glyphs are ASCII by the standards; a byte that is not is taken as Latin 1. */
static void text_add_name(struct text *text, struct bytes name)
{
    for (uint64_t i = 0; i < name.length; i++)
        text_add_character(text, name.at[i]);
}

bool name_spells(struct bytes name, struct bytes text)
{
    char spelled[MAX_GLYPH_NAME_BYTES * 2 + 1]; /* Latin 1 takes two bytes at most */
    struct text own = text_start(spelled, sizeof(spelled));

    /* Most names differ at once. */
    if (name.length == 0 || text.length == 0 || (name.at[0] < 0x80 && name.at[0] != text.at[0]))
        return false;
    text_add_name(&own, name);
    return text_end(&own) == text.length && memcmp(spelled, text.at, (size_t)text.length) == 0;
}

/* A font with character set names keeps them there, and its `post` has none. */
static bool names_in_cff(font_face_t face)
{
    return face->metrics.outlines == FONT_OUTLINE_CFF && !face->cff.by_cid;
}

size_t font_face_copy_glyph_name(font_face_t face, uint32_t glyph, char *buffer, size_t size)
{
    struct text text = text_start(buffer, size);
    struct bytes name;

    if (glyph < face->metrics.glyph_count &&
        (names_in_cff(face) ? cff_glyph_name(face, glyph, &name) : post_name(face, glyph, &name)))
        text_add_name(&text, name);
    return text_end(&text);
}

bool font_face_glyph_with_name(font_face_t face, const char *name, uint32_t *glyph)
{
    const struct bytes wanted = bytes_of(name);
    uint8_t marked[65536 / 8] = {0}; /* the numbers in the array of format 2 that mean `name` */
    struct post_names names;
    struct bytes other;
    uint32_t count, value;

    if (wanted.length == 0)
        return false;
    if (names_in_cff(face))
        return cff_glyph_with_name(face, wanted, glyph);

    const uint32_t format = post_open(face, &count, &names);
    if (format == 0)
        return false;
    for (uint32_t i = 0; i < POST_ROMAN_NAMES; i++) {
        if (name_spells(bytes_of(macintosh_glyph_name(i)), wanted))
            marked[i / 8] |= (uint8_t)(1 << i % 8);
    }
    /* Format 2 may also spell a name of that list out, or one name twice. */
    while (format == 2 && names.next < 65536 - POST_ROMAN_NAMES && post_next(&names, &other)) {
        const uint32_t i = POST_ROMAN_NAMES + names.next - 1;
        if (name_spells(other, wanted))
            marked[i / 8] |= (uint8_t)(1 << i % 8);
    }
    for (uint32_t i = 0; i < count && i < face->metrics.glyph_count; i++) {
        value = i;
        if (format == 2 && !read_u16(face->post, POST_HEADER_BYTES + 2 + (uint64_t)i * 2, &value))
            return false;
        if ((marked[value / 8] >> value % 8 & 1) != 0) {
            *glyph = i;
            return true;
        }
    }
    return false;
}
