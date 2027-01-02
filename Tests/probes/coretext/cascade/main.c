// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Font fallback. For a handful of base fonts: the default cascade list for a list of
// languages, which font CTFontCreateForString gives for a string the base font may not
// cover, and which fonts the runs of a CTLine of that string carry, which is what a
// program sees. Two of the base fonts carry an explicit kCTFontCascadeListAttribute.
//
// Only the names of the fonts chosen are written. The test font is made from data and is
// not registered, so the probe changes nothing on the Mac.

#include "../../probe.h"
#include "../describe.h"
#include "../testfont.h"

struct base {
    const char *label;
    CTFontRef font;
};

enum { BASES = 7 };

static struct base bases[BASES];

struct sample {
    const char *label;
    UniChar units[4];
    CFIndex count;
};

// The test font maps a, e, U+0301, space, U+05D0 and U+4E00 of these, and nothing else.
static const struct sample samples[] = {
    {"latin-a", {0x0061}, 1},
    {"latin-e-acute", {0x00E9}, 1},
    {"latin-e-combining-acute", {0x0065, 0x0301}, 2},
    {"greek-alpha", {0x03B1}, 1},
    {"cyrillic-de", {0x0434}, 1},
    {"hebrew-alef", {0x05D0}, 1},
    {"arabic-beh", {0x0628}, 1},
    {"devanagari-ka", {0x0915}, 1},
    {"thai-ko-kai", {0x0E01}, 1},
    {"hangul-ga", {0xAC00}, 1},
    {"hiragana-a", {0x3042}, 1},
    {"han-4e2d", {0x4E2D}, 1},
    {"han-4e00", {0x4E00}, 1},
    {"han-plane-2-20000", {0xD840, 0xDC00}, 2},
    {"emoji-1f600", {0xD83D, 0xDE00}, 2},
    {"heart-2764", {0x2764}, 1},
    {"heart-emoji-selector", {0x2764, 0xFE0F}, 2},
    {"heart-text-selector", {0x2764, 0xFE0E}, 2},
    {"flag-pair-jp", {0xD83C, 0xDDEF, 0xD83C, 0xDDF5}, 4},
    {"math-infinity", {0x221E}, 1},
    {"arrow-right", {0x2192}, 1},
    {"box-drawing-2500", {0x2500}, 1},
    {"braille-2800", {0x2800}, 1},
    {"private-use-e000", {0xE000}, 1},
    {"private-use-10fffd", {0xDBFF, 0xDFFD}, 2},
    {"unassigned-0378", {0x0378}, 1},
    {"noncharacter-ffff", {0xFFFF}, 1},
    {"replacement-fffd", {0xFFFD}, 1},
    {"space", {0x0020}, 1},
    {"zero-width-joiner", {0x200D}, 1},
    {"latin-then-han", {0x0061, 0x4E2D}, 2},
};

static CFStringRef string_of(const struct sample *sample)
{
    return CFStringCreateWithCharacters(NULL, sample->units, sample->count);
}

static const struct sample *sample_named(const char *label)
{
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        if (strcmp(samples[i].label, label) == 0)
            return &samples[i];
    }
    must(0, "sample label");
    return NULL;
}

static CFStringRef text(const char *word)
{
    return word == NULL ? NULL : CFStringCreateWithCString(NULL, word, kCFStringEncodingUTF8);
}

static CTFontRef cascading(CTFontDescriptorRef descriptor, CTFontDescriptorRef next)
{
    return CTFontCreateWithFontDescriptor(
        CTFontDescriptorCreateCopyWithAttributes(
            descriptor, dictionary_of((const void *[]){kCTFontCascadeListAttribute},
                                      (const void *[]){array_of((const void *[]){next}, 1)}, 1)),
        12, NULL);
}

// make_bases creates the base fonts. A base the Mac does not give stays NULL and its
// lines say so.
static void make_bases(void)
{
    CTFontDescriptorRef const ours = testfont_descriptor(NULL);
    CTFontDescriptorRef const helvetica =
        CTFontDescriptorCreateWithNameAndSize(CFSTR("Helvetica"), 12);

    bases[0] = (struct base){"helvetica", CTFontCreateWithName(CFSTR("Helvetica"), 12, NULL)};
    bases[1] = (struct base){"times", CTFontCreateWithName(CFSTR("Times-Roman"), 12, NULL)};
    bases[2] = (struct base){"menlo", CTFontCreateWithName(CFSTR("Menlo-Regular"), 12, NULL)};
    bases[3] =
        (struct base){"ui-system", CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 12, NULL)};
    bases[4] = (struct base){"testfont", testfont_font(NULL, 12)};
    bases[5] = (struct base){"helvetica-cascade-testfont",
                             ours == NULL ? NULL : cascading(helvetica, ours)};
    bases[6] = (struct base){"testfont-cascade-helvetica",
                             ours == NULL ? NULL : cascading(ours, helvetica)};
    for (size_t i = 0; i < BASES; i++) {
        line_begin("base");
        put_word("base", bases[i].label);
        put_font(bases[i].font);
        line_end();
    }
}

static void cascade_lists(void)
{
    static const struct {
        const char *label;
        const char *languages[2];
        CFIndex count;
    } lists[] = {
        {"null", {NULL}, -1},        {"en", {"en"}, 1},
        {"ja", {"ja"}, 1},           {"zh-Hans", {"zh-Hans"}, 1},
        {"zh-Hant", {"zh-Hant"}, 1}, {"ko", {"ko"}, 1},
        {"ar", {"ar"}, 1},           {"ja,zh-Hans", {"ja", "zh-Hans"}, 2},
    };

    for (size_t b = 0; b < BASES; b++) {
        if (bases[b].font == NULL)
            continue;
        for (size_t l = 0; l < sizeof(lists) / sizeof(lists[0]); l++) {
            CFArrayRef const languages =
                lists[l].count < 0 ? NULL
                                   : array_of((const void *[]){text(lists[l].languages[0]),
                                                               text(lists[l].languages[1])},
                                              lists[l].count);

            line_begin("cascade-list");
            put_word("base", bases[b].label);
            put_word("languages", lists[l].label);
            put_names(CTFontCopyDefaultCascadeListForLanguages(bases[b].font, languages), 1000);
            line_end();
        }
    }
}

