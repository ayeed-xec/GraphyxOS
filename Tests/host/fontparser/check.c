/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The font parser against fonts made by hand (fonts.h and testfont.h). What is expected
 * comes from the numbers the fonts were made of and from the formats' definitions, worked
 * out by hand, never from the parser.
 */

#include <FontServices/FontParser.h>

#include <pthread.h>
#include <stdarg.h>

#include "everywhere.h"
#include "face.h"

static unsigned long checks;
static unsigned long failed;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                   \
        }                                                                                          \
    } while (0)

#define CHECK_TEXT(got, wanted) check_text(__LINE__, got, wanted)

static void check_text(int line, const char *got, const char *wanted)
{
    checks++;
    if (strcmp(got, wanted) != 0) {
        failed++;
        fprintf(stderr, "FAIL %s:%d:\n  got    %s\n  wanted %s\n", __FILE__, line, got, wanted);
    }
}

/* ---- Helpers ---- */

static font_scratch_t scratch;
static int released;

static void free_bytes(void *context)
{
    free(context);
    released++;
}

/* The face of a file, which it takes over, in a block of its exact size. */
static enum font_status open_status(struct buffer *file, uint32_t index, font_face_t *face)
{
    font_source_t source;
    void *const exact = malloc(file->size);

    *face = NULL;
    if (exact == NULL)
        abort();
    memcpy(exact, file->at, file->size);
    free(file->at);
    const enum font_status status =
        font_source_create(exact, file->size, free_bytes, exact, &source);
    *file = (struct buffer){0};
    if (status != FONT_OK) {
        free(exact);
        return status;
    }
    const enum font_status made = font_face_create(source, index, face);
    font_source_release(source);
    return made;
}

static font_face_t open_face(struct buffer file)
{
    font_face_t face;
    const enum font_status status = open_status(&file, 0, &face);
    if (status != FONT_OK) {
        fprintf(stderr, "a font of this suite is refused: %d\n", (int)status);
        exit(1);
    }
    return face;
}

static enum font_status status_of(struct buffer file)
{
    font_face_t face;
    const enum font_status status = open_status(&file, 0, &face);
    font_face_release(face);
    return status;
}

struct drawing {
    char text[2048];
    size_t used;
};

__attribute__((format(printf, 2, 3))) static void draw(struct drawing *d, const char *format, ...)
{
    va_list list;
    va_start(list, format);
    const int n = vsnprintf(d->text + d->used, sizeof(d->text) - d->used, format, list);
    va_end(list);
    if (n > 0 && (size_t)n < sizeof(d->text) - d->used)
        d->used += (size_t)n;
}

static void draw_move(void *d, double x, double y)
{
    draw(d, "M%.10g,%.10g ", x, y);
}

static void draw_line(void *d, double x, double y)
{
    draw(d, "L%.10g,%.10g ", x, y);
}

static void draw_quad(void *d, double a, double b, double x, double y)
{
    draw(d, "Q%.10g,%.10g,%.10g,%.10g ", a, b, x, y);
}

static void draw_cubic(void *d, double a, double b, double e, double f, double x, double y)
{
    draw(d, "C%.10g,%.10g,%.10g,%.10g,%.10g,%.10g ", a, b, e, f, x, y);
}

static void draw_close(void *d)
{
    draw(d, "Z ");
}

static const char *outline(font_face_t face, uint32_t glyph)
{
    static const struct font_outline_sink sink = {draw_move, draw_line, draw_quad, draw_cubic,
                                                  draw_close};
    static struct drawing d;

    d.used = 0;
    d.text[0] = '\0';
    if (!font_face_outline(face, glyph, scratch, &sink, &d))
        return d.used == 0 ? "damaged" : "sent and damaged";
    if (d.used != 0)
        d.text[d.used - 1] = '\0';
    return d.text;
}

static bool sound(font_face_t face, uint32_t glyph)
{
    struct folding f = {0};
    return font_face_outline(face, glyph, scratch, &folding_sink, &f);
}

/* ---- The whole face ---- */

static void check_plain(void)
{
    font_face_t face = open_face(plain_font(TESTFONT_VMTX | TESTFONT_ITALIC));
    struct font_metrics m;
    double x_min, y_min, x_max, y_max;
    char text[64];
    size_t length = 0;

    font_face_metrics(face, &m);
    CHECK(m.units_per_em == 1000 && m.glyph_count == 29 && m.outlines == FONT_OUTLINE_GLYF);
    CHECK(m.ascent == 800 && m.descent == -200 && m.leading == 90);
    CHECK(m.cap_height == 700 && m.x_height == 500);
    CHECK(m.underline_position == -100 && m.underline_thickness == 50);
    CHECK(m.weight_class == 400 && m.width_class == 5 && m.stem_v == 0);
    CHECK(m.italic_angle < 0 && (m.mac_style & 2) != 0 && (m.selection & 1) != 0);
    CHECK(!m.fixed_pitch && m.has_vertical_metrics);

    CHECK_TEXT(outline(face, TESTFONT_GLYPH_SPACE), "");
    CHECK_TEXT(outline(face, TESTFONT_GLYPH_A), "M50,0 L300,700 L550,0 Z M200,140 L400,140 "
                                                "L300,420 Z");
    CHECK_TEXT(outline(face, TESTFONT_GLYPH_SMALL_O),
               "M250,0 Q50,0,50,250 Q50,500,250,500 Q450,500,450,250 Q450,0,250,0 Z "
               "M250,80 Q370,80,370,250 Q370,420,250,420 Q130,420,130,250 Q130,80,250,80 Z");
    CHECK_TEXT(outline(face, 29), "damaged");
    CHECK(font_face_glyph_box(face, TESTFONT_GLYPH_ACUTE, scratch, &x_min, &y_min, &x_max, &y_max));
    CHECK(x_min == -200 && y_min == 560 && x_max == -60 && y_max == 720);
    CHECK(
        !font_face_glyph_box(face, TESTFONT_GLYPH_SPACE, scratch, &x_min, &y_min, &x_max, &y_max));
    CHECK(font_face_advance(face, TESTFONT_GLYPH_T, scratch) == 550);
    CHECK(font_face_advance(face, 29, scratch) == 0);
    CHECK(font_face_vertical_advance(face, TESTFONT_GLYPH_T, scratch) == 1000);
    CHECK(font_face_vertical_origin(face, TESTFONT_GLYPH_T, scratch) == 800);

    CHECK(font_face_glyph(face, 'A') == TESTFONT_GLYPH_A && font_face_glyph(face, 0xA0) == 1);
    CHECK(font_face_glyph(face, 0x4E8C) == 27 && font_face_glyph(face, 'z') == 0);
    CHECK(font_face_glyph(face, 0x10041) == 0 && font_face_glyph(face, 0xFFFFFFFF) == 0);
    CHECK(font_face_variant_glyph(face, 'A', 0xFE00) == 0);

    CHECK(font_face_copy_name(face, 1, text, sizeof(text)) == 10);
    CHECK_TEXT(text, "Probe Sans");
    CHECK(font_face_copy_name(face, 6, text, sizeof(text)) == 17);
    CHECK_TEXT(text, "ProbeSans-Regular");
    CHECK(font_face_copy_name(face, 6, text, 6) == 17);
    CHECK_TEXT(text, "Probe");
    CHECK(font_face_copy_name(face, 6, NULL, 0) == 17);
    CHECK(font_face_copy_name(face, 99, text, sizeof(text)) == 0 && text[0] == '\0');
    CHECK(font_face_copy_glyph_name(face, 5, text, sizeof(text)) == 0); /* `post` format 3 */

    CHECK(font_face_table_count(face) == 12);
    CHECK(font_face_table_tag(face, 0) == FONT_TAG('O', 'S', '/', '2'));
    CHECK(font_face_table(face, FONT_TAG('h', 'e', 'a', 'd'), &length) != NULL && length == 54);
    CHECK(font_face_table(face, FONT_TAG('n', 'o', 'n', 'e'), &length) == NULL && length == 0);
    CHECK(font_face_axis_count(face) == 0 && font_face_instance_count(face) == 0);
    font_face_release(face);
}

static void check_lifetimes(void)
{
    struct buffer file = plain_font(0);
    font_source_t source = NULL;
    font_face_t one, two, gone;
    const double none = 0;

    released = 0;
    CHECK(font_source_create(file.at, file.size, free_bytes, file.at, &source) == FONT_OK);
    CHECK(font_source_face_count(source) == 1);
    CHECK(font_face_create(source, 0, &one) == FONT_OK);
    CHECK(font_face_create(source, 1, &gone) == FONT_NO_SUCH_FACE && gone == NULL);
    CHECK(font_face_create(source, 0, &two) == FONT_OK);
    const uint64_t first = font_face_identity(one);
    CHECK(first != 0 && first != font_face_identity(two));
    font_source_release(font_source_retain(source));
    font_source_release(source);
    CHECK(font_face_retain(one) == one);
    font_face_release(one);
    CHECK(released == 0 && font_face_glyph(one, 'A') == TESTFONT_GLYPH_A);
    /* A face without axes still gives a new face. */
    font_face_t same;
    CHECK(font_face_create_variation(two, &none, 0, &same) == FONT_OK);
    font_face_release(one);
    font_face_release(two);
    CHECK(released == 0 && font_face_identity(same) > first);
    font_face_release(same);
    CHECK(released == 1);
    font_face_release(NULL);
    font_source_release(NULL);

    CHECK(font_source_create("", 0, free_bytes, NULL, &source) == FONT_NOT_A_FONT);
    CHECK(font_source_create("GIF89a......", 12, free_bytes, NULL, &source) == FONT_NOT_A_FONT);
    CHECK(source == NULL && released == 1);
}

