// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Font descriptors and matching. What an unmatched descriptor holds and what each
// attribute reads as; which faces of a family that the probe registers itself a query
// matches and in which order; which font a name, a descriptor or a change of traits gives;
// and, for Apple's own fonts, which font a name or a user interface font type gives.
//
// The family is "Probe Sans", nine faces of the test font registered for this process
// only and unregistered at the end. Of Apple's fonts only names, traits and file paths
// are written.

#include "../../probe.h"
#include "../describe.h"
#include "../testfont.h"

#define FAMILY CFSTR("Probe Sans")
#define ABSENT_NAME CFSTR("NoSuchFont-Regular")
#define ABSENT_FAMILY CFSTR("No Such Family")

struct face {
    const char *style;
    const char *postscript_name;
    unsigned weight_class;
    unsigned width_class;
    unsigned flags;
};

static const struct face faces[] = {
    {"Light", "ProbeSans-Light", 300, 5, 0},
    {"Regular", "ProbeSans-Regular", 400, 5, 0},
    {"Bold", "ProbeSans-Bold", 700, 5, 0},
    {"Black", "ProbeSans-Black", 900, 5, 0},
    {"Italic", "ProbeSans-Italic", 400, 5, TESTFONT_ITALIC},
    {"Bold Italic", "ProbeSans-BoldItalic", 700, 5, TESTFONT_ITALIC},
    {"Condensed", "ProbeSans-Condensed", 400, 3, 0},
    {"Expanded", "ProbeSans-Expanded", 400, 7, 0},
    {"Mono", "ProbeSans-Mono", 400, 5, TESTFONT_MONOSPACE},
};

enum { FACES = sizeof(faces) / sizeof(faces[0]) };

static CFURLRef face_urls[FACES];
static bool face_registered[FACES];

// Every public attribute key of CTFontDescriptor.h. `names` marks the ones that say which
// font it is; for Apple's fonts the value of any other attribute is not written, only its
// type.
static const struct {
    const char *label;
    const CFStringRef *key;
    bool names;
} attributes[] = {
    {"kCTFontURLAttribute", &kCTFontURLAttribute, true},
    {"kCTFontNameAttribute", &kCTFontNameAttribute, true},
    {"kCTFontDisplayNameAttribute", &kCTFontDisplayNameAttribute, true},
    {"kCTFontFamilyNameAttribute", &kCTFontFamilyNameAttribute, true},
    {"kCTFontStyleNameAttribute", &kCTFontStyleNameAttribute, true},
    {"kCTFontTraitsAttribute", &kCTFontTraitsAttribute, true},
    {"kCTFontVariationAttribute", &kCTFontVariationAttribute, false},
    {"kCTFontVariationAxesAttribute", &kCTFontVariationAxesAttribute, false},
    {"kCTFontSizeAttribute", &kCTFontSizeAttribute, true},
    {"kCTFontMatrixAttribute", &kCTFontMatrixAttribute, false},
    {"kCTFontCascadeListAttribute", &kCTFontCascadeListAttribute, false},
    {"kCTFontCharacterSetAttribute", &kCTFontCharacterSetAttribute, false},
    {"kCTFontLanguagesAttribute", &kCTFontLanguagesAttribute, false},
    {"kCTFontBaselineAdjustAttribute", &kCTFontBaselineAdjustAttribute, false},
    {"kCTFontMacintoshEncodingsAttribute", &kCTFontMacintoshEncodingsAttribute, false},
    {"kCTFontFeaturesAttribute", &kCTFontFeaturesAttribute, false},
    {"kCTFontFeatureSettingsAttribute", &kCTFontFeatureSettingsAttribute, false},
    {"kCTFontFixedAdvanceAttribute", &kCTFontFixedAdvanceAttribute, false},
    {"kCTFontOrientationAttribute", &kCTFontOrientationAttribute, true},
    {"kCTFontFormatAttribute", &kCTFontFormatAttribute, true},
    {"kCTFontRegistrationScopeAttribute", &kCTFontRegistrationScopeAttribute, true},
    {"kCTFontPriorityAttribute", &kCTFontPriorityAttribute, true},
    {"kCTFontEnabledAttribute", &kCTFontEnabledAttribute, true},
    {"kCTFontDownloadableAttribute", &kCTFontDownloadableAttribute, true},
    {"kCTFontDownloadedAttribute", &kCTFontDownloadedAttribute, true},
};

