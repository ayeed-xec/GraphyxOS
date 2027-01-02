/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Font files made by hand for the parser's suite and its fuzzer, from the OpenType
 * specification and Adobe Technical Notes 5176 and 5177. Each starts as the test
 * font of the CoreText probes, and has tables replaced or added. A builder that
 * runs out of memory ends the program.
 */

#ifndef FONTS_H
#define FONTS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TESTFONT_BYTES_ONLY 1
#include "testfont.h"

struct buffer {
    uint8_t *at;
    size_t size, room;
};

static inline void put(struct buffer *b, const void *bytes, size_t count)
{
    if (b->size + count > b->room) {
        b->room = (b->size + count) * 2;
        b->at = realloc(b->at, b->room);
        if (b->at == NULL)
            abort();
    }
    if (count != 0)
        memcpy(b->at + b->size, bytes, count);
    b->size += count;
}

static inline void put8(struct buffer *b, uint32_t v)
{
    const uint8_t byte = (uint8_t)v;
    put(b, &byte, 1);
}

static inline void put16(struct buffer *b, uint32_t v)
{
    put8(b, v >> 8);
    put8(b, v);
}

static inline void put32(struct buffer *b, uint32_t v)
{
    put16(b, v >> 16);
    put16(b, v);
}

static inline void put_s16(struct buffer *b, int v)
{
    put16(b, (uint32_t)v);
}

static inline void put_buffer(struct buffer *b, struct buffer *from)
{
    put(b, from->at, from->size);
    free(from->at);
    *from = (struct buffer){0};
}

static inline void set16(uint8_t *at, uint32_t v)
{
    at[0] = (uint8_t)(v >> 8);
    at[1] = (uint8_t)v;
}

static inline void set32(uint8_t *at, uint32_t v)
{
    set16(at, v >> 16);
    set16(at + 2, v);
}

static inline uint32_t get32(const uint8_t *at)
{
    return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static inline void put_words(struct buffer *b, const uint16_t *words, size_t count)
{
    for (size_t i = 0; i < count; i++)
        put16(b, words[i]);
}

#define PUT_WORDS(b, words) put_words(b, words, sizeof(words) / sizeof((words)[0]))

/* ---- Files ---- */

struct table {
    const char *tag;
    struct buffer bytes; /* freed by font_with */
};

/* `base` with the tables of the list in place of its own of the same tag, or added. */
static inline struct buffer font_with(const struct buffer *base, uint32_t version,
                                      struct table *tables, size_t count)
{
    const uint32_t old = (uint32_t)base->at[4] << 8 | base->at[5];
    struct buffer file = {0}, data = {0};
    uint32_t kept = 0;

    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            put32(&file, version);
            put16(&file, kept + (uint32_t)count);
            put16(&file, 0); /* the search fields, which nothing reads */
            put32(&file, 0);
        }
        for (uint32_t i = 0; i < old; i++) {
            const uint8_t *const record = base->at + 12 + i * 16;
            bool replaced = false;
            for (size_t n = 0; n < count; n++)
                replaced |= memcmp(tables[n].tag, record, 4) == 0;
            if (replaced)
                continue;
            if (pass == 0) {
                kept++;
                continue;
            }
            put(&file, record, 8);
            put32(&file, (uint32_t)(12 + (kept + count) * 16 + data.size));
            put(&file, record + 12, 4);
            put(&data, base->at + get32(record + 8), get32(record + 12));
        }
    }
    for (size_t n = 0; n < count; n++) {
        put(&file, tables[n].tag, 4);
        put32(&file, 0);
        put32(&file, (uint32_t)(12 + (kept + count) * 16 + data.size));
        put32(&file, (uint32_t)tables[n].bytes.size);
        put_buffer(&data, &tables[n].bytes);
    }
    put_buffer(&file, &data);
    return file;
}

static inline struct buffer plain_font(unsigned flags)
{
    const struct testfont_options options = {.flags = flags};
    struct buffer font = {0};
    size_t size = 0;
    unsigned char *const bytes = testfont_build(&options, &size);

    if (bytes == NULL)
        abort();
    put(&font, bytes, size);
    free(bytes);
    return font;
}

