// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asks what the named colour spaces are (name, model, components, flags, size of the
// ICC data), what a CGColor keeps of the components it is given, which numbers colour
// matching between spaces gives, the transfer curves, and which bytes an 8-bit bitmap
// stores for a colour of a given space.

#include "../cg.h"

struct named_space {
    const char *name;
    const CFStringRef *constant;
};

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
static const struct named_space named_spaces[] = {
    {"SRGB", &kCGColorSpaceSRGB},
    {"DisplayP3", &kCGColorSpaceDisplayP3},
    {"ExtendedSRGB", &kCGColorSpaceExtendedSRGB},
    {"LinearSRGB", &kCGColorSpaceLinearSRGB},
    {"ExtendedLinearSRGB", &kCGColorSpaceExtendedLinearSRGB},
    {"GenericGrayGamma2_2", &kCGColorSpaceGenericGrayGamma2_2},
    {"LinearGray", &kCGColorSpaceLinearGray},
    {"ExtendedGray", &kCGColorSpaceExtendedGray},
    {"ExtendedLinearGray", &kCGColorSpaceExtendedLinearGray},
    {"GenericRGBLinear", &kCGColorSpaceGenericRGBLinear},
    {"GenericCMYK", &kCGColorSpaceGenericCMYK},
    {"GenericXYZ", &kCGColorSpaceGenericXYZ},
    {"GenericLab", &kCGColorSpaceGenericLab},
    {"ACESCGLinear", &kCGColorSpaceACESCGLinear},
    {"AdobeRGB1998", &kCGColorSpaceAdobeRGB1998},
    {"DCIP3", &kCGColorSpaceDCIP3},
    {"ITUR_709", &kCGColorSpaceITUR_709},
    {"ROMMRGB", &kCGColorSpaceROMMRGB},
    {"ITUR_2020", &kCGColorSpaceITUR_2020},
    {"ExtendedDisplayP3", &kCGColorSpaceExtendedDisplayP3},
    {"ExtendedLinearDisplayP3", &kCGColorSpaceExtendedLinearDisplayP3},
    {"ExtendedITUR_2020", &kCGColorSpaceExtendedITUR_2020},
    {"ExtendedLinearITUR_2020", &kCGColorSpaceExtendedLinearITUR_2020},
    {"LinearDisplayP3", &kCGColorSpaceLinearDisplayP3},
    {"LinearITUR_2020", &kCGColorSpaceLinearITUR_2020},
    {"ITUR_2100_PQ", &kCGColorSpaceITUR_2100_PQ},
    {"ITUR_2100_HLG", &kCGColorSpaceITUR_2100_HLG},
    {"DisplayP3_HLG", &kCGColorSpaceDisplayP3_HLG},
    {"DisplayP3_PQ", &kCGColorSpaceDisplayP3_PQ},
    {"GenericGray", &kCGColorSpaceGenericGray},
    {"GenericRGB", &kCGColorSpaceGenericRGB},
};
#pragma clang diagnostic pop

#define NAMED_COUNT (sizeof(named_spaces) / sizeof(named_spaces[0]))

static const char *const made_spaces[] = {
    "DeviceRGB", "DeviceGray", "DeviceCMYK",     "Pattern",
    "Indexed",   "Lab",        "CalibratedGray", "CalibratedRGB",
};

#define MADE_COUNT (sizeof(made_spaces) / sizeof(made_spaces[0]))

