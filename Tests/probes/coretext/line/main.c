// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What a CTLine made by CTLineCreateWithAttributedString holds for short strings set in
// the test font, and what the CTLine functions answer for it. Every case goes through
// examine(), so each check below appears once per case, named by case=<name>.

#include "../../probe.h"
#include "../dump.h"
#include "../testfont.h"

// A 200x50 gray bitmap context for CTLineGetImageBounds, and the "." line used as the
// truncation token.
static CGContextRef bitmap;
static CTLineRef token;

static void dump_bounds(const char *context, CTLineRef line)
{
    static const struct {
        const char *name;
        CTLineBoundsOptions options;
    } cases[] = {
        {"none", 0},
        {"exclude-typographic-leading", kCTLineBoundsExcludeTypographicLeading},
        {"exclude-typographic-shifts", kCTLineBoundsExcludeTypographicShifts},
        {"use-hanging-punctuation", kCTLineBoundsUseHangingPunctuation},
        {"use-glyph-path-bounds", kCTLineBoundsUseGlyphPathBounds},
        {"use-optical-bounds", kCTLineBoundsUseOpticalBounds},
        {"include-language-extents", kCTLineBoundsIncludeLanguageExtents},
    };
    char label[160];

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        snprintf(label, sizeof(label), "%s options=%s", context, cases[i].name);
        dump_rect("bounds", label, CTLineGetBoundsWithOptions(line, cases[i].options));
    }
    // The text position is not the origin, so the answer shows whether it is included.
    CGContextSetTextPosition(bitmap, 10, 20);
    snprintf(label, sizeof(label), "%s text-position=10,20", context);
    dump_rect("image-bounds", label, CTLineGetImageBounds(line, bitmap));
}

static void dump_flush(const char *context, CTLineRef line, double width)
{
    const CGFloat factors[] = {0, 0.5, 1};
    const double widths[] = {width + 100, width, width / 2, 0};

    for (size_t f = 0; f < sizeof(factors) / sizeof(factors[0]); f++) {
        for (size_t w = 0; w < sizeof(widths) / sizeof(widths[0]); w++)
            printf("flush %s factor=%.17g flush-width=%.17g offset=%.17g\n", context, factors[f],
                   widths[w], CTLineGetPenOffsetForFlush(line, factors[f], widths[w]));
    }
    fflush(stdout);
}

// The glyph positions of the justified line show where the extra or missing width went.
static void dump_justified(const char *context, CTLineRef line, double width)
{
    const CGFloat factors[] = {0, 0.5, 1};
    const double targets[] = {width + 20, width - 5};
    char label[160];

    for (size_t f = 0; f < sizeof(factors) / sizeof(factors[0]); f++) {
        for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
            snprintf(label, sizeof(label), "%s factor=%.17g target=%.17g", context, factors[f],
                     targets[t]);
            dump_line("justified", label, CTLineCreateJustifiedLine(line, factors[f], targets[t]));
        }
    }
}

// Three widths: one that cuts nothing, one that cuts some glyphs, and one narrower than
// any glyph and than the token.
static void dump_truncated(const char *context, CTLineRef line, double width)
{
    static const struct {
        const char *name;
        CTLineTruncationType type;
    } types[] = {
        {"start", kCTLineTruncationStart},
        {"end", kCTLineTruncationEnd},
        {"middle", kCTLineTruncationMiddle},
    };
    const double widths[] = {width + 10, width * 0.6, 1};
    char label[160];

    for (size_t t = 0; t < sizeof(types) / sizeof(types[0]); t++) {
        for (size_t w = 0; w < sizeof(widths) / sizeof(widths[0]); w++) {
            snprintf(label, sizeof(label), "%s type=%s token=period truncation-width=%.17g",
                     context, types[t].name, widths[w]);
            dump_line("truncated", label,
                      CTLineCreateTruncatedLine(line, widths[w], types[t].type, token));
            snprintf(label, sizeof(label), "%s type=%s token=null truncation-width=%.17g", context,
                     types[t].name, widths[w]);
            dump_line("truncated", label,
                      CTLineCreateTruncatedLine(line, widths[w], types[t].type, NULL));
        }
    }
}