/* A collection of two files; their table offsets move by where each one starts. */
static inline struct buffer collection(const struct buffer *one, const struct buffer *two)
{
    struct buffer file = {0};
    const struct buffer *const fonts[2] = {one, two};
    uint32_t start = 20;

    put(&file, "ttcf", 4);
    put32(&file, 0x00010000);
    put32(&file, 2);
    put32(&file, start);
    put32(&file, start + (uint32_t)one->size);
    for (int i = 0; i < 2; i++) {
        put(&file, fonts[i]->at, fonts[i]->size);
        const uint32_t tables = (uint32_t)fonts[i]->at[4] << 8 | fonts[i]->at[5];
        for (uint32_t t = 0; t < tables; t++) {
            uint8_t *const offset = file.at + start + 12 + t * 16 + 8;
            set32(offset, get32(offset) + start);
        }
        start += (uint32_t)fonts[i]->size;
    }
    return file;
}

static inline struct buffer maxp_table(uint32_t glyphs)
{
    struct buffer b = {0};
    put32(&b, 0x00010000);
    put16(&b, glyphs);
    for (int i = 0; i < 13; i++)
        put16(&b, 0);
    return b;
}

/* ---- glyf ---- */

struct glyphs {
    struct buffer glyf, loca;
};

static inline void glyph_end(struct glyphs *g)
{
    while (g->glyf.size % 4 != 0)
        put8(&g->glyf, 0);
    put32(&g->loca, (uint32_t)g->glyf.size);
}

/* The header; contours is -1 for components. The box matters only for xMin and yMax. */
static inline void glyph_start(struct glyphs *g, int contours, int x_min, int y_max)
{
    if (g->loca.size == 0)
        put32(&g->loca, 0);
    put_s16(&g->glyf, contours);
    put_s16(&g->glyf, x_min);
    put_s16(&g->glyf, 0);
    put_s16(&g->glyf, 0);
    put_s16(&g->glyf, y_max);
}

static inline void glyph_empty(struct glyphs *g)
{
    if (g->loca.size == 0)
        put32(&g->loca, 0);
    glyph_end(g);
}

/* One contour of points on the curve, every number in two bytes. */
static inline void glyph_contour(struct glyphs *g, const int (*points)[2], int count)
{
    int x_min = points[0][0], y_max = points[0][1];

    for (int i = 1; i < count; i++) {
        x_min = points[i][0] < x_min ? points[i][0] : x_min;
        y_max = points[i][1] > y_max ? points[i][1] : y_max;
    }
    glyph_start(g, 1, x_min, y_max);
    put16(&g->glyf, (uint32_t)count - 1);
    put16(&g->glyf, 0);
    for (int i = 0; i < count; i++)
        put8(&g->glyf, 1);
    for (int axis = 0; axis < 2; axis++) {
        for (int i = 0; i < count; i++)
            put_s16(&g->glyf, points[i][axis] - (i == 0 ? 0 : points[i - 1][axis]));
    }
    glyph_end(g);
}

/* `count` contour points at the origin, in as few bytes as the format allows. */
static inline void glyph_many_points(struct glyphs *g, uint32_t count)
{
    glyph_start(g, 1, 0, 0);
    put16(&g->glyf, count - 1);
    put16(&g->glyf, 0);
    while (count != 0) {
        const uint32_t run = count > 256 ? 256 : count;
        put8(&g->glyf, 1 | 8 | 16 | 32); /* on the curve, repeated, the same x and y */
        put8(&g->glyf, run - 1);
        count -= run;
    }
    glyph_end(g);
}

/* hmtx with the same advance and a left side bearing of 50 for each glyph. */
static inline struct buffer hmtx_table(uint32_t advance, int bearing, uint32_t glyphs)
{
    struct buffer b = {0};
    for (uint32_t i = 0; i < (glyphs < 29 ? 29 : glyphs); i++) {
        put16(&b, advance);
        put_s16(&b, bearing);
    }
    return b;
}

static inline struct buffer glyf_font(const struct buffer *base, struct glyphs *g, int bearing,
                                      struct table *more, size_t more_count)
{
    const uint32_t count = (uint32_t)(g->loca.size / 4 - 1);
    struct table tables[16] = {{"glyf", g->glyf},
                               {"loca", g->loca},
                               {"maxp", maxp_table(count)},
                               {"hmtx", hmtx_table(600, bearing, count)}};

