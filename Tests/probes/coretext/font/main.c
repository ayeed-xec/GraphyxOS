// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What CTFont reports for a font whose every table is known (../testfont.h): the
// scaled metrics, names, traits, character and glyph lookups, per-glyph advances and
// rectangles, table list, coverage, features, derived copies, and what the font
// manager makes of data that is not a font. Numbers are printed with %.17g, so the
// arithmetic CoreText does on the font's integers is visible exactly. A rectangle is
// printed as x,y,width,height and a transform as a,b,c,d,tx,ty.

#include "../../probe.h"

#include "../testfont.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static const double sizes[] = {12.0, 13.0, 17.5, 1000.0};
static const unsigned ems[] = {1000, 2048};

// Every glyph of the test font, then one glyph id past the end.
enum { GLYPHS = TESTFONT_GLYPH_COUNT + 1 };

static const char *text_of(CFStringRef string, char *buffer, size_t size)
{
    if (string == NULL)
        return "(null)";
    if (!CFStringGetCString(string, buffer, (CFIndex)size, kCFStringEncodingUTF8))
        return "(unconvertible)";
    return buffer;
}

static void release(CFTypeRef object)
{
    if (object != NULL)
        CFRelease(object);
}

struct text {
    char bytes[160];
};

static struct text rect_text(CGRect rect)
{
    struct text t;

    snprintf(t.bytes, sizeof(t.bytes), "%.17g,%.17g,%.17g,%.17g", (double)rect.origin.x,
             (double)rect.origin.y, (double)rect.size.width, (double)rect.size.height);
    return t;
}

static struct text matrix_text(CGAffineTransform m)
{
    struct text t;

    snprintf(t.bytes, sizeof(t.bytes), "%.17g,%.17g,%.17g,%.17g,%.17g,%.17g", (double)m.a,
             (double)m.b, (double)m.c, (double)m.d, (double)m.tx, (double)m.ty);
    return t;
}

// The number a dictionary holds under a key, or "absent" or "not-a-number".
static struct text number_text(CFDictionaryRef dictionary, CFStringRef key)
{
    struct text t;
    double value = 0.0;
    CFTypeRef number = dictionary != NULL ? CFDictionaryGetValue(dictionary, key) : NULL;

    if (number == NULL)
        snprintf(t.bytes, sizeof(t.bytes), "absent");
    else if (CFGetTypeID(number) != CFNumberGetTypeID() ||
             !CFNumberGetValue((CFNumberRef)number, kCFNumberDoubleType, &value))
        snprintf(t.bytes, sizeof(t.bytes), "not-a-number");
    else
        snprintf(t.bytes, sizeof(t.bytes), "%.17g", value);
    return t;
}

static struct testfont_options options_for(unsigned em, unsigned flags)
{
    struct testfont_options options;

    memset(&options, 0, sizeof(options));
    options.units_per_em = em;
    options.flags = flags;
    return options;
}

// font: printed only when macOS refuses the test font, naming the variant; the checks
// that need that font are then missing from the output.
static CTFontRef open_font(const struct testfont_options *options, double size)
{
    CTFontRef font = testfont_font(options, (CGFloat)size);

    if (font == NULL)
        probe_note("font", "status=refused upm=%u flags=0x%x weight-class=%u width-class=%u",
                   options->units_per_em, options->flags, options->weight_class,
                   options->width_class);
    return font;
}

// descriptor-from-data: what CTFontManagerCreateFontDescriptorFromData returns for one
// piece of data, and whether a font can be made from the descriptor.
static void report_data(const char *name, CFDataRef data)
{
    char buffer[256];
    CTFontDescriptorRef descriptor = CTFontManagerCreateFontDescriptorFromData(data);

    if (descriptor == NULL) {
        probe_note("descriptor-from-data", "case=%s result=null", name);
        return;
    }
    CFStringRef postscript = CTFontDescriptorCopyAttribute(descriptor, kCTFontNameAttribute);
    CTFontRef font = CTFontCreateWithFontDescriptor(descriptor, 12.0, NULL);
    probe_note("descriptor-from-data", "case=%s result=descriptor name=%s font=%s glyph-count=%ld",
               name, text_of(postscript, buffer, sizeof(buffer)), font != NULL ? "created" : "null",
               font != NULL ? (long)CTFontGetGlyphCount(font) : -1L);
    release(font);
    release(postscript);
    release(descriptor);
}