// A space by the short name used in the case names: a constant of the table above, or
// one of the spaces that a function makes. The caller releases it.
static CGColorSpaceRef space_called(const char *name)
{
    static const CGFloat d50[3] = {0.9642, 1.0, 0.8249};
    static const CGFloat d65[3] = {0.9505, 1.0, 1.089};
    static const CGFloat black[3] = {0.0, 0.0, 0.0};
    static const CGFloat range[4] = {-128.0, 127.0, -128.0, 127.0};
    static const CGFloat gamma[3] = {2.2, 2.2, 2.2};
    static const CGFloat matrix[9] = {0.4124, 0.2126, 0.0193, 0.3576, 0.7152,
                                      0.1192, 0.1805, 0.0722, 0.9505};
    static const unsigned char table[6] = {255, 0, 0, 0, 0, 255};

    for (size_t i = 0; i < NAMED_COUNT; i++)
        if (strcmp(name, named_spaces[i].name) == 0)
            return CGColorSpaceCreateWithName(*named_spaces[i].constant);
    if (strcmp(name, "DeviceRGB") == 0)
        return CGColorSpaceCreateDeviceRGB();
    if (strcmp(name, "DeviceGray") == 0)
        return CGColorSpaceCreateDeviceGray();
    if (strcmp(name, "DeviceCMYK") == 0)
        return CGColorSpaceCreateDeviceCMYK();
    if (strcmp(name, "Pattern") == 0)
        return CGColorSpaceCreatePattern(NULL);
    if (strcmp(name, "Indexed") == 0) {
        CGColorSpaceRef base = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGColorSpaceRef indexed = CGColorSpaceCreateIndexed(base, 1, table);
        CGColorSpaceRelease(base);
        return indexed;
    }
    if (strcmp(name, "Lab") == 0)
        return CGColorSpaceCreateLab(d50, black, range);
    if (strcmp(name, "CalibratedGray") == 0)
        return CGColorSpaceCreateCalibratedGray(d65, black, 2.2);
    if (strcmp(name, "CalibratedRGB") == 0)
        return CGColorSpaceCreateCalibratedRGB(d65, black, gamma, matrix);
    return NULL;
}

// The name a space reports, "(null)" when it reports none and "none" for no space.
static const char *space_text(char *text, size_t size, CGColorSpaceRef space)
{
    if (space == NULL) {
        snprintf(text, size, "none");
        return text;
    }
    CFStringRef name = CGColorSpaceCopyName(space);
    cg_string(text, size, name);
    if (name != NULL)
        CFRelease(name);
    return text;
}

// Components as "a,b,c". `text` has room for 256 characters, which is nine numbers.
static const char *list_text(char text[256], const CGFloat *values, size_t count)
{
    size_t used = 0;

    text[0] = '\0';
    if (values == NULL) {
        snprintf(text, 256, "(null)");
        return text;
    }
    for (size_t i = 0; i < count && i < 9; i++) {
        char number[32];
        used += (size_t)snprintf(text + used, 256 - used, "%s%s", i ? "," : "",
                                 cg_num(number, values[i]));
    }
    return text;
}

static const char *subject_name;
static CGColorSpaceRef subject;

static void space_identity(void)
{
    char copied[128], got[128], base[128];
    CGColorSpaceRef under = CGColorSpaceGetBaseColorSpace(subject);

    space_text(copied, sizeof(copied), subject);
    cg_string(got, sizeof(got), CGColorSpaceGetName(subject));
    if (under != NULL)
        space_text(base, sizeof(base), under);
    probe_note("space", "case=%s copy-name=%s get-name=%s model=%d components=%zu base=%s%s",
               subject_name, copied, got, (int)CGColorSpaceGetModel(subject),
               CGColorSpaceGetNumberOfComponents(subject), under != NULL ? "space:" : "null",
               under != NULL ? base : "");
}

static void space_flags(void)
{
    int hdr;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    hdr = CGColorSpaceIsHDR(subject);
#pragma clang diagnostic pop
    probe_note("space-flags",
               "case=%s wide-gamut=%d extended-range=%d supports-output=%d is-hdr=%d pq-based=%d "
               "hlg-based=%d itur-2100-tf=%d",
               subject_name, (int)CGColorSpaceIsWideGamutRGB(subject),
               (int)CGColorSpaceUsesExtendedRange(subject),
               (int)CGColorSpaceSupportsOutput(subject), hdr, (int)CGColorSpaceIsPQBased(subject),
               (int)CGColorSpaceIsHLGBased(subject), (int)CGColorSpaceUsesITUR_2100TF(subject));
}

