// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How wide the characters of the system font are, so that text in our own system font
// takes the same room (ADR-936). Only advances are asked, and only through CTFont: no font
// file is opened and no table is read. The answers are in points, for the size asked.
//
// font:    what the system gave for a weight, by each way to ask for one.
// widths:  sixteen characters a line from `from`; "-" where the font has no glyph.
// set:     one number over all widths of a set, printed on both architectures. The widths
//          themselves are printed by arm64 alone: x86_64 only has to agree.

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include "../../probe.h"

// run.sh links no framework for a main.c probe, so the object file names what it needs.
__asm__(".linker_option \"-framework\", \"CoreText\"");
__asm__(".linker_option \"-framework\", \"CoreGraphics\"");
__asm__(".linker_option \"-framework\", \"CoreFoundation\"");

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

struct range {
    UniChar first, last;
};

// The Latin, Greek and Cyrillic that an interface font has, with the signs around them.
static const struct range repertoire[] = {
    {0x0020, 0x007E}, {0x00A0, 0x024F}, {0x02B0, 0x036F}, {0x0370, 0x03FF},
    {0x0400, 0x052F}, {0x1E00, 0x1EFF}, {0x2000, 0x206F}, {0x2070, 0x209F},
    {0x20A0, 0x20CF}, {0x2100, 0x218F}, {0x2190, 0x21FF}, {0x2200, 0x22FF},
    {0x2300, 0x23FF}, {0x2460, 0x24FF}, {0x25A0, 0x25FF}, {0xFB00, 0xFB06},
};
static const struct range ascii[] = {{0x0020, 0x007E}};

struct weight {
    const char *name;
    double trait;     // kCTFontWeightTrait, the values AppKit documents as NSFontWeight
    double variation; // the same weight on the scale of the `wght` axis
};

static const struct weight weights[] = {
    {"ultralight", -0.8, 100}, {"thin", -0.6, 200},   {"light", -0.4, 300},
    {"regular", 0.0, 400},     {"medium", 0.23, 500}, {"semibold", 0.3, 600},
    {"bold", 0.4, 700},        {"heavy", 0.56, 800},  {"black", 0.62, 900},
};
enum { REGULAR = 3, BOLD = 6 };

static bool prints_widths(void)
{
#if defined(__arm64__)
    return true;
#else
    return false;
#endif
}

static CTFontRef with_attribute(CTFontRef base, CFStringRef key, CFTypeRef value)
{
    CFDictionaryRef attributes =
        CFDictionaryCreate(NULL, (const void **)&key, (const void **)&value, 1,
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CTFontDescriptorRef descriptor = CTFontDescriptorCreateWithAttributes(attributes);
    CTFontRef font = CTFontCreateCopyWithAttributes(base, CTFontGetSize(base), NULL, descriptor);

    CFRelease(descriptor);
    CFRelease(attributes);
    return font;
}

static CTFontRef with_number(CTFontRef base, CFStringRef outer, CFTypeRef inner, double value)
{
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberDoubleType, &value);
    CFDictionaryRef one =
        CFDictionaryCreate(NULL, (const void **)&inner, (const void **)&number, 1,
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CTFontRef font = with_attribute(base, outer, one);

    CFRelease(one);
    CFRelease(number);
    return font;
}

static CTFontRef system_font(double size)
{
    return CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, size, NULL);
}

static CTFontRef by_trait(double size, const struct weight *w)
{
    CTFontRef base = system_font(size);
    CTFontRef font =
        base ? with_number(base, kCTFontTraitsAttribute, kCTFontWeightTrait, w->trait) : NULL;

    if (base)
        CFRelease(base);
    return font;
}

static CTFontRef by_variation(double size, const struct weight *w)
{
    const int tag = 'w' << 24 | 'g' << 16 | 'h' << 8 | 't';
    CTFontRef base = system_font(size);
    CFNumberRef axis = CFNumberCreate(NULL, kCFNumberIntType, &tag);
    CTFontRef font = base ? with_number(base, kCTFontVariationAttribute, axis, w->variation) : NULL;

    CFRelease(axis);
    if (base)
        CFRelease(base);
    return font;
}

static CTFontRef italic_of(CTFontRef font)
{
    return font ? CTFontCreateCopyWithSymbolicTraits(font, 0, NULL, kCTFontTraitItalic,
                                                     kCTFontTraitItalic)
                : NULL;
}

// The widths of `ranges`, and a number over their bits.
static void report_set(const char *set, const char *route, const char *weight, bool italic,
                       CTFontRef font, const struct range *ranges, size_t range_count, bool print)
{
    uint64_t hash = 0xCBF29CE484222325u;
    unsigned glyph_count = 0;
    double total = 0;

    if (!font) {
        printf("set name=%s route=%s weight=%s italic=%d font=null\n", set, route, weight, italic);
        return;
    }
    const double size = CTFontGetSize(font);
    for (size_t r = 0; r < range_count; r++) {
        for (unsigned from = ranges[r].first; from <= ranges[r].last; from += 16) {
            UniChar characters[16];
            CGGlyph glyphs[16] = {0};
            CGSize advances[16] = {{0}};
            CFIndex count = 0;

            while (count < 16 && from + (unsigned)count <= ranges[r].last) {
                characters[count] = (UniChar)(from + (unsigned)count);
                count++;
            }
            CTFontGetGlyphsForCharacters(font, characters, glyphs, count);
            CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, glyphs, advances, count);
            bool any = false;
            for (CFIndex i = 0; i < count; i++) {
                uint64_t bits = 0;
                const double width = glyphs[i] ? advances[i].width : -1;
                memcpy(&bits, &width, sizeof(bits));
                hash = (hash ^ bits) * 0x100000001B3u;
                any |= glyphs[i] != 0;
                glyph_count += glyphs[i] != 0;
                total += glyphs[i] ? width : 0;
            }
            if (!any || !print)
                continue;
            printf("widths route=%s weight=%s italic=%d size=%g from=U+%04X values=", route, weight,
                   italic, size, from);
            for (CFIndex i = 0; i < count; i++) {
                if (glyphs[i])
                    printf("%s%.9g", i ? "," : "", advances[i].width);
                else
                    printf("%s-", i ? "," : "");
            }
            printf("\n");
        }
    }
    printf("set name=%s route=%s weight=%s italic=%d size=%g glyphs=%u total=%.17g hash=%016llx\n",
           set, route, weight, italic, size, glyph_count, total, (unsigned long long)hash);
}

