// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Where CTTypesetter breaks a line, where tabs put the text after them, and how a line
// with both writing directions is ordered. All text is set in the test font at 12
// points, so a width step of 50 font units is 0.6 points.

#include "../../probe.h"
#include "../dump.h"
#include "../testfont.h"

#define STEP (50.0 * DUMP_SIZE / 1000.0)

// What examine() asks beyond the whole line.
enum { ASK_BREAKS = 1, ASK_WRAP = 2, ASK_CARETS = 4 };

// The width at which every case is wrapped into lines: five glyphs of 500 units.
#define WRAP_WIDTH 30.0

static CTFontRef font;

// dump_breaks asks for the line break and the cluster break at index 0 for every width
// from 0 to the first one past the full width, and for the width and trailing whitespace
// width of the line made from each answer. A line is written for the first width and
// then only for a width whose answers differ from the width before it. With an offset,
// the WithOffset functions are asked instead.
static void dump_breaks(const char *check, const char *context, CTTypesetterRef typesetter,
                        double full, const double *offset)
{
    char previous[256] = "";
    char current[256];

    printf("%s %s full-width=%.17g step=%.17g\n", check, context, full, STEP);
    for (long i = 0; (double)(i - 1) * STEP <= full; i++) {
        double const width = (double)i * STEP;
        CFIndex const by_line =
            offset != NULL ? CTTypesetterSuggestLineBreakWithOffset(typesetter, 0, width, *offset)
                           : CTTypesetterSuggestLineBreak(typesetter, 0, width);
        CFIndex const by_cluster =
            offset != NULL
                ? CTTypesetterSuggestClusterBreakWithOffset(typesetter, 0, width, *offset)
                : CTTypesetterSuggestClusterBreak(typesetter, 0, width);
        int used = snprintf(current, sizeof(current), "line-break=%ld cluster-break=%ld",
                            (long)by_line, (long)by_cluster);

        // A count of 0 would ask CTTypesetterCreateLine for the rest of the string.
        if (by_line > 0) {
            CFRange const range = CFRangeMake(0, by_line);
            CTLineRef const line =
                offset != NULL ? CTTypesetterCreateLineWithOffset(typesetter, range, *offset)
                               : CTTypesetterCreateLine(typesetter, range);

            if (line != NULL)
                snprintf(current + used, sizeof(current) - (size_t)used,
                         " line-width=%.17g line-trailing-whitespace=%.17g",
                         CTLineGetTypographicBounds(line, NULL, NULL, NULL),
                         CTLineGetTrailingWhitespaceWidth(line));
        }
        if (i == 0 || strcmp(current, previous) != 0)
            printf("%s %s width=%.17g %s\n", check, context, width, current);
        memcpy(previous, current, sizeof(previous));
    }
    fflush(stdout);
}

// dump_wrap breaks the whole string into lines of one width, the way a caller lays out
// a paragraph, and writes each line with its runs: the ranges show which line gets the
// spaces and the newline, the runs what a line that ends at a soft hyphen draws.
static void dump_wrap(const char *context, CTTypesetterRef typesetter, CFIndex length)
{
    char label[160];
    CFIndex start = 0;

    for (long number = 0; start < length; number++) {
        CFIndex const count = CTTypesetterSuggestLineBreak(typesetter, start, WRAP_WIDTH);

        snprintf(label, sizeof(label), "%s wrap-width=%.17g line=%ld start=%ld count=%ld", context,
                 WRAP_WIDTH, number, (long)start, (long)count);
        if (count <= 0) {
            printf("wrap %s result=none\n", label);
            fflush(stdout);
            return;
        }
        dump_line("wrap", label, CTTypesetterCreateLine(typesetter, CFRangeMake(start, count)));
        start += count;
    }
}

static void dump_carets(const char *context, CTLineRef line)
{
    dump_offsets(context, line);
    dump_hits(context, line);
}

// examine makes the typesetter of a case and writes the line for the range (0, 0), which
// asks for the whole string, and the line for the range (1, 0).
static void examine(const char *name, CFAttributedStringRef text, CFDictionaryRef options,
                    unsigned ask)
{
    const double offset = 10;
    char context[96];

    snprintf(context, sizeof(context), "case=%s", name);
    dump_units(context, text);
    CTTypesetterRef const typesetter =
        options != NULL ? CTTypesetterCreateWithAttributedStringAndOptions(text, options)
                        : CTTypesetterCreateWithAttributedString(text);

    if (typesetter == NULL) {
        printf("whole %s typesetter=null\n", context);
        fflush(stdout);
        return;
    }
    CTLineRef const whole = CTTypesetterCreateLine(typesetter, CFRangeMake(0, 0));

    dump_line("whole", context, whole);
    dump_line_metrics("rest", context, CTTypesetterCreateLine(typesetter, CFRangeMake(1, 0)));
    if (whole == NULL)
        return;
    if (ask & ASK_CARETS)
        dump_carets(context, whole);
    if (ask & ASK_BREAKS) {
        double const full = CTLineGetTypographicBounds(whole, NULL, NULL, NULL);

        dump_breaks("break", context, typesetter, full, NULL);
        dump_breaks("break-offset", context, typesetter, full, &offset);
    }
    if (ask & ASK_WRAP)
        dump_wrap(context, typesetter, CFAttributedStringGetLength(text));
}

