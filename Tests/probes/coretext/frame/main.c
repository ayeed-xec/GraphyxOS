// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How CTFramesetter fills a path with lines: where the first baseline and each next one
// go, what each paragraph style setting and frame attribute changes, what fits, and what
// a run delegate and vertical forms do to a run. All text is set in the test font at 12
// points.

#include "../../probe.h"
#include "../dump.h"
#include "../testfont.h"

// Three paragraphs: one that wraps in a 200-point frame, a short one, and one that wraps.
#define PARAGRAPHS                                                                                 \
    "a bold old man made me a medal and a fine comb of lime and lemon foam in a mill on an "       \
    "icefall\nno one came\na fine bean field filled a nomad inn and fed a famed clan of madmen"

// Two paragraphs whose first holds a word wider than the frame, for the line break modes.
#define LONG_WORD                                                                                  \
    "a bold old man made abcdefabcdefabcdefabcdefabcdefabcdefabcdefabcdef of lime\nno one came"

static CTFontRef font;

static CGPathRef rect_path(CGFloat x, CGFloat y, CGFloat width, CGFloat height)
{
    return CGPathCreateWithRect(CGRectMake(x, y, width, height), NULL);
}

// dump_frame writes the frame as "frame" and each of its lines as "frame-line" with the
// origin CTFrameGetLineOrigins gives it; with runs, each line's runs follow as
// "frame-line-run".
static void dump_frame(const char *context, CTFrameRef frame, bool runs)
{
    if (frame == NULL) {
        printf("frame %s frame=null\n", context);
        fflush(stdout);
        return;
    }
    CFArrayRef const lines = CTFrameGetLines(frame);
    CFIndex const count = CFArrayGetCount(lines);
    CFRange const range = CTFrameGetStringRange(frame);
    CFRange const visible = CTFrameGetVisibleStringRange(frame);
    CGRect const box = CGPathGetBoundingBox(CTFrameGetPath(frame));
    CFDictionaryRef const attributes = CTFrameGetFrameAttributes(frame);
    CGPoint *const origins = calloc((size_t)count + 1, sizeof(*origins));
    char label[160];

    must(origins != NULL, "calloc");
    printf("frame %s lines=%ld range=%ld,%ld visible=%ld,%ld path-box=%.17g,%.17g,%.17g,%.17g "
           "attributes=",
           context, (long)count, (long)range.location, (long)range.length, (long)visible.location,
           (long)visible.length, box.origin.x, box.origin.y, box.size.width, box.size.height);
    if (attributes == NULL)
        printf("null\n");
    else
        printf("%ld\n", (long)CFDictionaryGetCount(attributes));
    fflush(stdout);
    CTFrameGetLineOrigins(frame, CFRangeMake(0, 0), origins);
    for (CFIndex i = 0; i < count; i++) {
        CTLineRef const line = CFArrayGetValueAtIndex(lines, i);

        snprintf(label, sizeof(label), "%s line=%ld origin=%.17g,%.17g", context, (long)i,
                 origins[i].x, origins[i].y);
        if (runs)
            dump_line("frame-line", label, line);
        else
            dump_line_metrics("frame-line", label, line);
    }
    free(origins);
}

static void frame_case(const char *name, CFAttributedStringRef text, CGPathRef path,
                       CFDictionaryRef attributes, bool runs)
{
    CTFramesetterRef const framesetter = CTFramesetterCreateWithAttributedString(text);
    char context[96];

    snprintf(context, sizeof(context), "case=%s", name);
    must(framesetter != NULL, "CTFramesetterCreateWithAttributedString");
    dump_frame(context, CTFramesetterCreateFrame(framesetter, CFRangeMake(0, 0), path, attributes),
               runs);
}

// The same text in rectangles: at the origin, away from it, too short for all lines,
// and shorter than one line.
static void rect_cases(void)
{
    CFAttributedStringRef const text = dump_text(PARAGRAPHS, font);

    dump_units("case=paragraphs", text);
    dump_units("case=long-word", dump_text(LONG_WORD, font));
    frame_case("rect", text, rect_path(0, 0, 200, 300), NULL, false);
    frame_case("rect-origin-10-20", text, rect_path(10, 20, 200, 300), NULL, false);
    frame_case("rect-height-30", text, rect_path(0, 0, 200, 30), NULL, false);
    frame_case("rect-height-5", text, rect_path(0, 0, 200, 5), NULL, false);
}