static void report_font(const char *route, const char *weight, bool italic, CTFontRef font)
{
    char name[128] = "(null)";
    double value = 0;

    if (!font) {
        printf("font route=%s weight=%s italic=%d result=null\n", route, weight, italic);
        return;
    }
    CFStringRef postscript = CTFontCopyPostScriptName(font);
    CFDictionaryRef traits = CTFontCopyTraits(font);
    CFNumberRef number = traits ? CFDictionaryGetValue(traits, kCTFontWeightTrait) : NULL;
    if (postscript)
        CFStringGetCString(postscript, name, sizeof(name), kCFStringEncodingUTF8);
    if (number)
        CFNumberGetValue(number, kCFNumberDoubleType, &value);
    printf("font route=%s weight=%s italic=%d result=font name=%s size=%g weight-trait=%.9g "
           "symbolic=0x%08x\n",
           route, weight, italic, name, CTFontGetSize(font), value,
           (unsigned)CTFontGetSymbolicTraits(font));
    if (traits)
        CFRelease(traits);
    if (postscript)
        CFRelease(postscript);
}

static void release(CTFontRef font)
{
    if (font)
        CFRelease(font);
}

// Every way to ask for a weight, at the size of a control. Equal numbers mean equal fonts.
static void report_routes(void)
{
    static const struct {
        const char *name;
        CTFontUIFontType type;
    } types[] = {{"ui-system", kCTFontUIFontSystem},
                 {"ui-emphasized", kCTFontUIFontEmphasizedSystem}};

    for (size_t i = 0; i < COUNT(types); i++) {
        CTFontRef font = CTFontCreateUIFontForLanguage(types[i].type, 13, NULL);
        report_font(types[i].name, "own", false, font);
        report_set("ascii", types[i].name, "own", false, font, ascii, 1, false);
        release(font);
    }
    for (size_t i = 0; i < COUNT(weights); i++) {
        CTFontRef traited = by_trait(13, &weights[i]);
        CTFontRef varied = by_variation(13, &weights[i]);
        CTFontRef italic = italic_of(traited);

        report_font("trait", weights[i].name, false, traited);
        report_set("ascii", "trait", weights[i].name, false, traited, ascii, 1, false);
        report_font("variation", weights[i].name, false, varied);
        report_set("ascii", "variation", weights[i].name, false, varied, ascii, 1, prints_widths());
        report_font("trait", weights[i].name, true, italic);
        release(italic);
        release(varied);
        release(traited);
    }
}

// How a width follows the size: ASCII at each whole size an interface uses, between two of
// them, and far outside.
static void report_sizes(void)
{
    static const double more[] = {12.5, 13.25, 17.5, 44, 48,  52,  56,
                                  64,   72,    80,   96, 128, 256, 1000};
    static const int shown[] = {REGULAR, BOLD};

    for (size_t w = 0; w < COUNT(shown); w++) {
        const struct weight *const weight = &weights[shown[w]];
        for (int size = 6; size <= 40; size++) {
            CTFontRef font = by_trait(size, weight);
            report_set("ascii", "trait", weight->name, false, font, ascii, 1, prints_widths());
            release(font);
        }
        for (size_t i = 0; i < COUNT(more); i++) {
            CTFontRef font = by_trait(more[i], weight);
            report_set("ascii", "trait", weight->name, false, font, ascii, 1, prints_widths());
            release(font);
        }
    }
}

// The whole repertoire at each weight, in text, title and display sizes.
static void report_repertoire(void)
{
    static const double sizes[] = {13, 20, 28, 96};

    for (size_t w = 0; w < COUNT(weights); w++) {
        for (size_t s = 0; s < COUNT(sizes); s++) {
            CTFontRef font = by_trait(sizes[s], &weights[w]);
            report_set("repertoire", "trait", weights[w].name, false, font, repertoire,
                       COUNT(repertoire), prints_widths());
            if (sizes[s] == 13) {
                CTFontRef italic = italic_of(font);
                report_set("repertoire", "trait", weights[w].name, true, italic, repertoire,
                           COUNT(repertoire), prints_widths());
                release(italic);
            }
            release(font);
        }
    }
}

int main(void)
{
    CTFontRef font = system_font(13);

    if (!font) {
        printf("font route=ui-system weight=own italic=0 result=null\n");
        return 1;
    }
    release(font);
    report_routes();
    report_sizes();
    report_repertoire();
    return 0;
}