    *g = (struct glyphs){{0}, {0}};
    for (size_t i = 0; i < more_count; i++)
        tables[4 + i] = more[i];
    return font_with(base, 0x00010000, tables, 4 + more_count);
}

/* ---- Variations ---- */

/* Axes wght 100..400..900 and wdth 50..100..200, one instance at 900 and 200. */
static inline struct buffer fvar_table(uint32_t axes)
{
    struct buffer b = {0};
    put32(&b, 0x00010000);
    put16(&b, 16);
    put16(&b, 2);
    put16(&b, axes);
    put16(&b, 20);
    put16(&b, 1);
    put16(&b, 4 + axes * 4);
    for (uint32_t i = 0; i < axes; i++) {
        put(&b, i == 0 ? "wght" : "wdth", 4);
        put32(&b, (i == 0 ? 100U : 50U) << 16);
        put32(&b, (i == 0 ? 400U : 100U) << 16);
        put32(&b, (i == 0 ? 900U : 200U) << 16);
        put16(&b, i == 0 ? 0 : 1);
        put16(&b, 256 + i);
    }
    put16(&b, 258);
    put16(&b, 0);
    for (uint32_t i = 0; i < axes; i++)
        put32(&b, (i == 0 ? 900U : 200U) << 16);
    return b;
}

static inline struct buffer avar_table(void)
{
    /* On axis 1 the normalised 0.5 means 0.25; axis 2 is left alone. */
    static const int pairs[][2] = {{-16384, -16384}, {0, 0}, {8192, 4096}, {16384, 16384}};
    struct buffer b = {0};
    put32(&b, 0x00010000);
    put16(&b, 0);
    put16(&b, 2);
    put16(&b, 4);
    for (int i = 0; i < 4; i++) {
        put_s16(&b, pairs[i][0]);
        put_s16(&b, pairs[i][1]);
    }
    put16(&b, 0);
    return b;
}

/* A store for two axes with one region for each, its peak at the axis' end, and one
   row of two 16-bit deltas for every item. */
static inline struct buffer store_table(const int (*rows)[2], uint32_t count)
{
    struct buffer b = {0};
    put16(&b, 1);
    put32(&b, 12);
    put16(&b, 1);
    put32(&b, 12 + 4 + 24);
    put16(&b, 2);
    put16(&b, 2);
    for (int region = 0; region < 2; region++) {
        for (int axis = 0; axis < 2; axis++) {
            put16(&b, 0);
            put16(&b, region == axis ? 0x4000 : 0);
            put16(&b, region == axis ? 0x4000 : 0);
        }
    }
    put16(&b, count);
    put16(&b, 2);
    put16(&b, 2);
    put16(&b, 0);
    put16(&b, 1);
    for (uint32_t i = 0; i < count; i++) {
        put_s16(&b, rows[i][0]);
        put_s16(&b, rows[i][1]);
    }
    return b;
}

static inline struct buffer hvar_table(const int (*rows)[2], uint32_t count)
{
    struct buffer b = {0}, store = store_table(rows, count);
    put32(&b, 0x00010000);
    put32(&b, 20);
    for (int i = 0; i < 3; i++)
        put32(&b, 0);
    put_buffer(&b, &store);
    return b;
}

/* gvar for two axes and one glyph that varies: glyph 1, whose four points move by what
   `data` says; `data` is the glyph's whole variation data. */
static inline struct buffer gvar_table(struct buffer *data, uint32_t glyphs, uint32_t axes)
{
    struct buffer b = {0};
    const uint32_t start = 20 + (glyphs + 1) * 4;

    while (data->size % 4 != 0)
        put8(data, 0);
    put32(&b, 0x00010000);
    put16(&b, axes);
    put16(&b, 0);
    put32(&b, start);
    put16(&b, glyphs);
    put16(&b, 1);
    put32(&b, start);
    for (uint32_t i = 0; i <= glyphs; i++)
        put32(&b, i < 2 ? 0 : (uint32_t)data->size);
    put_buffer(&b, data);
    return b;
}