// kCTParagraphStyleSpecifierLineSpacing is deprecated; the probe asks what it still does.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

enum value_kind { KIND_FLOAT, KIND_BYTE, KIND_TABS, KIND_OPTIONS };

// Every specifier and the type of its value. Alignment and line break mode are unsigned
// bytes and base writing direction a signed one; all three are read and set as int8_t.
static const struct {
    const char *name;
    CTParagraphStyleSpecifier specifier;
    enum value_kind kind;
} specifiers[] = {
    {"alignment", kCTParagraphStyleSpecifierAlignment, KIND_BYTE},
    {"first-line-head-indent", kCTParagraphStyleSpecifierFirstLineHeadIndent, KIND_FLOAT},
    {"head-indent", kCTParagraphStyleSpecifierHeadIndent, KIND_FLOAT},
    {"tail-indent", kCTParagraphStyleSpecifierTailIndent, KIND_FLOAT},
    {"tab-stops", kCTParagraphStyleSpecifierTabStops, KIND_TABS},
    {"default-tab-interval", kCTParagraphStyleSpecifierDefaultTabInterval, KIND_FLOAT},
    {"line-break-mode", kCTParagraphStyleSpecifierLineBreakMode, KIND_BYTE},
    {"line-height-multiple", kCTParagraphStyleSpecifierLineHeightMultiple, KIND_FLOAT},
    {"maximum-line-height", kCTParagraphStyleSpecifierMaximumLineHeight, KIND_FLOAT},
    {"minimum-line-height", kCTParagraphStyleSpecifierMinimumLineHeight, KIND_FLOAT},
    {"line-spacing", kCTParagraphStyleSpecifierLineSpacing, KIND_FLOAT},
    {"paragraph-spacing", kCTParagraphStyleSpecifierParagraphSpacing, KIND_FLOAT},
    {"paragraph-spacing-before", kCTParagraphStyleSpecifierParagraphSpacingBefore, KIND_FLOAT},
    {"base-writing-direction", kCTParagraphStyleSpecifierBaseWritingDirection, KIND_BYTE},
    {"maximum-line-spacing", kCTParagraphStyleSpecifierMaximumLineSpacing, KIND_FLOAT},
    {"minimum-line-spacing", kCTParagraphStyleSpecifierMinimumLineSpacing, KIND_FLOAT},
    {"line-spacing-adjustment", kCTParagraphStyleSpecifierLineSpacingAdjustment, KIND_FLOAT},
    {"line-bounds-options", kCTParagraphStyleSpecifierLineBoundsOptions, KIND_OPTIONS},
};

// One setting alone on the three paragraphs.
static const struct {
    const char *name;
    CTParagraphStyleSpecifier specifier;
    enum value_kind kind;
    double value;
} settings[] = {
    {"alignment-left", kCTParagraphStyleSpecifierAlignment, KIND_BYTE, kCTTextAlignmentLeft},
    {"alignment-right", kCTParagraphStyleSpecifierAlignment, KIND_BYTE, kCTTextAlignmentRight},
    {"alignment-center", kCTParagraphStyleSpecifierAlignment, KIND_BYTE, kCTTextAlignmentCenter},
    {"alignment-justified", kCTParagraphStyleSpecifierAlignment, KIND_BYTE,
     kCTTextAlignmentJustified},
    {"alignment-natural", kCTParagraphStyleSpecifierAlignment, KIND_BYTE, kCTTextAlignmentNatural},
    {"first-line-head-indent-20", kCTParagraphStyleSpecifierFirstLineHeadIndent, KIND_FLOAT, 20},
    {"head-indent-15", kCTParagraphStyleSpecifierHeadIndent, KIND_FLOAT, 15},
    {"tail-indent--30", kCTParagraphStyleSpecifierTailIndent, KIND_FLOAT, -30},
    {"tail-indent-150", kCTParagraphStyleSpecifierTailIndent, KIND_FLOAT, 150},
    {"line-spacing-5", kCTParagraphStyleSpecifierLineSpacing, KIND_FLOAT, 5},
    {"line-spacing-adjustment-5", kCTParagraphStyleSpecifierLineSpacingAdjustment, KIND_FLOAT, 5},
    {"minimum-line-spacing-4", kCTParagraphStyleSpecifierMinimumLineSpacing, KIND_FLOAT, 4},
    {"maximum-line-spacing-2", kCTParagraphStyleSpecifierMaximumLineSpacing, KIND_FLOAT, 2},
    {"minimum-line-height-30", kCTParagraphStyleSpecifierMinimumLineHeight, KIND_FLOAT, 30},
    {"maximum-line-height-8", kCTParagraphStyleSpecifierMaximumLineHeight, KIND_FLOAT, 8},
    {"line-height-multiple-1.5", kCTParagraphStyleSpecifierLineHeightMultiple, KIND_FLOAT, 1.5},
    {"line-height-multiple-0.5", kCTParagraphStyleSpecifierLineHeightMultiple, KIND_FLOAT, 0.5},
    {"paragraph-spacing-7", kCTParagraphStyleSpecifierParagraphSpacing, KIND_FLOAT, 7},
    {"paragraph-spacing-before-9", kCTParagraphStyleSpecifierParagraphSpacingBefore, KIND_FLOAT, 9},
    {"base-writing-direction-right-to-left", kCTParagraphStyleSpecifierBaseWritingDirection,
     KIND_BYTE, kCTWritingDirectionRightToLeft},
};