// A null or empty CFData may stop the process, so those two are asked in a child and
// the signal is the answer.
static void report_data_in_child(const char *name, CFDataRef data)
{
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        report_data(name, data);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note("descriptor-from-data", "case=%s signal=%d", name, signal_of(status));
}

static void report_changed_data(const char *name, const unsigned char *bytes, size_t length,
                                size_t change_at)
{
    unsigned char *const copy = malloc(length);

    must(copy != NULL, "malloc");
    memcpy(copy, bytes, length);
    if (change_at < length)
        copy[change_at] ^= 0xff;
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, copy, (CFIndex)length);
    must(data != NULL, "CFDataCreate");
    report_data(name, data);
    release(data);
    free(copy);
}

// These run before the parent touches CoreText, so the children start from a process
// that has not yet connected to any font service.
static void report_refused_data(void)
{
    unsigned char garbage[64];
    size_t length = 0;
    unsigned char *const font = testfont_build(NULL, &length);
    CFDataRef none = NULL;

    memset(garbage, 0xa5, sizeof(garbage));
    CFDataRef empty = CFDataCreate(kCFAllocatorDefault, garbage, 0);
    must(font != NULL && empty != NULL, "test font bytes");
    report_data_in_child("null", none);
    report_data_in_child("empty", empty);
    release(empty);
    report_changed_data("garbage-64", garbage, sizeof(garbage), sizeof(garbage));
    report_changed_data("valid", font, length, length);
    report_changed_data("first-half", font, length / 2, length);
    report_changed_data("header-only", font, 12, length);
    // Byte 16 starts the checksum of the first table in the directory.
    report_changed_data("wrong-table-checksum", font, length, 16);
    report_changed_data("wrong-sfnt-version", font, length, 0);
    free(font);
}

// metrics, bounding-box, matrix: the font-wide numbers at one size.
static void report_metrics(const char *name, CTFontRef font, unsigned em, double size)
{
    probe_note("metrics",
               "case=%s upm=%u size=%.17g get-size=%.17g ascent=%.17g descent=%.17g leading=%.17g "
               "units-per-em=%u glyph-count=%ld underline-position=%.17g "
               "underline-thickness=%.17g cap-height=%.17g x-height=%.17g slant-angle=%.17g",
               name, em, size, (double)CTFontGetSize(font), (double)CTFontGetAscent(font),
               (double)CTFontGetDescent(font), (double)CTFontGetLeading(font),
               CTFontGetUnitsPerEm(font), (long)CTFontGetGlyphCount(font),
               (double)CTFontGetUnderlinePosition(font), (double)CTFontGetUnderlineThickness(font),
               (double)CTFontGetCapHeight(font), (double)CTFontGetXHeight(font),
               (double)CTFontGetSlantAngle(font));
    probe_note("bounding-box", "case=%s upm=%u size=%.17g box=%s", name, em, size,
               rect_text(CTFontGetBoundingBox(font)).bytes);
    probe_note("matrix", "case=%s upm=%u size=%.17g matrix=%s", name, em, size,
               matrix_text(CTFontGetMatrix(font)).bytes);
}