/* Square 50..550 by 0..700. At weight 1 all points and the advance move by numbers of their
   own; at width 1 two opposite corners are named and the others follow. */
static inline struct buffer square_deltas(void)
{
    struct buffer d = {0}, first = {0}, second = {0};
    static const int x[8] = {0, 0, 100, 100, 0, 100, 0, 0};

    put8(&first, 0); /* every point */
    put8(&first, 7);
    for (int i = 0; i < 8; i++)
        put8(&first, (uint32_t)x[i]);
    put8(&first, 0x80 | 7);

    put8(&second, 2); /* two points, in bytes: 0 and 2 more */
    put8(&second, 1);
    put8(&second, 0);
    put8(&second, 2);
    put8(&second, 0x40 | 1); /* x in words */
    put_s16(&second, -200);
    put_s16(&second, 200);
    put8(&second, 1); /* y in bytes */
    put8(&second, 0);
    put8(&second, 20);

    put16(&d, 2);
    put16(&d, 4 + 2 * 8);
    put16(&d, (uint32_t)first.size);
    put16(&d, 0x8000 | 0x2000);
    put16(&d, 0x4000);
    put16(&d, 0);
    put16(&d, (uint32_t)second.size);
    put16(&d, 0x8000 | 0x2000);
    put16(&d, 0);
    put16(&d, 0x4000);
    put_buffer(&d, &first);
    put_buffer(&d, &second);
    return d;
}

static const int square[4][2] = {{50, 0}, {50, 700}, {550, 700}, {550, 0}};

static inline struct buffer variable_font(const struct buffer *base, bool with_hvar)
{
    static const int rows[3][2] = {{0, 0}, {100, 31}, {7, -700}};
    struct glyphs g = {{0}, {0}};
    struct buffer deltas = square_deltas();
    struct table more[] = {{"fvar", fvar_table(2)},
                           {"avar", avar_table()},
                           {"gvar", gvar_table(&deltas, 3, 2)},
                           {"HVAR", hvar_table(rows, 3)}};

    glyph_empty(&g);
    glyph_contour(&g, square, 4);
    glyph_contour(&g, square, 4);
    if (!with_hvar)
        free(more[3].bytes.at);
    return glyf_font(base, &g, 50, more, with_hvar ? 4 : 3);
}

/* A store for two axes with three regions: 0 grows with the weight, 1 with the width, and 2
   is there from a quarter of the weight to its end, with its peak half way. Two rows of a
   16-bit and an 8-bit delta for regions 0 and 1, and one of a 32-bit and a 16-bit delta for
   regions 2 and 0. */
static inline struct buffer mixed_store(void)
{
    static const uint16_t words[] = {
        1,      0,      16,     2,      0,      56,     0, 72, /* the regions, two sets of data */
        2,      3,      0,      0x4000, 0x4000, 0,      0, 0,  /* region 0 */
        0,      0,      0,      0,      0x4000, 0x4000,        /* region 1 */
        0x1000, 0x2000, 0x4000, 0,      0,      0,             /* region 2 */
        2,      1,      2,      0,      1,                     /* rows of 100, 5 and -20, 7 */
        100,    0x05FF, 0xEC07, 1,      0x8001, 2,      2, 0,  1, 4464, 3}; /* a row of 70000, 3 */
    struct buffer b = {0};
    PUT_WORDS(&b, words);
    return b;
}

/* HVAR or VVAR: the store, then the maps that are not empty. They are for advances, the two
   bearings, and in VVAR origins. */
static inline struct buffer mapped_table(struct buffer store, struct buffer advances, bool tall,
                                         struct buffer origins)
{
    struct buffer b = {0};
    const uint32_t head = tall ? 24 : 20, first = head + (uint32_t)store.size;

    put32(&b, 0x00010000);
    put32(&b, head);
    put32(&b, advances.size != 0 ? first : 0);
    put32(&b, 0);
    put32(&b, 0);
    if (tall)
        put32(&b, origins.size != 0 ? first + (uint32_t)advances.size : 0);
    put_buffer(&b, &store);
    put_buffer(&b, &advances);
    put_buffer(&b, &origins);
    return b;
}