static CTFontDescriptorRef with(CFStringRef key, CFTypeRef value)
{
    return CTFontDescriptorCreateWithAttributes(
        dictionary_of((const void *[]){key}, (const void *[]){value}, 1));
}

// family_with is a query for the probe's family and one more attribute.
static CTFontDescriptorRef family_with(CFStringRef key, CFTypeRef value)
{
    return CTFontDescriptorCreateWithAttributes(dictionary_of(
        (const void *[]){kCTFontFamilyNameAttribute, key}, (const void *[]){FAMILY, value}, 2));
}

static CFDictionaryRef trait(CFStringRef key, CFNumberRef value)
{
    return dictionary_of((const void *[]){key}, (const void *[]){value}, 1);
}

static CFDictionaryRef symbolic(CTFontSymbolicTraits traits)
{
    return trait(kCTFontSymbolicTrait, integer_of((int)traits));
}

static CTFontDescriptorRef matched(CFStringRef postscript_name)
{
    return CTFontDescriptorCreateMatchingFontDescriptor(with(kCTFontNameAttribute, postscript_name),
                                                        NULL);
}

// held writes the attributes dictionary of a descriptor that was made and never matched.
static void held(const char *name, CTFontDescriptorRef descriptor)
{
    line_begin("unmatched-attributes");
    put_word("case", name);
    if (descriptor == NULL)
        put_word("descriptor", "null");
    else {
        CFDictionaryRef const all = CTFontDescriptorCopyAttributes(descriptor);

        put_long("count", (long)CFDictionaryGetCount(all));
        putchar(' ');
        put_pairs(all, ' ', 2);
    }
    line_end();
}

static void unmatched(void)
{
    CTFontDescriptorRef const named = CTFontDescriptorCreateWithNameAndSize(ABSENT_NAME, 12);
    CTFontDescriptorRef const attributed = CTFontDescriptorCreateWithAttributes(dictionary_of(
        (const void *[]){kCTFontFamilyNameAttribute, kCTFontSizeAttribute, CFSTR("probeCustomKey")},
        (const void *[]){FAMILY, number_of(14), CFSTR("custom value")}, 3));
    CTFontDescriptorRef const weight =
        CTFontDescriptorCreateCopyWithVariation(named, integer_of(0x77676874), 700);
    CTFontDescriptorRef const bold = CTFontDescriptorCreateCopyWithSymbolicTraits(
        attributed, kCTFontTraitBold, kCTFontTraitBold);

    held("name-and-size", named);
    held("name-and-size-zero", CTFontDescriptorCreateWithNameAndSize(ABSENT_NAME, 0));
    held("attributes-empty", CTFontDescriptorCreateWithAttributes(dictionary_of(NULL, NULL, 0)));
    held("attributes-family-size-custom", attributed);
    held("copy-with-attributes",
         CTFontDescriptorCreateCopyWithAttributes(
             attributed,
             dictionary_of((const void *[]){kCTFontFamilyNameAttribute, kCTFontStyleNameAttribute},
                           (const void *[]){ABSENT_FAMILY, CFSTR("Bold")}, 2)));
    held("copy-with-variation-wght", weight);
    held("copy-with-variation-wght-wdth",
         CTFontDescriptorCreateCopyWithVariation(weight, integer_of(0x77647468), 75));
    held("copy-with-feature",
         CTFontDescriptorCreateCopyWithFeature(named, integer_of(1), integer_of(2)));
    held("copy-with-family", CTFontDescriptorCreateCopyWithFamily(attributed, ABSENT_FAMILY));
    held("copy-with-symbolic-traits-bold", bold);
    if (bold != NULL)
        held("copy-with-symbolic-traits-bold-then-italic",
             CTFontDescriptorCreateCopyWithSymbolicTraits(bold, kCTFontTraitItalic,
                                                          kCTFontTraitItalic));
}

// read_attributes asks a descriptor for every attribute, one line each.
static void read_attributes(const char *name, CTFontDescriptorRef descriptor, bool ours)
{
    if (descriptor == NULL) {
        probe_note("attribute", "case=%s descriptor=null", name);
        return;
    }
    for (size_t i = 0; i < sizeof(attributes) / sizeof(attributes[0]); i++) {
        CFTypeRef const value = CTFontDescriptorCopyAttribute(descriptor, *attributes[i].key);

        line_begin("attribute");
        put_word("case", name);
        put_word("key", attributes[i].label);
        if (value == NULL || ours || attributes[i].names)
            put_keyed("value", value);
        else {
            fputs(" value=", stdout);
            put_type(value);
        }
        line_end();
    }
}