// advance, bounding-rect, optical-bounds, vertical-translation: one line per glyph;
// the -total lines give what each call returned for all the glyphs together.
static void report_glyph_metrics(CTFontRef font, unsigned em, double size, int vmtx)
{
    static const CTFontOrientation orientations[3] = {
        kCTFontOrientationDefault,
        kCTFontOrientationHorizontal,
        kCTFontOrientationVertical,
    };
    CGGlyph glyphs[GLYPHS];
    CGSize advances[3][GLYPHS], translations[GLYPHS];
    CGRect rects[3][GLYPHS], optical[GLYPHS];
    double advance_total[3];
    CGRect rect_total[3];

    for (unsigned g = 0; g < GLYPHS; g++)
        glyphs[g] = (CGGlyph)g;
    memset(advances, 0, sizeof(advances));
    memset(translations, 0, sizeof(translations));
    memset(rects, 0, sizeof(rects));
    memset(optical, 0, sizeof(optical));
    for (unsigned o = 0; o < 3; o++) {
        advance_total[o] =
            CTFontGetAdvancesForGlyphs(font, orientations[o], glyphs, advances[o], GLYPHS);
        rect_total[o] =
            CTFontGetBoundingRectsForGlyphs(font, orientations[o], glyphs, rects[o], GLYPHS);
    }
    const CGRect optical_total = CTFontGetOpticalBoundsForGlyphs(font, glyphs, optical, GLYPHS, 0);
    CTFontGetVerticalTranslationsForGlyphs(font, glyphs, translations, GLYPHS);

    for (unsigned g = 0; g < GLYPHS; g++) {
        probe_note("advance",
                   "upm=%u size=%.17g vmtx=%d glyph=%u default=%.17g,%.17g horizontal=%.17g,%.17g "
                   "vertical=%.17g,%.17g",
                   em, size, vmtx, g, (double)advances[0][g].width, (double)advances[0][g].height,
                   (double)advances[1][g].width, (double)advances[1][g].height,
                   (double)advances[2][g].width, (double)advances[2][g].height);
        probe_note("bounding-rect",
                   "upm=%u size=%.17g vmtx=%d glyph=%u default=%s horizontal=%s "
                   "vertical=%s",
                   em, size, vmtx, g, rect_text(rects[0][g]).bytes, rect_text(rects[1][g]).bytes,
                   rect_text(rects[2][g]).bytes);
        probe_note("optical-bounds", "upm=%u size=%.17g vmtx=%d glyph=%u box=%s", em, size, vmtx, g,
                   rect_text(optical[g]).bytes);
        probe_note("vertical-translation", "upm=%u size=%.17g vmtx=%d glyph=%u value=%.17g,%.17g",
                   em, size, vmtx, g, (double)translations[g].width,
                   (double)translations[g].height);
    }
    probe_note("advance-total",
               "upm=%u size=%.17g vmtx=%d default=%.17g horizontal=%.17g "
               "vertical=%.17g",
               em, size, vmtx, advance_total[0], advance_total[1], advance_total[2]);
    probe_note("bounding-rect-total",
               "upm=%u size=%.17g vmtx=%d default=%s horizontal=%s "
               "vertical=%s",
               em, size, vmtx, rect_text(rect_total[0]).bytes, rect_text(rect_total[1]).bytes,
               rect_text(rect_total[2]).bytes);
    probe_note("optical-bounds-total", "upm=%u size=%.17g vmtx=%d box=%s", em, size, vmtx,
               rect_text(optical_total).bytes);
}

// Every size and em: the font-wide numbers and the per-glyph ones; the per-glyph ones
// again with vertical metrics in the font, at the smallest and the largest size.
static void report_sizes(void)
{
    for (size_t e = 0; e < COUNT(ems); e++) {
        for (size_t s = 0; s < COUNT(sizes); s++) {
            for (int vmtx = 0; vmtx < 2; vmtx++) {
                if (vmtx && s != 0 && s != COUNT(sizes) - 1)
                    continue;
                const struct testfont_options options =
                    options_for(ems[e], vmtx ? TESTFONT_VMTX : 0);
                CTFontRef font = open_font(&options, sizes[s]);
                if (font == NULL)
                    continue;
                if (!vmtx)
                    report_metrics("plain", font, ems[e], sizes[s]);
                report_glyph_metrics(font, ems[e], sizes[s], vmtx);
                release(font);
            }
        }
    }
    const struct testfont_options italic = options_for(1000, TESTFONT_ITALIC);
    CTFontRef font = open_font(&italic, 12.0);
    if (font != NULL)
        report_metrics("italic", font, 1000, 12.0);
    release(font);
}