// Each caret is written as index:edge:offset, where edge is L for a leading edge and T
// for a trailing one, in the order CoreText enumerates them.
static void dump_carets(const char *context, CTLineRef line)
{
    __block bool first = true;

    printf("carets %s values=", context);
    CTLineEnumerateCaretOffsets(line, ^(double offset, CFIndex index, bool leading, bool *stop) {
      (void)stop;
      printf("%s%ld:%c:%.17g", first ? "" : ",", (long)index, leading ? 'L' : 'T', offset);
      first = false;
    });
    putchar('\n');
    fflush(stdout);
}

static void examine(const char *name, CFAttributedStringRef text)
{
    char context[96];

    snprintf(context, sizeof(context), "case=%s", name);
    dump_units(context, text);
    CTLineRef const line = CTLineCreateWithAttributedString(text);

    dump_line("line", context, line);
    if (line == NULL)
        return;
    double const width = CTLineGetTypographicBounds(line, NULL, NULL, NULL);

    dump_bounds(context, line);
    dump_offsets(context, line);
    dump_hits(context, line);
    dump_carets(context, line);
    dump_flush(context, line, width);
    dump_justified(context, line, width);
    dump_truncated(context, line, width);
}

static void plain_case(const char *name, const char *utf8, CTFontRef font)
{
    examine(name, dump_text(utf8, font));
}

// A case with one attribute on the whole string.
static void attribute_case(const char *name, const char *utf8, CTFontRef font, CFStringRef key,
                           CFTypeRef value)
{
    CFMutableAttributedStringRef const text = dump_text(utf8, font);

    CFAttributedStringSetAttribute(text, dump_all(text), key, value);
    examine(name, text);
}

// A case whose second half is set in another font.
static void two_font_case(const char *name, const char *utf8, CTFontRef first, CTFontRef second)
{
    CFMutableAttributedStringRef const text = dump_text(utf8, first);
    CFIndex const length = CFAttributedStringGetLength(text);

    CFAttributedStringSetAttribute(text, CFRangeMake(length / 2, length - length / 2),
                                   kCTFontAttributeName, second);
    examine(name, text);
}

// Kerning: the font has the pairs A V -80 and V A -80 in a kern table, in GPOS, in both,
// or not at all.
static void kerning_cases(CTFontRef plain, CTFontRef kern)
{
    CTFontRef const gpos =
        dump_flagged_font(TESTFONT_GPOS_KERN, "Probe Gpos", "ProbeGpos-Regular", DUMP_SIZE);
    CTFontRef const both = dump_flagged_font(TESTFONT_KERN_TABLE | TESTFONT_GPOS_KERN,
                                             "Probe Kern Gpos", "ProbeKernGpos-Regular", DUMP_SIZE);

    plain_case("ava-no-kerning", "AVA", plain);
    plain_case("ava-kern-table", "AVA", kern);
    plain_case("ava-gpos-kern", "AVA", gpos);
    plain_case("ava-kern-table-and-gpos", "AVA", both);
    // The kern attribute on a font that kerns: 0 is documented to turn kerning off.
    attribute_case("kern-attribute-0", "AVA", kern, kCTKernAttributeName, dump_float(0));
    attribute_case("kern-attribute-2.5", "AVA", kern, kCTKernAttributeName, dump_float(2.5));
    attribute_case("kern-attribute--1", "AVA", kern, kCTKernAttributeName, dump_float(-1));
    attribute_case("tracking-1", "AVA", kern, kCTTrackingAttributeName, dump_float(1));
}

// Ligatures: "fi" in a font with and without a GSUB liga lookup for f i, and the
// ligature attribute on the font that has it. The offsets and hits of these cases show
// the caret inside the ligature.
static void ligature_cases(CTFontRef plain)
{
    CTFontRef const liga =
        dump_flagged_font(TESTFONT_GSUB_LIGA, "Probe Liga", "ProbeLiga-Regular", DUMP_SIZE);

    plain_case("fi-no-liga", "fi", plain);
    plain_case("fi-liga", "fi", liga);
    plain_case("fifi-liga", "afifi", liga);
    attribute_case("fi-liga-attribute-0", "fi", liga, kCTLigatureAttributeName, dump_integer(0));
    attribute_case("fi-liga-attribute-1", "fi", liga, kCTLigatureAttributeName, dump_integer(1));
    attribute_case("fi-liga-attribute-2", "fi", liga, kCTLigatureAttributeName, dump_integer(2));
}