static void check_collection(void)
{
    struct buffer plain = plain_font(0), spaced = plain_font(TESTFONT_MONOSPACE);
    struct buffer file = collection(&plain, &spaced), again = collection(&plain, &spaced);
    font_face_t face;

    CHECK(open_status(&file, 1, &face) == FONT_OK);
    CHECK(font_face_advance(face, 1, scratch) == 600);
    CHECK_TEXT(outline(face, TESTFONT_GLYPH_A), "M50,0 L300,700 L550,0 Z M200,140 L400,140 "
                                                "L300,420 Z");
    font_face_release(face);
    CHECK(open_status(&again, 2, &face) == FONT_NO_SUCH_FACE);
    free(plain.at);
    free(spaced.at);
}

/* ---- Names ---- */

static void put_name(struct buffer *b, struct buffer *strings, const uint32_t ids[4],
                     const char *bytes, size_t length)
{
    for (int i = 0; i < 4; i++)
        put16(b, ids[i]);
    put16(b, (uint32_t)length);
    put16(b, (uint32_t)strings->size);
    put(strings, bytes, length);
}

static void check_names(void)
{
    struct buffer plain = plain_font(0), name = {0}, strings = {0}, post = {0};
    struct font_name raw;
    char text[64];
    uint32_t glyph;

    put16(&name, 0);
    put16(&name, 5);
    put16(&name, 6 + 5 * 12);
    put_name(&name, &strings, (const uint32_t[]){1, 0, 0, 1}, "\x80\xA5x", 3);
    put_name(&name, &strings, (const uint32_t[]){1, 0, 0, 2}, "mac", 3);
    put_name(&name, &strings, (const uint32_t[]){3, 1, 0x407, 2}, "\0d\0e", 4);
    /* A with dots, a smiling face in two halves, and a half without its other. */
    put_name(&name, &strings, (const uint32_t[]){3, 1, 0x409, 2},
             "\x00\xC4\xD8\x3D\xDE\x00\xDC\x00", 8);
    put_name(&name, &strings, (const uint32_t[]){3, 3, 0x409, 4}, "\x90\x01", 2); /* PRC */
    put_buffer(&name, &strings);

    /* Glyph 1 is number 36 of the Macintosh list, glyphs 2 and 3 have names of their own. */
    for (int i = 0; i < 8; i++)
        put32(&post, i == 0 ? 0x00020000 : 0);
    put16(&post, 5);
    put16(&post, 0);
    put16(&post, 36);
    put16(&post, 259);
    put16(&post, 258);
    put16(&post, 300);
    put(&post, "\3one\3two", 8);

    struct table tables[] = {{"name", name}, {"post", post}};
    font_face_t face = open_face(font_with(&plain, 0x00010000, tables, 2));

    CHECK(font_face_name_count(face) == 5 && !font_face_name_at(face, 5, &raw));
    CHECK(font_face_name_at(face, 2, &raw) && raw.language == 0x407 && raw.length == 4);
    CHECK(font_face_copy_name(face, 1, text, sizeof(text)) == 6);
    CHECK_TEXT(text, "\xC3\x84\xE2\x80\xA2x");
    CHECK(font_face_copy_name(face, 2, text, sizeof(text)) == 9);
    CHECK_TEXT(text, "\xC3\x84\xF0\x9F\x98\x80\xEF\xBF\xBD");
    CHECK(font_face_copy_name(face, 2, text, 6) == 9);
    CHECK_TEXT(text, "\xC3\x84"); /* not half of the smiling face */
    CHECK(font_face_copy_name(face, 4, text, sizeof(text)) == 0);

    CHECK(font_face_copy_glyph_name(face, 0, text, sizeof(text)) == 7);
    CHECK_TEXT(text, ".notdef");
    font_face_copy_glyph_name(face, 1, text, sizeof(text));
    CHECK_TEXT(text, "A");
    font_face_copy_glyph_name(face, 2, text, sizeof(text));
    CHECK_TEXT(text, "two");
    font_face_copy_glyph_name(face, 3, text, sizeof(text));
    CHECK_TEXT(text, "one");
    CHECK(font_face_copy_glyph_name(face, 4, text, sizeof(text)) == 0);
    CHECK(font_face_copy_glyph_name(face, 5, text, sizeof(text)) == 0);
    CHECK(font_face_glyph_with_name(face, "one", &glyph) && glyph == 3);
    CHECK(font_face_glyph_with_name(face, "A", &glyph) && glyph == 1);
    CHECK(!font_face_glyph_with_name(face, "B", &glyph));
    CHECK(!font_face_glyph_with_name(face, "", &glyph));
    font_face_release(face);
    free(plain.at);
}

/* ---- Names by the thousand ---- */

/* Strings of three bytes, all different. */
static void spell(uint32_t i, char name[4])
{
    for (int n = 0; n < 3; n++, i /= 41)
        name[n] = (char)('A' + i % 41);
    name[3] = '\0';
}

static void check_many_names(void)
{
    enum { STRINGS = 65536 - 258, GLYPHS = 65535 };
    struct buffer plain = plain_font(0), post = {0};
    char text[64], wanted[64];
    uint32_t glyph, wrong = 0;

    /* `post` with as many strings as format 2 can name; glyph i has string i. */
    for (int i = 0; i < 8; i++)
        put32(&post, i == 0 ? 0x00020000 : 0);
    put16(&post, GLYPHS);
    for (uint32_t i = 0; i < GLYPHS; i++)
        put16(&post, i < STRINGS ? 258 + i : 0);
    for (uint32_t i = 0; i < STRINGS; i++) {
        spell(i, text);
        put8(&post, 3);
        put(&post, text, 3);
    }
    struct table tables[] = {{"post", post}, {"maxp", maxp_table(GLYPHS)}};
    font_face_t face = open_face(font_with(&plain, 0x00010000, tables, 2));
    for (uint32_t i = 0; i < STRINGS; i++) {
        spell(i, wanted);
        wrong += font_face_copy_glyph_name(face, i, text, sizeof(text)) != 3 ||
                 strcmp(text, wanted) != 0;
    }
    CHECK(wrong == 0);
    spell(STRINGS - 1, wanted);
    CHECK(font_face_glyph_with_name(face, wanted, &glyph) && glyph == STRINGS - 1);
    font_face_release(face);

    /* Character sets in ranges, of one glyph up to many, over the standard strings. */
    for (uint32_t format = 1; format <= 2; format++) {
        struct buffer *const many = calloc(GLYPHS, sizeof(*many));
        uint16_t *const strings = calloc(GLYPHS, sizeof(*strings));
        struct compact c = {.glyph_count = GLYPHS, .many = many};
        if (many == NULL || strings == NULL)
            abort();
        put8(&c.ranges, format);
        for (uint32_t i = 1, n = 0; i < GLYPHS; n++) {
            const uint32_t left = n % 7 != 0 ? 0 : format == 1 ? 255 : 300, first = 1 + n % 90;
            put16(&c.ranges, first);
            if (format == 1)
                put8(&c.ranges, left);
            else
                put16(&c.ranges, left);
            for (uint32_t k = 0; k <= left && i < GLYPHS; k++)
                strings[i++] = (uint16_t)(first + k);
        }
        face = open_face(compact_font(&plain, &c));
        wrong = 0;
        for (uint32_t i = 0; i < GLYPHS; i++) {
            font_face_copy_glyph_name(face, i, text, sizeof(text));
            wrong += strcmp(text, cff_standard_string(strings[i])) != 0;
        }
        CHECK(wrong == 0);
        font_face_release(face);
        free(strings);
        free(many);
    }

    /* One range, written out by hand. */
    struct compact c = {.glyph_count = 4};
    for (int i = 0; i < 4; i++)
        c.glyphs[i] = charstring("endchar");
    put8(&c.ranges, 1);
    put16(&c.ranges, 34);
    put8(&c.ranges, 1);
    face = open_face(compact_font(&plain, &c));
    CHECK(font_face_copy_glyph_name(face, 2, text, sizeof(text)) == 1 && text[0] == 'B');
    font_face_release(face);

    /* A set in no known format still has glyph 0, whose name is fixed. */
    c = (struct compact){.glyph_count = 2};
    c.glyphs[0] = charstring("endchar");
    c.glyphs[1] = charstring("endchar");
    put8(&c.ranges, 9);
    put16(&c.ranges, 0);
    face = open_face(compact_font(&plain, &c));
    CHECK(font_face_copy_glyph_name(face, 0, text, sizeof(text)) == 7);
    CHECK(font_face_glyph_with_name(face, ".notdef", &glyph) && glyph == 0);
    CHECK(font_face_copy_glyph_name(face, 1, text, sizeof(text)) == 0);
    font_face_release(face);
    free(plain.at);
}