// name, name-key: the four name functions and CTFontCopyName for each name key.
static void report_names_of(const char *name, const struct testfont_options *options)
{
    static const char *const keys[] = {
        "kCTFontCopyrightNameKey",    "kCTFontFamilyNameKey",      "kCTFontSubFamilyNameKey",
        "kCTFontStyleNameKey",        "kCTFontUniqueNameKey",      "kCTFontFullNameKey",
        "kCTFontVersionNameKey",      "kCTFontPostScriptNameKey",  "kCTFontTrademarkNameKey",
        "kCTFontManufacturerNameKey", "kCTFontDesignerNameKey",    "kCTFontDescriptionNameKey",
        "kCTFontVendorURLNameKey",    "kCTFontDesignerURLNameKey", "kCTFontLicenseNameKey",
        "kCTFontLicenseURLNameKey",   "kCTFontSampleTextNameKey",  "kCTFontPostScriptCIDNameKey",
    };
    const CFStringRef values[] = {
        kCTFontCopyrightNameKey,    kCTFontFamilyNameKey,      kCTFontSubFamilyNameKey,
        kCTFontStyleNameKey,        kCTFontUniqueNameKey,      kCTFontFullNameKey,
        kCTFontVersionNameKey,      kCTFontPostScriptNameKey,  kCTFontTrademarkNameKey,
        kCTFontManufacturerNameKey, kCTFontDesignerNameKey,    kCTFontDescriptionNameKey,
        kCTFontVendorURLNameKey,    kCTFontDesignerURLNameKey, kCTFontLicenseNameKey,
        kCTFontLicenseURLNameKey,   kCTFontSampleTextNameKey,  kCTFontPostScriptCIDNameKey,
    };
    char buffer[512];
    CTFontRef font = open_font(options, 12.0);

    if (font == NULL)
        return;
    CFStringRef postscript = CTFontCopyPostScriptName(font);
    CFStringRef family = CTFontCopyFamilyName(font);
    CFStringRef full = CTFontCopyFullName(font);
    CFStringRef display = CTFontCopyDisplayName(font);
    probe_note("name", "case=%s function=CTFontCopyPostScriptName value=%s", name,
               text_of(postscript, buffer, sizeof(buffer)));
    probe_note("name", "case=%s function=CTFontCopyFamilyName value=%s", name,
               text_of(family, buffer, sizeof(buffer)));
    probe_note("name", "case=%s function=CTFontCopyFullName value=%s", name,
               text_of(full, buffer, sizeof(buffer)));
    probe_note("name", "case=%s function=CTFontCopyDisplayName value=%s", name,
               text_of(display, buffer, sizeof(buffer)));
    release(display);
    release(full);
    release(family);
    release(postscript);
    for (size_t i = 0; i < COUNT(keys); i++) {
        CFStringRef value = CTFontCopyName(font, values[i]);
        probe_note("name-key", "case=%s key=%s value=%s", name, keys[i],
                   text_of(value, buffer, sizeof(buffer)));
        release(value);
    }
    release(font);
}

static void report_names(void)
{
    struct testfont_options options = options_for(1000, 0);

    report_names_of("default", &options);
    options.family = "Other Family";
    options.style = "Black";
    options.postscript_name = "OtherFamily-Black";
    report_names_of("other", &options);
}

// traits: the symbolic traits and the numbers of the traits dictionary for one
// combination of OS/2 classes and flags.
static void report_traits_of(unsigned weight_class, unsigned width_class, unsigned flags)
{
    struct testfont_options options = options_for(1000, flags);

    options.weight_class = weight_class;
    options.width_class = width_class;
    CTFontRef font = open_font(&options, 12.0);
    if (font == NULL)
        return;
    CFDictionaryRef traits = CTFontCopyTraits(font);
    probe_note("traits",
               "weight-class=%u width-class=%u italic=%d monospace=%d symbolic=0x%08x "
               "dictionary-symbolic=%s weight=%s width=%s slant=%s slant-angle=%.17g",
               weight_class, width_class, (flags & TESTFONT_ITALIC) != 0,
               (flags & TESTFONT_MONOSPACE) != 0, (unsigned)CTFontGetSymbolicTraits(font),
               number_text(traits, kCTFontSymbolicTrait).bytes,
               number_text(traits, kCTFontWeightTrait).bytes,
               number_text(traits, kCTFontWidthTrait).bytes,
               number_text(traits, kCTFontSlantTrait).bytes, (double)CTFontGetSlantAngle(font));
    release(traits);
    release(font);
}