// Only the length of the ICC data is printed, never its bytes.
static void space_icc(void)
{
    CFDataRef icc = CGColorSpaceCopyICCData(subject);

    if (icc == NULL) {
        probe_note("space-icc", "case=%s icc-length=null", subject_name);
        return;
    }
    probe_note("space-icc", "case=%s icc-length=%ld", subject_name, (long)CFDataGetLength(icc));
    CFRelease(icc);
}

static void space_one(const char *name, const CFStringRef *constant)
{
    char text[128];
    CGColorSpaceRef again;

    subject_name = name;
    subject = space_called(name);
    again = space_called(name);
    probe_note("space-made", "case=%s made=%d constant=%s again=%s", name, subject != NULL,
               constant != NULL ? cg_string(text, sizeof(text), *constant) : "-",
               subject == NULL    ? "null"
               : again == subject ? "same"
                                  : "different");
    if (subject != NULL) {
        cg_child("space", name, space_identity);
        cg_child("space-flags", name, space_flags);
        cg_child("space-icc", name, space_icc);
    }
    CGColorSpaceRelease(again);
    CGColorSpaceRelease(subject);
    subject = NULL;
}

static void check_space(void)
{
    for (size_t i = 0; i < NAMED_COUNT; i++)
        space_one(named_spaces[i].name, named_spaces[i].constant);
    for (size_t i = 0; i < MADE_COUNT; i++)
        space_one(made_spaces[i], NULL);
}

static void color_line(const char *check, const char *name, CGColorRef color)
{
    char list[256], alpha[32], space[128];

    if (color == NULL) {
        probe_note(check, "case=%s color=null", name);
        return;
    }
    size_t count = CGColorGetNumberOfComponents(color);
    probe_note(check, "case=%s count=%zu components=%s alpha=%s space=%s", name, count,
               list_text(list, CGColorGetComponents(color), count),
               cg_num(alpha, CGColorGetAlpha(color)),
               space_text(space, sizeof(space), CGColorGetColorSpace(color)));
}

static void color_in(const char *name, const char *space_name, const CGFloat *components)
{
    CGColorSpaceRef space = space_called(space_name);
    CGColorRef color = CGColorCreate(space, components);

    color_line("color", name, color);
    CGColorRelease(color);
    CGColorSpaceRelease(space);
}

static void color_nan(void)
{
    static const CGFloat components[4] = {NAN, 0.5, NAN, NAN};

    color_in("create-srgb-nan", "SRGB", components);
    color_in("create-extended-srgb-nan", "ExtendedSRGB", components);
}

static void color_null_space(void)
{
    static const CGFloat components[4] = {0.1, 0.2, 0.3, 0.4};
    CGColorRef color = CGColorCreate(NULL, components);

    color_line("color", "create-null-space", color);
    CGColorRelease(color);
}