/* A name is what is given out: it ends at a 0, and a byte past ASCII is Latin 1. */
static void check_odd_names(void)
{
    struct buffer plain = plain_font(0), name = {0}, strings = {0}, post = {0};
    char text[64];
    uint32_t glyph;

    put16(&name, 0);
    put16(&name, 2);
    put16(&name, 6 + 2 * 12);
    put_name(&name, &strings, (const uint32_t[]){3, 1, 0x409, 1}, "\0a\0\0\0b", 6);
    put_name(&name, &strings, (const uint32_t[]){1, 0, 0, 2}, "ab\0c", 4);
    put_buffer(&name, &strings);
    for (int i = 0; i < 8; i++)
        put32(&post, i == 0 ? 0x00020000 : 0);
    put16(&post, 4);
    put16(&post, 0);
    for (uint32_t i = 0; i < 3; i++)
        put16(&post, 258 + i);
    put(&post, "\3a\xE4z\4cd\0e\1\0", 11);
    struct table tables[] = {{"name", name}, {"post", post}};
    font_face_t face = open_face(font_with(&plain, 0x00010000, tables, 2));

    CHECK(font_face_copy_name(face, 1, text, sizeof(text)) == 1);
    CHECK_TEXT(text, "a");
    CHECK(font_face_copy_name(face, 2, text, sizeof(text)) == 2);
    CHECK_TEXT(text, "ab");
    CHECK(font_face_copy_glyph_name(face, 1, text, sizeof(text)) == 4);
    CHECK_TEXT(text, "a\xC3\xA4z");
    CHECK(font_face_glyph_with_name(face, "a\xC3\xA4z", &glyph) && glyph == 1);
    CHECK(!font_face_glyph_with_name(face, "a\xE4z", &glyph));
    CHECK(font_face_copy_glyph_name(face, 2, text, sizeof(text)) == 2);
    CHECK(font_face_glyph_with_name(face, "cd", &glyph) && glyph == 2);
    CHECK(font_face_copy_glyph_name(face, 3, text, sizeof(text)) == 0);
    font_face_release(face);
    free(plain.at);
}

/* Threads that ask one new face for names at once; `check threads` runs it alone, under the
   sanitizer for threads. */
static void *ask_names(void *context)
{
    font_face_t face = context;
    uintptr_t wrong = 0;
    char text[8], wanted[4];

    for (uint32_t i = 0; i < 3000; i++) {
        spell(i, wanted);
        wrong += font_face_copy_glyph_name(face, i, text, sizeof(text)) != 3 ||
                 strcmp(text, wanted) != 0;
    }
    return (void *)wrong;
}

static void check_threads(void)
{
    struct buffer plain = plain_font(0);

    for (int round = 0; round < 20; round++) {
        struct buffer post = {0};
        char text[4];
        for (int i = 0; i < 8; i++)
            put32(&post, i == 0 ? 0x00020000 : 0);
        put16(&post, 3000);
        for (uint32_t i = 0; i < 3000; i++)
            put16(&post, 258 + i);
        for (uint32_t i = 0; i < 3000; i++) {
            spell(i, text);
            put8(&post, 3);
            put(&post, text, 3);
        }
        struct table tables[] = {{"post", post}, {"maxp", maxp_table(3000)}};
        font_face_t face = open_face(font_with(&plain, 0x00010000, tables, 2));
        pthread_t threads[4];
        uintptr_t wrong = 0;
        for (int i = 0; i < 4; i++) {
            if (pthread_create(&threads[i], NULL, ask_names, face) != 0)
                abort();
        }
        for (int i = 0; i < 4; i++) {
            void *result = NULL;
            pthread_join(threads[i], &result);
            wrong += (uintptr_t)result;
        }
        CHECK(wrong == 0);
        font_face_release(face);
    }
    free(plain.at);
}

/* ---- Characters ---- */

static font_face_t face_with_map(const struct buffer *plain, uint32_t platform, uint32_t encoding,
                                 struct buffer *map)
{
    struct buffer cmap = {0};
    put16(&cmap, 0);
    put16(&cmap, 1);
    put16(&cmap, platform);
    put16(&cmap, encoding);
    put32(&cmap, 12);
    put_buffer(&cmap, map);
    struct table table = {"cmap", cmap};
    return open_face(font_with(plain, 0x00010000, &table, 1));
}

static void check_characters(void)
{
    struct buffer plain = plain_font(0), map = {0};
    font_face_t face;

    /* Format 0, Macintosh Roman: 0x80 is A with dots. */
    put16(&map, 0);
    put16(&map, 262);
    put16(&map, 0);
    for (uint32_t i = 0; i < 256; i++)
        put8(&map, i == 'a' ? 9 : i == 0x80 ? 5 : i == 'z' ? 200 : 0);
    face = face_with_map(&plain, 1, 0, &map);
    CHECK(font_face_glyph(face, 'a') == 9 && font_face_glyph(face, 0xC4) == 5);
    CHECK(font_face_glyph(face, 0x80) == 0);
    CHECK(font_face_glyph(face, 'z') == 0); /* the font has no glyph 200 */
    font_face_release(face);

    /* Format 4 with a delta, an array of glyphs and the closing segment. */
    static const uint16_t segments[] = {
        4,     0,   0,      6, 0, 0, 0, /* three segments */
        'c',   'r', 0xFFFF, 0,          /* ends */
        'a',   'p', 0xFFFF,             /* starts */
        65448, 1,   1,                  /* deltas: a is 9 */
        0,     4,   0,                  /* offsets */
        20,    0,   22                  /* p is 21, q none, r 23 */
    };
    for (size_t i = 0; i < sizeof(segments) / sizeof(segments[0]); i++)
        put16(&map, segments[i]);
    face = face_with_map(&plain, 3, 1, &map);
    CHECK(font_face_glyph(face, 'a') == 9 && font_face_glyph(face, 'c') == 11);
    CHECK(font_face_glyph(face, 'd') == 0 && font_face_glyph(face, 'p') == 21);
    CHECK(font_face_glyph(face, 'q') == 0 && font_face_glyph(face, 'r') == 23);
    CHECK(font_face_glyph(face, 0xFFFF) == 0);
    font_face_release(face);

    /* Format 6 in the private area of a symbol font. */
    static const uint16_t trimmed[] = {6, 16, 0, 0xF041, 3, 7, 8, 9};
    for (size_t i = 0; i < 8; i++)
        put16(&map, trimmed[i]);
    face = face_with_map(&plain, 3, 0, &map);
    CHECK(font_face_glyph(face, 0xF042) == 8 && font_face_glyph(face, 'B') == 8);
    CHECK(font_face_glyph(face, 'D') == 0 && font_face_glyph(face, 0x142) == 0);
    font_face_release(face);

    /* Format 10. */
    put16(&map, 10);
    put16(&map, 0);
    put32(&map, 24);
    put32(&map, 0);
    put32(&map, 0x1F600);
    put32(&map, 2);
    put16(&map, 3);
    put16(&map, 4);
    face = face_with_map(&plain, 3, 10, &map);
    CHECK(font_face_glyph(face, 0x1F601) == 4 && font_face_glyph(face, 0x1F602) == 0);
    font_face_release(face);

    /* Formats 12 and 13: the glyphs count up, or stay. */
    for (uint32_t format = 12; format <= 13; format++) {
        put16(&map, format);
        put16(&map, 0);
        put32(&map, 40);
        put32(&map, 0);
        put32(&map, 2);
        put32(&map, 'a');
        put32(&map, 'c');
        put32(&map, 9);
        put32(&map, 0x20000);
        put32(&map, 0x20002);
        put32(&map, 26);
        face = face_with_map(&plain, 3, 10, &map);
        CHECK(font_face_glyph(face, 'c') == (format == 12 ? 11 : 9));
        CHECK(font_face_glyph(face, 0x20001) == (format == 12 ? 27 : 26));
        CHECK(font_face_glyph(face, 0x20003) == 0 && font_face_glyph(face, 'd') == 0);
        font_face_release(face);
    }

    /* Format 14 beside format 6: a has its usual form, b one of its own, c none. */
    struct buffer cmap = {0};
    static const uint16_t small[] = {6, 16, 0, 'a', 3, 9, 10, 11};
    put16(&cmap, 0);
    put16(&cmap, 2);
    put16(&cmap, 0);
    put16(&cmap, 5);
    put32(&cmap, 20 + 16);
    put16(&cmap, 3);
    put16(&cmap, 1);
    put32(&cmap, 20);
    for (size_t i = 0; i < 8; i++)
        put16(&cmap, small[i]);
    put16(&cmap, 14);
    put32(&cmap, 0);
    put32(&cmap, 1);
    put8(&cmap, 0);
    put16(&cmap, 0xFE01);
    put32(&cmap, 21);
    put32(&cmap, 29);
    put32(&cmap, 1); /* default: a alone */
    put32(&cmap, (uint32_t)'a' << 8);
    put32(&cmap, 1); /* of its own: b */
    put8(&cmap, 0);
    put16(&cmap, 'b');
    put16(&cmap, 20);
    struct table table = {"cmap", cmap};
    face = open_face(font_with(&plain, 0x00010000, &table, 1));
    CHECK(font_face_variant_glyph(face, 'a', 0xFE01) == 9);
    CHECK(font_face_variant_glyph(face, 'b', 0xFE01) == 20);
    CHECK(font_face_variant_glyph(face, 'c', 0xFE01) == 0);
    CHECK(font_face_variant_glyph(face, 'a', 0xFE00) == 0 && font_face_glyph(face, 'b') == 10);
    font_face_release(face);
    free(plain.at);
}