static void localized(const char *name, CTFontDescriptorRef descriptor)
{
    static const struct {
        const char *label;
        const CFStringRef *key;
    } asked[] = {
        {"family", &kCTFontFamilyNameAttribute},
        {"style", &kCTFontStyleNameAttribute},
        {"display", &kCTFontDisplayNameAttribute},
        {"name", &kCTFontNameAttribute},
    };

    if (descriptor == NULL) {
        probe_note("localized", "case=%s descriptor=null", name);
        return;
    }
    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
        CFStringRef language = NULL;
        CFTypeRef const value =
            CTFontDescriptorCopyLocalizedAttribute(descriptor, *asked[i].key, &language);

        line_begin("localized");
        put_word("case", name);
        put_word("attribute", asked[i].label);
        put_keyed("value", value);
        put_string("language", language);
        line_end();
    }
}

static void register_family(struct scratch *scratch)
{
    for (size_t i = 0; i < FACES; i++) {
        struct testfont_options const options = {
            .weight_class = faces[i].weight_class,
            .width_class = faces[i].width_class,
            .flags = faces[i].flags,
            .style = faces[i].style,
            .postscript_name = faces[i].postscript_name,
        };
        char file[64];
        size_t length = 0;
        unsigned char *const bytes = testfont_build(&options, &length);
        CFErrorRef error = NULL;

        must(bytes != NULL, "testfont_build");
        snprintf(file, sizeof(file), "%s.ttf", faces[i].postscript_name);
        face_urls[i] = scratch_file(scratch, file, bytes, length);
        free(bytes);
        face_registered[i] =
            CTFontManagerRegisterFontsForURL(face_urls[i], kCTFontManagerScopeProcess, &error);
        line_begin("register");
        put_word("face", faces[i].postscript_name);
        put_word("ok", face_registered[i] ? "true" : "false");
        put_error(error);
        line_end();
    }
}

static void unregister_family(void)
{
    for (size_t i = 0; i < FACES; i++) {
        if (!face_registered[i])
            continue;
        CFErrorRef error = NULL;
        bool const ok =
            CTFontManagerUnregisterFontsForURL(face_urls[i], kCTFontManagerScopeProcess, &error);

        line_begin("unregister");
        put_word("face", faces[i].postscript_name);
        put_word("ok", ok ? "true" : "false");
        put_error(error);
        line_end();
    }
}

// match asks which faces a query matches: all of them in the order CoreText gives, and
// the one it gives when asked for one.
static void match(const char *name, const char *mandatory_name, CTFontDescriptorRef query,
                  CFSetRef mandatory)
{
    line_begin("match-all");
    put_word("case", name);
    put_word("mandatory", mandatory_name);
    put_names(CTFontDescriptorCreateMatchingFontDescriptors(query, mandatory), 12);
    line_end();
    line_begin("match-one");
    put_word("case", name);
    put_word("mandatory", mandatory_name);
    put_descriptor(CTFontDescriptorCreateMatchingFontDescriptor(query, mandatory));
    line_end();
}