#pragma clang diagnostic pop

// The six line break modes on the text with a word wider than the frame.
static const struct {
    const char *name;
    CTLineBreakMode mode;
} break_modes[] = {
    {"line-break-word-wrapping", kCTLineBreakByWordWrapping},
    {"line-break-char-wrapping", kCTLineBreakByCharWrapping},
    {"line-break-clipping", kCTLineBreakByClipping},
    {"line-break-truncating-head", kCTLineBreakByTruncatingHead},
    {"line-break-truncating-tail", kCTLineBreakByTruncatingTail},
    {"line-break-truncating-middle", kCTLineBreakByTruncatingMiddle},
};

static void style_cases(void)
{
    CGPathRef const path = rect_path(0, 0, 200, 300);

    frame_case("long-word-no-style", dump_text(LONG_WORD, font), path, NULL, false);
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
        CFMutableAttributedStringRef const text = dump_text(PARAGRAPHS, font);
        const CGFloat number = settings[i].value;
        const int8_t byte = (int8_t)settings[i].value;

        if (settings[i].kind == KIND_BYTE)
            dump_style(text, settings[i].specifier, sizeof(byte), &byte);
        else
            dump_style(text, settings[i].specifier, sizeof(number), &number);
        frame_case(settings[i].name, text, path, NULL, false);
    }
    for (size_t i = 0; i < sizeof(break_modes) / sizeof(break_modes[0]); i++) {
        CFMutableAttributedStringRef const text = dump_text(LONG_WORD, font);

        dump_style(text, kCTParagraphStyleSpecifierLineBreakMode, sizeof(break_modes[i].mode),
                   &break_modes[i].mode);
        frame_case(break_modes[i].name, text, path, NULL, true);
    }
}

// dump_style_values reads every specifier back from a style: whether
// CTParagraphStyleGetValueForSpecifier found it, and its value. Tab stops are written
// as alignment:location.
static void dump_style_values(const char *context, CTParagraphStyleRef style)
{
    for (size_t i = 0; i < sizeof(specifiers) / sizeof(specifiers[0]); i++) {
        CTParagraphStyleSpecifier const specifier = specifiers[i].specifier;
        CGFloat number = 0;
        int8_t byte = 0;
        CTLineBoundsOptions options = 0;
        CFArrayRef tabs = NULL;
        bool found = false;

        printf("style-value %s specifier=%s", context, specifiers[i].name);
        switch (specifiers[i].kind) {
        case KIND_FLOAT:
            found = CTParagraphStyleGetValueForSpecifier(style, specifier, sizeof(number), &number);
            printf(" found=%d value=%.17g\n", found, number);
            break;
        case KIND_BYTE:
            found = CTParagraphStyleGetValueForSpecifier(style, specifier, sizeof(byte), &byte);
            printf(" found=%d value=%d\n", found, byte);
            break;
        case KIND_OPTIONS:
            found =
                CTParagraphStyleGetValueForSpecifier(style, specifier, sizeof(options), &options);
            printf(" found=%d value=%lu\n", found, (unsigned long)options);
            break;
        case KIND_TABS:
            found = CTParagraphStyleGetValueForSpecifier(style, specifier, sizeof(tabs), &tabs);
            printf(" found=%d", found);
            if (tabs == NULL) {
                printf(" value=null\n");
                break;
            }
            printf(" count=%ld value=", (long)CFArrayGetCount(tabs));
            for (CFIndex t = 0; t < CFArrayGetCount(tabs); t++) {
                CTTextTabRef const tab = CFArrayGetValueAtIndex(tabs, t);

                printf("%s%d:%.17g", t ? "," : "", (int)CTTextTabGetAlignment(tab),
                       CTTextTabGetLocation(tab));
            }
            putchar('\n');
            break;
        }
    }
    fflush(stdout);
}