// Characters the font does not map. The default ignorables, tab and newline show which
// glyph, advance and string index they get; "z" and U+1F600 show the fallback run, whose
// font is the point of the case.
static void unmapped_cases(CTFontRef plain)
{
    static const struct {
        const char *name;
        const char *utf8;
    } cases[] = {
        {"zero-width-joiner", "a\u200db"},
        {"zero-width-non-joiner", "a\u200cb"},
        {"soft-hyphen", "a\u00adb"},
        {"variation-selector-16", "a\ufe0fb"},
        {"zero-width-space", "a\u200bb"},
        {"byte-order-mark", "a\ufeffb"},
        {"tab", "a\tb"},
        {"newline", "a\nb"},
        {"fallback-z", "aza"},
        {"fallback-emoji", "a\U0001f600b"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        plain_case(cases[i].name, cases[i].utf8, plain);
}

// Attributes that move or scale glyphs, and ones that should not change any metric.
static void attribute_cases(CTFontRef plain, CTFontRef kern)
{
    attribute_case("baseline-offset-3", "ab", plain, kCTBaselineOffsetAttributeName, dump_float(3));
    attribute_case("superscript-1", "ab", plain, kCTSuperscriptAttributeName, dump_integer(1));
    attribute_case("superscript--1", "ab", plain, kCTSuperscriptAttributeName, dump_integer(-1));

    // Compare with case=ava-kern-table.
    CFMutableAttributedStringRef const painted = dump_text("AVA", kern);

    CFAttributedStringSetAttribute(painted, dump_all(painted), kCTForegroundColorAttributeName,
                                   CGColorCreateGenericRGB(1, 0, 0, 1));
    CFAttributedStringSetAttribute(painted, dump_all(painted), kCTStrokeColorAttributeName,
                                   CGColorCreateGenericRGB(0, 0, 1, 1));
    CFAttributedStringSetAttribute(painted, dump_all(painted), kCTStrokeWidthAttributeName,
                                   dump_float(3));
    examine("foreground-and-stroke", painted);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    CTFontRef const plain = dump_flagged_font(0, NULL, NULL, DUMP_SIZE);
    CTFontRef const large = dump_flagged_font(0, NULL, NULL, 24);
    CTFontRef const kern =
        dump_flagged_font(TESTFONT_KERN_TABLE, "Probe Kern", "ProbeKern-Regular", DUMP_SIZE);
    const struct testfont_options tall_options = {.ascent = 900,
                                                  .descent = 300,
                                                  .line_gap = 200,
                                                  .family = "Probe Tall",
                                                  .postscript_name = "ProbeTall-Regular"};
    CTFontRef const tall = dump_font(&tall_options, DUMP_SIZE);
    CGColorSpaceRef const gray = CGColorSpaceCreateDeviceGray();

    bitmap = CGBitmapContextCreate(NULL, 200, 50, 8, 0, gray, kCGImageAlphaNone);
    must(bitmap != NULL, "CGBitmapContextCreate");
    token = CTLineCreateWithAttributedString(dump_text(".", plain));
    must(token != NULL, "token line");
    dump_font_metrics("case=plain", plain);
    dump_font_metrics("case=large", large);
    dump_font_metrics("case=tall", tall);

    plain_case("empty", "", plain);
    plain_case("single", "A", plain);
    kerning_cases(plain, kern);
    ligature_cases(plain);
    plain_case("trailing-spaces", "ab  ", plain);
    plain_case("combining-mark", "a\u0301", plain);
    unmapped_cases(plain);
    two_font_case("mixed-sizes-12-24", "abab", plain, large);
    two_font_case("mixed-ascent", "abab", plain, tall);
    attribute_cases(plain, kern);
    // No font attribute: the run's font is CoreText's default.
    plain_case("no-font-attribute", "ab", NULL);
    return 0;
}