static void matching(void)
{
    static const struct {
        const char *label;
        CTFontSymbolicTraits traits;
    } masks[] = {
        {"family-traits-bold", kCTFontTraitBold},
        {"family-traits-italic", kCTFontTraitItalic},
        {"family-traits-bold-italic", kCTFontTraitBold | kCTFontTraitItalic},
        {"family-traits-condensed", kCTFontTraitCondensed},
        {"family-traits-expanded", kCTFontTraitExpanded},
        {"family-traits-monospace", kCTFontTraitMonoSpace},
    };
    static const double weights[] = {-1, -0.4, 0, 0.23, 0.3, 0.4, 0.62, 1};
    CTFontDescriptorRef const sized = family_with(kCTFontSizeAttribute, number_of(24));
    CTFontDescriptorRef const sized_match =
        CTFontDescriptorCreateMatchingFontDescriptor(sized, NULL);

    match("family", "null", with(kCTFontFamilyNameAttribute, FAMILY), NULL);
    for (size_t i = 0; i < sizeof(masks) / sizeof(masks[0]); i++)
        match(masks[i].label, "null",
              family_with(kCTFontTraitsAttribute, symbolic(masks[i].traits)), NULL);
    for (size_t i = 0; i < sizeof(weights) / sizeof(weights[0]); i++) {
        char label[48];

        snprintf(label, sizeof(label), "family-weight-trait:%.17g", weights[i]);
        match(label, "null",
              family_with(kCTFontTraitsAttribute, trait(kCTFontWeightTrait, number_of(weights[i]))),
              NULL);
    }
    match("family-style-bold", "null", family_with(kCTFontStyleNameAttribute, CFSTR("Bold")), NULL);
    match("family-style-bold-italic", "null",
          family_with(kCTFontStyleNameAttribute, CFSTR("Bold Italic")), NULL);
    match("family-style-absent", "null",
          family_with(kCTFontStyleNameAttribute, CFSTR("No Such Style")), NULL);
    match("name-postscript", "null", with(kCTFontNameAttribute, CFSTR("ProbeSans-Bold")), NULL);
    match("name-full-name", "null", with(kCTFontNameAttribute, CFSTR("Probe Sans Bold")), NULL);
    match("name-family-name", "null", with(kCTFontNameAttribute, FAMILY), NULL);
    match("display-name", "null", with(kCTFontDisplayNameAttribute, CFSTR("Probe Sans Bold")),
          NULL);
    match("name-absent", "null", with(kCTFontNameAttribute, ABSENT_NAME), NULL);
    match("family-absent", "null", with(kCTFontFamilyNameAttribute, ABSENT_FAMILY), NULL);
    match("family-size", "null", sized, NULL);
    line_begin("match-size");
    put_word("case", "family-size");
    put_keyed("query", CTFontDescriptorCopyAttribute(sized, kCTFontSizeAttribute));
    if (sized_match == NULL)
        put_word("descriptor", "null");
    else
        put_keyed("matched", CTFontDescriptorCopyAttribute(sized_match, kCTFontSizeAttribute));
    line_end();
}

// mandatory asks each query, in which one attribute names nothing that exists, with each
// set of attributes that must match.
static void mandatory(void)
{
    static const struct {
        const char *label;
        const CFStringRef *key;
    } sets[] = {
        {"null", NULL},
        {"family", &kCTFontFamilyNameAttribute},
        {"name", &kCTFontNameAttribute},
        {"traits", &kCTFontTraitsAttribute},
    };
    const struct {
        const char *label;
        CTFontDescriptorRef query;
    } queries[] = {
        {"family-and-absent-style", family_with(kCTFontStyleNameAttribute, CFSTR("No Such Style"))},
        {"family-and-absent-name", family_with(kCTFontNameAttribute, ABSENT_NAME)},
        {"family-and-bold", family_with(kCTFontTraitsAttribute, symbolic(kCTFontTraitBold))},
        {"absent-family-and-bold",
         CTFontDescriptorCreateWithAttributes(
             dictionary_of((const void *[]){kCTFontFamilyNameAttribute, kCTFontTraitsAttribute},
                           (const void *[]){ABSENT_FAMILY, symbolic(kCTFontTraitBold)}, 2))},
    };

    for (size_t q = 0; q < sizeof(queries) / sizeof(queries[0]); q++) {
        for (size_t s = 0; s < sizeof(sets) / sizeof(sets[0]); s++) {
            CFSetRef const set =
                sets[s].key == NULL
                    ? NULL
                    : CFSetCreate(NULL, (const void *[]){*sets[s].key}, 1, &kCFTypeSetCallBacks);

            match(queries[q].label, sets[s].label, queries[q].query, set);
        }
    }
}

// copied writes what a copy of a matched descriptor holds and which font it names.
static void copied(const char *name, CTFontDescriptorRef descriptor)
{
    line_begin("descriptor-copy");
    put_word("case", name);
    if (descriptor != NULL) {
        fputs(" keys=", stdout);
        put_keys(CTFontDescriptorCopyAttributes(descriptor));
    }
    put_descriptor(descriptor);
    line_end();
}