/* ---- glyf ---- */

static void component(struct glyphs *g, uint32_t flags, uint32_t glyph, int first, int second)
{
    put16(&g->glyf, flags | 1);
    put16(&g->glyf, glyph);
    put_s16(&g->glyf, first);
    put_s16(&g->glyf, second);
}

static void check_components(void)
{
    struct buffer plain = plain_font(0);
    struct glyphs g = {{0}, {0}};

    glyph_empty(&g);
    glyph_contour(&g, square, 4);
    /* 2: the square, and half of it 600 to the right and 10 up. */
    glyph_start(&g, -1, 50, 700);
    component(&g, 2 | 0x20, 1, 0, 0);
    component(&g, 2 | 8, 1, 600, 10);
    put16(&g.glyf, 0x2000);
    glyph_end(&g);
    /* 3: the second square has its point 0 on point 2 of the first. */
    glyph_start(&g, -1, 50, 1400);
    component(&g, 2 | 0x20, 1, 0, 0);
    component(&g, 0, 1, 2, 0);
    glyph_end(&g);
    /* 4: turned by a quarter, its bearing that of `hmtx`: xMin -700 goes to 50. */
    glyph_start(&g, -1, -700, 550);
    component(&g, 2 | 0x80, 1, 0, 0);
    put16(&g.glyf, 0);
    put16(&g.glyf, 0x4000);
    put_s16(&g.glyf, -0x4000);
    put16(&g.glyf, 0);
    glyph_end(&g);
    /* 5: itself. 6: a glyph that is not there. */
    glyph_start(&g, -1, 0, 0);
    component(&g, 2, 5, 0, 0);
    glyph_end(&g);
    glyph_start(&g, -1, 0, 0);
    component(&g, 2, 7, 0, 0);
    glyph_end(&g);

    font_face_t face = open_face(glyf_font(&plain, &g, 50, NULL, 0));
    CHECK_TEXT(outline(face, 2), "M50,0 L50,700 L550,700 L550,0 Z "
                                 "M625,10 L625,360 L875,360 L875,10 Z");
    CHECK_TEXT(outline(face, 3), "M50,0 L50,700 L550,700 L550,0 Z "
                                 "M550,700 L550,1400 L1050,1400 L1050,700 Z");
    CHECK_TEXT(outline(face, 4), "M750,50 L50,50 L50,550 L750,550 Z");
    CHECK_TEXT(outline(face, 5), "damaged");
    CHECK_TEXT(outline(face, 6), "damaged");
    font_face_release(face);
    free(plain.at);
}

/* ---- Variations ---- */

static font_face_t at_place(font_face_t face, double weight, double width)
{
    font_face_t varied;
    const double values[2] = {weight, width};
    if (font_face_create_variation(face, values, 2, &varied) != FONT_OK)
        abort();
    return varied;
}

static void check_variations(void)
{
    struct buffer plain = plain_font(0);

    for (int with_hvar = 0; with_hvar < 2; with_hvar++) {
        font_face_t face = open_face(variable_font(&plain, with_hvar != 0)), varied;
        struct font_axis axis;
        uint16_t name = 0, postscript = 0;
        double values[2] = {0, 0};

        CHECK(font_face_axis_count(face) == 2 && !font_face_axis(face, 2, &axis));
        CHECK(font_face_axis(face, 1, &axis) && axis.tag == FONT_TAG('w', 'd', 't', 'h'));
        CHECK(axis.minimum == 50 && axis.initial == 100 && axis.maximum == 200);
        CHECK(axis.value == 100 && axis.hidden && axis.name == 257);
        CHECK(font_face_instance_count(face) == 1);
        CHECK(font_face_instance(face, 0, &name, &postscript, values, 2));
        CHECK(name == 258 && postscript == 0xFFFF && values[0] == 900 && values[1] == 200);

        CHECK_TEXT(outline(face, 1), "M50,0 L50,700 L550,700 L550,0 Z");
        CHECK(font_face_advance(face, 1, scratch) == 600);

        varied = at_place(face, 900, 100);
        CHECK(font_face_axis(varied, 0, &axis) && axis.value == 900);
        CHECK_TEXT(outline(varied, 1), "M50,0 L50,700 L650,700 L650,0 Z");
        CHECK_TEXT(outline(varied, 2), "M50,0 L50,700 L550,700 L550,0 Z");
        CHECK(font_face_advance(varied, 1, scratch) == 700);
        CHECK(font_face_advance(varied, 2, scratch) == (with_hvar != 0 ? 607 : 600));
        font_face_release(varied);

        /* The corners that the second tuple leaves out go with the one they share a side with.
           Its phantom points are not named, so without HVAR the advance stays. */
        varied = at_place(face, 400, 200);
        CHECK_TEXT(outline(varied, 1), "M-150,0 L-150,720 L750,720 L750,0 Z");
        CHECK(font_face_advance(varied, 1, scratch) == (with_hvar != 0 ? 631 : 600));
        CHECK(font_face_advance(varied, 2, scratch) == (with_hvar != 0 ? 0 : 600));
        font_face_release(varied);

        /* Half way is a quarter after `avar`; past the end of an axis is its end. */
        varied = at_place(face, 650, 100);
        CHECK_TEXT(outline(varied, 1), "M50,0 L50,700 L575,700 L575,0 Z");
        CHECK(font_face_advance(varied, 1, scratch) == 625);
        font_face_t back = at_place(varied, 5000, -3);
        CHECK(font_face_axis(back, 0, &axis) && axis.value == 900);
        CHECK(font_face_axis(back, 1, &axis) && axis.value == 50);
        CHECK_TEXT(outline(back, 1), "M50,0 L50,700 L650,700 L650,0 Z");
        font_face_release(back);
        font_face_release(varied);
        font_face_release(face);
    }
    free(plain.at);
}

/* ---- Every part of the variation tables ---- */

