// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asks which pixel formats CGBitmapContextCreate accepts, what it chooses for the row
// length, what a new bitmap context holds and reports, how an image made from it relates
// to its memory, and which bytes each pixel format stores for one colour.

#include "../cg.h"

#define COUNT_OF(list) (sizeof(list) / sizeof((list)[0]))

static const char *const space_names[] = {
    "none",      "DeviceGray",         "GenericGrayGamma2_2", "DeviceRGB",  "SRGB",
    "DisplayP3", "ExtendedLinearSRGB", "DeviceCMYK",          "GenericLab",
};

// The caller releases the space; "none" is no space.
static CGColorSpaceRef space_called(const char *name)
{
    if (strcmp(name, "DeviceGray") == 0)
        return CGColorSpaceCreateDeviceGray();
    if (strcmp(name, "GenericGrayGamma2_2") == 0)
        return CGColorSpaceCreateWithName(kCGColorSpaceGenericGrayGamma2_2);
    if (strcmp(name, "DeviceRGB") == 0)
        return CGColorSpaceCreateDeviceRGB();
    if (strcmp(name, "SRGB") == 0)
        return CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (strcmp(name, "DisplayP3") == 0)
        return CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
    if (strcmp(name, "ExtendedLinearSRGB") == 0)
        return CGColorSpaceCreateWithName(kCGColorSpaceExtendedLinearSRGB);
    if (strcmp(name, "DeviceCMYK") == 0)
        return CGColorSpaceCreateDeviceCMYK();
    if (strcmp(name, "GenericLab") == 0)
        return CGColorSpaceCreateWithName(kCGColorSpaceGenericLab);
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

static const uint32_t orders[] = {
    kCGBitmapByteOrderDefault,  kCGBitmapByteOrder16Little, kCGBitmapByteOrder16Big,
    kCGBitmapByteOrder32Little, kCGBitmapByteOrder32Big,
};
static const char *const order_names[] = {"default", "16little", "16big", "32little", "32big"};

static size_t format_space;

// One colour space of the acceptance matrix. The refusals are logged to the standard
// error stream, which this child alone sends to /dev/null.
static void format_matrix(void)
{
    static const size_t depths[] = {1, 2, 4, 5, 8, 10, 16, 32};
    const char *name = space_names[format_space];
    CGColorSpaceRef space = space_called(name);
    unsigned tried = 0, made = 0;

    if (freopen("/dev/null", "w", stderr) == NULL)
        probe_note("format", "case=%s-stderr redirected=0", name);
    for (size_t d = 0; d < COUNT_OF(depths); d++)
        for (uint32_t alpha = 0; alpha < 8; alpha++)
            for (size_t o = 0; o < COUNT_OF(orders); o++)
                for (uint32_t real = 0; real < 2; real++) {
                    char reported[128];
                    uint32_t info =
                        alpha | orders[o] | (real ? (uint32_t)kCGBitmapFloatComponents : 0);
                    CGContextRef context =
                        CGBitmapContextCreate(NULL, 4, 4, depths[d], 0, space, info);

                    tried++;
                    if (context == NULL)
                        continue;
                    made++;
                    probe_note(
                        "format",
                        "case=%s-bpc%zu-alpha%u-%s-float%u bpc=%zu bpp=%zu row=%zu info=0x%x "
                        "alpha-info=%u data=%d space=%s",
                        name, depths[d], (unsigned)alpha, order_names[o], (unsigned)real,
                        CGBitmapContextGetBitsPerComponent(context),
                        CGBitmapContextGetBitsPerPixel(context),
                        CGBitmapContextGetBytesPerRow(context),
                        (unsigned)CGBitmapContextGetBitmapInfo(context),
                        (unsigned)CGBitmapContextGetAlphaInfo(context),
                        CGBitmapContextGetData(context) != NULL,
                        space_text(reported, sizeof(reported),
                                   CGBitmapContextGetColorSpace(context)));
                    CGContextRelease(context);
                }
    probe_note("format-count", "case=%s tried=%u made=%u", name, tried, made);
    CGColorSpaceRelease(space);
}

static void check_format(void)
{
    for (format_space = 0; format_space < COUNT_OF(space_names); format_space++)
        cg_child("format", space_names[format_space], format_matrix);
}

struct layout {
    const char *name;
    const char *space;
    size_t bits;
    size_t bytes;
    uint32_t info;
};

static void check_row(void)
{
    static const struct layout layouts[] = {
        {"rgba8", "SRGB", 8, 4, kCGImageAlphaPremultipliedLast},
        {"gray8", "GenericGrayGamma2_2", 8, 1, kCGImageAlphaNone},
        {"alpha8", "none", 8, 1, kCGImageAlphaOnly},
        {"rgba16", "SRGB", 16, 8, kCGImageAlphaPremultipliedLast},
        {"rgba-float32", "SRGB", 32, 16,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapFloatComponents},
    };

    for (size_t i = 0; i < COUNT_OF(layouts); i++) {
        CGColorSpaceRef space = space_called(layouts[i].space);
        for (size_t step = 1; step <= 43; step++) {
            size_t width = step <= 40 ? step : step == 41 ? 100 : step == 42 ? 1000 : 1001;
            CGContextRef context =
                CGBitmapContextCreate(NULL, width, 2, layouts[i].bits, 0, space, layouts[i].info);
            if (context == NULL)
                probe_note("row", "case=%s-w%zu made=0", layouts[i].name, width);
            else
                probe_note("row", "case=%s-w%zu made=1 row=%zu", layouts[i].name, width,
                           CGBitmapContextGetBytesPerRow(context));
            CGContextRelease(context);
        }
        CGColorSpaceRelease(space);
    }
}

// Caller memory for a 4 by 2 bitmap and a row length the caller names.
static void check_row_given(void)
{
    static const size_t rgba_rows[] = {0, 1, 12, 15, 16, 17, 18, 19, 20, 24, 32, 64};
    static const size_t gray_rows[] = {0, 3, 4, 5, 8};
    static const size_t deep_rows[] = {0, 31, 32, 33, 34, 36, 40};
    CGColorSpaceRef srgb = space_called("SRGB");
    CGColorSpaceRef gray = space_called("GenericGrayGamma2_2");
    uint8_t *memory = calloc(1, 1024);

    must(memory != NULL, "calloc");
    for (size_t i = 0; i < COUNT_OF(rgba_rows); i++) {
        CGContextRef context = CGBitmapContextCreate(memory, 4, 2, 8, rgba_rows[i], srgb,
                                                     kCGImageAlphaPremultipliedLast);
        probe_note("row-given", "case=rgba8-w4-row%zu made=%d row=%zu", rgba_rows[i],
                   context != NULL, context != NULL ? CGBitmapContextGetBytesPerRow(context) : 0);
        CGContextRelease(context);
    }
    for (size_t i = 0; i < COUNT_OF(gray_rows); i++) {
        CGContextRef context =
            CGBitmapContextCreate(memory, 4, 2, 8, gray_rows[i], gray, kCGImageAlphaNone);
        probe_note("row-given", "case=gray8-w4-row%zu made=%d row=%zu", gray_rows[i],
                   context != NULL, context != NULL ? CGBitmapContextGetBytesPerRow(context) : 0);
        CGContextRelease(context);
    }
    for (size_t i = 0; i < COUNT_OF(deep_rows); i++) {
        CGContextRef context = CGBitmapContextCreate(memory, 4, 2, 16, deep_rows[i], srgb,
                                                     kCGImageAlphaPremultipliedLast);
        probe_note("row-given", "case=rgba16-w4-row%zu made=%d row=%zu", deep_rows[i],
                   context != NULL, context != NULL ? CGBitmapContextGetBytesPerRow(context) : 0);
        CGContextRelease(context);
    }
    free(memory);
    CGColorSpaceRelease(gray);
    CGColorSpaceRelease(srgb);
}

static size_t size_width, size_height;
static const char *size_name;

// The memory of the context is never touched here.
static void size_case(void)
{
    CGColorSpaceRef srgb = space_called("SRGB");
    CGContextRef context = CGBitmapContextCreate(NULL, size_width, size_height, 8, 0, srgb,
                                                 kCGImageAlphaPremultipliedLast);

    if (context == NULL)
        probe_note("size", "case=%s made=0", size_name);
    else
        probe_note("size", "case=%s made=1 width=%zu height=%zu row=%zu data=%d", size_name,
                   CGBitmapContextGetWidth(context), CGBitmapContextGetHeight(context),
                   CGBitmapContextGetBytesPerRow(context), CGBitmapContextGetData(context) != NULL);
    CGContextRelease(context);
    CGColorSpaceRelease(srgb);
}

static void check_size(void)
{
    static const struct {
        const char *name;
        size_t width, height;
    } cases[] = {
        {"w0-h4", 0, 4},
        {"w4-h0", 4, 0},
        {"w0-h0", 0, 0},
        {"w1-h1", 1, 1},
        {"w2to30-h1", (size_t)1 << 30, 1},
        {"w1-h2to30", 1, (size_t)1 << 30},
    };

    for (size_t i = 0; i < COUNT_OF(cases); i++) {
        size_name = cases[i].name;
        size_width = cases[i].width;
        size_height = cases[i].height;
        cg_child("size", size_name, size_case);
    }
}

static void check_initial(void)
{
    char hex[64];
    CGColorSpaceRef srgb = space_called("SRGB");
    CGContextRef narrow =
        CGBitmapContextCreate(NULL, 4, 1, 8, 0, srgb, kCGImageAlphaPremultipliedLast);
    CGContextRef wide =
        CGBitmapContextCreate(NULL, 16, 1, 8, 0, srgb, kCGImageAlphaPremultipliedLast);
    const uint8_t *bytes = narrow != NULL ? CGBitmapContextGetData(narrow) : NULL;

    if (bytes == NULL)
        probe_note("initial", "case=rgba8-w4-h1 data=null");
    else
        probe_note("initial", "case=rgba8-w4-h1 row0=%s", cg_hex(hex, bytes, 16));
    bytes = wide != NULL ? CGBitmapContextGetData(wide) : NULL;
    if (bytes == NULL)
        probe_note("initial", "case=rgba8-w16-h1 data=null");
    else {
        int zero = 1;
        for (size_t i = 0; i < 64; i++)
            zero = zero && bytes[i] == 0;
        probe_note("initial", "case=rgba8-w16-h1 first-64-bytes-zero=%d", zero);
    }
    CGContextRelease(wide);
    CGContextRelease(narrow);
    CGColorSpaceRelease(srgb);
}

static int null_getter;
static const char *const null_getter_names[] = {
    "null-width",          "null-height",        "null-bits-per-component",
    "null-bits-per-pixel", "null-bytes-per-row", "null-color-space",
    "null-alpha-info",     "null-bitmap-info",   "null-data",
};

static void getter_of_null(void)
{
    const char *name = null_getter_names[null_getter];

    switch (null_getter) {
    case 0:
        probe_note("getters", "case=%s value=%zu", name, CGBitmapContextGetWidth(NULL));
        break;
    case 1:
        probe_note("getters", "case=%s value=%zu", name, CGBitmapContextGetHeight(NULL));
        break;
    case 2:
        probe_note("getters", "case=%s value=%zu", name, CGBitmapContextGetBitsPerComponent(NULL));
        break;
    case 3:
        probe_note("getters", "case=%s value=%zu", name, CGBitmapContextGetBitsPerPixel(NULL));
        break;
    case 4:
        probe_note("getters", "case=%s value=%zu", name, CGBitmapContextGetBytesPerRow(NULL));
        break;
    case 5:
        probe_note("getters", "case=%s value=%s", name,
                   CGBitmapContextGetColorSpace(NULL) == NULL ? "null" : "space");
        break;
    case 6:
        probe_note("getters", "case=%s value=%u", name,
                   (unsigned)CGBitmapContextGetAlphaInfo(NULL));
        break;
    case 7:
        probe_note("getters", "case=%s value=0x%x", name,
                   (unsigned)CGBitmapContextGetBitmapInfo(NULL));
        break;
    default:
        probe_note("getters", "case=%s value=%s", name,
                   CGBitmapContextGetData(NULL) == NULL ? "null" : "pointer");
        break;
    }
}

static void check_getters(void)
{
    char reported[128];
    CGColorSpaceRef p3 = space_called("DisplayP3");
    uint32_t info = (uint32_t)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little;
    uint8_t *memory = calloc(5, 40);

    must(memory != NULL, "calloc");
    CGContextRef context = CGBitmapContextCreate(memory, 7, 5, 8, 40, p3, info);
    if (context == NULL)
        probe_note("getters", "case=given-w7-h5-row40 made=0");
    else
        probe_note("getters",
                   "case=given-w7-h5-row40 made=1 width=%zu height=%zu bpc=%zu bpp=%zu row=%zu "
                   "info=0x%x passed-info=0x%x alpha-info=%u data=%s space=%s space-pointer=%s",
                   CGBitmapContextGetWidth(context), CGBitmapContextGetHeight(context),
                   CGBitmapContextGetBitsPerComponent(context),
                   CGBitmapContextGetBitsPerPixel(context), CGBitmapContextGetBytesPerRow(context),
                   (unsigned)CGBitmapContextGetBitmapInfo(context), (unsigned)info,
                   (unsigned)CGBitmapContextGetAlphaInfo(context),
                   CGBitmapContextGetData(context) == memory ? "same" : "different",
                   space_text(reported, sizeof(reported), CGBitmapContextGetColorSpace(context)),
                   CGBitmapContextGetColorSpace(context) == p3 ? "same" : "different");
    CGContextRelease(context);
    free(memory);
    CGColorSpaceRelease(p3);
    for (null_getter = 0; null_getter < (int)COUNT_OF(null_getter_names); null_getter++)
        cg_child("getters", null_getter_names[null_getter], getter_of_null);
}

static CGContextRef defaults_context;

static void defaults_current_point(void)
{
    char text[256];

    probe_note("defaults", "case=path-current-point-empty value=%s",
               cg_point(text, CGContextGetPathCurrentPoint(defaults_context)));
}

static void check_defaults(void)
{
    char text[256];
    CGColorSpaceRef srgb = space_called("SRGB");
    CGContextRef context =
        CGBitmapContextCreate(NULL, 10, 20, 8, 0, srgb, kCGImageAlphaPremultipliedLast);

    CGColorSpaceRelease(srgb);
    must(context != NULL, "rgba context");
    probe_note("defaults", "case=ctm value=%s", cg_transform(text, CGContextGetCTM(context)));
    probe_note("defaults", "case=user-space-to-device-space value=%s",
               cg_transform(text, CGContextGetUserSpaceToDeviceSpaceTransform(context)));
    probe_note("defaults", "case=clip-bounding-box value=%s",
               cg_rect(text, CGContextGetClipBoundingBox(context)));
    probe_note("defaults", "case=text-matrix value=%s",
               cg_transform(text, CGContextGetTextMatrix(context)));
    probe_note("defaults", "case=text-position value=%s",
               cg_point(text, CGContextGetTextPosition(context)));
    probe_note("defaults", "case=interpolation-quality value=%d",
               (int)CGContextGetInterpolationQuality(context));
    probe_note("defaults", "case=path-empty value=%d", (int)CGContextIsPathEmpty(context));
    probe_note("defaults", "case=path-bounding-box-empty value=%s",
               cg_rect(text, CGContextGetPathBoundingBox(context)));
    defaults_context = context;
    cg_child("defaults", "path-current-point-empty", defaults_current_point);
    CGContextRelease(context);
}

// The first pixel of what the image's data provider gives, or "null".
static const char *first_pixel(char text[16], CGImageRef image, const void *against,
                               const char **relation)
{
    CFDataRef data = image != NULL ? CGDataProviderCopyData(CGImageGetDataProvider(image)) : NULL;

    *relation = "null";
    if (data == NULL || CFDataGetLength(data) < 4) {
        snprintf(text, 16, "null");
    }
    else {
        cg_hex(text, CFDataGetBytePtr(data), 4);
        *relation = (const void *)CFDataGetBytePtr(data) == against ? "same" : "different";
    }
    if (data != NULL)
        CFRelease(data);
    return text;
}

static void image_of(const char *name, bool own_memory)
{
    char before[16], after[16], held_text[16], reported[128];
    const char *relation_before, *relation_after;
    CGColorSpaceRef srgb = space_called("SRGB");
    uint8_t *memory = own_memory ? calloc(3, 8) : NULL;
    CGContextRef context = CGBitmapContextCreate(memory, 2, 3, 8, own_memory ? 8 : 0, srgb,
                                                 kCGImageAlphaPremultipliedLast);

    must(context != NULL, "rgba context");
    CGContextSetRGBFillColor(context, 1, 0, 0, 1);
    CGContextFillRect(context, CGRectMake(0, 0, 2, 3));
    CGImageRef image = CGBitmapContextCreateImage(context);
    if (image == NULL) {
        probe_note("image", "case=%s image=null", name);
    }
    else {
        probe_note("image",
                   "case=%s-getters width=%zu height=%zu bpc=%zu bpp=%zu row=%zu info=0x%x "
                   "alpha-info=%u space=%s should-interpolate=%d intent=%d mask=%d "
                   "context-row=%zu",
                   name, CGImageGetWidth(image), CGImageGetHeight(image),
                   CGImageGetBitsPerComponent(image), CGImageGetBitsPerPixel(image),
                   CGImageGetBytesPerRow(image), (unsigned)CGImageGetBitmapInfo(image),
                   (unsigned)CGImageGetAlphaInfo(image),
                   space_text(reported, sizeof(reported), CGImageGetColorSpace(image)),
                   (int)CGImageGetShouldInterpolate(image), (int)CGImageGetRenderingIntent(image),
                   (int)CGImageIsMask(image), CGBitmapContextGetBytesPerRow(context));
        CFDataRef held = CGDataProviderCopyData(CGImageGetDataProvider(image));
        first_pixel(before, image, CGBitmapContextGetData(context), &relation_before);
        CGContextSetRGBFillColor(context, 0, 0, 1, 1);
        CGContextFillRect(context, CGRectMake(0, 0, 2, 3));
        first_pixel(after, image, CGBitmapContextGetData(context), &relation_after);
        if (held != NULL && CFDataGetLength(held) >= 4)
            cg_hex(held_text, CFDataGetBytePtr(held), 4);
        else
            snprintf(held_text, sizeof(held_text), "null");
        probe_note("image",
                   "case=%s-copy first-pixel-before=%s data-pointer-before=%s "
                   "first-pixel-after=%s data-pointer-after=%s earlier-copy-after=%s "
                   "context-first-pixel-after=%s",
                   name, before, relation_before, after, relation_after, held_text,
                   cg_hex(reported, CGBitmapContextGetData(context), 4));
        if (held != NULL)
            CFRelease(held);
        CGImageRef second = CGBitmapContextCreateImage(context);
        probe_note("image", "case=%s-second-image pointer=%s", name,
                   second == NULL    ? "null"
                   : second == image ? "same"
                                     : "different");
        CGImageRelease(second);
    }
    CGImageRelease(image);
    CGContextRelease(context);
    free(memory);
    CGColorSpaceRelease(srgb);
}

static void check_image(void)
{
    image_of("context-memory", false);
    image_of("caller-memory", true);
}

static void check_orientation(void)
{
    struct cg_canvas canvas = cg_canvas_rgba(2, 2);

    CGContextSetRGBFillColor(canvas.context, 1, 0, 0, 1);
    CGContextFillRect(canvas.context, CGRectMake(0, 0, 1, 1));
    for (size_t row = 0; row < 2; row++)
        for (size_t column = 0; column < 2; column++) {
            char hex[16];
            probe_note("orientation", "case=fill-0-0-1-1-row%zu-column%zu hex=%s", row, column,
                       cg_hex(hex, canvas.bytes + row * canvas.row + column * 4, 4));
        }
    cg_canvas_free(&canvas);
}

static struct {
    int calls;
    void *info;
    void *data;
} released;

static void release_memory(void *info, void *data)
{
    released.calls++;
    released.info = info;
    released.data = data;
}

static void check_with_data(void)
{
    static int token;
    CGColorSpaceRef srgb = space_called("SRGB");
    uint8_t *memory = calloc(4, 16);

    must(memory != NULL, "calloc");
    memset(&released, 0, sizeof(released));
    CGContextRef context = CGBitmapContextCreateWithData(
        memory, 4, 4, 8, 16, srgb, kCGImageAlphaPremultipliedLast, release_memory, &token);
    probe_note("with-data", "case=alone step=1-created made=%d calls=%d", context != NULL,
               released.calls);
    CGContextRelease(context);
    probe_note("with-data", "case=alone step=2-context-released calls=%d info=%s data=%s",
               released.calls, released.info == &token ? "same" : "different",
               released.data == memory ? "same" : "different");

    memset(&released, 0, sizeof(released));
    context = CGBitmapContextCreateWithData(memory, 4, 4, 8, 16, srgb,
                                            kCGImageAlphaPremultipliedLast, release_memory, &token);
    CGImageRef image = context != NULL ? CGBitmapContextCreateImage(context) : NULL;
    probe_note("with-data", "case=with-image step=1-image-made made=%d image=%d calls=%d",
               context != NULL, image != NULL, released.calls);
    CGContextRelease(context);
    probe_note("with-data", "case=with-image step=2-context-released calls=%d", released.calls);
    CGImageRelease(image);
    probe_note("with-data", "case=with-image step=3-image-released calls=%d", released.calls);

    memset(&released, 0, sizeof(released));
    context = CGBitmapContextCreateWithData(NULL, 4, 4, 8, 0, srgb, kCGImageAlphaPremultipliedLast,
                                            release_memory, &token);
    probe_note("with-data", "case=null-data step=1-created made=%d calls=%d", context != NULL,
               released.calls);
    CGContextRelease(context);
    probe_note("with-data", "case=null-data step=2-context-released calls=%d data=%s",
               released.calls, released.data == NULL ? "null" : "pointer");
    free(memory);
    CGColorSpaceRelease(srgb);
}

static void check_pixel_formats(void)
{
    static const struct layout layouts[] = {
        {"rgba8-premultiplied-last-default", "SRGB", 8, 4, kCGImageAlphaPremultipliedLast},
        {"rgba8-premultiplied-last-32little", "SRGB", 8, 4,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Little},
        {"rgba8-premultiplied-last-32big", "SRGB", 8, 4,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big},
        {"rgba8-premultiplied-first-default", "SRGB", 8, 4, kCGImageAlphaPremultipliedFirst},
        {"rgba8-premultiplied-first-32little", "SRGB", 8, 4,
         (uint32_t)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little},
        {"rgba8-premultiplied-first-32big", "SRGB", 8, 4,
         (uint32_t)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Big},
        {"rgba8-none-skip-last-default", "SRGB", 8, 4, kCGImageAlphaNoneSkipLast},
        {"rgba8-none-skip-last-32little", "SRGB", 8, 4,
         (uint32_t)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Little},
        {"rgba8-none-skip-last-32big", "SRGB", 8, 4,
         (uint32_t)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big},
        {"rgba8-none-skip-first-default", "SRGB", 8, 4, kCGImageAlphaNoneSkipFirst},
        {"rgba8-none-skip-first-32little", "SRGB", 8, 4,
         (uint32_t)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little},
        {"rgba8-none-skip-first-32big", "SRGB", 8, 4,
         (uint32_t)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Big},
        {"rgba16-premultiplied-last-default", "SRGB", 16, 8, kCGImageAlphaPremultipliedLast},
        {"rgba16-premultiplied-last-16little", "SRGB", 16, 8,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder16Little},
        {"rgba16-premultiplied-last-16big", "SRGB", 16, 8,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder16Big},
        {"rgba16-none-skip-last-default", "SRGB", 16, 8, kCGImageAlphaNoneSkipLast},
        {"rgba-float32-premultiplied-last-default", "SRGB", 32, 16,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapFloatComponents},
        {"rgba-float32-premultiplied-last-32little", "SRGB", 32, 16,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapFloatComponents |
             kCGBitmapByteOrder32Little},
        {"rgba-float32-premultiplied-last-32big", "SRGB", 32, 16,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapFloatComponents |
             kCGBitmapByteOrder32Big},
        {"rgba-float32-none-skip-last-default", "SRGB", 32, 16,
         (uint32_t)kCGImageAlphaNoneSkipLast | kCGBitmapFloatComponents},
        {"rgba-float16-premultiplied-last-default", "SRGB", 16, 8,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapFloatComponents},
        {"rgba-float16-premultiplied-last-16little", "SRGB", 16, 8,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapFloatComponents |
             kCGBitmapByteOrder16Little},
        {"rgba-float16-premultiplied-last-16big", "SRGB", 16, 8,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapFloatComponents |
             kCGBitmapByteOrder16Big},
        {"gray8-none", "GenericGrayGamma2_2", 8, 1, kCGImageAlphaNone},
        {"gray8-premultiplied-last", "GenericGrayGamma2_2", 8, 2, kCGImageAlphaPremultipliedLast},
        {"gray16-none-default", "GenericGrayGamma2_2", 16, 2, kCGImageAlphaNone},
        {"gray16-none-16little", "GenericGrayGamma2_2", 16, 2,
         (uint32_t)kCGImageAlphaNone | kCGBitmapByteOrder16Little},
        {"gray16-none-16big", "GenericGrayGamma2_2", 16, 2,
         (uint32_t)kCGImageAlphaNone | kCGBitmapByteOrder16Big},
        {"gray-float32-none-default", "GenericGrayGamma2_2", 32, 4,
         (uint32_t)kCGImageAlphaNone | kCGBitmapFloatComponents},
        {"gray-float32-none-32little", "GenericGrayGamma2_2", 32, 4,
         (uint32_t)kCGImageAlphaNone | kCGBitmapFloatComponents | kCGBitmapByteOrder32Little},
        {"alpha8-only", "none", 8, 1, kCGImageAlphaOnly},
    };
    CGColorRef color = CGColorCreateSRGB(1.0, 0.5, 0.25, 0.5);

    must(color != NULL, "sRGB colour");
    for (size_t i = 0; i < COUNT_OF(layouts); i++) {
        char hex[64];
        CGColorSpaceRef space = space_called(layouts[i].space);
        CGContextRef context =
            CGBitmapContextCreate(NULL, 1, 1, layouts[i].bits, 0, space, layouts[i].info);
        const uint8_t *bytes = context != NULL ? CGBitmapContextGetData(context) : NULL;

        if (bytes == NULL) {
            probe_note("pixel-formats", "case=%s made=%d", layouts[i].name, context != NULL);
        }
        else {
            size_t count = CGBitmapContextGetBitsPerPixel(context) / 8;
            if (count > 16)
                count = 16;
            memset(CGBitmapContextGetData(context), 0, count);
            CGContextSetFillColorWithColor(context, color);
            CGContextFillRect(context, CGRectMake(0, 0, 1, 1));
            probe_note("pixel-formats", "case=%s made=1 bpp=%zu info=0x%x hex=%s", layouts[i].name,
                       CGBitmapContextGetBitsPerPixel(context),
                       (unsigned)CGBitmapContextGetBitmapInfo(context), cg_hex(hex, bytes, count));
        }
        CGContextRelease(context);
        CGColorSpaceRelease(space);
    }
    CGColorRelease(color);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    check_format();
    check_row();
    check_row_given();
    check_size();
    check_initial();
    check_getters();
    check_defaults();
    check_image();
    check_orientation();
    check_with_data();
    check_pixel_formats();
    return 0;
}