/* Glyphs 0 to 2 use rows (1, 0), (0, 1) and (0, 0), and the glyphs after them the last. In
   format 0 an entry has one byte, in format 1 two. */
static inline struct buffer delta_map(uint32_t format)
{
    struct buffer b = {0};
    put8(&b, format);
    put8(&b, format == 0 ? 0x03 : 0x10); /* 4 bits, or 1, for the row in its set */
    if (format == 0)
        put16(&b, 3);
    else
        put32(&b, 3);
    for (uint32_t i = 0; i < 3; i++) {
        const uint32_t outer = i == 0, inner = i == 1;
        if (format == 0)
            put8(&b, outer << 4 | inner);
        else
            put16(&b, outer << 1 | inner);
    }
    return b;
}

/* MVAR: number i of the face grows by 10 * (i + 1) with the weight. */
static inline struct buffer mvar_table(void)
{
    static const char tags[7][5] = {"cpht", "hasc", "hdsc", "hlgp", "undo", "unds", "xhgt"};
    static const uint16_t head[] = {1, 0, 0, 8, 7, 12 + 7 * 8};
    int rows[7][2] = {{0}};
    struct buffer b = {0};

    PUT_WORDS(&b, head);
    for (uint32_t i = 0; i < 7; i++) {
        put(&b, tags[i], 4);
        put16(&b, 0);
        put16(&b, i);
        rows[i][0] = 10 * ((int)i + 1);
    }
    struct buffer store = store_table((const int(*)[2])rows, 7);
    put_buffer(&b, &store);
    return b;
}

/* gvar where glyph 1, a square, has point numbers that both of its tuples share, two opposite
   corners and the right side: its right moves by 100 with the weight, in a tuple that all
   glyphs share, and its top by 40 in a region that ends where the axis does. */
static inline struct buffer shared_gvar(uint32_t glyphs)
{
    static const uint16_t data[] = {0x8000 | 2, 24, /* two tuples, shared numbers */
                                    0,          0,  /* the shared tuple 0; sizes are below */
                                    0,          0x8000 | 0x4000,
                                    0x2000,     0, /* its own, from and to */
                                    0x1000,     0,
                                    0x4000,     0};
    struct buffer b = {0}, d = {0};
    const uint32_t start = 20 + (glyphs + 1) * 4;

    PUT_WORDS(&d, data);
    /* Three point numbers in bytes: 0, 2 and 5 are steps of 0, 2 and 3. */
    static const uint8_t numbers[] = {3, 2, 0, 2, 3};
    static const uint8_t wider[] = {2, 0, 100, 100, 0x82};
    static const uint8_t taller[] = {0x82, 2, 0, 40, 0};
    put(&d, numbers, sizeof(numbers));
    put(&d, wider, sizeof(wider));
    put(&d, taller, sizeof(taller));
    set16(d.at + 4, sizeof(wider));
    set16(d.at + 8, sizeof(taller));
    while (d.size % 4 != 0)
        put8(&d, 0);

    put32(&b, 0x00010000);
    put16(&b, 2);
    put16(&b, 1);
    put32(&b, start + (uint32_t)d.size);
    put16(&b, glyphs);
    put16(&b, 1);
    put32(&b, start);
    for (uint32_t i = 0; i <= glyphs; i++)
        put32(&b, i < 2 ? 0 : (uint32_t)d.size);
    put_buffer(&b, &d);
    put16(&b, 0x4000); /* the shared tuple: the end of the weight axis */
    put16(&b, 0);
    return b;
}

/* Glyphs: empty, two squares, a header without contours. `more` comes after fvar. */
static inline struct buffer moving_font(const struct buffer *base, struct table *more,
                                        size_t more_count)
{
    struct glyphs g = {{0}, {0}};
    struct table tables[12] = {{"fvar", fvar_table(2)}};

    glyph_empty(&g);
    glyph_contour(&g, square, 4);
    glyph_contour(&g, square, 4);
    glyph_start(&g, 0, 0, 0);
    glyph_end(&g);
    for (size_t i = 0; i < more_count; i++)
        tables[1 + i] = more[i];
    return glyf_font(base, &g, 50, tables, 1 + more_count);
}