static void check_deltas(void)
{
    struct buffer plain = plain_font(TESTFONT_VMTX), none = {0};
    font_face_t face, varied;
    struct font_metrics m;

    /* Maps of both formats onto rows of every size; glyph 3 uses the last entry. */
    for (uint32_t format = 0; format <= 1; format++) {
        struct table hvar = {"HVAR", mapped_table(mixed_store(), delta_map(format), false, none)};
        face = open_face(moving_font(&plain, &hvar, 1));
        varied = at_place(face, 650, 100); /* half way, the peak of region 2 */
        CHECK(font_face_advance(varied, 0, scratch) == 600 + 70000 + 1.5);
        CHECK(font_face_advance(varied, 1, scratch) == 600 - 10);
        CHECK(font_face_advance(varied, 2, scratch) == 600 + 50);
        CHECK(font_face_advance(varied, 3, scratch) == 600 + 50);
        font_face_release(varied);
        varied = at_place(face, 712.5, 100); /* three quarters of the way down from it */
        CHECK(font_face_advance(varied, 0, scratch) == 600 + 52500 + 1.875);
        font_face_release(varied);
        varied = at_place(face, 900, 200);
        CHECK(font_face_advance(varied, 0, scratch) == 603);
        CHECK(font_face_advance(varied, 1, scratch) == 600 - 20 + 7);
        CHECK(font_face_advance(varied, 2, scratch) == 600 + 100 + 5);
        /* A variation of a variation starts from the values alone. */
        font_face_t back = at_place(varied, 400, 100);
        CHECK(font_face_advance(back, 1, scratch) == 600);
        font_face_release(back);
        back = at_place(varied, 650, 100);
        font_face_release(varied);
        CHECK(font_face_advance(back, 1, scratch) == 600 - 10);
        font_face_release(back);
        font_face_release(face);
    }

    /* MVAR moves the numbers of the face and leaves the face it came from. */
    struct table mvar = {"MVAR", mvar_table()};
    face = open_face(moving_font(&plain, &mvar, 1));
    varied = at_place(face, 900, 100);
    font_face_metrics(varied, &m);
    CHECK(m.cap_height == 710 && m.ascent == 820 && m.descent == -170 && m.leading == 130);
    CHECK(m.underline_position == -50 && m.underline_thickness == 110 && m.x_height == 570);
    font_face_release(varied);
    varied = at_place(face, 400, 200); /* no region of these rows */
    font_face_metrics(varied, &m);
    CHECK(m.ascent == 800 && m.underline_position == -100);
    font_face_release(varied);
    font_face_metrics(face, &m);
    CHECK(m.ascent == 800 && m.descent == -200 && m.leading == 90);
    font_face_release(face);

    /* gvar with a shared tuple, shared point numbers and a region with a start and an end. */
    struct table gvar = {"gvar", shared_gvar(4)};
    face = open_face(moving_font(&plain, &gvar, 1));
    varied = at_place(face, 650, 100);
    CHECK_TEXT(outline(varied, 1), "M50,0 L50,740 L600,740 L600,0 Z");
    CHECK(font_face_advance(varied, 1, scratch) == 650);
    font_face_release(varied);
    varied = at_place(face, 712.5, 100);
    CHECK_TEXT(outline(varied, 1), "M50,0 L50,730 L612.5,730 L612.5,0 Z");
    CHECK(font_face_advance(varied, 1, scratch) == 662.5);
    font_face_release(varied);
    varied = at_place(face, 900, 100);
    CHECK_TEXT(outline(varied, 1), "M50,0 L50,700 L650,700 L650,0 Z");
    CHECK_TEXT(outline(varied, 2), "M50,0 L50,700 L550,700 L550,0 Z");
    font_face_release(varied);
    font_face_release(face);

    /* A glyph without contours still has an advance that moves, with a header or without. */
    for (int header = 0; header < 2; header++) {
        static const uint8_t wider[] = {0, 3, 0, 100, 0, 0, 0x80 | 3}; /* the right side by 100 */
        struct buffer data = {0};
        struct glyphs g = {{0}, {0}};
        static const uint16_t tuple[] = {1, 10, 7, 0x8000 | 0x2000, 0x4000};
        PUT_WORDS(&data, tuple);
        put(&data, wider, sizeof(wider));
        glyph_empty(&g);
        if (header != 0) {
            glyph_start(&g, 0, 0, 0);
            glyph_end(&g);
        }
        else {
            glyph_empty(&g);
        }
        struct table tables[] = {{"fvar", fvar_table(1)}, {"gvar", gvar_table(&data, 2, 1)}};
        face = open_face(glyf_font(&plain, &g, 50, tables, 2));
        varied = at_place(face, 900, 0);
        CHECK(font_face_advance(face, 1, scratch) == 600);
        CHECK(font_face_advance(varied, 1, scratch) == 700);
        CHECK_TEXT(outline(varied, 1), "");
        font_face_release(varied);
        font_face_release(face);
    }

    /* An HVAR whose regions are cut short is no HVAR, so gvar decides. */
    struct buffer store = {0};
    static const uint16_t cut[] = {1, 0, 8, 0, 2, 4000, 0};
    PUT_WORDS(&store, cut);
    struct table damaged[] = {{"gvar", shared_gvar(4)},
                              {"HVAR", mapped_table(store, none, false, none)}};
    face = open_face(moving_font(&plain, damaged, 2));
    varied = at_place(face, 900, 100);
    CHECK(font_face_advance(varied, 1, scratch) == 700);
    font_face_release(varied);
    font_face_release(face);
    free(plain.at);
}

static void check_vertical(void)
{
    struct buffer plain = plain_font(TESTFONT_VMTX), data = {0}, none = {0};
    font_face_t face, varied;

    /* With TrueType outlines VORG counts for nothing, and `gvar` moves the phantom points: here
       the top by 40 and the bottom by -10. */
    static const uint16_t tuple[] = {1, 12, 13, 0x8000 | 0x2000, 0x4000, 0};
    static const uint8_t moves[] = {0, 0x80 | 7, 0x80 | 5, 1, 40, 0xF6};
    PUT_WORDS(&data, tuple);
    set16(data.at + 4, sizeof(moves));
    put(&data, moves, sizeof(moves));
    struct table more[] = {{"gvar", gvar_table(&data, 4, 2)},
                           {"vmtx", hmtx_table(1000, 20, 4)},
                           {"VORG", vorg_table()}};
    face = open_face(moving_font(&plain, more, 3));
    CHECK(font_face_vertical_origin(face, 1, scratch) == 720);
    CHECK(font_face_vertical_origin(face, 2, scratch) == 720);
    CHECK(font_face_vertical_advance(face, 1, scratch) == 1000);
    varied = at_place(face, 900, 100);
    CHECK(font_face_vertical_origin(varied, 1, scratch) == 760);
    CHECK(font_face_vertical_advance(varied, 1, scratch) == 1050);
    CHECK(font_face_vertical_advance(varied, 2, scratch) == 1000);
    font_face_release(varied);
    font_face_release(face);

    /* VVAR beside TrueType outlines is for the advances alone. */
    struct table vvar[] = {{"vmtx", hmtx_table(1000, 20, 4)},
                           {"VVAR", mapped_table(mixed_store(), delta_map(0), true, delta_map(0))}};
    face = open_face(moving_font(&plain, vvar, 2));
    varied = at_place(face, 900, 100);
    CHECK(font_face_vertical_advance(varied, 2, scratch) == 1100);
    CHECK(font_face_vertical_origin(varied, 2, scratch) == 720);
    font_face_release(varied);
    font_face_release(face);

    /* With charstrings VORG decides, and VVAR moves what it says. */
    face = open_face(tall_font());
    CHECK(font_face_vertical_origin(face, 1, scratch) == 880);
    CHECK(font_face_vertical_origin(face, 2, scratch) == 700);
    varied = at_place(face, 900, 200);
    CHECK(font_face_vertical_origin(varied, 1, scratch) == 880 - 20 + 7);
    CHECK(font_face_vertical_origin(varied, 2, scratch) == 700 + 100 + 5);
    CHECK(font_face_vertical_advance(varied, 0, scratch) == 1003);
    CHECK(font_face_vertical_advance(varied, 2, scratch) == 1105);
    font_face_release(varied);
    font_face_release(face);

    /* Without VORG the top of the outline and the bearing do. */
    struct compact c = {.glyph_count = 2};
    c.glyphs[0] = charstring("endchar");
    c.glyphs[1] = charstring("50 hmoveto 500 hlineto 700 vlineto endchar");
    struct buffer font = compact_font(&plain, &c);
    struct table vmtx = {"vmtx", hmtx_table(1000, 20, 2)};
    face = open_face(font_with(&font, VERSION_OTTO, &vmtx, 1));
    CHECK(font_face_vertical_origin(face, 1, scratch) == 720);
    font_face_release(face);
    free(font.at);
    free(none.at);
    free(plain.at);
}

/* `loca` in halves: offsets of two bytes that count in twos. */
static void check_short_loca(void)
{
    struct buffer plain = plain_font(0), head = {0}, loca = {0};
    struct glyphs g = {{0}, {0}};
    size_t length = 0;
    font_face_t face = open_face(plain_font(0));
    const void *const bytes = font_face_table(face, FONT_TAG('h', 'e', 'a', 'd'), &length);

    put(&head, bytes, length);
    set16(head.at + 50, 0);
    font_face_release(face);
    glyph_empty(&g);
    glyph_contour(&g, square, 4);
    glyph_contour(&g, (const int[3][2]){{0, 0}, {5, 9}, {9, 0}}, 3);
    for (size_t at = 0; at < g.loca.size; at += 4)
        put16(&loca, get32(g.loca.at + at) / 2);
    free(g.loca.at);
    struct table tables[] = {{"glyf", g.glyf},
                             {"loca", loca},
                             {"head", head},
                             {"maxp", maxp_table(3)},
                             {"hmtx", hmtx_table(600, 0, 3)}};
    tables[4].bytes.at[7] = 50; /* the bearing of glyph 1 is its xMin */
    face = open_face(font_with(&plain, 0x00010000, tables, 5));
    CHECK_TEXT(outline(face, 0), "");
    CHECK_TEXT(outline(face, 1), "M50,0 L50,700 L550,700 L550,0 Z");
    CHECK_TEXT(outline(face, 2), "M0,0 L5,9 L9,0 Z");
    font_face_release(face);
    free(plain.at);
}

/* Of several subtables the best known encoding is used, whether the list is in the order
   OpenType asks for or backwards. */