// The defaults of a style made with no settings, and whether a copy keeps two settings.
static void style_value_cases(void)
{
    const CTTextAlignment alignment = kCTTextAlignmentRight;
    const CGFloat indent = 15;
    const CTParagraphStyleSetting two[] = {
        {kCTParagraphStyleSpecifierAlignment, sizeof(alignment), &alignment},
        {kCTParagraphStyleSpecifierHeadIndent, sizeof(indent), &indent},
    };
    CTParagraphStyleRef const empty = CTParagraphStyleCreate(NULL, 0);
    CTParagraphStyleRef const set = CTParagraphStyleCreate(two, 2);

    must(empty != NULL && set != NULL, "CTParagraphStyleCreate");
    dump_style_values("case=no-settings", empty);
    dump_style_values("case=alignment-right-head-indent-15", set);
    CTParagraphStyleRef const copy = CTParagraphStyleCreateCopy(set);

    must(copy != NULL, "CTParagraphStyleCreateCopy");
    dump_style_values("case=copy-of-alignment-right-head-indent-15", copy);
}

// The fit range and the %.17g size show what fits a constraint and whether the size is
// rounded up. "once" is 23.4 points wide.
static void suggest_case(const char *name, const char *utf8)
{
    const CGSize constraints[] = {
        {200, CGFLOAT_MAX},
        {CGFLOAT_MAX, CGFLOAT_MAX},
        {0, 0},
        {50, 20},
    };
    CTFramesetterRef const framesetter =
        CTFramesetterCreateWithAttributedString(dump_text(utf8, font));

    must(framesetter != NULL, "CTFramesetterCreateWithAttributedString");
    for (size_t i = 0; i < sizeof(constraints) / sizeof(constraints[0]); i++) {
        CFRange fit = CFRangeMake(0, 0);
        CGSize const size = CTFramesetterSuggestFrameSizeWithConstraints(
            framesetter, CFRangeMake(0, 0), NULL, constraints[i], &fit);

        printf("suggest case=%s constraint=%.17g,%.17g width=%.17g height=%.17g fit=%ld,%ld\n",
               name, constraints[i].width, constraints[i].height, size.width, size.height,
               (long)fit.location, (long)fit.length);
    }
    fflush(stdout);
}

static void attribute_cases(void)
{
    CFAttributedStringRef const text = dump_text(PARAGRAPHS, font);
    CGPathRef const rect = rect_path(0, 0, 200, 300);
    CGMutablePathRef const triangle = CGPathCreateMutable();
    CGMutablePathRef const hole = CGPathCreateMutable();
    CFTypeRef clip = dump_pair(kCTFramePathClippingPathAttributeName, rect_path(50, 100, 100, 100));

    frame_case(
        "progression-top-to-bottom", text, rect,
        dump_pair(kCTFrameProgressionAttributeName, dump_integer(kCTFrameProgressionTopToBottom)),
        false);
    frame_case(
        "progression-right-to-left", text, rect,
        dump_pair(kCTFrameProgressionAttributeName, dump_integer(kCTFrameProgressionRightToLeft)),
        false);
    frame_case(
        "progression-left-to-right", text, rect,
        dump_pair(kCTFrameProgressionAttributeName, dump_integer(kCTFrameProgressionLeftToRight)),
        false);
    frame_case("path-width-20", text, rect,
               dump_pair(kCTFramePathWidthAttributeName, dump_float(20)), false);

    CGPathMoveToPoint(triangle, NULL, 0, 0);
    CGPathAddLineToPoint(triangle, NULL, 200, 0);
    CGPathAddLineToPoint(triangle, NULL, 100, 300);
    CGPathCloseSubpath(triangle);
    frame_case("triangle", text, triangle, NULL, false);

    // Two rectangles drawn in the same direction: the inner one is a hole under the
    // even-odd rule and filled under the winding number rule.
    CGPathAddRect(hole, NULL, CGRectMake(0, 0, 200, 300));
    CGPathAddRect(hole, NULL, CGRectMake(50, 100, 100, 100));
    frame_case("hole-no-fill-rule", text, hole, NULL, false);
    frame_case("hole-even-odd", text, hole,
               dump_pair(kCTFramePathFillRuleAttributeName, dump_integer(kCTFramePathFillEvenOdd)),
               false);
    frame_case(
        "hole-winding-number", text, hole,
        dump_pair(kCTFramePathFillRuleAttributeName, dump_integer(kCTFramePathFillWindingNumber)),
        false);
    frame_case("clipping-path", text, rect,
               dump_pair(kCTFrameClippingPathsAttributeName,
                         CFArrayCreate(kCFAllocatorDefault, &clip, 1, &kCFTypeArrayCallBacks)),
               false);
}