static void check_color(void)
{
    static const CGFloat plain[4] = {0.25, 0.5, 0.75, 0.5};
    static const CGFloat outside[4] = {-0.5, 1.5, 2.0, 1.0};
    static const CGFloat alpha_above[4] = {0.25, 0.5, 0.75, 1.5};
    static const CGFloat alpha_below[4] = {0.25, 0.5, 0.75, -0.5};
    static const CGFloat gray[2] = {0.25, 0.5};
    static const CGFloat gray_outside[2] = {1.5, 1.0};
    static const CGFloat cmyk[5] = {0.1, 0.2, 0.3, 0.4, 0.5};
    CGColorRef color;
    CGColorRef copy;

    color_in("create-srgb", "SRGB", plain);
    color_in("create-display-p3", "DisplayP3", plain);
    color_in("create-device-rgb", "DeviceRGB", plain);
    color_in("create-device-gray", "DeviceGray", gray);
    color_in("create-device-cmyk", "DeviceCMYK", cmyk);
    color_in("create-srgb-outside", "SRGB", outside);
    color_in("create-extended-srgb-outside", "ExtendedSRGB", outside);
    color_in("create-device-rgb-outside", "DeviceRGB", outside);
    color_in("create-srgb-alpha-above", "SRGB", alpha_above);
    color_in("create-srgb-alpha-below", "SRGB", alpha_below);
    color_in("create-extended-srgb-alpha-above", "ExtendedSRGB", alpha_above);
    color_in("create-gray-outside", "GenericGrayGamma2_2", gray_outside);
    color_in("create-extended-gray-outside", "ExtendedGray", gray_outside);
    cg_child("color", "create-nan", color_nan);
    cg_child("color", "create-null-space", color_null_space);

    color = CGColorCreateGenericGray(0.25, 0.5);
    color_line("color", "generic-gray", color);
    CGColorRelease(color);
    color = CGColorCreateGenericRGB(0.25, 0.5, 0.75, 0.5);
    color_line("color", "generic-rgb", color);
    CGColorRelease(color);
    color = CGColorCreateGenericCMYK(0.1, 0.2, 0.3, 0.4, 0.5);
    color_line("color", "generic-cmyk", color);
    CGColorRelease(color);
    color = CGColorCreateSRGB(0.25, 0.5, 0.75, 0.5);
    color_line("color", "srgb", color);
    CGColorRelease(color);
    color = CGColorCreateGenericGrayGamma2_2(0.25, 0.5);
    color_line("color", "generic-gray-gamma-2-2", color);
    CGColorRelease(color);
    color = CGColorCreateSRGB(-0.5, 1.5, 2.0, 1.5);
    color_line("color", "srgb-outside", color);
    CGColorRelease(color);
    color = CGColorCreateGenericRGB(-0.5, 1.5, 2.0, 1.5);
    color_line("color", "generic-rgb-outside", color);
    CGColorRelease(color);
    color = CGColorCreateGenericGray(1.5, -0.5);
    color_line("color", "generic-gray-outside", color);
    CGColorRelease(color);

    // A constant colour is not owned by the caller.
    color_line("color", "constant-black", CGColorGetConstantColor(kCGColorBlack));
    color_line("color", "constant-white", CGColorGetConstantColor(kCGColorWhite));
    color_line("color", "constant-clear", CGColorGetConstantColor(kCGColorClear));
    probe_note("color", "case=constant-black-twice pointer=%s",
               CGColorGetConstantColor(kCGColorBlack) == CGColorGetConstantColor(kCGColorBlack)
                   ? "same"
                   : "different");

    color = CGColorCreateSRGB(0.25, 0.5, 0.75, 0.5);
    copy = CGColorCreateCopyWithAlpha(color, 0.125);
    color_line("color", "copy-with-alpha", copy);
    color_line("color", "copy-with-alpha-source-after", color);
    CGColorRelease(copy);
    copy = CGColorCreateCopyWithAlpha(color, 2.0);
    color_line("color", "copy-with-alpha-above", copy);
    CGColorRelease(copy);
    copy = CGColorCreateCopyWithAlpha(color, -1.0);
    color_line("color", "copy-with-alpha-below", copy);
    CGColorRelease(copy);
    copy = CGColorCreateCopyWithAlpha(color, 0.5);
    probe_note("color", "case=copy-with-same-alpha pointer=%s",
               copy == color ? "same" : "different");
    CGColorRelease(copy);
    CGColorRelease(color);
}

struct swatch {
    const char *name;
    CGFloat values[5];
};

static const struct swatch rgb_swatches[] = {
    {"black", {0.0, 0.0, 0.0, 1.0, 0.0}},
    {"white", {1.0, 1.0, 1.0, 1.0, 0.0}},
    {"red", {1.0, 0.0, 0.0, 1.0, 0.0}},
    {"green", {0.0, 1.0, 0.0, 1.0, 0.0}},
    {"blue", {0.0, 0.0, 1.0, 1.0, 0.0}},
    {"cyan", {0.0, 1.0, 1.0, 1.0, 0.0}},
    {"magenta", {1.0, 0.0, 1.0, 1.0, 0.0}},
    {"yellow", {1.0, 1.0, 0.0, 1.0, 0.0}},
    {"grey", {0.5, 0.5, 0.5, 1.0, 0.0}},
    {"quarters", {0.25, 0.5, 0.75, 1.0, 0.0}},
    {"dark", {0.1, 0.2, 0.3, 1.0, 0.0}},
    {"orange", {0.9, 0.6, 0.1, 1.0, 0.0}},
    {"quarters-half-alpha", {0.25, 0.5, 0.75, 0.5, 0.0}},
};