static void break_cases(void)
{
    static const struct {
        const char *name;
        const char *utf8;
    } cases[] = {
        {"words", "aaa bbb ccc"},
        {"two-spaces", "aaa  bbb"},
        {"hyphen", "aaa-bbb"},
        {"no-break-space", "aaa\u00a0bbb"},
        {"soft-hyphen", "aaa\u00adbbb"},
        {"no-opportunity", "aaaaaaaaaaaa"},
        {"cjk", "\u4e00\u4e8c\u4e00\u4e8c"},
        {"hebrew-words", "\u05d0\u05d1\u05d2 \u05d1\u05d2\u05d0 \u05d2\u05d0\u05d1"},
        {"line-feed", "aaa\nbbb"},
        {"carriage-return-line-feed", "aaa\r\nbbb"},
        {"line-separator", "aaa\u2028bbb"},
        {"paragraph-separator", "aaa\u2029bbb"},
        {"tab", "a\tb"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        examine(cases[i].name, dump_text(cases[i].utf8, font), NULL, ASK_BREAKS | ASK_WRAP);
}

static void option_cases(void)
{
    examine("allow-unbounded-layout", dump_text("aaa bbb ccc", font),
            dump_pair(kCTTypesetterOptionAllowUnboundedLayout, kCFBooleanTrue),
            ASK_BREAKS | ASK_WRAP);
    examine("forced-embedding-level-1", dump_text("ab cd", font),
            dump_pair(kCTTypesetterOptionForcedEmbeddingLevel, dump_integer(1)), ASK_CARETS);
}

// A case with tab stops of one alignment at 100 and 200. Its text has three tabs, so the
// last one is past the last stop. With terminators, each stop carries them as its
// kCTTabColumnTerminatorsAttributeName option.
static void tab_stop_case(const char *name, const char *utf8, CTTextAlignment alignment,
                          const char *terminators)
{
    CFDictionaryRef options = NULL;
    const void *stops[2];
    CFMutableAttributedStringRef const text = dump_text(utf8, font);

    if (terminators != NULL) {
        CFStringRef const characters =
            CFStringCreateWithCString(kCFAllocatorDefault, terminators, kCFStringEncodingUTF8);

        options =
            dump_pair(kCTTabColumnTerminatorsAttributeName,
                      CFCharacterSetCreateWithCharactersInString(kCFAllocatorDefault, characters));
    }
    stops[0] = CTTextTabCreate(alignment, 100, options);
    stops[1] = CTTextTabCreate(alignment, 200, options);
    must(stops[0] != NULL && stops[1] != NULL, "CTTextTabCreate");
    CFArrayRef const array = CFArrayCreate(kCFAllocatorDefault, stops, 2, &kCFTypeArrayCallBacks);

    dump_style(text, kCTParagraphStyleSpecifierTabStops, sizeof(array), &array);
    examine(name, text, NULL, ASK_CARETS);
}

// The run positions of each whole line show where the text after a tab starts.
static void tab_cases(void)
{
    const CGFloat interval = 50;
    CFMutableAttributedStringRef text;

    examine("tabs-no-style", dump_text("a\tb\tc", font), NULL, ASK_CARETS);
    text = dump_text("a\tb\tc", font);
    dump_style(text, kCTParagraphStyleSpecifierDefaultTabInterval, sizeof(interval), &interval);
    examine("tabs-default-interval-50", text, NULL, ASK_CARETS);
    tab_stop_case("tabs-left", "a\tbb\tcc\tdd", kCTTextAlignmentLeft, NULL);
    tab_stop_case("tabs-right", "a\tbb\tcc\tdd", kCTTextAlignmentRight, NULL);
    tab_stop_case("tabs-center", "a\tbb\tcc\tdd", kCTTextAlignmentCenter, NULL);
    tab_stop_case("tabs-justified", "a\tbb\tcc\tdd", kCTTextAlignmentJustified, NULL);
    tab_stop_case("tabs-natural", "a\tbb\tcc\tdd", kCTTextAlignmentNatural, NULL);
    // CoreText has no decimal alignment constant; a decimal tab is a right-aligned stop
    // whose column terminators hold the decimal separator.
    tab_stop_case("tabs-decimal", "a\t10.01\t1.1\tb", kCTTextAlignmentRight, ".");
}

#define LATIN_HEBREW_LATIN "ab \u05d0\u05d1\u05d2 cd"

// A case with both directions: a base writing direction from a paragraph style (or none),
// and a kCTWritingDirectionAttributeName array on a range (or none). The runs of the
// whole line show the visual order, the offsets both carets at a direction boundary, and
// the wrapped lines the breaks inside the right-to-left part.
static void bidi_case(const char *name, const char *utf8, const CTWritingDirection *base,
                      CFRange directed, const int *levels, CFIndex level_count)
{
    CFMutableAttributedStringRef const text = dump_text(utf8, font);

    if (base != NULL)
        dump_style(text, kCTParagraphStyleSpecifierBaseWritingDirection, sizeof(*base), base);
    if (level_count > 0) {
        const void *numbers[2];

        for (CFIndex i = 0; i < level_count; i++)
            numbers[i] = dump_integer(levels[i]);
        CFAttributedStringSetAttribute(
            text, directed, kCTWritingDirectionAttributeName,
            CFArrayCreate(kCFAllocatorDefault, numbers, level_count, &kCFTypeArrayCallBacks));
    }
    examine(name, text, NULL, ASK_CARETS | ASK_WRAP);
}

static void bidi_cases(void)
{
    const CTWritingDirection natural = kCTWritingDirectionNatural;
    const CTWritingDirection left = kCTWritingDirectionLeftToRight;
    const CTWritingDirection right = kCTWritingDirectionRightToLeft;
    const int right_embedding[] = {(int)kCTWritingDirectionRightToLeft |
                                   (int)kCTWritingDirectionEmbedding};
    const int right_override[] = {(int)kCTWritingDirectionRightToLeft |
                                  (int)kCTWritingDirectionOverride};
    const int left_embedding[] = {(int)kCTWritingDirectionLeftToRight |
                                  (int)kCTWritingDirectionEmbedding};
    const int left_override[] = {(int)kCTWritingDirectionLeftToRight |
                                 (int)kCTWritingDirectionOverride};
    const int nested[] = {(int)kCTWritingDirectionRightToLeft | (int)kCTWritingDirectionEmbedding,
                          (int)kCTWritingDirectionLeftToRight | (int)kCTWritingDirectionOverride};
    CFRange const none = CFRangeMake(0, 0);
    CFRange const whole = CFRangeMake(0, 9);
    CFRange const latin = CFRangeMake(0, 2);
    CFRange const hebrew = CFRangeMake(3, 3);

    bidi_case("bidi-no-style", LATIN_HEBREW_LATIN, NULL, none, NULL, 0);
    bidi_case("bidi-base-natural", LATIN_HEBREW_LATIN, &natural, none, NULL, 0);
    bidi_case("bidi-base-left-to-right", LATIN_HEBREW_LATIN, &left, none, NULL, 0);
    bidi_case("bidi-base-right-to-left", LATIN_HEBREW_LATIN, &right, none, NULL, 0);
    bidi_case("bidi-hebrew-first-natural", "\u05d0\u05d1\u05d2 ab", &natural, none, NULL, 0);
    bidi_case("bidi-hebrew-first-left-to-right", "\u05d0\u05d1\u05d2 ab", &left, none, NULL, 0);
    bidi_case("bidi-embedding-right-to-left-whole", LATIN_HEBREW_LATIN, NULL, whole,
              right_embedding, 1);
    bidi_case("bidi-override-right-to-left-latin", LATIN_HEBREW_LATIN, NULL, latin, right_override,
              1);
    bidi_case("bidi-embedding-left-to-right-hebrew", LATIN_HEBREW_LATIN, NULL, hebrew,
              left_embedding, 1);
    bidi_case("bidi-override-left-to-right-hebrew", LATIN_HEBREW_LATIN, NULL, hebrew, left_override,
              1);
    bidi_case("bidi-nested-hebrew", LATIN_HEBREW_LATIN, NULL, hebrew, nested, 2);
    bidi_case("bidi-long-no-style",
              "ab \u05d0\u05d1\u05d2 \u05d1\u05d2\u05d0 \u05d2\u05d0\u05d1 cd", NULL, none, NULL,
              0);
    bidi_case("bidi-long-base-right-to-left",
              "ab \u05d0\u05d1\u05d2 \u05d1\u05d2\u05d0 \u05d2\u05d0\u05d1 cd", &right, none, NULL,
              0);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    font = dump_flagged_font(0, NULL, NULL, DUMP_SIZE);
    dump_font_metrics("case=plain", font);
    break_cases();
    option_cases();
    tab_cases();
    bidi_cases();
    return 0;
}