static void report_traits(void)
{
    static const unsigned odd_weights[] = {1, 250, 950, 1000};

    for (unsigned weight = 100; weight <= 900; weight += 100)
        report_traits_of(weight, 5, 0);
    for (size_t i = 0; i < COUNT(odd_weights); i++)
        report_traits_of(odd_weights[i], 5, 0);
    for (unsigned width = 1; width <= 9; width++)
        report_traits_of(400, width, 0);
    report_traits_of(400, 5, TESTFONT_MONOSPACE);
    report_traits_of(400, 5, TESTFONT_ITALIC);
    report_traits_of(700, 5, TESTFONT_ITALIC);
}

// glyphs-for-characters: the boolean result and the glyphs written. The glyph buffer
// starts as 0xAAAA (43690), so an entry the call left alone shows.
static void report_glyphs_for(CTFontRef font, const char *name, const UniChar *characters,
                              size_t count)
{
    enum { MOST = 2 * TESTFONT_GLYPH_COUNT };
    CGGlyph glyphs[MOST];
    char list[MOST * 6 + 1];
    size_t used = 0;

    must(count <= MOST, "character count");
    for (size_t i = 0; i < count; i++)
        glyphs[i] = 0xAAAA;
    const bool result = CTFontGetGlyphsForCharacters(font, characters, glyphs, (CFIndex)count);
    list[0] = '\0';
    for (size_t i = 0; i < count; i++)
        used += (size_t)snprintf(list + used, sizeof(list) - used, "%s%u", i ? "," : "",
                                 (unsigned)glyphs[i]);
    probe_note("glyphs-for-characters", "case=%s count=%zu result=%d glyphs=%s", name, count,
               (int)result, list);
}

static void report_characters(CTFontRef font)
{
    static const UniChar unmapped[] = {0x0042};
    static const UniChar mixed[] = {0x0041, 0x0042, 0x0056};
    static const UniChar pair[] = {0xD83D, 0xDE00};
    static const UniChar lone[] = {0xD83D};
    static const UniChar controls[] = {0x0000, 0x0009, 0x000A, 0x000D, 0x200B, 0xFEFF, 0xFFFF};
    UniChar repertoire[2 * TESTFONT_GLYPH_COUNT];
    size_t count = 0;

    for (unsigned g = 0; g < TESTFONT_GLYPH_COUNT; g++) {
        const unsigned codes[2] = {testfont_glyphs[g].code, testfont_glyphs[g].alternate};
        for (unsigned k = 0; k < 2; k++) {
            char name[16];
            if (codes[k] == 0)
                continue;
            repertoire[count] = (UniChar)codes[k];
            snprintf(name, sizeof(name), "U+%04X", codes[k]);
            report_glyphs_for(font, name, &repertoire[count], 1);
            count++;
        }
    }
    report_glyphs_for(font, "repertoire", repertoire, count);
    report_glyphs_for(font, "unmapped-bmp", unmapped, COUNT(unmapped));
    report_glyphs_for(font, "mapped-unmapped-mapped", mixed, COUNT(mixed));
    report_glyphs_for(font, "unmapped-surrogate-pair", pair, COUNT(pair));
    report_glyphs_for(font, "lone-surrogate", lone, COUNT(lone));
    report_glyphs_for(font, "controls", controls, COUNT(controls));
}

// glyph-with-name, name-for-glyph: the font's post table is format 3 and stores no
// names, so these show what CoreText does without them.
static void report_glyph_names(CTFontRef font)
{
    static const char *const names[] = {"A", "space", ".notdef", "o", "f_i", "uni4E00", "nothing"};
    static const CGGlyph glyphs[] = {TESTFONT_GLYPH_NOTDEF, TESTFONT_GLYPH_A, TESTFONT_GLYPH_F_I,
                                     TESTFONT_GLYPH_COUNT};
    char buffer[256];

    for (size_t i = 0; i < COUNT(names); i++) {
        CFStringRef name =
            CFStringCreateWithCString(kCFAllocatorDefault, names[i], kCFStringEncodingUTF8);
        must(name != NULL, "CFStringCreateWithCString");
        probe_note("glyph-with-name", "name=%s glyph=%u", names[i],
                   (unsigned)CTFontGetGlyphWithName(font, name));
        release(name);
    }
    for (size_t i = 0; i < COUNT(glyphs); i++) {
        CFStringRef name = CTFontCopyNameForGlyph(font, glyphs[i]);
        probe_note("name-for-glyph", "glyph=%u name=%s", (unsigned)glyphs[i],
                   text_of(name, buffer, sizeof(buffer)));
        release(name);
    }
}