static void descriptor_copies(void)
{
    CTFontDescriptorRef const regular = matched(CFSTR("ProbeSans-Regular"));
    CTFontDescriptorRef const bold = matched(CFSTR("ProbeSans-Bold"));
    CTFontDescriptorRef const helvetica_bold = matched(CFSTR("Helvetica-Bold"));

    if (regular == NULL || bold == NULL) {
        probe_note("descriptor-copy", "skipped=the-registered-faces-do-not-match-by-name");
        return;
    }
    copied("regular-add-bold", CTFontDescriptorCreateCopyWithSymbolicTraits(
                                   regular, kCTFontTraitBold, kCTFontTraitBold));
    copied("regular-add-italic", CTFontDescriptorCreateCopyWithSymbolicTraits(
                                     regular, kCTFontTraitItalic, kCTFontTraitItalic));
    copied("regular-add-bold-italic", CTFontDescriptorCreateCopyWithSymbolicTraits(
                                          regular, kCTFontTraitBold | kCTFontTraitItalic,
                                          kCTFontTraitBold | kCTFontTraitItalic));
    copied("bold-remove-bold",
           CTFontDescriptorCreateCopyWithSymbolicTraits(bold, 0, kCTFontTraitBold));
    copied("regular-add-condensed", CTFontDescriptorCreateCopyWithSymbolicTraits(
                                        regular, kCTFontTraitCondensed, kCTFontTraitCondensed));
    copied("regular-add-monospace", CTFontDescriptorCreateCopyWithSymbolicTraits(
                                        regular, kCTFontTraitMonoSpace, kCTFontTraitMonoSpace));
    copied("regular-family-helvetica",
           CTFontDescriptorCreateCopyWithFamily(regular, CFSTR("Helvetica")));
    copied("bold-family-helvetica", CTFontDescriptorCreateCopyWithFamily(bold, CFSTR("Helvetica")));
    copied("regular-family-absent", CTFontDescriptorCreateCopyWithFamily(regular, ABSENT_FAMILY));
    if (helvetica_bold != NULL)
        copied("helvetica-bold-family-ours",
               CTFontDescriptorCreateCopyWithFamily(helvetica_bold, FAMILY));
}

static void created(const char *check, const char *name, CTFontRef font)
{
    line_begin(check);
    put_word("case", name);
    put_font(font);
    line_end();
}

static void creation(void)
{
    CTFontDescriptorRef const absent_family = with(kCTFontFamilyNameAttribute, ABSENT_FAMILY);
    CTFontDescriptorRef const absent_name = CTFontDescriptorCreateWithNameAndSize(ABSENT_NAME, 0);
    CTFontDescriptorRef const bold_query = family_with(kCTFontStyleNameAttribute, CFSTR("Bold"));
    CFStringRef const bold = CFSTR("ProbeSans-Bold");

    created("create-with-descriptor", "absent-family",
            CTFontCreateWithFontDescriptor(absent_family, 12, NULL));
    created("create-with-descriptor", "absent-family-size-0",
            CTFontCreateWithFontDescriptor(absent_family, 0, NULL));
    created("create-with-descriptor", "absent-name",
            CTFontCreateWithFontDescriptor(absent_name, 12, NULL));
    created("create-with-descriptor", "family-style-bold",
            CTFontCreateWithFontDescriptor(bold_query, 12, NULL));
    created(
        "create-with-descriptor", "descriptor-size-24-font-size-0",
        CTFontCreateWithFontDescriptor(family_with(kCTFontSizeAttribute, number_of(24)), 0, NULL));
    created(
        "create-with-descriptor", "descriptor-size-24-font-size-10",
        CTFontCreateWithFontDescriptor(family_with(kCTFontSizeAttribute, number_of(24)), 10, NULL));

    created("create-with-name", "postscript-name", CTFontCreateWithName(bold, 12, NULL));
    created("create-with-name", "postscript-name-size-0", CTFontCreateWithName(bold, 0, NULL));
    created("create-with-name", "absent", CTFontCreateWithName(ABSENT_NAME, 12, NULL));
    created("create-with-name", "empty", CTFontCreateWithName(CFSTR(""), 12, NULL));
    created("create-with-name", "family-name", CTFontCreateWithName(FAMILY, 12, NULL));
    created("create-with-name", "full-name",
            CTFontCreateWithName(CFSTR("Probe Sans Bold"), 12, NULL));

    created("create-with-options", "name-default",
            CTFontCreateWithNameAndOptions(bold, 12, NULL, kCTFontOptionsDefault));
    created("create-with-options", "name-prevent-auto-activation",
            CTFontCreateWithNameAndOptions(bold, 12, NULL, kCTFontOptionsPreventAutoActivation));
    created(
        "create-with-options", "absent-name-prevent-auto-activation",
        CTFontCreateWithNameAndOptions(ABSENT_NAME, 12, NULL, kCTFontOptionsPreventAutoActivation));
    created("create-with-options", "descriptor-prevent-auto-activation",
            CTFontCreateWithFontDescriptorAndOptions(bold_query, 12, NULL,
                                                     kCTFontOptionsPreventAutoActivation));
    created("create-with-options", "absent-family-prevent-auto-activation",
            CTFontCreateWithFontDescriptorAndOptions(absent_family, 12, NULL,
                                                     kCTFontOptionsPreventAutoActivation));
}

