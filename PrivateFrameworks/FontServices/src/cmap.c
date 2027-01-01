/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* `cmap`: characters to glyphs, formats 0, 4, 6, 10, 12, 13 and 14. */

#include "face.h"

/* Checks the arrays of a subtable once; the lookups still go through the reader. */
static bool map_check(struct bytes table, struct char_map *map)
{
    uint32_t format, count, length;

    if (!read_u16(table, 0, &format))
        return false;
    *map = (struct char_map){.format = format};
    switch (format) {
    case 0:
        map->count = 256;
        return part(table, 0, 6 + 256, &map->table);
    case 4:
        /* The length field is 16 bits and wrong in large fonts; the arrays decide. */
        if (!read_u16(table, 6, &count) || count < 2 || !has(table, 0, 16 + (uint64_t)count * 4))
            return false;
        map->table = table;
        map->count = count / 2;
        return true;
    case 6:
        if (!read_u16(table, 8, &count))
            return false;
        map->count = count;
        return part(table, 0, 10 + (uint64_t)count * 2, &map->table);
    case 10:
        if (!read_u32(table, 16, &count))
            return false;
        map->count = count;
        return part(table, 0, 20 + (uint64_t)count * 2, &map->table);
    case 12:
    case 13:
        if (!read_u32(table, 4, &length) || !read_u32(table, 12, &count))
            return false;
        map->count = count;
        return part(table, 0, 16 + (uint64_t)count * 12, &map->table);
    default:
        return false;
    }
}

/* How much an encoding is wanted; 0 is never used. Full Unicode before the BMP. */
static int encoding_rank(uint32_t platform, uint32_t encoding)
{
    if (platform == 3 && encoding == 10)
        return 9;
    if (platform == 0 && (encoding == 4 || encoding == 6))
        return 8;
    if (platform == 3 && encoding == 1)
        return 7;
    if (platform == 0 && encoding <= 3)
        return 3 + (int)encoding;
    if (platform == 3 && encoding == 0)
        return 2;
    if (platform == 1 && encoding == 0)
        return 1;
    return 0;
}

void characters_open(font_face_t face)
{
    struct bytes cmap, table;
    uint32_t count;
    int best = 0;

    if (!face_table(face, FONT_TAG('c', 'm', 'a', 'p'), &cmap) || !read_u16(cmap, 2, &count))
        return;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t platform, encoding, offset, format;
        struct char_map map;
        if (!read_u16(cmap, 4 + (uint64_t)i * 8, &platform) ||
            !read_u16(cmap, 6 + (uint64_t)i * 8, &encoding) ||
            !read_u32(cmap, 8 + (uint64_t)i * 8, &offset) || !rest(cmap, offset, &table))
            continue;
        if (platform == 0 && encoding == 5) {
            if (read_u16(table, 0, &format) && format == 14)
                face->selectors = table;
            continue;
        }
        const int rank = encoding_rank(platform, encoding);
        if (rank <= best || !map_check(table, &map))
            continue;
        map.symbol = platform == 3 && encoding == 0;
        map.roman = platform == 1;
        face->characters = map;
        best = rank;
    }
}

static uint32_t segment_glyph(const struct char_map *map, uint32_t code)
{
    const struct bytes t = map->table;
    const uint64_t size = (uint64_t)map->count * 2;
    const uint64_t ends = 14, starts = ends + size + 2, deltas = starts + size,
                   offsets = deltas + size;
    uint32_t low = 0, high = map->count, start, end, delta, offset, glyph;

    if (code > 0xFFFF)
        return 0;
    while (low < high) {
        const uint32_t middle = low + (high - low) / 2;
        if (!read_u16(t, ends + (uint64_t)middle * 2, &end))
            return 0;
        if (end < code)
            low = middle + 1;
        else
            high = middle;
    }
    if (low == map->count || !read_u16(t, starts + (uint64_t)low * 2, &start) || code < start ||
        !read_u16(t, deltas + (uint64_t)low * 2, &delta) ||
        !read_u16(t, offsets + (uint64_t)low * 2, &offset))
        return 0;
    if (offset == 0)
        return (code + delta) & 0xFFFF;
    /* 0xFFFF marks the last segment of some fonts, which has no glyphs. */
    if (offset == 0xFFFF ||
        !read_u16(t, offsets + (uint64_t)low * 2 + offset + (uint64_t)(code - start) * 2, &glyph) ||
        glyph == 0)
        return 0;
    return (glyph + delta) & 0xFFFF;
}