// The run delegate's callbacks count their calls; the reference constant is the counter.
struct delegate_calls {
    long ascent, descent, width, dealloc;
};

static CGFloat delegate_ascent(void *calls)
{
    ((struct delegate_calls *)calls)->ascent++;
    return 20;
}

static CGFloat delegate_descent(void *calls)
{
    ((struct delegate_calls *)calls)->descent++;
    return 5;
}

static CGFloat delegate_width(void *calls)
{
    ((struct delegate_calls *)calls)->width++;
    return 30;
}

static void delegate_dealloc(void *calls)
{
    ((struct delegate_calls *)calls)->dealloc++;
}

// An attachment: U+FFFC with a run delegate between letters of the test font. The font
// does not map U+FFFC, so its run also shows which font the character falls back to.
static void attachment_case(void)
{
    static struct delegate_calls calls;
    const CTRunDelegateCallbacks callbacks = {
        .version = kCTRunDelegateVersion1,
        .dealloc = delegate_dealloc,
        .getAscent = delegate_ascent,
        .getDescent = delegate_descent,
        .getWidth = delegate_width,
    };
    CTRunDelegateRef const delegate = CTRunDelegateCreate(&callbacks, &calls);
    CFMutableAttributedStringRef const text = dump_text("ab\ufffccd", font);

    must(delegate != NULL, "CTRunDelegateCreate");
    printf("delegate case=attachment refcon-same=%d\n", CTRunDelegateGetRefCon(delegate) == &calls);
    CFAttributedStringSetAttribute(text, CFRangeMake(2, 1), kCTRunDelegateAttributeName, delegate);
    dump_units("case=attachment", text);
    dump_line("attachment-line", "case=attachment", CTLineCreateWithAttributedString(text));
    frame_case("attachment", text, rect_path(0, 0, 200, 300), NULL, true);
    printf("delegate case=attachment ascent-calls=%ld descent-calls=%ld width-calls=%ld "
           "dealloc-calls=%ld\n",
           calls.ascent, calls.descent, calls.width, calls.dealloc);
    fflush(stdout);
}

// Vertical forms on a CJK run, as a line and in a frame whose lines progress from right
// to left, in a font without and with vertical metrics.
static void vertical_case(const char *name, CTFontRef cjk)
{
    CFMutableAttributedStringRef const text = dump_text("\u4e00\u4e8c\u4e00", cjk);
    char context[96];

    snprintf(context, sizeof(context), "case=%s", name);
    CFAttributedStringSetAttribute(text, dump_all(text), kCTVerticalFormsAttributeName,
                                   kCFBooleanTrue);
    dump_line("vertical-line", context, CTLineCreateWithAttributedString(text));
    frame_case(
        name, text, rect_path(0, 0, 200, 300),
        dump_pair(kCTFrameProgressionAttributeName, dump_integer(kCTFrameProgressionRightToLeft)),
        true);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    font = dump_flagged_font(0, NULL, NULL, DUMP_SIZE);
    dump_font_metrics("case=plain", font);
    rect_cases();
    style_cases();
    style_value_cases();
    suggest_case("paragraphs", PARAGRAPHS);
    suggest_case("once", "once");
    attribute_cases();
    attachment_case();
    vertical_case("vertical-no-vmtx", font);
    vertical_case("vertical-vmtx", dump_flagged_font(TESTFONT_VMTX, "Probe Vertical",
                                                     "ProbeVertical-Regular", DUMP_SIZE));
    return 0;
}
