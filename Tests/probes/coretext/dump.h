// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Shared by the CoreText layout probes (line, typesetter, frame): how an attributed
// string is built from the test font and how a line and its glyph runs are written.
//
// A line is "<check> <context> key=value ...", where the context is the key=value pairs
// that name the case ("case=kern-table factor=0.5"). Every floating-point value is
// written with %.17g, a string range as location,length, a list with commas. A run of an
// Apple font appears only where a case measures fallback, and then with its PostScript
// name, glyph numbers and advances for the few characters of the case, never its tables.
//
// A probe is one short process: it does not release the objects it creates.

#ifndef CORETEXT_DUMP_H
#define CORETEXT_DUMP_H

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <stdbool.h>

#include "../probe.h"
#include "testfont.h"

// The point size every probe uses unless a case says otherwise: a glyph 500 units wide
// is then 6 points wide.
#define DUMP_SIZE 12.0

// dump_font makes a test font, or ends the probe when macOS refuses the font's bytes.
// Each variant gets its own family and PostScript name, so that two fonts built from
// different options are never taken for one.
static inline CTFontRef dump_font(const struct testfont_options *options, CGFloat size)
{
    CTFontRef const font = testfont_font(options, size);

    if (font == NULL) {
        printf("font status=refused\n");
        fflush(stdout);
        exit(1);
    }
    return font;
}

static inline CTFontRef dump_flagged_font(unsigned flags, const char *family,
                                          const char *postscript_name, CGFloat size)
{
    const struct testfont_options options = {
        .flags = flags, .family = family, .postscript_name = postscript_name};

    return dump_font(&options, size);
}

static inline void dump_postscript_name(CTFontRef font, char *text, size_t size)
{
    CFStringRef const name = font != NULL ? CTFontCopyPostScriptName(font) : NULL;

    if (name == NULL || !CFStringGetCString(name, text, (CFIndex)size, kCFStringEncodingUTF8))
        snprintf(text, size, "(null)");
}

// dump_font_metrics writes what CoreText reports for a font the cases use, so a line's
// ascent, descent and leading can be read against its fonts'.
static inline void dump_font_metrics(const char *context, CTFontRef font)
{
    char name[128];

    dump_postscript_name(font, name, sizeof(name));
    printf("font %s name=%s size=%.17g units-per-em=%u ascent=%.17g descent=%.17g leading=%.17g\n",
           context, name, CTFontGetSize(font), CTFontGetUnitsPerEm(font), CTFontGetAscent(font),
           CTFontGetDescent(font), CTFontGetLeading(font));
    fflush(stdout);
}

static inline CFNumberRef dump_float(double value)
{
    return CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &value);
}

static inline CFNumberRef dump_integer(int value)
{
    return CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value);
}

static inline CFDictionaryRef dump_pair(CFTypeRef key, CFTypeRef value)
{
    return CFDictionaryCreate(kCFAllocatorDefault, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks,
                              &kCFTypeDictionaryValueCallBacks);
}

// dump_text makes the attributed string of a case from UTF-8, with the font on all of
// it. A NULL font leaves the font attribute out.
static inline CFMutableAttributedStringRef dump_text(const char *utf8, CTFontRef font)
{
    CFStringRef const string =
        CFStringCreateWithCString(kCFAllocatorDefault, utf8, kCFStringEncodingUTF8);
    CFMutableAttributedStringRef const text =
        CFAttributedStringCreateMutable(kCFAllocatorDefault, 0);

    must(string != NULL && text != NULL, "attributed string");
    CFAttributedStringReplaceString(text, CFRangeMake(0, 0), string);
    if (font != NULL)
        CFAttributedStringSetAttribute(text, CFRangeMake(0, CFStringGetLength(string)),
                                       kCTFontAttributeName, font);
    return text;
}

static inline CFRange dump_all(CFAttributedStringRef text)
{
    return CFRangeMake(0, CFAttributedStringGetLength(text));
}

// dump_style puts a paragraph style with one setting on the whole string.
static inline void dump_style(CFMutableAttributedStringRef text,
                              CTParagraphStyleSpecifier specifier, size_t size, const void *value)
{
    const CTParagraphStyleSetting setting = {specifier, size, value};
    CTParagraphStyleRef const style = CTParagraphStyleCreate(&setting, 1);

    must(style != NULL, "CTParagraphStyleCreate");
    CFAttributedStringSetAttribute(text, dump_all(text), kCTParagraphStyleAttributeName, style);
}