static void check_encodings(void)
{
    /* From the worst to the best, with the place of each in the sorted list. */
    static const struct {
        uint16_t platform, encoding;
        uint32_t place;
    } known[] = {{1, 0, 5}, {3, 0, 6}, {0, 0, 0}, {0, 1, 1}, {0, 2, 2},
                 {0, 3, 3}, {3, 1, 7}, {0, 4, 4}, {3, 10, 8}};
    enum { ALL = sizeof(known) / sizeof(known[0]) };
    struct buffer plain = plain_font(0);

    for (uint32_t kept = 1; kept <= ALL; kept++) {
        for (int backwards = 0; backwards < 2; backwards++) {
            struct buffer cmap = {0};
            put16(&cmap, 0);
            put16(&cmap, kept);
            for (uint32_t i = 0; i < ALL; i++) {
                for (uint32_t n = 0; n < kept; n++) {
                    if (known[n].place != (backwards != 0 ? ALL - 1 - i : i))
                        continue;
                    put16(&cmap, known[n].platform);
                    put16(&cmap, known[n].encoding);
                    put32(&cmap, 4 + kept * 8 + n * 12);
                }
            }
            for (uint32_t n = 0; n < kept; n++) { /* format 6: `a` is glyph 1 + n */
                const uint16_t map[] = {6, 12, 0, 'a', 1, (uint16_t)(1 + n)};
                PUT_WORDS(&cmap, map);
            }
            struct table table = {"cmap", cmap};
            font_face_t face = open_face(font_with(&plain, 0x00010000, &table, 1));
            CHECK(font_face_glyph(face, 'a') == kept);
            font_face_release(face);
        }
    }

    /* An encoding that is not known is not used, so the font has no characters. */
    struct buffer map = {0};
    static const uint16_t other[] = {0, 1, 2, 1, 0, 12, 6, 12, 0, 'a', 1, 1};
    PUT_WORDS(&map, other);
    struct table table = {"cmap", map};
    CHECK(status_of(font_with(&plain, 0x00010000, &table, 1)) == FONT_DAMAGED);
    free(plain.at);
}

/* ---- CFF ---- */

static const char *const ordinary_matrix =
    "#30 #10 #0 #31 0 0 #30 #10 #0 #31 0 0 #12 #7"; /* 0.001 0 0 0.001 0 0 */
static const char *const slanted_matrix =
    "#30 #10 #0 #31 0 #30 #10 #0 #2 #95 #30 #10 #0 #31 0 0 #12 #7"; /* 0.001 0 0.00025 0.001 */

/* The outline of one charstring; the font also has two subroutines. */
static const char *drawn(const struct buffer *plain, const char *text, const char *matrix, bool two)
{
    static const int rows[1][2] = {{0, 0}};
    static char result[2048];
    struct compact c = {
        .glyph_count = 2, .local_count = 2, .global_count = 1, .two = two, .matrix = matrix};

    c.glyphs[0] = charstring(two ? "" : "endchar");
    c.glyphs[1] = charstring(text);
    c.local[0] = charstring(two ? "500 hlineto" : "500 hlineto return");
    c.local[1] = charstring(two ? "-106 callsubr" : "-107 callgsubr 50 endchar");
    c.global[0] = charstring(two ? "700 vlineto" : "700 vlineto return");
    if (two)
        c.store = store_table(rows, 1);
    font_face_t face = open_face(compact_font(plain, &c));
    snprintf(result, sizeof(result), "%s", outline(face, 1));
    font_face_release(face);
    return result;
}

static void check_charstrings(void)
{
    static const struct {
        const char *code, *path;
    } cases[] = {
        {"endchar", ""},
        {"77 endchar", ""},
        {"50 0 rmoveto 500 hlineto 700 vlineto -500 hlineto endchar",
         "M50,0 L550,0 L550,700 L50,700 Z"},
        /* The same with a width, hints and a mask; the mask's byte looks like endchar. */
        {"33 10 20 hstemhm 30 40 hintmask #14 50 hmoveto 500 700 -500 hlineto endchar",
         "M50,0 L550,0 L550,700 L50,700 Z"},
        {"1 2 3 4 hstem 5 6 vstem 50 hmoveto 1 2 cntrmask #224 500 700 -500 hlineto endchar",
         "M50,0 L550,0 L550,700 L50,700 Z"},
        {"9 50 vmoveto 1 2 3 4 rlineto 5 hmoveto endchar", "M0,50 L1,52 L4,56 Z"},
        {"5 vlineto endchar", "M0,0 L0,5 Z"}, /* no move: it starts at the origin */
        {"0 hmoveto 1 2 3 4 5 6 7 8 9 10 11 12 rrcurveto endchar",
         "M0,0 C1,2,4,6,9,12 C16,20,25,30,36,42 Z"},
        {"0 hmoveto 1 2 3 4 5 6 7 8 rcurveline endchar", "M0,0 C1,2,4,6,9,12 L16,20 Z"},
        {"0 hmoveto 7 8 1 2 3 4 5 6 rlinecurve endchar", "M0,0 L7,8 C8,10,11,14,16,20 Z"},
        {"0 hmoveto 9 1 2 3 4 5 6 7 8 vvcurveto endchar",
         "M0,0 C9,1,11,4,11,8 C11,13,17,20,17,28 Z"},
        {"0 hmoveto 9 1 2 3 4 hhcurveto endchar", "M0,0 C1,9,3,12,7,12 Z"},
        {"0 hmoveto 1 2 3 4 5 6 7 8 9 vhcurveto endchar", "M0,0 C0,1,2,4,6,4 C11,4,17,11,26,19 Z"},
        {"0 hmoveto 1 2 3 4 5 hvcurveto endchar", "M0,0 C1,0,3,3,8,7 Z"},
        {"0 hmoveto 1 2 3 4 5 6 7 hflex endchar", "M0,0 C1,0,3,3,7,3 C12,3,18,0,25,0 Z"},
        {"0 hmoveto 1 2 3 4 5 6 7 8 9 10 11 12 50 flex endchar",
         "M0,0 C1,2,4,6,9,12 C16,20,25,30,36,42 Z"},
        {"0 hmoveto 1 2 3 4 5 6 7 8 9 hflex1 endchar", "M0,0 C1,2,4,6,9,6 C15,6,22,14,31,0 Z"},
        {"0 hmoveto 10 2 30 4 5 6 7 8 9 10 11 flex1 endchar",
         "M0,0 C10,2,40,6,45,12 C52,20,61,30,72,0 Z"},
        {"0 hmoveto 1 20 3 4 5 6 7 8 9 10 11 flex1 endchar",
         "M0,0 C1,20,4,24,9,30 C16,38,25,48,0,59 Z"},
        {"50 hmoveto -107 callsubr -106 callsubr", "M50,0 L550,0 L550,700 Z"},
        {"w1.5 w-0.25 rmoveto 1 hlineto endchar", "M1.5,-0.25 L2.5,-0.25 Z"},
        /* Arithmetic: each result is where the line goes. */
        {"0 hmoveto 3 4 add 5 mul 2 sub 3 div hlineto endchar", "M0,0 L11,0 Z"},
        {"0 hmoveto -9 abs sqrt neg dup hlineto endchar", "M0,0 L-3,0 L-3,-3 Z"},
        {"0 hmoveto 7 8 exch rlineto endchar", "M0,0 L8,7 Z"},
        {"0 hmoveto 1 2 3 4 3 1 roll hlineto endchar", "M0,0 L1,0 L1,4 L3,4 L3,7 Z"},
        {"0 hmoveto 1 2 3 4 3 -1 roll hlineto endchar", "M0,0 L1,0 L1,3 L5,3 L5,5 Z"},
        {"0 hmoveto 5 6 1 index drop hlineto endchar", "M0,0 L5,0 L5,6 Z"},
        {"0 hmoveto 42 3 put 3 get hlineto endchar", "M0,0 L42,0 Z"},
        {"0 hmoveto 11 22 1 2 ifelse 11 22 2 1 ifelse hlineto endchar", "M0,0 L11,0 L11,22 Z"},
        {"0 hmoveto 1 0 and 1 0 or 0 not 5 5 eq add add add hlineto endchar", "M0,0 L3,0 Z"},
        {"0 hmoveto 5 dotsection 6 hlineto endchar", "M0,0 L6,0 Z"},
        /* Damage: nothing is sent, also of the sound part before it. */
        {"50 hmoveto 500 hlineto", "damaged"},
        {"50 hmoveto 500 hlineto 1 0 div hlineto endchar", "damaged"},
        {"50 hmoveto 500 hlineto #9 endchar", "damaged"},
        {"50 hmoveto add endchar", "damaged"},
        {"50 hmoveto 99 callsubr endchar", "damaged"},
        {"50 hmoveto 5 32 put endchar", "damaged"},
        {"50 hmoveto -1 sqrt endchar", "damaged"},
        {"hmoveto endchar", "damaged"},
        {"1 hmoveto 1 blend endchar", "damaged"},
        {"1 hmoveto 30000 dup mul dup mul hlineto endchar", "damaged"},
    };
    struct buffer plain = plain_font(0);

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        CHECK_TEXT(drawn(&plain, cases[i].code, NULL, false), cases[i].path);

    /* A matrix keeps its shape and loses its scale. */
    static const char *const slope = "0 hmoveto 400 vlineto 100 hlineto endchar";
    CHECK_TEXT(drawn(&plain, slope, ordinary_matrix, false), "M0,0 L0,400 L100,400 Z");
    CHECK_TEXT(drawn(&plain, slope, slanted_matrix, false), "M0,0 L100,400 L200,400 Z");
    free(plain.at);
}

