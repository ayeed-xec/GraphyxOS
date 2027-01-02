// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Which character map of a font is used when it has several. Each font here is the test
// font with a `cmap` of its own, in which every subtable sends the letter a to another
// glyph, so the glyph tells which subtable answered.
//
// map:  the subtables of a font as platform.encoding, each with its glyph, and the glyphs
//       that CTFont gives for U+0061 and for U+F061, where symbol fonts have their letters.
//       "symbol-at" says at which of the two the subtable 3.0 has the letter.

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include "../../probe.h"
#include "../testfont.h"

// run.sh links no framework for a main.c probe, so the object file names what it needs.
__asm__(".linker_option \"-framework\", \"CoreText\"");
__asm__(".linker_option \"-framework\", \"CoreGraphics\"");
__asm__(".linker_option \"-framework\", \"CoreFoundation\"");

struct encoding {
    unsigned platform, encoding, format;
};

// In the order that OpenType wants the records in. Number n has the letter at glyph n + 1.
static const struct encoding known[] = {{0, 0, 4}, {0, 1, 4}, {0, 2, 4}, {0, 3, 4},  {0, 4, 12},
                                        {1, 0, 0}, {3, 0, 4}, {3, 1, 4}, {3, 10, 12}};
enum { KNOWN = sizeof(known) / sizeof(known[0]), SYMBOL = 6, LETTER = 'a', PRIVATE = 0xF061 };

static void put_subtable(struct testfont_buffer *b, unsigned which, unsigned letter)
{
    const long glyph = (long)which + 1;

    switch (known[which].format) {
    case 0:
        testfont_put16(b, 0);
        testfont_put16(b, 262);
        testfont_put16(b, 0);
        for (unsigned i = 0; i < 256; i += 2)
            testfont_put16(b, i == (letter & ~1U) ? glyph << (letter % 2 != 0 ? 0 : 8) : 0);
        break;
    case 4: {
        // Two segments: the letter, and the one that ends every such table.
        const long words[] = {4,
                              32,
                              0,
                              4,
                              4,
                              1,
                              0,
                              (long)letter,
                              0xFFFF,
                              0,
                              (long)letter,
                              0xFFFF,
                              glyph - (long)letter,
                              1,
                              0,
                              0};
        for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++)
            testfont_put16(b, words[i] & 0xFFFF);
        break;
    }
    default:
        testfont_put16(b, 12);
        testfont_put16(b, 0);
        testfont_put32(b, 28);
        testfont_put32(b, 0);
        testfont_put32(b, 1);
        testfont_put32(b, letter);
        testfont_put32(b, letter);
        testfont_put32(b, (unsigned long)glyph);
        break;
    }
}

static unsigned subtable_size(unsigned which)
{
    return known[which].format == 0 ? 262 : known[which].format == 4 ? 32 : 28;
}

static void set32(unsigned char *at, size_t value)
{
    at[0] = (unsigned char)(value >> 24);
    at[1] = (unsigned char)(value >> 16);
    at[2] = (unsigned char)(value >> 8);
    at[3] = (unsigned char)value;
}

// The test font with the subtables whose bits are in `set`, its new `cmap` at the end. The
// checksum in the directory is the old one, which CoreText does not mind (coretext/font).
static CFDataRef font_with(unsigned set, unsigned symbol_letter, unsigned number)
{
    char name[32];
    struct testfont_buffer map = {0};
    size_t length = 0, count = 0;

    snprintf(name, sizeof(name), "ProbeMap%u-Regular", number);
    const struct testfont_options options = {.family = name, .postscript_name = name};
    unsigned char *const font = testfont_build(&options, &length);
    must(font != NULL, "test font bytes");

    for (unsigned i = 0; i < KNOWN; i++)
        count += set >> i & 1;
    size_t at = 4 + count * 8;
    testfont_put16(&map, 0);
    testfont_put16(&map, (long)count);
    for (unsigned i = 0; i < KNOWN; i++) {
        if ((set >> i & 1) == 0)
            continue;
        testfont_put16(&map, (long)known[i].platform);
        testfont_put16(&map, (long)known[i].encoding);
        testfont_put32(&map, (unsigned long)at);
        at += subtable_size(i);
    }
    for (unsigned i = 0; i < KNOWN; i++) {
        if ((set >> i & 1) != 0)
            put_subtable(&map, i, i == SYMBOL ? symbol_letter : LETTER);
    }
    must(!map.failed && map.length == at, "size of the character map");

    const size_t start = (length + 3) & ~(size_t)3, whole = start + map.length;
    unsigned char *const file = calloc(1, whole);
    must(file != NULL, "memory for the font");
    memcpy(file, font, length);
    memcpy(file + start, map.data, map.length);
    const unsigned tables = (unsigned)file[4] << 8 | file[5];
    bool placed = false;
    for (unsigned i = 0; i < tables; i++) {
        unsigned char *const record = file + 12 + (size_t)i * 16;
        if (memcmp(record, "cmap", 4) != 0)
            continue;
        set32(record + 8, start);
        set32(record + 12, map.length);
        placed = true;
    }
    must(placed, "a character map to replace");

    CFDataRef data = CFDataCreate(kCFAllocatorDefault, file, (CFIndex)whole);
    must(data != NULL, "font data");
    free(file);
    free(font);
    free(map.data);
    return data;
}

static void report(unsigned set, unsigned symbol_letter)
{
    static unsigned number;
    const UniChar characters[2] = {LETTER, PRIVATE};
    CGGlyph glyphs[2] = {0, 0};
    char list[128] = "";
    size_t used = 0;

    for (unsigned i = 0; i < KNOWN; i++) {
        if ((set >> i & 1) != 0)
            used +=
                (size_t)snprintf(list + used, sizeof(list) - used, "%s%u.%u:%u",
                                 used != 0 ? "," : "", known[i].platform, known[i].encoding, i + 1);
    }
    const char *const where = (set >> SYMBOL & 1) == 0  ? "none"
                              : symbol_letter == LETTER ? "U+0061"
                                                        : "U+F061";
    CFDataRef data = font_with(set, symbol_letter, number++);
    CTFontDescriptorRef descriptor = CTFontManagerCreateFontDescriptorFromData(data);
    CTFontRef font =
        descriptor != NULL ? CTFontCreateWithFontDescriptor(descriptor, 12, NULL) : NULL;

    if (font == NULL) {
        probe_note("map", "tables=%s symbol-at=%s result=null", list, where);
    }
    else {
        CTFontGetGlyphsForCharacters(font, &characters[0], &glyphs[0], 1);
        CTFontGetGlyphsForCharacters(font, &characters[1], &glyphs[1], 1);
        probe_note("map", "tables=%s symbol-at=%s result=font U+0061=%u U+F061=%u", list, where,
                   glyphs[0], glyphs[1]);
        CFRelease(font);
    }
    if (descriptor != NULL)
        CFRelease(descriptor);
    CFRelease(data);
}

int main(int argc, char **argv)
{
    static const unsigned letters[2] = {PRIVATE, LETTER};

    probe_enter(argc, argv);
    // Each alone, each pair, and all: one and the same subtable twice is the one alone.
    for (unsigned i = 0; i < KNOWN; i++) {
        for (unsigned n = i; n < KNOWN; n++) {
            const unsigned set = 1U << i | 1U << n;
            report(set, letters[0]);
            if ((set >> SYMBOL & 1) != 0)
                report(set, letters[1]);
        }
    }
    report((1U << KNOWN) - 1, letters[0]);
    report((1U << KNOWN) - 1, letters[1]);
    return 0;
}