/* VORG: 880 for every glyph but glyph 2, which has 700. */
static inline struct buffer vorg_table(void)
{
    static const uint16_t words[] = {1, 0, 880, 1, 2, 700};
    struct buffer b = {0};
    PUT_WORDS(&b, words);
    return b;
}

/* ---- CFF ---- */

static inline void cs_number(struct buffer *b, int v)
{
    if (v >= -107 && v <= 107) {
        put8(b, (uint32_t)(v + 139));
        return;
    }
    put8(b, 28);
    put_s16(b, v);
}

/* A charstring or DICT from text: numbers, "#n" for a byte as it is, "w1.5" for a 16.16
   number, and operators by name. */
static inline struct buffer charstring(const char *text)
{
    static const struct {
        const char *name;
        uint32_t code;
    } operators[] = {
        {"hstem", 1},      {"vstem", 3},          {"vmoveto", 4},     {"rlineto", 5},
        {"hlineto", 6},    {"vlineto", 7},        {"rrcurveto", 8},   {"callsubr", 10},
        {"return", 11},    {"endchar", 14},       {"vsindex", 15},    {"blend", 16},
        {"hstemhm", 18},   {"hintmask", 19},      {"cntrmask", 20},   {"rmoveto", 21},
        {"hmoveto", 22},   {"vstemhm", 23},       {"rcurveline", 24}, {"rlinecurve", 25},
        {"vvcurveto", 26}, {"hhcurveto", 27},     {"callgsubr", 29},  {"vhcurveto", 30},
        {"hvcurveto", 31}, {"dotsection", 0xC00}, {"and", 0xC03},     {"or", 0xC04},
        {"not", 0xC05},    {"abs", 0xC09},        {"add", 0xC0A},     {"sub", 0xC0B},
        {"div", 0xC0C},    {"neg", 0xC0E},        {"eq", 0xC0F},      {"drop", 0xC12},
        {"put", 0xC14},    {"get", 0xC15},        {"ifelse", 0xC16},  {"random", 0xC17},
        {"mul", 0xC18},    {"sqrt", 0xC1A},       {"dup", 0xC1B},     {"exch", 0xC1C},
        {"index", 0xC1D},  {"roll", 0xC1E},       {"hflex", 0xC22},   {"flex", 0xC23},
        {"hflex1", 0xC24}, {"flex1", 0xC25},
    };
    struct buffer b = {0};
    char word[32];
    int used = 0;

    for (; sscanf(text, "%31s%n", word, &used) == 1; text += used) {
        bool known = false;
        if (word[0] == '#') {
            put8(&b, (uint32_t)atoi(word + 1));
            continue;
        }
        if (word[0] == 'w' && word[1] != '\0') {
            put8(&b, 255);
            put32(&b, (uint32_t)(int32_t)(atof(word + 1) * 65536.0));
            continue;
        }
        for (size_t i = 0; i < sizeof(operators) / sizeof(operators[0]); i++) {
            if (strcmp(word, operators[i].name) != 0)
                continue;
            if (operators[i].code >= 0xC00)
                put8(&b, 12);
            put8(&b, operators[i].code);
            known = true;
        }
        if (!known)
            cs_number(&b, atoi(word));
    }
    return b;
}

static inline void put_index(struct buffer *b, struct buffer *items, uint32_t count, bool two)
{
    uint32_t offset = 1;

    if (two)
        put32(b, count);
    else
        put16(b, count);
    if (count == 0)
        return;
    put8(b, 4);
    for (uint32_t i = 0; i <= count; i++) {
        put32(b, offset);
        if (i < count)
            offset += (uint32_t)items[i].size;
    }
    for (uint32_t i = 0; i < count; i++)
        put_buffer(b, &items[i]);
}

static inline void dict_offset(struct buffer *b, size_t value, uint32_t code)
{
    put8(b, 29);
    put32(b, (uint32_t)value);
    if (code >= 0xC00)
        put8(b, 12);
    put8(b, code);
}