// ligature-carets: the count asked with no buffer, then the count and positions
// written into a buffer of eight.
static void report_carets(CTFontRef font, int gsub)
{
    static const CGGlyph glyphs[] = {TESTFONT_GLYPH_F_I, TESTFONT_GLYPH_A};

    for (size_t i = 0; i < COUNT(glyphs); i++) {
        CGFloat positions[8] = {0};
        CGFloat *const nowhere = NULL;
        char list[8 * 26 + 1];
        size_t used = 0;
        const CFIndex wanted = CTFontGetLigatureCaretPositions(font, glyphs[i], nowhere, 0);
        const CFIndex count = CTFontGetLigatureCaretPositions(font, glyphs[i], positions, 8);

        list[0] = '\0';
        for (CFIndex k = 0; k < count && k < 8; k++)
            used += (size_t)snprintf(list + used, sizeof(list) - used, "%s%.17g", k ? "," : "",
                                     (double)positions[k]);
        probe_note("ligature-carets",
                   "gsub=%d glyph=%u count-without-buffer=%ld count=%ld "
                   "positions=%s",
                   gsub, (unsigned)glyphs[i], (long)wanted, (long)count, used ? list : "-");
    }
}

// tables, table: the tags CTFontCopyAvailableTables lists for the test font, and the
// length of one table that is there and of one that may not be.
static void report_tables(CTFontRef font, unsigned flags)
{
    static const CTFontTableTag asked[] = {kCTFontTableHead, kCTFontTableKern};
    char list[64 * 5 + 1];
    size_t used = 0;
    CFArrayRef tags = CTFontCopyAvailableTables(font, kCTFontTableOptionNoOptions);
    const CFIndex count = tags != NULL ? CFArrayGetCount(tags) : 0;

    list[0] = '\0';
    for (CFIndex i = 0; i < count && i < 64; i++) {
        // The array holds the tags themselves, not objects.
        const CTFontTableTag tag = (CTFontTableTag)(uintptr_t)CFArrayGetValueAtIndex(tags, i);
        used += (size_t)snprintf(list + used, sizeof(list) - used, "%s%c%c%c%c", i ? "," : "",
                                 (int)(tag >> 24), (int)((tag >> 16) & 0xff),
                                 (int)((tag >> 8) & 0xff), (int)(tag & 0xff));
    }
    if (tags == NULL)
        probe_note("tables", "flags=0x%x result=null", flags);
    else
        probe_note("tables", "flags=0x%x count=%ld tags=%s", flags, (long)count, used ? list : "-");
    release(tags);
    for (size_t i = 0; i < COUNT(asked); i++) {
        CFDataRef table = CTFontCopyTable(font, asked[i], kCTFontTableOptionNoOptions);
        probe_note("table", "flags=0x%x tag=%c%c%c%c length=%ld", flags, (int)(asked[i] >> 24),
                   (int)((asked[i] >> 16) & 0xff), (int)((asked[i] >> 8) & 0xff),
                   (int)(asked[i] & 0xff), table != NULL ? (long)CFDataGetLength(table) : -1L);
        release(table);
    }
}