static const struct swatch gray_swatches[] = {
    {"g0", {0.0, 1.0, 0.0, 0.0, 0.0}},   {"g25", {0.25, 1.0, 0.0, 0.0, 0.0}},
    {"g50", {0.5, 1.0, 0.0, 0.0, 0.0}},  {"g75", {0.75, 1.0, 0.0, 0.0, 0.0}},
    {"g100", {1.0, 1.0, 0.0, 0.0, 0.0}}, {"g50-half-alpha", {0.5, 0.5, 0.0, 0.0, 0.0}},
};

static const struct swatch cmyk_swatches[] = {
    {"c0000", {0.0, 0.0, 0.0, 0.0, 1.0}}, {"c0001", {0.0, 0.0, 0.0, 1.0, 1.0}},
    {"c0010", {0.0, 0.0, 1.0, 0.0, 1.0}}, {"c0011", {0.0, 0.0, 1.0, 1.0, 1.0}},
    {"c0100", {0.0, 1.0, 0.0, 0.0, 1.0}}, {"c0101", {0.0, 1.0, 0.0, 1.0, 1.0}},
    {"c0110", {0.0, 1.0, 1.0, 0.0, 1.0}}, {"c0111", {0.0, 1.0, 1.0, 1.0, 1.0}},
    {"c1000", {1.0, 0.0, 0.0, 0.0, 1.0}}, {"c1001", {1.0, 0.0, 0.0, 1.0, 1.0}},
    {"c1010", {1.0, 0.0, 1.0, 0.0, 1.0}}, {"c1011", {1.0, 0.0, 1.0, 1.0, 1.0}},
    {"c1100", {1.0, 1.0, 0.0, 0.0, 1.0}}, {"c1101", {1.0, 1.0, 0.0, 1.0, 1.0}},
    {"c1110", {1.0, 1.0, 1.0, 0.0, 1.0}}, {"c1111", {1.0, 1.0, 1.0, 1.0, 1.0}},
    {"mixed", {0.2, 0.4, 0.6, 0.1, 1.0}},
};

#define COUNT_OF(list) (sizeof(list) / sizeof((list)[0]))

static const char *const intent_names[] = {"default", "absolute", "relative", "perceptual",
                                           "saturation"};
static const CGColorRenderingIntent intents[] = {
    kCGRenderingIntentDefault,
    kCGRenderingIntentAbsoluteColorimetric,
    kCGRenderingIntentRelativeColorimetric,
    kCGRenderingIntentPerceptual,
    kCGRenderingIntentSaturation,
};

static struct {
    const char *source;
    const char *destination;
    size_t intent;
    const struct swatch *swatches;
    size_t count;
} pair;

static void match_pair(void)
{
    CGColorSpaceRef source = space_called(pair.source);
    CGColorSpaceRef destination = space_called(pair.destination);

    for (size_t i = 0; i < pair.count; i++) {
        char list[256];
        CGColorRef color = CGColorCreate(source, pair.swatches[i].values);
        CGColorRef matched = color == NULL ? NULL
                                           : CGColorCreateCopyByMatchingToColorSpace(
                                                 destination, intents[pair.intent], color, NULL);

        if (matched == NULL)
            probe_note("match", "case=%s-%s-%s-%s out=null source-made=%d", pair.source,
                       pair.destination, intent_names[pair.intent], pair.swatches[i].name,
                       color != NULL);
        else
            probe_note("match", "case=%s-%s-%s-%s out=%s", pair.source, pair.destination,
                       intent_names[pair.intent], pair.swatches[i].name,
                       list_text(list, CGColorGetComponents(matched),
                                 CGColorGetNumberOfComponents(matched)));
        CGColorRelease(matched);
        CGColorRelease(color);
    }
    CGColorSpaceRelease(destination);
    CGColorSpaceRelease(source);
}