// put_choice writes the font a call chose for part of a string and whether it is the
// base font itself.
static void put_choice(CTFontRef base, CTFontRef chosen)
{
    if (chosen == NULL) {
        put_word("font", "null");
        return;
    }
    put_string("ps", CTFontCopyPostScriptName(chosen));
    put_string("family", CTFontCopyFamilyName(chosen));
    put_word("same-object", chosen == base ? "yes" : "no");
    put_word("equal", CFEqual(chosen, base) ? "yes" : "no");
}

static void for_string(const struct base *base, const struct sample *sample, CFRange range)
{
    line_begin("for-string");
    put_word("base", base->label);
    put_word("string", sample->label);
    printf(" range=%ld+%ld", (long)range.location, (long)range.length);
    put_choice(base->font, CTFontCreateForString(base->font, string_of(sample), range));
    line_end();
}

static void for_string_with_language(const struct base *base, const struct sample *sample,
                                     const char *language)
{
    line_begin("for-string-language");
    put_word("base", base->label);
    put_word("string", sample->label);
    put_word("language", language == NULL ? "null" : language);
    put_choice(base->font,
               CTFontCreateForStringWithLanguage(base->font, string_of(sample),
                                                 CFRangeMake(0, sample->count), text(language)));
    line_end();
}

// line_runs lays the string out in the base font and writes each run's range in the
// string, its font and how many glyphs it holds. language is a kCTLanguageAttributeName
// value, or NULL for none.
static void line_runs(const char *check, const struct base *base, const struct sample *sample,
                      const char *language)
{
    CFDictionaryRef const attributes =
        dictionary_of((const void *[]){kCTFontAttributeName, kCTLanguageAttributeName},
                      (const void *[]){base->font, text(language)}, language == NULL ? 1 : 2);
    CFArrayRef const runs = CTLineGetGlyphRuns(CTLineCreateWithAttributedString(
        CFAttributedStringCreate(NULL, string_of(sample), attributes)));

    line_begin(check);
    put_word("base", base->label);
    put_word("string", sample->label);
    put_word("language", language == NULL ? "none" : language);
    put_long("runs", (long)CFArrayGetCount(runs));
    for (CFIndex i = 0; i < CFArrayGetCount(runs); i++) {
        CTRunRef const run = CFArrayGetValueAtIndex(runs, i);
        CFRange const range = CTRunGetStringRange(run);
        CTFontRef const font = CFDictionaryGetValue(CTRunGetAttributes(run), kCTFontAttributeName);

        printf(" run%ld=%ld+%ld,glyphs:%ld,font:", (long)i, (long)range.location,
               (long)range.length, (long)CTRunGetGlyphCount(run));
        put_text(font == NULL ? NULL : CTFontCopyPostScriptName(font));
    }
    line_end();
}

static void strings(void)
{
    const struct sample *const mixed = sample_named("latin-then-han");

    for (size_t b = 0; b < BASES; b++) {
        if (bases[b].font == NULL)
            continue;
        for (size_t s = 0; s < sizeof(samples) / sizeof(samples[0]); s++)
            for_string(&bases[b], &samples[s], CFRangeMake(0, samples[s].count));
        for_string(&bases[b], mixed, CFRangeMake(0, 1));
        for_string(&bases[b], mixed, CFRangeMake(1, 1));
        for_string(&bases[b], mixed, CFRangeMake(0, 0));
        for_string(&bases[b], mixed, CFRangeMake(1, 0));
        for (size_t s = 0; s < sizeof(samples) / sizeof(samples[0]); s++)
            line_runs("line-runs", &bases[b], &samples[s], NULL);
    }
}

// languages asks whether a language changes the font chosen for a Han character that
// Japanese and Chinese fonts draw differently.
static void languages(void)
{
    static const char *const tags[] = {NULL, "ja", "zh-Hans", "zh-Hant", "ko"};
    const struct sample direct = {"han-76f4", {0x76F4}, 1};

    for (size_t b = 0; b < BASES; b++) {
        if (bases[b].font == NULL)
            continue;
        for (size_t t = 0; t < sizeof(tags) / sizeof(tags[0]); t++) {
            for_string_with_language(&bases[b], &direct, tags[t]);
            line_runs("line-language", &bases[b], &direct, tags[t]);
        }
    }
}

// last_resort names the font CoreText gives when no font has the character.
static void last_resort(void)
{
    static const char *const uncovered[] = {"unassigned-0378", "noncharacter-ffff",
                                            "private-use-10fffd"};

    if (bases[0].font == NULL)
        return;
    for (size_t i = 0; i < sizeof(uncovered) / sizeof(uncovered[0]); i++) {
        const struct sample *const sample = sample_named(uncovered[i]);
        CTFontRef const font =
            CTFontCreateForString(bases[0].font, string_of(sample), CFRangeMake(0, sample->count));

        line_begin("last-resort");
        put_word("base", bases[0].label);
        put_word("string", sample->label);
        put_font(font);
        if (font != NULL)
            put_keyed("url", CTFontDescriptorCopyAttribute(CTFontCopyFontDescriptor(font),
                                                           kCTFontURLAttribute));
        line_end();
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    make_bases();
    cascade_lists();
    strings();
    languages();
    last_resort();
    return 0;
}