// character-set, languages, string-encoding: what CoreText derives from the cmap.
static void report_coverage(CTFontRef font)
{
    static const UTF32Char codes[] = {0x0000, 0x000D, 0x0020, 0x0041, 0x0042, 0x00A0, 0x0301,
                                      0x05D0, 0x4E00, 0x4E01, 0xFEFF, 0xFFFF, 0x1F600};
    char buffer[64], list[8 * 66 + 1];
    size_t used = 0;
    CFCharacterSetRef set = CTFontCopyCharacterSet(font);
    CFArrayRef languages = CTFontCopySupportedLanguages(font);
    const CFIndex count = languages != NULL ? CFArrayGetCount(languages) : 0;

    for (size_t i = 0; i < COUNT(codes); i++) {
        if (set == NULL)
            probe_note("character-set", "code=U+%04X result=null", (unsigned)codes[i]);
        else
            probe_note("character-set", "code=U+%04X member=%d", (unsigned)codes[i],
                       (int)CFCharacterSetIsLongCharacterMember(set, codes[i]));
    }
    release(set);
    list[0] = '\0';
    for (CFIndex i = 0; i < count && i < 8; i++)
        used += (size_t)snprintf(
            list + used, sizeof(list) - used, "%s%s", i ? "," : "",
            text_of((CFStringRef)CFArrayGetValueAtIndex(languages, i), buffer, sizeof(buffer)));
    if (languages == NULL)
        probe_note("languages", "result=null");
    else
        probe_note("languages", "count=%ld first=%s", (long)count, used ? list : "-");
    release(languages);
    probe_note("string-encoding", "value=%u", (unsigned)CTFontGetStringEncoding(font));
}

// features, feature, feature-settings, variation-axes, variation: the layout features
// CoreText lists with and without a GSUB table, and the variation data of a font that
// has none.
static void report_features(CTFontRef font, int gsub)
{
    char buffer[256];
    CFArrayRef features = CTFontCopyFeatures(font);
    CFArrayRef settings = CTFontCopyFeatureSettings(font);
    const CFIndex count = features != NULL ? CFArrayGetCount(features) : -1;

    probe_note("features", "gsub=%d count=%ld", gsub, (long)count);
    for (CFIndex i = 0; i < count; i++) {
        CFDictionaryRef feature = (CFDictionaryRef)CFArrayGetValueAtIndex(features, i);
        CFArrayRef selectors =
            (CFArrayRef)CFDictionaryGetValue(feature, kCTFontFeatureTypeSelectorsKey);
        probe_note("feature", "gsub=%d index=%ld type=%s name=%s selectors=%ld", gsub, (long)i,
                   number_text(feature, kCTFontFeatureTypeIdentifierKey).bytes,
                   text_of((CFStringRef)CFDictionaryGetValue(feature, kCTFontFeatureTypeNameKey),
                           buffer, sizeof(buffer)),
                   selectors != NULL ? (long)CFArrayGetCount(selectors) : -1L);
    }
    probe_note("feature-settings", "gsub=%d count=%ld", gsub,
               settings != NULL ? (long)CFArrayGetCount(settings) : -1L);
    release(settings);
    release(features);
}

static void report_variations(CTFontRef font)
{
    CFArrayRef axes = CTFontCopyVariationAxes(font);
    CFDictionaryRef variation = CTFontCopyVariation(font);

    probe_note("variation-axes", "count=%ld", axes != NULL ? (long)CFArrayGetCount(axes) : -1L);
    probe_note("variation", "count=%ld",
               variation != NULL ? (long)CFDictionaryGetCount(variation) : -1L);
    release(variation);
    release(axes);
}

// One derived font: null, or its name, size, matrix, traits and two numbers that show
// whether the size and the matrix reached the metrics. The advance is that of the
// glyph for "A".
static void report_copy(const char *check, const char *name, CTFontRef original, CTFontRef copy)
{
    static const UniChar letter = 0x0041;
    char buffer[256];
    CGGlyph glyph = 0;
    CGSize advance = {0.0, 0.0};

    if (copy == NULL) {
        probe_note(check, "case=%s result=null", name);
        return;
    }
    CFStringRef postscript = CTFontCopyPostScriptName(copy);
    CTFontGetGlyphsForCharacters(copy, &letter, &glyph, 1);
    CTFontGetAdvancesForGlyphs(copy, kCTFontOrientationDefault, &glyph, &advance, 1);
    probe_note(
        check,
        "case=%s result=font same-object=%d postscript=%s size=%.17g matrix=%s "
        "symbolic=0x%08x slant-angle=%.17g ascent=%.17g glyph-count=%ld advance-A=%.17g,%.17g",
        name, copy == original, text_of(postscript, buffer, sizeof(buffer)),
        (double)CTFontGetSize(copy), matrix_text(CTFontGetMatrix(copy)).bytes,
        (unsigned)CTFontGetSymbolicTraits(copy), (double)CTFontGetSlantAngle(copy),
        (double)CTFontGetAscent(copy), (long)CTFontGetGlyphCount(copy), (double)advance.width,
        (double)advance.height);
    release(postscript);
}