struct compact {
    struct buffer glyphs[8], local[16], global[2];
    uint32_t glyph_count, local_count, global_count;
    const char *matrix;      /* bytes of reals for FontMatrix in the text of charstring() */
    struct buffer store;     /* CFF2 */
    const uint16_t *charset; /* string numbers of glyph 1 and on; NULL means ISOAdobe */
    struct buffer ranges;    /* or the whole character set as bytes */
    struct buffer *many;     /* in place of `glyphs` */
    uint32_t private_size;   /* the Private DICT is made longer to have this size */
    uint32_t name_size;      /* and the name of string 392 */
    bool two, cid;
};

/* The table for what is in `c`, which is used up. Offsets have a fixed size, so the top
   DICT can be written twice. */
static inline struct buffer compact_table(struct compact *c)
{
    static const char *const names[] = {"first.own", "second.own"};
    struct buffer strings = {0}, globals = {0}, charstrings = {0}, charset = {0}, private = {0},
                  locals = {0}, fonts = {0}, select = {0}, b = {0}, item, one;
    size_t at_charset = 0, at_select = 0, at_charstrings = 0, at_store = 0, at_private = 0,
           at_fonts = 0;
    struct buffer own[2] = {{0}, {0}};

    for (int i = 0; i < 2; i++)
        put(&own[i], names[i], strlen(names[i]));
    while (own[1].size < c->name_size)
        put8(&own[1], 'n');
    put_index(&strings, own, 2, false);
    put_index(&globals, c->global, c->global_count, c->two);
    put_index(&charstrings, c->many != NULL ? c->many : c->glyphs, c->glyph_count, c->two);
    if (c->ranges.size != 0) {
        put_buffer(&charset, &c->ranges);
    }
    else if (c->charset != NULL) {
        put8(&charset, 0);
        for (uint32_t i = 1; i < c->glyph_count; i++)
            put16(&charset, c->charset[i - 1]);
    }
    if (!c->two) {
        item = charstring("84 #11"); /* StdVW */
        put_buffer(&private, &item);
    }
    while (private.size + 6 < c->private_size)
        put8(&private, 6); /* BlueValues without a number, which nothing reads */
    dict_offset(&private, private.size + 6, 19);
    put_index(&locals, c->local, c->local_count, c->two);
    if (c->cid) { /* every glyph uses the one font: format 3 with one range */
        put8(&select, 3);
        put16(&select, 1);
        put16(&select, 0);
        put8(&select, 0);
        put16(&select, c->glyph_count);
    }

    for (int pass = 0; pass < 2; pass++) {
        struct buffer top = {0};
        b.size = 0;
        if (c->cid) {
            item = charstring("0 0 0 #12 #30");
            put_buffer(&top, &item);
        }
        if (c->matrix != NULL) {
            item = charstring(c->matrix);
            put_buffer(&top, &item);
        }
        if (!c->two)
            dict_offset(&top, at_charset, 15);
        dict_offset(&top, at_charstrings, 17);
        if (c->two || c->cid) {
            dict_offset(&top, at_fonts, 0xC00 | 36);
        }
        else {
            put8(&top, 29);
            put32(&top, (uint32_t) private.size);
            dict_offset(&top, at_private, 18);
        }
        if (c->cid)
            dict_offset(&top, at_select, 0xC00 | 37);
        if (c->store.size != 0)
            dict_offset(&top, at_store, 24);

        put8(&b, c->two ? 2 : 1);
        put8(&b, 0);
        put8(&b, c->two ? 5 : 4);
        if (c->two) {
            put16(&b, (uint32_t)top.size);
            put_buffer(&b, &top);
        }
        else {
            put8(&b, 4);
            one = charstring("#80 #114");
            put_index(&b, &one, 1, false);
            put_index(&b, &top, 1, false);
            put(&b, strings.at, strings.size);
        }
        put(&b, globals.at, globals.size);
        at_charset = charset.size != 0 ? b.size : 0;
        put(&b, charset.at, charset.size);
        at_select = b.size;
        put(&b, select.at, select.size);
        at_charstrings = b.size;
        put(&b, charstrings.at, charstrings.size);
        at_store = b.size;
        if (c->store.size != 0) {
            put16(&b, (uint32_t)c->store.size);
            put(&b, c->store.at, c->store.size);
        }
        at_private = b.size;
        put(&b, private.at, private.size);
        put(&b, locals.at, locals.size);
        at_fonts = b.size;
        put8(&fonts, 29);
        put32(&fonts, (uint32_t) private.size);
        dict_offset(&fonts, at_private, 18);
        put_index(&b, &fonts, 1, c->two);
    }
    free(strings.at);
    free(globals.at);
    free(charset.at);
    free(select.at);
    free(charstrings.at);
    free(private.at);
    free(locals.at);
    free(c->store.at);
    c->store = (struct buffer){0};
    return b;
}