static void match(const char *source, const char *destination, size_t intent,
                  const struct swatch *swatches, size_t count)
{
    char name[128];

    pair.source = source;
    pair.destination = destination;
    pair.intent = intent;
    pair.swatches = swatches;
    pair.count = count;
    snprintf(name, sizeof(name), "%s-%s-%s", source, destination, intent_names[intent]);
    cg_child("match", name, match_pair);
}

static void check_match(void)
{
    static const char *const from_rgb[][2] = {
        {"SRGB", "LinearSRGB"},
        {"LinearSRGB", "SRGB"},
        {"SRGB", "ExtendedLinearSRGB"},
        {"DisplayP3", "ExtendedSRGB"},
        {"SRGB", "GenericGrayGamma2_2"},
        {"SRGB", "LinearGray"},
        {"DeviceRGB", "SRGB"},
        {"SRGB", "DeviceRGB"},
        {"SRGB", "DeviceGray"},
        {"SRGB", "AdobeRGB1998"},
        {"SRGB", "ITUR_709"},
        {"SRGB", "ITUR_2020"},
        {"SRGB", "ROMMRGB"},
        {"SRGB", "GenericLab"},
        {"SRGB", "GenericXYZ"},
        {"SRGB", "DeviceCMYK"},
        {"SRGB", "GenericCMYK"},
        {"GenericRGB", "SRGB"},
    };
    static const char *const from_gray[][2] = {
        {"GenericGrayGamma2_2", "SRGB"},
        {"LinearGray", "SRGB"},
        {"DeviceGray", "SRGB"},
        {"DeviceGray", "GenericGrayGamma2_2"},
    };

    for (size_t intent = 0; intent < COUNT_OF(intents); intent++) {
        match("SRGB", "DisplayP3", intent, rgb_swatches, COUNT_OF(rgb_swatches));
        match("DisplayP3", "SRGB", intent, rgb_swatches, COUNT_OF(rgb_swatches));
    }
    for (size_t i = 0; i < COUNT_OF(from_rgb); i++)
        match(from_rgb[i][0], from_rgb[i][1], 0, rgb_swatches, COUNT_OF(rgb_swatches));
    for (size_t i = 0; i < COUNT_OF(from_gray); i++)
        match(from_gray[i][0], from_gray[i][1], 0, gray_swatches, COUNT_OF(gray_swatches));
    match("DeviceCMYK", "SRGB", 0, cmyk_swatches, COUNT_OF(cmyk_swatches));
}

// The transfer curve between two spaces with the same primaries: the first component
// of k/32 in every colour component.
static void ramp(const char *from, const char *to)
{
    CGColorSpaceRef source = space_called(from);
    CGColorSpaceRef destination = space_called(to);
    size_t count = source != NULL ? CGColorSpaceGetNumberOfComponents(source) : 0;

    for (int k = 0; k <= 32; k++) {
        char in[32], out[32];
        CGFloat values[5] = {1.0, 1.0, 1.0, 1.0, 1.0};
        for (size_t i = 0; i < count && i < 4; i++)
            values[i] = k / 32.0;
        CGColorRef color = CGColorCreate(source, values);
        CGColorRef matched = color == NULL
                                 ? NULL
                                 : CGColorCreateCopyByMatchingToColorSpace(
                                       destination, kCGRenderingIntentDefault, color, NULL);
        const CGFloat *result = matched != NULL ? CGColorGetComponents(matched) : NULL;

        if (result == NULL)
            probe_note("ramp", "case=%s-%s-%d in=%s out=null", from, to, k, cg_num(in, k / 32.0));
        else
            probe_note("ramp", "case=%s-%s-%d in=%s out=%s", from, to, k, cg_num(in, k / 32.0),
                       cg_num(out, result[0]));
        CGColorRelease(matched);
        CGColorRelease(color);
    }
    CGColorSpaceRelease(destination);
    CGColorSpaceRelease(source);
}

static void check_ramp(void)
{
    ramp("GenericGrayGamma2_2", "LinearGray");
    ramp("LinearGray", "GenericGrayGamma2_2");
    ramp("SRGB", "LinearSRGB");
    ramp("LinearSRGB", "SRGB");
    ramp("DisplayP3", "LinearDisplayP3");
    ramp("LinearDisplayP3", "DisplayP3");
}