// copy-with-attributes, created-with-matrix, copy-with-symbolic-traits,
// copy-with-family: what the deriving calls return for a font that has no siblings.
static void report_copies(CTFontRef font)
{
    static const struct {
        const char *name;
        CTFontSymbolicTraits traits;
    } traits[] = {
        {"bold", kCTFontTraitBold},
        {"italic", kCTFontTraitItalic},
        {"bold-italic", kCTFontTraitBold | kCTFontTraitItalic},
        {"monospace", kCTFontTraitMonoSpace},
    };
    static const struct {
        const char *name, *family;
    } families[] = {
        {"own-family", "Probe Sans"},
        {"helvetica", "Helvetica"},
        {"missing-family", "No Such Family 0451"},
    };
    const CGAffineTransform wide = CGAffineTransformMake(2.0, 0.0, 0.0, 1.0, 0.0, 0.0);
    const CGAffineTransform moved = CGAffineTransformMake(1.0, 0.0, 0.5, 1.5, 3.0, 4.0);
    const struct testfont_options options = options_for(1000, 0);
    CTFontRef copy;

    report_copy("copy-with-attributes", "original", font, font);
    copy = CTFontCreateCopyWithAttributes(font, 24.0, NULL, NULL);
    report_copy("copy-with-attributes", "size-24", font, copy);
    release(copy);
    copy = CTFontCreateCopyWithAttributes(font, 0.0, NULL, NULL);
    report_copy("copy-with-attributes", "size-0", font, copy);
    release(copy);
    copy = CTFontCreateCopyWithAttributes(font, 0.0, &wide, NULL);
    report_copy("copy-with-attributes", "size-0-matrix-wide", font, copy);
    release(copy);
    copy = CTFontCreateCopyWithAttributes(font, 24.0, &moved, NULL);
    report_copy("copy-with-attributes", "size-24-matrix-moved", font, copy);
    release(copy);

    CTFontDescriptorRef descriptor = testfont_descriptor(&options);
    if (descriptor != NULL) {
        copy = CTFontCreateWithFontDescriptor(descriptor, 12.0, &wide);
        report_copy("created-with-matrix", "size-12-matrix-wide", font, copy);
        release(copy);
        copy = CTFontCreateWithFontDescriptor(descriptor, 0.0, NULL);
        report_copy("created-with-matrix", "size-0", font, copy);
        release(copy);
    }
    release(descriptor);

    for (size_t i = 0; i < COUNT(traits); i++) {
        copy =
            CTFontCreateCopyWithSymbolicTraits(font, 0.0, NULL, traits[i].traits, traits[i].traits);
        report_copy("copy-with-symbolic-traits", traits[i].name, font, copy);
        release(copy);
    }
    for (size_t i = 0; i < COUNT(families); i++) {
        CFStringRef family = CFStringCreateWithCString(kCFAllocatorDefault, families[i].family,
                                                       kCFStringEncodingUTF8);
        must(family != NULL, "CFStringCreateWithCString");
        copy = CTFontCreateCopyWithFamily(font, 0.0, NULL, family);
        report_copy("copy-with-family", families[i].name, font, copy);
        release(copy);
        release(family);
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    report_refused_data();
    report_sizes();
    report_names();
    report_traits();

    const struct testfont_options plain = options_for(1000, 0);
    const struct testfont_options layout = options_for(
        1000, TESTFONT_KERN_TABLE | TESTFONT_GSUB_LIGA | TESTFONT_GPOS_KERN | TESTFONT_VMTX);
    CTFontRef font = open_font(&plain, 12.0);
    if (font != NULL) {
        report_characters(font);
        report_glyph_names(font);
        report_carets(font, 0);
        report_tables(font, plain.flags);
        report_coverage(font);
        report_features(font, 0);
        report_variations(font);
        report_copies(font);
    }
    release(font);
    font = open_font(&layout, 12.0);
    if (font != NULL) {
        report_carets(font, 1);
        report_tables(font, layout.flags);
        report_features(font, 1);
    }
    release(font);
    return 0;
}