static void check_compact(void)
{
    static const uint16_t charset[] = {34, 125, 391, 392}; /* A, acute, and two of its own */
    struct buffer plain = plain_font(0);
    struct font_metrics m;
    char text[32];
    uint32_t glyph;

    for (int cid = 0; cid < 2; cid++) {
        struct compact c = {.glyph_count = 5, .charset = charset, .cid = cid != 0};
        c.glyphs[0] = charstring("endchar");
        c.glyphs[1] = charstring("0 hmoveto 10 20 hlineto endchar");
        c.glyphs[2] = charstring("0 hmoveto 1 2 hlineto endchar");
        c.glyphs[3] = charstring("100 200 65 194 endchar"); /* A, and an acute there */
        c.glyphs[4] = charstring("100 200 65 66 endchar");  /* there is no B */
        font_face_t face = open_face(compact_font(&plain, &c));
        font_face_metrics(face, &m);
        CHECK(m.outlines == FONT_OUTLINE_CFF && m.stem_v == 84 && m.glyph_count == 5);
        CHECK_TEXT(outline(face, 1), "M0,0 L10,0 L10,20 Z");
        CHECK_TEXT(outline(face, 3),
                   cid != 0 ? "damaged" : "M0,0 L10,0 L10,20 Z M100,200 L101,200 L101,202 Z");
        CHECK_TEXT(outline(face, 4), "damaged");
        font_face_copy_glyph_name(face, 2, text, sizeof(text));
        CHECK_TEXT(text, cid != 0 ? "" : "acute");
        font_face_copy_glyph_name(face, 4, text, sizeof(text));
        CHECK_TEXT(text, cid != 0 ? "" : "second.own");
        if (cid == 0) {
            CHECK(font_face_glyph_with_name(face, "first.own", &glyph) && glyph == 3);
            CHECK(!font_face_glyph_with_name(face, "B", &glyph));
        }
        font_face_release(face);
    }

    /* CFF2: 50 moves by 100 at the end of the weight axis and by 30 at that of the width. */
    static const int rows[1][2] = {{0, 0}};
    struct compact c = {.glyph_count = 2, .two = true, .local_count = 1};
    c.glyphs[0] = charstring("");
    c.glyphs[1] = charstring("50 7 100 30 0 10 2 blend rmoveto -107 callsubr");
    c.local[0] = charstring("500 hlineto 700 vlineto");
    c.store = store_table(rows, 1);
    font_face_t face = open_face(compact_font(&plain, &c));
    font_face_metrics(face, &m);
    CHECK(m.outlines == FONT_OUTLINE_CFF2);
    CHECK_TEXT(outline(face, 0), "");
    CHECK_TEXT(outline(face, 1), "M50,7 L550,7 L550,707 Z");
    font_face_t varied = at_place(face, 650, 200);
    CHECK_TEXT(outline(varied, 1), "M130,17 L630,17 L630,717 Z");
    font_face_release(varied);
    font_face_release(face);
    CHECK_TEXT(drawn(&plain, "1 hmoveto 2 hlineto endchar", NULL, true), "damaged");
    CHECK_TEXT(drawn(&plain, "1 hmoveto 2 3 add hlineto", NULL, true), "damaged");
    CHECK_TEXT(drawn(&plain, "1 vsindex 1 2 3 1 blend hmoveto", NULL, true), "damaged");
    CHECK_TEXT(drawn(&plain, "0 vsindex 1 2 3 1 blend hmoveto 2 hlineto", NULL, true),
               "M1,0 L3,0 Z");
    free(plain.at);
}

/* ---- Limits: each at its value and one past it ---- */

static void repeat(struct buffer *b, const char *text, uint32_t times)
{
    struct buffer once = charstring(text);
    for (uint32_t i = 0; i < times; i++)
        put(b, once.at, once.size);
    free(once.at);
}

static bool runs(const struct buffer *plain, struct buffer code, bool two)
{
    static const int rows[1][2] = {{0, 0}};
    struct compact c = {.glyph_count = 1, .two = two};
    c.glyphs[0] = code;
    if (two)
        c.store = store_table(rows, 1);
    font_face_t face = open_face(compact_font(plain, &c));
    const bool ok = sound(face, 0);
    font_face_release(face);
    return ok;
}