// Fills the one pixel of `canvas`, cleared first, with a colour of the space called
// `space_name` and prints the bytes stored.
static void draw(const char *name, struct cg_canvas *canvas, const char *space_name,
                 const CGFloat *components)
{
    char hex[16];
    CGColorSpaceRef space = space_called(space_name);
    CGColorRef color = CGColorCreate(space, components);

    cg_canvas_clear(canvas);
    if (color != NULL) {
        CGContextSetFillColorWithColor(canvas->context, color);
        CGContextFillRect(canvas->context, CGRectMake(0, 0, 1, 1));
    }
    probe_note("draw8", "case=%s color-made=%d hex=%s", name, color != NULL,
               cg_hex(hex, canvas->bytes, canvas->pixel));
    CGColorRelease(color);
    CGColorSpaceRelease(space);
}

static struct cg_canvas canvas_in(const char *space_name, size_t pixel, uint32_t info)
{
    CGColorSpaceRef space = space_called(space_name);
    struct cg_canvas canvas = cg_canvas_make(1, 1, pixel, space, info);

    CGColorSpaceRelease(space);
    must(canvas.context != NULL, "one pixel context");
    return canvas;
}

static void check_draw8(void)
{
    static const int exact[] = {0, 1, 2, 127, 128, 254, 255};
    static const int between[] = {0, 100, 200};
    static const double parts[] = {0.49, 0.5, 0.51};
    static const char *const part_names[] = {"49", "50", "51"};
    static const double alphas[] = {0.0, 1.0 / 255.0, 0.25, 0.5, 0.75, 254.0 / 255.0, 1.0};
    static const char *const alpha_names[] = {"0", "1of255", "25", "50", "75", "254of255", "1"};
    static const size_t few[] = {1, 2, 3, 4, 7, 8, 9, 10, 11};
    uint32_t rgba = (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
    struct cg_canvas srgb = cg_canvas_rgba(1, 1);
    struct cg_canvas p3 = canvas_in("DisplayP3", 4, rgba);
    struct cg_canvas gray = canvas_in("GenericGrayGamma2_2", 1, kCGImageAlphaNone);
    struct cg_canvas linear_gray = canvas_in("LinearGray", 1, kCGImageAlphaNone);
    char name[128];

    for (size_t i = 0; i < COUNT_OF(exact); i++) {
        CGFloat v = exact[i] / 255.0;
        CGFloat values[4] = {v, v, v, 1.0};
        snprintf(name, sizeof(name), "srgb-to-srgb-%dof255", exact[i]);
        draw(name, &srgb, "SRGB", values);
    }
    for (size_t i = 0; i < COUNT_OF(between); i++)
        for (size_t j = 0; j < COUNT_OF(parts); j++) {
            CGFloat v = (between[i] + parts[j]) / 255.0;
            CGFloat values[4] = {v, v, v, 1.0};
            snprintf(name, sizeof(name), "srgb-to-srgb-%d.%sof255", between[i], part_names[j]);
            draw(name, &srgb, "SRGB", values);
        }
    for (size_t i = 0; i < COUNT_OF(few); i++) {
        const struct swatch *swatch = &rgb_swatches[few[i]];
        snprintf(name, sizeof(name), "p3-to-srgb-%s", swatch->name);
        draw(name, &srgb, "DisplayP3", swatch->values);
        snprintf(name, sizeof(name), "srgb-to-p3-%s", swatch->name);
        draw(name, &p3, "SRGB", swatch->values);
        snprintf(name, sizeof(name), "device-rgb-to-srgb-%s", swatch->name);
        draw(name, &srgb, "DeviceRGB", swatch->values);
        snprintf(name, sizeof(name), "srgb-to-gray-%s", swatch->name);
        draw(name, &gray, "SRGB", swatch->values);
        snprintf(name, sizeof(name), "srgb-to-linear-gray-%s", swatch->name);
        draw(name, &linear_gray, "SRGB", swatch->values);
    }
    for (int k = 0; k <= 8; k++) {
        CGFloat values[2] = {k / 8.0, 1.0};
        snprintf(name, sizeof(name), "gray-to-srgb-%dof8", k);
        draw(name, &srgb, "GenericGrayGamma2_2", values);
        snprintf(name, sizeof(name), "linear-gray-to-srgb-%dof8", k);
        draw(name, &srgb, "LinearGray", values);
        snprintf(name, sizeof(name), "device-gray-to-srgb-%dof8", k);
        draw(name, &srgb, "DeviceGray", values);
        snprintf(name, sizeof(name), "gray-to-gray-%dof8", k);
        draw(name, &gray, "GenericGrayGamma2_2", values);
        snprintf(name, sizeof(name), "gray-to-linear-gray-%dof8", k);
        draw(name, &linear_gray, "GenericGrayGamma2_2", values);
    }
    for (size_t i = 0; i < COUNT_OF(alphas); i++) {
        CGFloat values[4] = {1.0, 0.5, 0.25, alphas[i]};
        snprintf(name, sizeof(name), "srgb-alpha-%s", alpha_names[i]);
        draw(name, &srgb, "SRGB", values);
    }
    cg_canvas_free(&linear_gray);
    cg_canvas_free(&gray);
    cg_canvas_free(&p3);
    cg_canvas_free(&srgb);
}

static void intent_null_space(void)
{
    CGColorRef color = CGColorCreateSRGB(0.25, 0.5, 0.75, 1.0);
    CGColorRef matched =
        CGColorCreateCopyByMatchingToColorSpace(NULL, kCGRenderingIntentDefault, color, NULL);

    color_line("intent", "null-space", matched);
    CGColorRelease(matched);
    CGColorRelease(color);
}

static void intent_null_color(void)
{
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorRef matched =
        CGColorCreateCopyByMatchingToColorSpace(space, kCGRenderingIntentDefault, NULL, NULL);

    color_line("intent", "null-color", matched);
    CGColorRelease(matched);
    CGColorSpaceRelease(space);
}

static void intent_pattern(void)
{
    CGColorSpaceRef space = CGColorSpaceCreatePattern(NULL);
    CGColorRef color = CGColorCreateSRGB(0.25, 0.5, 0.75, 1.0);
    CGColorRef matched =
        CGColorCreateCopyByMatchingToColorSpace(space, kCGRenderingIntentDefault, color, NULL);

    color_line("intent", "pattern-destination", matched);
    CGColorRelease(matched);
    CGColorRelease(color);
    CGColorSpaceRelease(space);
}

static void check_intent(void)
{
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef p3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
    CGColorRef color = CGColorCreateSRGB(0.25, 0.5, 0.75, 1.0);
    CGColorRef matched =
        CGColorCreateCopyByMatchingToColorSpace(p3, kCGRenderingIntentDefault, color, NULL);
    CGColorRef unchanged =
        CGColorCreateCopyByMatchingToColorSpace(srgb, kCGRenderingIntentDefault, color, NULL);

    probe_note("intent", "case=space-of-matched made=%d space-pointer=%s", matched != NULL,
               matched == NULL                       ? "null"
               : CGColorGetColorSpace(matched) == p3 ? "same"
                                                     : "different");
    probe_note("intent", "case=source-space-pointer pointer=%s",
               CGColorGetColorSpace(color) == srgb ? "same" : "different");
    probe_note("intent", "case=match-to-own-space made=%d color-pointer=%s", unchanged != NULL,
               unchanged == color ? "same" : "different");
    color_line("intent", "match-to-own-space-value", unchanged);
    CGColorRelease(unchanged);
    CGColorRelease(matched);
    CGColorRelease(color);
    CGColorSpaceRelease(p3);
    CGColorSpaceRelease(srgb);
    cg_child("intent", "null-space", intent_null_space);
    cg_child("intent", "null-color", intent_null_color);
    cg_child("intent", "pattern-destination", intent_pattern);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    check_space();
    check_color();
    check_match();
    check_ramp();
    check_draw8();
    check_intent();
    return 0;
}