// dump_units writes the string of a case as UTF-16 code units, so a string index on a
// later line can be read against it.
static inline void dump_units(const char *context, CFAttributedStringRef text)
{
    CFStringRef const string = CFAttributedStringGetString(text);
    CFIndex const length = CFStringGetLength(string);

    printf("text %s length=%ld units=", context, (long)length);
    for (CFIndex i = 0; i < length; i++)
        printf("%s%04x", i ? "," : "", (unsigned)CFStringGetCharacterAtIndex(string, i));
    putchar('\n');
    fflush(stdout);
}

static inline void dump_rect(const char *check, const char *context, CGRect rect)
{
    printf("%s %s x=%.17g y=%.17g width=%.17g height=%.17g\n", check, context, rect.origin.x,
           rect.origin.y, rect.size.width, rect.size.height);
    fflush(stdout);
}

// dump_run writes one glyph run: its font, status flags, string range, typographic
// bounds and text matrix, then for each glyph its number, position, advance and the
// string index it came from.
static inline void dump_run(const char *check, const char *context, CFIndex index, CTRunRef run)
{
    CFIndex const count = CTRunGetGlyphCount(run);
    CFRange const all = CFRangeMake(0, 0);
    CFRange const range = CTRunGetStringRange(run);
    CTRunStatus const status = CTRunGetStatus(run);
    CGAffineTransform const matrix = CTRunGetTextMatrix(run);
    CFDictionaryRef const attributes = CTRunGetAttributes(run);
    CTFontRef const font =
        attributes != NULL ? CFDictionaryGetValue(attributes, kCTFontAttributeName) : NULL;
    CGGlyph *const glyphs = calloc((size_t)count + 1, sizeof(*glyphs));
    CGPoint *const positions = calloc((size_t)count + 1, sizeof(*positions));
    CGSize *const advances = calloc((size_t)count + 1, sizeof(*advances));
    CFIndex *const indices = calloc((size_t)count + 1, sizeof(*indices));
    CGFloat ascent = 0, descent = 0, leading = 0;
    double const width = CTRunGetTypographicBounds(run, all, &ascent, &descent, &leading);
    char name[128];

    must(glyphs != NULL && positions != NULL && advances != NULL && indices != NULL, "calloc");
    dump_postscript_name(font, name, sizeof(name));
    CTRunGetGlyphs(run, all, glyphs);
    CTRunGetPositions(run, all, positions);
    CTRunGetAdvances(run, all, advances);
    CTRunGetStringIndices(run, all, indices);
    printf("%s %s run=%ld font=%s size=%.17g status=%u right-to-left=%d non-monotonic=%d "
           "non-identity-matrix=%d range=%ld,%ld glyphs=%ld width=%.17g ascent=%.17g "
           "descent=%.17g leading=%.17g matrix=%.17g,%.17g,%.17g,%.17g,%.17g,%.17g",
           check, context, (long)index, name, font != NULL ? CTFontGetSize(font) : 0.0,
           (unsigned)status, (status & kCTRunStatusRightToLeft) != 0,
           (status & kCTRunStatusNonMonotonic) != 0,
           (status & kCTRunStatusHasNonIdentityMatrix) != 0, (long)range.location,
           (long)range.length, (long)count, width, ascent, descent, leading, matrix.a, matrix.b,
           matrix.c, matrix.d, matrix.tx, matrix.ty);
    printf(" ids=");
    for (CFIndex i = 0; i < count; i++)
        printf("%s%u", i ? "," : "", (unsigned)glyphs[i]);
    printf(" indices=");
    for (CFIndex i = 0; i < count; i++)
        printf("%s%ld", i ? "," : "", (long)indices[i]);
    printf(" positions=");
    for (CFIndex i = 0; i < count; i++)
        printf("%s%.17g:%.17g", i ? "," : "", positions[i].x, positions[i].y);
    printf(" advances=");
    for (CFIndex i = 0; i < count; i++)
        printf("%s%.17g:%.17g", i ? "," : "", advances[i].width, advances[i].height);
    putchar('\n');
    fflush(stdout);
    free(glyphs);
    free(positions);
    free(advances);
    free(indices);
}