static void font_copies(void)
{
    CTFontRef const regular = CTFontCreateWithName(CFSTR("ProbeSans-Regular"), 12, NULL);
    CTFontRef const bold = CTFontCreateWithName(CFSTR("ProbeSans-Bold"), 12, NULL);
    CTFontRef const bold_italic = CTFontCreateWithName(CFSTR("ProbeSans-BoldItalic"), 12, NULL);
    CTFontRef const helvetica_bold = CTFontCreateWithName(CFSTR("Helvetica-Bold"), 12, NULL);
    CTFontSymbolicTraits const both = kCTFontTraitBold | kCTFontTraitItalic;

    created(
        "font-copy-traits", "regular-add-bold",
        CTFontCreateCopyWithSymbolicTraits(regular, 0, NULL, kCTFontTraitBold, kCTFontTraitBold));
    created("font-copy-traits", "regular-add-italic",
            CTFontCreateCopyWithSymbolicTraits(regular, 0, NULL, kCTFontTraitItalic,
                                               kCTFontTraitItalic));
    created("font-copy-traits", "regular-add-bold-italic",
            CTFontCreateCopyWithSymbolicTraits(regular, 0, NULL, both, both));
    created("font-copy-traits", "bold-remove-bold",
            CTFontCreateCopyWithSymbolicTraits(bold, 0, NULL, 0, kCTFontTraitBold));
    created("font-copy-traits", "bold-italic-remove-italic",
            CTFontCreateCopyWithSymbolicTraits(bold_italic, 0, NULL, 0, kCTFontTraitItalic));
    created("font-copy-traits", "regular-add-condensed",
            CTFontCreateCopyWithSymbolicTraits(regular, 0, NULL, kCTFontTraitCondensed,
                                               kCTFontTraitCondensed));
    created("font-copy-traits", "regular-add-expanded",
            CTFontCreateCopyWithSymbolicTraits(regular, 0, NULL, kCTFontTraitExpanded,
                                               kCTFontTraitExpanded));
    created("font-copy-traits", "regular-add-monospace",
            CTFontCreateCopyWithSymbolicTraits(regular, 0, NULL, kCTFontTraitMonoSpace,
                                               kCTFontTraitMonoSpace));
    created(
        "font-copy-traits", "regular-add-bold-size-20",
        CTFontCreateCopyWithSymbolicTraits(regular, 20, NULL, kCTFontTraitBold, kCTFontTraitBold));

    created("font-copy-family", "regular-to-helvetica",
            CTFontCreateCopyWithFamily(regular, 0, NULL, CFSTR("Helvetica")));
    created("font-copy-family", "bold-to-helvetica",
            CTFontCreateCopyWithFamily(bold, 0, NULL, CFSTR("Helvetica")));
    created("font-copy-family", "bold-italic-to-helvetica",
            CTFontCreateCopyWithFamily(bold_italic, 0, NULL, CFSTR("Helvetica")));
    created("font-copy-family", "regular-to-absent",
            CTFontCreateCopyWithFamily(regular, 0, NULL, ABSENT_FAMILY));
    created("font-copy-family", "helvetica-bold-to-ours",
            CTFontCreateCopyWithFamily(helvetica_bold, 0, NULL, FAMILY));
}