static void check_limits(void)
{
    struct buffer plain = plain_font(0);
    font_source_t source;

    /* The size of a file is looked at before any byte past the header. */
    CHECK(font_source_create(plain.at, MAX_FILE_BYTES, NULL, NULL, &source) == FONT_OK);
    font_source_release(source);
    CHECK(font_source_create(plain.at, (size_t)MAX_FILE_BYTES + 1, NULL, NULL, &source) ==
          FONT_OVER_LIMIT);

    for (uint32_t past = 0; past < 2; past++) {
        const bool ok = past == 0;

        struct buffer b = {0};
        put(&b, "ttcf", 4);
        put32(&b, 0x00010000);
        put32(&b, MAX_FACES + past);
        for (uint32_t i = 0; i < MAX_FACES + past; i++)
            put32(&b, 12 + (MAX_FACES + past) * 4);
        put(&b, plain.at, 12);
        CHECK(status_of(b) == (ok ? FONT_DAMAGED : FONT_OVER_LIMIT));

        static struct table many[MAX_TABLES];
        static char tags[MAX_TABLES][5];
        const uint32_t more = MAX_TABLES + past - 10; /* the plain font has 10 */
        for (uint32_t i = 0; i < more; i++) {
            snprintf(tags[i], sizeof(tags[i]), "%04u", i);
            many[i] = (struct table){tags[i], {0}};
            put8(&many[i].bytes, 0);
        }
        CHECK(status_of(font_with(&plain, 0x00010000, many, more)) ==
              (ok ? FONT_OK : FONT_OVER_LIMIT));

        struct table fvar = {"fvar", fvar_table(MAX_AXES + past)};
        font_face_t face = open_face(font_with(&plain, 0x00010000, &fvar, 1));
        CHECK(font_face_axis_count(face) == (ok ? MAX_AXES : 0));
        font_face_release(face);

        struct table name = {"name", {0}};
        put16(&name.bytes, 0);
        put16(&name.bytes, MAX_NAMES + past);
        put16(&name.bytes, 6 + 12);
        for (uint32_t i = 0; i < (MAX_NAMES + past) * 6; i++)
            put16(&name.bytes, 0);
        face = open_face(font_with(&plain, 0x00010000, &name, 1));
        CHECK(font_face_name_count(face) == MAX_NAMES); /* the rest is left out */
        font_face_release(face);

        /* Points of one glyph, and of two components together. */
        struct glyphs g = {{0}, {0}};
        glyph_many_points(&g, MAX_POINTS - 4); /* and the four phantom points */
        glyph_many_points(&g, MAX_POINTS - 4 + past);
        face = open_face(glyf_font(&plain, &g, 0, NULL, 0));
        CHECK(sound(face, 0) && sound(face, 1) == ok);
        font_face_release(face);

        /* A chain of components: glyph 0 has the square below the last of them. */
        glyph_contour(&g, square, 4);
        for (uint32_t i = 0; i < MAX_COMPONENT_DEPTH + past; i++) {
            glyph_start(&g, -1, 50, 700);
            component(&g, 2, i, 0, 0);
            glyph_end(&g);
        }
        face = open_face(glyf_font(&plain, &g, 50, NULL, 0));
        CHECK(sound(face, MAX_COMPONENT_DEPTH + past) == ok);
        font_face_release(face);

        /* All components of one glyph. */
        glyph_empty(&g);
        glyph_start(&g, -1, 0, 0);
        for (uint32_t i = 0; i < MAX_COMPONENTS + past; i++)
            component(&g, 2 | (i + 1 < MAX_COMPONENTS + past ? 0x20 : 0), 0, 0, 0);
        glyph_end(&g);
        face = open_face(glyf_font(&plain, &g, 0, NULL, 0));
        CHECK(sound(face, 1) == ok);
        font_face_release(face);

        /* Charstrings: the stack, hints and operators. */
        struct buffer code = {0};
        repeat(&code, "1", MAX_CFF_STACK + past);
        repeat(&code, "rlineto endchar", 1);
        CHECK(runs(&plain, code, false) == ok);

        code = (struct buffer){0};
        repeat(&code, "1", MAX_CFF2_STACK + past);
        repeat(&code, "rlineto", 1);
        CHECK(runs(&plain, code, true) == ok);

        code = (struct buffer){0};
        repeat(&code, "1 1 hstem", MAX_CFF_HINTS + past);
        repeat(&code, "endchar", 1);
        CHECK(runs(&plain, code, false) == ok);

        code = (struct buffer){0};
        repeat(&code, "0 drop", MAX_OPERATORS / 2 - 1);
        repeat(&code, past == 0 ? "0 endchar" : "0 0 endchar", 1);
        CHECK(runs(&plain, code, false) == ok);

        /* Subroutine n calls n + 1. */
        struct compact c = {.glyph_count = 1, .local_count = MAX_SUBROUTINE_DEPTH + past};
        c.glyphs[0] = charstring("-107 callsubr endchar");
        for (uint32_t i = 0; i < c.local_count; i++) {
            char call[32];
            snprintf(call, sizeof(call), "%d callsubr return", (int)i - 106);
            c.local[i] = charstring(i + 1 < c.local_count ? call : "return");
        }
        face = open_face(compact_font(&plain, &c));
        CHECK(sound(face, 0) == ok);
        font_face_release(face);

        /* Regions of a store: with one too many there is no HVAR, and gvar decides. */
        struct buffer hvar = {0};
        put32(&hvar, 0x00010000);
        put32(&hvar, 20);
        for (int i = 0; i < 3; i++)
            put32(&hvar, 0);
        put16(&hvar, 1);
        put32(&hvar, 12);
        put16(&hvar, 1);
        put32(&hvar, 16 + (MAX_REGIONS + past) * 12);
        put16(&hvar, 2);
        put16(&hvar, MAX_REGIONS + past);
        for (uint32_t i = 0; i < (MAX_REGIONS + past) * 6; i++)
            put16(&hvar, 0);
        static const uint16_t data[] = {2, 1, 1, 0, 9, 9}; /* two rows of 9, always counted */
        for (size_t i = 0; i < 6; i++)
            put16(&hvar, data[i]);
        struct table varied[] = {{"fvar", fvar_table(2)}, {"HVAR", hvar}};
        face = open_face(font_with(&plain, 0x00010000, varied, 2));
        font_face_t heavy = at_place(face, 900, 100);
        CHECK(font_face_advance(heavy, 1, scratch) == (ok ? 259 : 250));
        font_face_release(heavy);
        font_face_release(face);

        /* A DICT, and a glyph's name. A CFF table with a larger DICT is no CFF table. */
        struct compact dict = {.glyph_count = 1, .private_size = MAX_DICT_BYTES + past};
        struct font_metrics m;
        dict.glyphs[0] = charstring("endchar");
        face = open_face(compact_font(&plain, &dict));
        font_face_metrics(face, &m);
        CHECK((m.outlines == FONT_OUTLINE_CFF) == ok);
        font_face_release(face);

        static const uint16_t own[] = {392};
        static char long_name[MAX_GLYPH_NAME_BYTES + 2];
        struct compact named = {
            .glyph_count = 2, .charset = own, .name_size = MAX_GLYPH_NAME_BYTES + past};
        uint32_t glyph;
        named.glyphs[0] = charstring("endchar");
        named.glyphs[1] = charstring("endchar");
        face = open_face(compact_font(&plain, &named));
        const size_t name_length = font_face_copy_glyph_name(face, 1, long_name, sizeof(long_name));
        CHECK(name_length == (ok ? MAX_GLYPH_NAME_BYTES : 0));
        CHECK(!ok || (font_face_glyph_with_name(face, long_name, &glyph) && glyph == 1));
        font_face_release(face);

        /* Regions that one row of deltas names: with one too many the row counts nothing. */
        struct buffer store = {0};
        static const uint16_t start[] = {1, 0, 12, 1, 0, 28, 2, 1, 0, 0x4000, 0x4000, 0, 0, 0};
        PUT_WORDS(&store, start);
        put16(&store, 2);
        put16(&store, 0);
        put16(&store, MAX_REGIONS + past);
        for (uint32_t i = 0; i < MAX_REGIONS + past; i++)
            put16(&store, 0);
        for (uint32_t i = 0; i < (MAX_REGIONS + past) * 2; i++)
            put8(&store, 1);
        struct table wide[] = {
            {"fvar", fvar_table(2)},
            {"HVAR", mapped_table(store, (struct buffer){0}, false, (struct buffer){0})}};
        face = open_face(font_with(&plain, 0x00010000, wide, 2));
        heavy = at_place(face, 900, 100);
        CHECK(font_face_advance(heavy, 1, scratch) == (ok ? 250 + MAX_REGIONS : 250));
        font_face_release(heavy);
        font_face_release(face);
    }

    /* Deltas of one glyph: 255 points and 4 phantom ones for each of up to 4095 tuples, in
       components that are all the same glyph. */
    struct glyphs g = {{0}, {0}};
    struct buffer deltas = {0}, body = {0};
    const uint32_t tuples = 4095, points = 255 + 4, cost = tuples * (points + 1);
    const uint32_t most = MAX_TUPLE_POINTS / cost;
    put16(&deltas, tuples);
    put16(&deltas, 4 + tuples * 6);
    for (uint32_t i = 0; i < tuples; i++) {
        put16(&deltas, 11);
        put16(&deltas, 0x8000 | 0x2000);
        put16(&deltas, 0x4000);
        static const uint8_t zeros[11] = {0,         0x80 | 63, 0x80 | 63, 0x80 | 63,
                                          0x80 | 63, 0x80 | 2,  0x80 | 63, 0x80 | 63,
                                          0x80 | 63, 0x80 | 63, 0x80 | 2};
        put(&body, zeros, sizeof(zeros));
    }
    put_buffer(&deltas, &body);
    glyph_empty(&g);
    glyph_many_points(&g, points - 4);
    for (uint32_t n = most; n <= most + 1; n++) {
        glyph_start(&g, -1, 0, 0);
        for (uint32_t i = 0; i < n; i++)
            component(&g, 2 | (i + 1 < n ? 0x20 : 0), 1, 0, 0);
        glyph_end(&g);
    }
    struct table tables[] = {{"fvar", fvar_table(1)}, {"gvar", gvar_table(&deltas, 4, 1)}};
    font_face_t face = open_face(glyf_font(&plain, &g, 0, tables, 2)), heavy;
    const double weight = 900;
    CHECK(font_face_create_variation(face, &weight, 1, &heavy) == FONT_OK);
    CHECK(sound(heavy, 1) && sound(heavy, 2) && !sound(heavy, 3) && sound(face, 3));
    font_face_release(heavy);
    font_face_release(face);
    free(plain.at);
}

/* ---- Damage ---- */

static void check_damage(void)
{
    static const char *const needed[] = {"head", "hhea", "maxp", "cmap", "hmtx"};
    struct buffer plain = plain_font(0);

    for (size_t i = 0; i < 5; i++) {
        struct table table = {needed[i], {0}};
        put32(&table.bytes, 0);
        CHECK(status_of(font_with(&plain, 0x00010000, &table, 1)) == FONT_DAMAGED);
    }
    /* Without outlines the face is there and its glyphs are not. */
    struct table loca = {"loca", {0}};
    put32(&loca.bytes, 0);
    font_face_t face = open_face(font_with(&plain, 0x00010000, &loca, 1));
    struct font_metrics m;
    font_face_metrics(face, &m);
    CHECK(m.outlines == FONT_OUTLINE_NONE && !sound(face, 5));
    CHECK(font_face_advance(face, TESTFONT_GLYPH_T, scratch) == 550);
    font_face_release(face);
    free(plain.at);

    for (int which = 0; which < SAMPLES; which++) {
        struct buffer file = sample(which);
        const uint64_t whole = exercise_copy(&file, file.size);
        CHECK(whole != 0);
        /* The file cut at every length; what is left must be read safely. */
        for (size_t size = 0; size < file.size; size++)
            (void)exercise_copy(&file, size);
        CHECK(exercise_copy(&file, file.size) == whole);
        free(file.at);
    }
}

static void check_same_everywhere(void)
{
    const uint64_t all = samples_answer();

    if (all != SAMPLES_ANSWER)
        fprintf(stderr, "the samples give 0x%016llX\n", (unsigned long long)all);
    CHECK(all == SAMPLES_ANSWER);
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "threads") == 0) {
        check_threads();
        printf("fontparser threads: %lu checks, %lu failed\n", checks, failed);
        return failed != 0;
    }
    scratch = font_scratch_create();
    if (scratch == NULL)
        return 1;
    check_plain();
    check_lifetimes();
    check_collection();
    check_names();
    check_many_names();
    check_odd_names();
    check_threads();
    check_characters();
    check_encodings();
    check_components();
    check_short_loca();
    check_variations();
    check_deltas();
    check_vertical();
    check_charstrings();
    check_compact();
    check_limits();
    check_damage();
    check_same_everywhere();
    font_scratch_destroy(scratch);
    printf("fontparser: %lu checks, %lu failed\n", checks, failed);
    return failed != 0;
}