static uint32_t group_glyph(const struct char_map *map, uint32_t code)
{
    uint32_t low = 0, high = map->count, start, end, glyph;

    while (low < high) {
        const uint32_t middle = low + (high - low) / 2;
        const uint64_t at = 16 + (uint64_t)middle * 12;
        if (!read_u32(map->table, at, &start) || !read_u32(map->table, at + 4, &end) ||
            !read_u32(map->table, at + 8, &glyph))
            return 0;
        if (code < start) {
            high = middle;
        }
        else if (code > end) {
            low = middle + 1;
        }
        else {
            const uint64_t found = (uint64_t)glyph + (map->format == 12 ? code - start : 0);
            return found <= 0xFFFF ? (uint32_t)found : 0;
        }
    }
    return 0;
}

static uint32_t map_glyph(const struct char_map *map, uint32_t code)
{
    uint32_t first, glyph = 0;

    switch (map->format) {
    case 0:
        if (code < 256)
            (void)read_u8(map->table, 6 + (uint64_t)code, &glyph);
        return glyph;
    case 4:
        return segment_glyph(map, code);
    case 6:
        if (read_u16(map->table, 6, &first) && code >= first && code - first < map->count)
            (void)read_u16(map->table, 10 + (uint64_t)(code - first) * 2, &glyph);
        return glyph;
    case 10:
        if (read_u32(map->table, 12, &first) && code >= first && code - first < map->count)
            (void)read_u16(map->table, 20 + (uint64_t)(code - first) * 2, &glyph);
        return glyph;
    default:
        return group_glyph(map, code);
    }
}

uint32_t font_face_glyph(font_face_t face, uint32_t character)
{
    const struct char_map *const map = &face->characters;
    uint32_t glyph;

    if (character > 0x10FFFF)
        return 0;
    if (map->roman && character >= 128) {
        uint32_t code = 128;
        while (code < 256 && macintosh_roman(code) != character)
            code++;
        if (code == 256)
            return 0;
        character = code;
    }
    glyph = map_glyph(map, character);
    /* Symbol fonts keep their 256 codes in the private area. */
    if (glyph == 0 && map->symbol && character < 256)
        glyph = map_glyph(map, 0xF000 + character);
    return glyph < face->metrics.glyph_count ? glyph : 0;
}

/* True when one of the ranges at `offset` holds the character. */
static bool in_default_ranges(struct bytes table, uint32_t offset, uint32_t character)
{
    uint32_t low = 0, high, start, more;

    if (!read_u32(table, offset, &high))
        return false;
    while (low < high) {
        const uint32_t middle = low + (high - low) / 2;
        const uint64_t at = (uint64_t)offset + 4 + (uint64_t)middle * 4;
        if (!read_u24(table, at, &start) || !read_u8(table, at + 3, &more))
            return false;
        if (character < start)
            high = middle;
        else if (character > start + more)
            low = middle + 1;
        else
            return true;
    }
    return false;
}

static uint32_t own_mapping(struct bytes table, uint32_t offset, uint32_t character)
{
    uint32_t low = 0, high, value, glyph;

    if (!read_u32(table, offset, &high))
        return 0;
    while (low < high) {
        const uint32_t middle = low + (high - low) / 2;
        const uint64_t at = (uint64_t)offset + 4 + (uint64_t)middle * 5;
        if (!read_u24(table, at, &value) || !read_u16(table, at + 3, &glyph))
            return 0;
        if (character < value)
            high = middle;
        else if (character > value)
            low = middle + 1;
        else
            return glyph;
    }
    return 0;
}

uint32_t font_face_variant_glyph(font_face_t face, uint32_t character, uint32_t selector)
{
    const struct bytes table = face->selectors;
    uint32_t low = 0, high, value, ranges, own;

    if (!read_u32(table, 6, &high))
        return 0;
    while (low < high) {
        const uint32_t middle = low + (high - low) / 2;
        const uint64_t at = 10 + (uint64_t)middle * 11;
        if (!read_u24(table, at, &value) || !read_u32(table, at + 3, &ranges) ||
            !read_u32(table, at + 7, &own))
            return 0;
        if (selector < value) {
            high = middle;
        }
        else if (selector > value) {
            low = middle + 1;
        }
        else {
            if (ranges != 0 && in_default_ranges(table, ranges, character))
                return font_face_glyph(face, character);
            const uint32_t glyph = own != 0 ? own_mapping(table, own, character) : 0;
            return glyph < face->metrics.glyph_count ? glyph : 0;
        }
    }
    return 0;
}