// system_names asks for Apple's fonts by the names programs use.
static void system_names(void)
{
    static const char *const names[] = {
        "Helvetica",     "Helvetica-Bold", "Times-Roman",   "Courier",
        "Menlo-Regular", "Monaco",         "LucidaGrande",  ".AppleSystemUIFont",
        "system-ui",     "-apple-system",  ".SFNS-Regular", "Arial",
        "Symbol",        "ZapfDingbats",
    };

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        CTFontRef const font = CTFontCreateWithName(
            CFStringCreateWithCString(NULL, names[i], kCFStringEncodingUTF8), 12, NULL);

        line_begin("system-name");
        printf(" name=\"%s\"", names[i]);
        put_font(font);
        if (font != NULL)
            put_keyed("url", CTFontDescriptorCopyAttribute(CTFontCopyFontDescriptor(font),
                                                           kCTFontURLAttribute));
        line_end();
    }
}

static void ui_fonts(void)
{
#define UI_FONT(type)                                                                              \
    {                                                                                              \
        #type, type                                                                                \
    }
    static const struct {
        const char *label;
        CTFontUIFontType type;
    } types[] = {
        UI_FONT(kCTFontUIFontNone),
        UI_FONT(kCTFontUIFontUser),
        UI_FONT(kCTFontUIFontUserFixedPitch),
        UI_FONT(kCTFontUIFontSystem),
        UI_FONT(kCTFontUIFontEmphasizedSystem),
        UI_FONT(kCTFontUIFontSmallSystem),
        UI_FONT(kCTFontUIFontSmallEmphasizedSystem),
        UI_FONT(kCTFontUIFontMiniSystem),
        UI_FONT(kCTFontUIFontMiniEmphasizedSystem),
        UI_FONT(kCTFontUIFontViews),
        UI_FONT(kCTFontUIFontApplication),
        UI_FONT(kCTFontUIFontLabel),
        UI_FONT(kCTFontUIFontMenuTitle),
        UI_FONT(kCTFontUIFontMenuItem),
        UI_FONT(kCTFontUIFontMenuItemMark),
        UI_FONT(kCTFontUIFontMenuItemCmdKey),
        UI_FONT(kCTFontUIFontWindowTitle),
        UI_FONT(kCTFontUIFontPushButton),
        UI_FONT(kCTFontUIFontUtilityWindowTitle),
        UI_FONT(kCTFontUIFontAlertHeader),
        UI_FONT(kCTFontUIFontSystemDetail),
        UI_FONT(kCTFontUIFontEmphasizedSystemDetail),
        UI_FONT(kCTFontUIFontToolbar),
        UI_FONT(kCTFontUIFontSmallToolbar),
        UI_FONT(kCTFontUIFontMessage),
        UI_FONT(kCTFontUIFontPalette),
        UI_FONT(kCTFontUIFontToolTip),
        UI_FONT(kCTFontUIFontControlContent),
    };
#undef UI_FONT
    static const double sizes[] = {0, 13};
    static const char *const languages[] = {NULL, "ja"};

    for (size_t t = 0; t < sizeof(types) / sizeof(types[0]); t++) {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
            for (size_t l = 0; l < sizeof(languages) / sizeof(languages[0]); l++) {
                CFStringRef const language =
                    languages[l] == NULL
                        ? NULL
                        : CFStringCreateWithCString(NULL, languages[l], kCFStringEncodingUTF8);

                line_begin("ui-font");
                put_word("type", types[t].label);
                put_long("value", (long)(int32_t)types[t].type);
                put_double("asked-size", sizes[s]);
                put_word("language", languages[l] == NULL ? "null" : languages[l]);
                put_font(CTFontCreateUIFontForLanguage(types[t].type, sizes[s], language));
                line_end();
            }
        }
    }
}

static bool is_ours(CTFontDescriptorRef descriptor)
{
    char *const name = name_of(descriptor);
    bool ours = false;

    for (size_t i = 0; i < FACES; i++)
        ours = ours || strcmp(name, faces[i].postscript_name) == 0;
    free(name);
    return ours;
}

