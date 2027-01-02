// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How long public CoreText calls take on a Mac with the test font. The rows
// are those of the benchmark plan in Docs/spec/CoreText.md. Each row runs five
// times and prints the fastest and the median, in nanoseconds for one unit.

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <time.h>

#include "../../probe.h"
#include "../testfont.h"

enum { rounds = 5, book_words = 16000 };

static const char *const words[] = {"aaa",  "bad", "bead", "fan",  "fail", "lime", "mine",
                                    "none", "AVA", "TomB", "dine", "01",   "fin.", "a-b,"};

static uint64_t now(void)
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static int by_value(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void report(const char *row, const char *unit, double per_unit[rounds])
{
    qsort(per_unit, rounds, sizeof(double), by_value);
    printf("speed row=%s unit=%s fastest=%.1f median=%.1f\n", row, unit, per_unit[0],
           per_unit[rounds / 2]);
}

static CFAttributedStringRef text_of(CFStringRef string, CTFontRef font)
{
    const void *keys[] = {kCTFontAttributeName};
    const void *values[] = {font};
    CFDictionaryRef attributes = CFDictionaryCreate(
        NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef text = CFAttributedStringCreate(NULL, string, attributes);
    CFRelease(attributes);
    return text;
}

// Words of the test font's repertoire, separated by spaces, in a fixed order.
static CFStringRef book(int count)
{
    CFMutableStringRef string = CFStringCreateMutable(NULL, 0);
    unsigned state = 12345;
    for (int i = 0; i < count; i++) {
        state = state * 1103515245u + 12345u;
        CFStringAppendCString(string, words[(state >> 16) % (sizeof(words) / sizeof(words[0]))],
                              kCFStringEncodingASCII);
        CFStringAppendCString(string, i % 40 == 39 ? "\n" : " ", kCFStringEncodingASCII);
    }
    return string;
}

static void open_face(void)
{
    CFDataRef data = testfont_data(NULL);
    double t[rounds];
    for (int r = 0; r < rounds; r++) {
        enum { n = 200 };
        uint64_t start = now();
        for (int i = 0; i < n; i++) {
            CTFontDescriptorRef descriptor = CTFontManagerCreateFontDescriptorFromData(data);
            CTFontRef font = CTFontCreateWithFontDescriptor(descriptor, 12, NULL);
            CFRelease(font);
            CFRelease(descriptor);
        }
        t[r] = (double)(now() - start) / n;
    }
    report("open-face", "font", t);
    CFRelease(data);
}

static void glyph_calls(CTFontRef font)
{
    enum { n = 4096, repeats = 200 };
    static UniChar characters[n];
    static CGGlyph glyphs[n];
    static CGSize advances[n];
    static const char letters[] = "AVWTabcdefilmno01 -.,";
    for (int i = 0; i < n; i++)
        characters[i] = (UniChar)letters[i % (sizeof(letters) - 1)];

    double t[rounds];
    for (int r = 0; r < rounds; r++) {
        uint64_t start = now();
        for (int i = 0; i < repeats; i++)
            CTFontGetGlyphsForCharacters(font, characters, glyphs, n);
        t[r] = (double)(now() - start) / ((double)n * repeats);
    }
    report("cmap-bmp", "character", t);

    for (int r = 0; r < rounds; r++) {
        uint64_t start = now();
        for (int i = 0; i < repeats; i++)
            CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, glyphs, advances, n);
        t[r] = (double)(now() - start) / ((double)n * repeats);
    }
    report("advances", "glyph", t);

    for (int r = 0; r < rounds; r++) {
        uint64_t start = now();
        for (int i = 0; i < n; i++) {
            CGPathRef path = CTFontCreatePathForGlyph(font, glyphs[i], NULL);
            if (path != NULL)
                CFRelease(path);
        }
        t[r] = (double)(now() - start) / n;
    }
    report("outline-glyf", "glyph", t);
}

static void lines(CTFontRef font)
{
    CFStringRef all = book(16);
    CFAttributedStringRef text = text_of(all, font);
    double length = (double)CFStringGetLength(all);
    double t[rounds];

    // The first line after the font is made, once: nothing is cached yet.
    uint64_t start = now();
    CTLineRef first = CTLineCreateWithAttributedString(text);
    printf("speed row=line-latin-cold unit=character once=%.1f characters=%.0f\n",
           (double)(now() - start) / length, length);
    CFRelease(first);

    for (int r = 0; r < rounds; r++) {
        enum { n = 2000 };
        start = now();
        for (int i = 0; i < n; i++)
            CFRelease(CTLineCreateWithAttributedString(text));
        t[r] = (double)(now() - start) / (n * length);
    }
    report("line-latin-warm", "character", t);
    CFRelease(text);
    CFRelease(all);
}

static void frame(CTFontRef font)
{
    CFStringRef all = book(book_words);
    CFAttributedStringRef text = text_of(all, font);
    double length = (double)CFStringGetLength(all);
    CGPathRef column = CGPathCreateWithRect(CGRectMake(0, 0, 400, 1e7), NULL);
    double t[rounds];
    CFIndex line_count = 0, break_count = 0;

    for (int r = 0; r < rounds; r++) {
        uint64_t start = now();
        CTFramesetterRef setter = CTFramesetterCreateWithAttributedString(text);
        CTFrameRef made = CTFramesetterCreateFrame(setter, CFRangeMake(0, 0), column, NULL);
        line_count = CFArrayGetCount(CTFrameGetLines(made));
        t[r] = (double)(now() - start) / length;
        CFRelease(made);
        CFRelease(setter);
    }
    report("frame-book", "character", t);
    printf("speed-frame characters=%.0f lines=%ld\n", length, (long)line_count);

    for (int r = 0; r < rounds; r++) {
        uint64_t start = now();
        CTTypesetterRef setter = CTTypesetterCreateWithAttributedString(text);
        break_count = 0;
        CFIndex at = 0, total = (CFIndex)length;
        while (at < total) {
            CFIndex taken = CTTypesetterSuggestLineBreak(setter, at, 400);
            if (taken <= 0)
                break;
            at += taken;
            break_count++;
        }
        t[r] = (double)(now() - start) / length;
        CFRelease(setter);
    }
    report("typesetter-breaks", "character", t);
    printf("speed-breaks characters=%.0f lines=%ld\n", length, (long)break_count);

    CFRelease(column);
    CFRelease(text);
    CFRelease(all);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    CTFontRef font = testfont_font(NULL, 12);
    if (font == NULL) {
        printf("font status=refused\n");
        return 1;
    }
    open_face();
    glyph_calls(font);
    lines(font);
    frame(font);
    CFRelease(font);
    return 0;
}