// dump_line_metrics writes a line without its runs: string range, glyph and run counts,
// typographic bounds and trailing whitespace width. A NULL line is written as line=null.
static inline void dump_line_metrics(const char *check, const char *context, CTLineRef line)
{
    if (line == NULL) {
        printf("%s %s line=null\n", check, context);
        fflush(stdout);
        return;
    }
    CFRange const range = CTLineGetStringRange(line);
    CGFloat ascent = 0, descent = 0, leading = 0;
    double const width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);

    printf("%s %s range=%ld,%ld glyphs=%ld runs=%ld width=%.17g ascent=%.17g descent=%.17g "
           "leading=%.17g trailing-whitespace=%.17g\n",
           check, context, (long)range.location, (long)range.length,
           (long)CTLineGetGlyphCount(line), (long)CFArrayGetCount(CTLineGetGlyphRuns(line)), width,
           ascent, descent, leading, CTLineGetTrailingWhitespaceWidth(line));
    fflush(stdout);
}

// dump_line writes a line as <check> and each of its runs as <check>-run.
static inline void dump_line(const char *check, const char *context, CTLineRef line)
{
    char run_check[64];

    dump_line_metrics(check, context, line);
    if (line == NULL)
        return;
    CFArrayRef const runs = CTLineGetGlyphRuns(line);

    snprintf(run_check, sizeof(run_check), "%s-run", check);
    for (CFIndex i = 0; i < CFArrayGetCount(runs); i++)
        dump_run(run_check, context, i, CFArrayGetValueAtIndex(runs, i));
}

// dump_offsets writes CTLineGetOffsetForStringIndex for every index of the line's
// string range and the one past it, as index:primary:secondary.
static inline void dump_offsets(const char *context, CTLineRef line)
{
    CFRange const range = CTLineGetStringRange(line);

    printf("offsets %s values=", context);
    for (CFIndex i = 0; i <= range.length; i++) {
        CGFloat secondary = 0;
        CGFloat const primary = CTLineGetOffsetForStringIndex(line, range.location + i, &secondary);

        printf("%s%ld:%.17g:%.17g", i ? "," : "", (long)(range.location + i), primary, secondary);
    }
    putchar('\n');
    fflush(stdout);
}

// The smallest advance above zero in the line, or 1 for a line without one.
static inline double dump_smallest_advance(CTLineRef line)
{
    CFArrayRef const runs = CTLineGetGlyphRuns(line);
    double smallest = 0;

    for (CFIndex r = 0; r < CFArrayGetCount(runs); r++) {
        CTRunRef const run = CFArrayGetValueAtIndex(runs, r);
        CFIndex const count = CTRunGetGlyphCount(run);
        CGSize *const advances = calloc((size_t)count + 1, sizeof(*advances));

        must(advances != NULL, "calloc");
        CTRunGetAdvances(run, CFRangeMake(0, 0), advances);
        for (CFIndex i = 0; i < count; i++) {
            if (advances[i].width > 0 && (smallest == 0 || advances[i].width < smallest))
                smallest = advances[i].width;
        }
        free(advances);
    }
    return smallest > 0 ? smallest : 1;
}

// dump_hits writes CTLineGetStringIndexForPosition, as x:index, from 5 points left of
// the line to 5 points right of it in steps of a quarter of the smallest advance, which
// shows where between two carets the answer changes, and then far outside on both sides.
static inline void dump_hits(const char *context, CTLineRef line)
{
    double const width = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
    double const step = dump_smallest_advance(line) / 4;
    double const far[] = {-1000, width + 1000};

    printf("hits %s step=%.17g values=", context, step);
    for (long i = 0; -5 + (double)i * step <= width + 5; i++) {
        double const x = -5 + (double)i * step;

        printf("%s%.17g:%ld", i ? "," : "", x,
               (long)CTLineGetStringIndexForPosition(line, CGPointMake(x, 0)));
    }
    for (size_t i = 0; i < sizeof(far) / sizeof(far[0]); i++)
        printf(",%.17g:%ld", far[i],
               (long)CTLineGetStringIndexForPosition(line, CGPointMake(far[i], 0)));
    putchar('\n');
    fflush(stdout);
}

#endif