// available counts what the font manager lists and whether the registered faces are in
// each list.
static void available(void)
{
    CFArrayRef const fonts = CTFontCollectionCreateMatchingFontDescriptors(
        CTFontCollectionCreateFromAvailableFonts(NULL));
    CFArrayRef const families = CTFontManagerCopyAvailableFontFamilyNames();
    CFArrayRef const names = CTFontManagerCopyAvailablePostScriptNames();
    long ours = 0;

    line_begin("available-fonts");
    if (fonts == NULL)
        put_word("count", "null");
    else {
        for (CFIndex i = 0; i < CFArrayGetCount(fonts); i++)
            ours += is_ours(CFArrayGetValueAtIndex(fonts, i));
        put_long("count", (long)CFArrayGetCount(fonts));
        put_long("ours", ours);
    }
    line_end();

    line_begin("available-families");
    put_long("count", families == NULL ? -1 : (long)CFArrayGetCount(families));
    put_word("ours", holds_string(families, FAMILY) ? "yes" : "no");
    line_end();

    ours = 0;
    for (size_t i = 0; i < FACES; i++)
        ours += holds_string(names, CFStringCreateWithCString(NULL, faces[i].postscript_name,
                                                              kCFStringEncodingUTF8));
    line_begin("available-postscript-names");
    put_long("count", names == NULL ? -1 : (long)CFArrayGetCount(names));
    put_long("ours", ours);
    line_end();
}

struct ordering {
    bool descending;
    long calls;
};

static CFComparisonResult by_name(CTFontDescriptorRef first, CTFontDescriptorRef second,
                                  void *context)
{
    struct ordering *const ordering = context;
    char *const one = name_of(first);
    char *const two = name_of(second);
    int const order = ordering->descending ? strcmp(two, one) : strcmp(one, two);

    ordering->calls++;
    free(one);
    free(two);
    return order < 0 ? kCFCompareLessThan : order > 0 ? kCFCompareGreaterThan : kCFCompareEqualTo;
}

static void collected(const char *name, CFArrayRef queries, CFDictionaryRef options)
{
    line_begin("collection");
    put_word("case", name);
    put_names(CTFontCollectionCreateMatchingFontDescriptors(
                  CTFontCollectionCreateWithFontDescriptors(queries, options)),
              24);
    line_end();
}

static void sorted(const char *name, CTFontCollectionRef collection, bool descending)
{
    struct ordering ordering = {.descending = descending};
    CFArrayRef const descriptors = CTFontCollectionCreateMatchingFontDescriptorsSortedWithCallback(
        collection, by_name, &ordering);

    line_begin("collection-sorted");
    put_word("case", name);
    put_names(descriptors, 24);
    put_long("calls", ordering.calls);
    line_end();
}

static void collections(void)
{
    CTFontDescriptorRef const family = with(kCTFontFamilyNameAttribute, FAMILY);
    CTFontDescriptorRef const bold = with(kCTFontNameAttribute, CFSTR("ProbeSans-Bold"));
    CFArrayRef const repeated = array_of((const void *[]){family, family, bold}, 3);
    CFArrayRef const once = array_of((const void *[]){family}, 1);
    CTFontCollectionRef const ours = CTFontCollectionCreateWithFontDescriptors(once, NULL);

    collected("family", once, NULL);
    collected("family-family-bold", repeated, NULL);
    collected("family-family-bold-remove-duplicates", repeated,
              dictionary_of((const void *[]){kCTFontCollectionRemoveDuplicatesOption},
                            (const void *[]){kCFBooleanTrue}, 1));
    collected("family-family-bold-keep-duplicates", repeated,
              dictionary_of((const void *[]){kCTFontCollectionRemoveDuplicatesOption},
                            (const void *[]){kCFBooleanFalse}, 1));
    sorted("ascending-by-name", ours, false);
    sorted("descending-by-name", ours, true);
}

int main(int argc, char **argv)
{
    static struct scratch scratch;
    static const struct testfont_options from_data = {
        .family = "Probe Data",
        .postscript_name = "ProbeData-Regular",
    };

    probe_enter(argc, argv);
    scratch_open(&scratch);

    unmatched();
    read_attributes("unmatched", CTFontDescriptorCreateWithNameAndSize(ABSENT_NAME, 12), true);
    read_attributes("testfont", testfont_descriptor(&from_data), true);

    register_family(&scratch);
    read_attributes("registered", matched(CFSTR("ProbeSans-Regular")), true);
    read_attributes("system", matched(CFSTR("Helvetica")), false);
    localized("registered", matched(CFSTR("ProbeSans-Regular")));
    localized("system", matched(CFSTR("Helvetica")));
    matching();
    mandatory();
    descriptor_copies();
    creation();
    font_copies();
    collections();
    available();
    system_names();
    ui_fonts();

    unregister_family();
    scratch_close(&scratch);
    return 0;
}