#define VERSION_OTTO 0x4F54544FU

/* The font for the table; a CFF2 one has the two axes. */
static inline struct buffer compact_font(const struct buffer *base, struct compact *c)
{
    const bool two = c->two;
    const uint32_t count = c->glyph_count;
    struct table tables[] = {{two ? "CFF2" : "CFF ", compact_table(c)},
                             {"maxp", maxp_table(count)},
                             {"hmtx", hmtx_table(600, 50, count)},
                             {"fvar", {0}}};

    if (two)
        tables[3].bytes = fvar_table(2);
    return font_with(base, VERSION_OTTO, tables, two ? 4 : 3);
}

/* A variable CFF2 font with vertical metrics and origins that vary: two glyphs 700 high. */
static inline struct buffer tall_font(void)
{
    struct buffer plain = plain_font(TESTFONT_VMTX), font, b;
    struct compact c = {.glyph_count = 3, .two = true};

    c.glyphs[0] = charstring("");
    c.glyphs[1] = charstring("50 hmoveto 500 hlineto 700 vlineto");
    c.glyphs[2] = charstring("50 hmoveto 500 hlineto 700 vlineto");
    font = compact_font(&plain, &c);
    struct table tables[] = {
        {"vmtx", hmtx_table(1000, 20, 3)},
        {"VORG", vorg_table()},
        {"VVAR", mapped_table(mixed_store(), delta_map(0), true, delta_map(1))}};
    b = font_with(&font, VERSION_OTTO, tables, 3);
    free(font.at);
    free(plain.at);
    return b;
}

/* A variable glyf font with every part of `gvar` and a map in HVAR. */
static inline struct buffer shared_font(void)
{
    struct buffer plain = plain_font(TESTFONT_VMTX), none = {0}, font;
    struct table more[] = {{"gvar", shared_gvar(4)},
                           {"HVAR", mapped_table(mixed_store(), delta_map(0), false, none)},
                           {"MVAR", mvar_table()}};
    font = moving_font(&plain, more, 3);
    free(plain.at);
    return font;
}

/* One of each kind: glyf, a collection, variable glyf, CFF, CFF2, and the two above. */
enum { SAMPLES = 7 };

static inline struct buffer sample(int which)
{
    static const uint16_t charset[] = {34, 125, 391};
    static const int rows[1][2] = {{0, 0}};
    if (which >= 5)
        return which == 5 ? tall_font() : shared_font();
    struct buffer plain = plain_font(TESTFONT_VMTX), file;
    struct compact c = {.glyph_count = 4, .charset = charset, .local_count = 1, .two = which == 4};

    if (which == 0)
        return plain;
    if (which == 1) {
        struct buffer other = plain_font(TESTFONT_MONOSPACE);
        file = collection(&plain, &other);
        free(other.at);
    }
    else if (which == 2) {
        file = variable_font(&plain, true);
    }
    else {
        c.glyphs[0] = charstring(c.two ? "" : "endchar");
        c.glyphs[1] = charstring("50 hmoveto 1 2 3 4 5 6 rrcurveto -107 callsubr");
        c.glyphs[2] = charstring(c.two ? "50 7 100 33 0 10 2 blend rmoveto 5 vlineto"
                                       : "1 2 hstemhm 3 4 hintmask #1 5 vmoveto 7 3 div hlineto "
                                         "endchar");
        c.glyphs[3] = charstring(c.two ? "5 hlineto" : "1 2 65 194 endchar");
        c.local[0] = charstring(c.two ? "9 hlineto" : "9 hlineto endchar");
        if (c.two)
            c.store = store_table(rows, 1);
        file = compact_font(&plain, &c);
    }
    free(plain.at);
    return file;
}

#endif
