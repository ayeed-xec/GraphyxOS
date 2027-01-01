// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asks what CGImage accepts and what drawing an image stores: which parameter sets
// CGImageCreate takes, exact bytes for 1:1 draws between pixel formats, decode arrays,
// masks, crops, the interpolation kernels when scaling up and down, edges, rotation,
// tiling and colour matching between spaces.

#include "../cg.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define RGBA_LAST ((uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big)

static CGColorSpaceRef srgb, gray, p3;

struct quality_name {
    CGInterpolationQuality quality;
    const char *name;
};

static const struct quality_name qualities[] = {
    {kCGInterpolationDefault, "default"}, {kCGInterpolationNone, "none"},
    {kCGInterpolationLow, "low"},         {kCGInterpolationMedium, "medium"},
    {kCGInterpolationHigh, "high"},
};

// An image over a private copy of `bytes`.
static CGImageRef image_full(size_t width, size_t height, size_t component, size_t pixel,
                             size_t row, CGColorSpaceRef space, uint32_t info, const uint8_t *bytes,
                             size_t length, const CGFloat *decode, CGColorRenderingIntent intent)
{
    CFDataRef data = CFDataCreate(NULL, bytes, (CFIndex)length);
    must(data != NULL, "image data");
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    must(provider != NULL, "image provider");
    CGImageRef image = CGImageCreate(width, height, component, pixel, row, space, info, provider,
                                     decode, true, intent);
    CGDataProviderRelease(provider);
    CFRelease(data);
    return image;
}

static CGImageRef image_of(size_t width, size_t height, size_t component, size_t pixel, size_t row,
                           CGColorSpaceRef space, uint32_t info, const uint8_t *bytes)
{
    return image_full(width, height, component, pixel, row, space, info, bytes, height * row, NULL,
                      kCGRenderingIntentDefault);
}

static CGImageRef rgba_image(size_t width, size_t height, const uint8_t *bytes)
{
    CGImageRef image = image_of(width, height, 8, 32, width * 4, srgb, RGBA_LAST, bytes);
    must(image != NULL, "rgba image");
    return image;
}

static CGImageRef gray_image(size_t width, size_t height, const uint8_t *bytes)
{
    CGImageRef image =
        image_of(width, height, 8, 8, width, gray, (uint32_t)kCGImageAlphaNone, bytes);
    must(image != NULL, "gray image");
    return image;
}

static struct cg_canvas gray_canvas(size_t width, size_t height)
{
    struct cg_canvas canvas = cg_canvas_make(width, height, 1, gray, (uint32_t)kCGImageAlphaNone);
    must(canvas.context != NULL, "gray context");
    return canvas;
}

static CGRect rect_of(const struct cg_canvas *canvas)
{
    return CGRectMake(0, 0, (CGFloat)canvas->width, (CGFloat)canvas->height);
}

static void draw(struct cg_canvas *canvas, CGImageRef image, CGRect rect,
                 CGInterpolationQuality quality)
{
    CGContextSaveGState(canvas->context);
    CGContextSetInterpolationQuality(canvas->context, quality);
    CGContextDrawImage(canvas->context, rect, image);
    CGContextRestoreGState(canvas->context);
}

// Sixteen distinct premultiplied pixels, alpha from 255 down to 60.
static void sample(uint8_t bytes[64])
{
    for (unsigned i = 0; i < 16; i++) {
        const unsigned alpha = 255 - i * 13;
        bytes[4 * i + 0] = (uint8_t)((i * 17 + 5) % (alpha + 1));
        bytes[4 * i + 1] = (uint8_t)((i * 29 + 7) % (alpha + 1));
        bytes[4 * i + 2] = (uint8_t)((i * 53 + 3) % (alpha + 1));
        bytes[4 * i + 3] = (uint8_t)alpha;
    }
}

static void note_row(const char *check, const char *name, const uint8_t *bytes, size_t count)
{
    char text[2 * 256 + 1];
    must(count <= 256, "row length");
    probe_note(check, "case=%s hex=%s", name, cg_hex(text, bytes, count));
}

// ---- create ----

struct space_name {
    CGColorSpaceRef space;
    const char *name;
    size_t components;
};

static struct space_name create_spaces[4];
static CGDataProviderRef create_provider;
static unsigned tried, made;

static void try_create(const char *suffix, size_t width, size_t height, size_t component,
                       size_t pixel, size_t row, size_t space, uint32_t info, const CGFloat *decode,
                       bool interpolate, CGColorRenderingIntent intent)
{
    char name[64];
    CGImageRef image =
        CGImageCreate(width, height, component, pixel, row, create_spaces[space].space, info,
                      create_provider, decode, interpolate, intent);
    tried++;
    if (image == NULL)
        return;
    made++;
    CFStringRef space_text = CGColorSpaceCopyName(CGImageGetColorSpace(image));
    probe_note("create",
               "case=%zux%zu-c%zu-p%zu-r%zu-%s-i%x%s width=%zu height=%zu bits-per-component=%zu "
               "bits-per-pixel=%zu bytes-per-row=%zu bitmap-info=0x%x alpha-info=%u is-mask=%d "
               "interpolate=%d intent=%d space-name=%s",
               width, height, component, pixel, row, create_spaces[space].name, info, suffix,
               CGImageGetWidth(image), CGImageGetHeight(image), CGImageGetBitsPerComponent(image),
               CGImageGetBitsPerPixel(image), CGImageGetBytesPerRow(image),
               (unsigned)CGImageGetBitmapInfo(image), (unsigned)CGImageGetAlphaInfo(image),
               CGImageIsMask(image), CGImageGetShouldInterpolate(image),
               (int)CGImageGetRenderingIntent(image), cg_string(name, sizeof(name), space_text));
    if (space_text != NULL)
        CFRelease(space_text);
    CGImageRelease(image);
}

static size_t exact_row(size_t width, size_t pixel)
{
    return (width * pixel + 7) / 8;
}

static void create_body(void)
{
    static const size_t depths[] = {1, 2, 4, 8, 16, 32};
    static const uint32_t orders[] = {kCGBitmapByteOrder16Little, kCGBitmapByteOrder32Little,
                                      kCGBitmapByteOrder16Big, kCGBitmapByteOrder32Big};
    static const uint32_t some_alphas[] = {kCGImageAlphaNone, kCGImageAlphaPremultipliedLast,
                                           kCGImageAlphaPremultipliedFirst,
                                           kCGImageAlphaNoneSkipFirst};
    static const CGFloat decode_rgba[8] = {0, 1, 0, 1, 0, 1, 0, 1};
    static const CGFloat decode_gray[2] = {1, 0};
    static uint8_t bytes[4096];

    // Refusals are logged to stderr, many hundred times here: they are not recorded.
    if (freopen("/dev/null", "w", stderr) == NULL)
        probe_note("create", "case=stderr-redirect done=0");
    create_spaces[0] = (struct space_name){CGColorSpaceCreateDeviceGray(), "device-gray", 1};
    create_spaces[1] = (struct space_name){srgb, "srgb", 3};
    create_spaces[2] = (struct space_name){CGColorSpaceCreateDeviceCMYK(), "device-cmyk", 4};
    create_spaces[3] = (struct space_name){NULL, "null", 1};
    create_provider = CGDataProviderCreateWithData(NULL, bytes, sizeof(bytes), NULL);
    must(create_provider != NULL, "create provider");

    // Every depth, alpha info and space, with bits per pixel for the colour components
    // alone, for one more component, 32, and one bit short.
    for (size_t d = 0; d < COUNT(depths); d++)
        for (uint32_t alpha = 0; alpha < 8; alpha++)
            for (size_t s = 0; s < 4; s++) {
                const size_t n = create_spaces[s].components;
                const size_t pixels[4] = {depths[d] * n, depths[d] * (n + 1), 32,
                                          depths[d] * n - 1};
                for (size_t p = 0; p < 4; p++) {
                    bool seen = pixels[p] == 0;
                    for (size_t q = 0; q < p; q++)
                        seen = seen || pixels[q] == pixels[p];
                    if (!seen)
                        try_create("", 2, 2, depths[d], pixels[p], exact_row(2, pixels[p]), s,
                                   alpha, NULL, true, kCGRenderingIntentDefault);
                }
            }

    // Byte orders and the float flag.
    for (size_t d = 3; d < COUNT(depths); d++)
        for (size_t s = 0; s < 2; s++)
            for (size_t a = 0; a < COUNT(some_alphas); a++) {
                const size_t n =
                    create_spaces[s].components + (some_alphas[a] != kCGImageAlphaNone);
                const size_t pixel = depths[d] * n;
                for (size_t o = 0; o < COUNT(orders); o++)
                    for (uint32_t f = 0; f < 2; f++)
                        try_create("", 2, 2, depths[d], pixel, exact_row(2, pixel), s,
                                   some_alphas[a] | orders[o] | (f ? kCGBitmapFloatComponents : 0),
                                   NULL, true, kCGRenderingIntentDefault);
                try_create("", 2, 2, depths[d], pixel, exact_row(2, pixel), s,
                           some_alphas[a] | kCGBitmapFloatComponents, NULL, true,
                           kCGRenderingIntentDefault);
            }

    // Five bits a component in 16 bits a pixel.
    for (size_t a = 0; a < COUNT(some_alphas); a++) {
        try_create("", 2, 2, 5, 16, 4, 1, some_alphas[a], NULL, true, kCGRenderingIntentDefault);
        try_create("", 2, 2, 5, 16, 4, 1, some_alphas[a] | kCGBitmapByteOrder16Little, NULL, true,
                   kCGRenderingIntentDefault);
        try_create("", 2, 2, 5, 16, 4, 1, some_alphas[a] | kCGBitmapByteOrder16Big, NULL, true,
                   kCGRenderingIntentDefault);
    }

    // Bytes per row: none, one short, exact plus one, plus three, double.
    {
        static const struct {
            size_t component, pixel, space;
            uint32_t info;
        } formats[] = {
            {8, 8, 0, kCGImageAlphaNone},
            {8, 32, 1, kCGImageAlphaPremultipliedLast},
            {16, 64, 1, kCGImageAlphaPremultipliedLast},
            {1, 1, 0, kCGImageAlphaNone},
        };
        for (size_t f = 0; f < COUNT(formats); f++) {
            const size_t exact = exact_row(3, formats[f].pixel);
            const size_t rows[5] = {0, exact - 1, exact + 1, exact + 3, exact * 2};
            for (size_t r = 0; r < 5; r++) {
                bool seen = false;
                for (size_t q = 0; q < r; q++)
                    seen = seen || rows[q] == rows[r];
                if (!seen)
                    try_create("", 3, 2, formats[f].component, formats[f].pixel, rows[r],
                               formats[f].space, formats[f].info, NULL, true,
                               kCGRenderingIntentDefault);
            }
        }
    }

    // Empty sizes, a decode array, no interpolation, another intent.
    try_create("", 0, 2, 8, 32, 8, 1, kCGImageAlphaPremultipliedLast, NULL, true,
               kCGRenderingIntentDefault);
    try_create("", 2, 0, 8, 32, 8, 1, kCGImageAlphaPremultipliedLast, NULL, true,
               kCGRenderingIntentDefault);
    try_create("", 0, 0, 8, 32, 0, 1, kCGImageAlphaPremultipliedLast, NULL, true,
               kCGRenderingIntentDefault);
    try_create("-decode", 2, 2, 8, 32, 8, 1, kCGImageAlphaPremultipliedLast, decode_rgba, true,
               kCGRenderingIntentDefault);
    try_create("-decode", 2, 2, 8, 8, 2, 0, kCGImageAlphaNone, decode_gray, true,
               kCGRenderingIntentDefault);
    try_create("-no-interpolate", 2, 2, 8, 32, 8, 1, kCGImageAlphaPremultipliedLast, NULL, false,
               kCGRenderingIntentDefault);
    try_create("-perceptual", 2, 2, 8, 32, 8, 1, kCGImageAlphaPremultipliedLast, NULL, true,
               kCGRenderingIntentPerceptual);
    try_create("-saturation", 2, 2, 8, 32, 8, 1, kCGImageAlphaPremultipliedLast, NULL, true,
               kCGRenderingIntentSaturation);

    probe_note("create-count", "case=all tried=%u made=%u", tried, made);
    CGDataProviderRelease(create_provider);
    CGColorSpaceRelease(create_spaces[0].space);
    CGColorSpaceRelease(create_spaces[2].space);
}

static void create_null_provider(void)
{
    CGImageRef image = CGImageCreate(2, 2, 8, 32, 8, srgb, (uint32_t)kCGImageAlphaPremultipliedLast,
                                     NULL, NULL, true, kCGRenderingIntentDefault);
    probe_note("create", "case=provider-null made=%d", image != NULL);
    CGImageRelease(image);
}

// ---- provider-short ----

static CGImageRef short_image;

static void provider_short_draw(void)
{
    struct cg_canvas canvas = cg_canvas_rgba(4, 4);
    draw(&canvas, short_image, rect_of(&canvas), kCGInterpolationDefault);
    cg_canvas_rows("provider-short", "drawn", &canvas);
    cg_canvas_free(&canvas);
}

// A 4x4 image of 16 bytes a row over 40 bytes (two and a half rows), every byte 0xc0.
static void provider_short(void)
{
    uint8_t bytes[40];
    memset(bytes, 0xc0, sizeof(bytes));
    short_image = image_full(4, 4, 8, 32, 16, srgb, RGBA_LAST, bytes, sizeof(bytes), NULL,
                             kCGRenderingIntentDefault);
    probe_note("provider-short", "case=create made=%d", short_image != NULL);
    if (short_image != NULL)
        cg_child("provider-short", "drawn", provider_short_draw);
    CGImageRelease(short_image);
}

// ---- draw-exact ----

static void draw_exact(void)
{
    uint8_t bytes[64];
    sample(bytes);
    CGImageRef image = rgba_image(4, 4, bytes);

    for (size_t y = 0; y < 4; y++) {
        char name[32];
        snprintf(name, sizeof(name), "source-row%zu", y);
        note_row("draw-exact", name, bytes + 16 * y, 16);
    }
    {
        struct cg_canvas canvas = cg_canvas_rgba(4, 4);
        draw(&canvas, image, rect_of(&canvas), kCGInterpolationDefault);
        probe_note("draw-exact", "case=rgba-to-rgba equal=%d top-row-is-image-row=%s",
                   memcmp(canvas.bytes, bytes, 64) == 0,
                   memcmp(canvas.bytes, bytes, 16) == 0        ? "first"
                   : memcmp(canvas.bytes, bytes + 48, 16) == 0 ? "last"
                                                               : "other");
        cg_canvas_rows("draw-exact", "rgba-to-rgba", &canvas);
        cg_canvas_free(&canvas);
    }
    {
        struct cg_canvas canvas = cg_canvas_make(
            4, 4, 4, srgb, (uint32_t)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
        must(canvas.context != NULL, "bgra context");
        draw(&canvas, image, rect_of(&canvas), kCGInterpolationDefault);
        cg_canvas_rows("draw-exact", "rgba-to-bgra", &canvas);
        cg_canvas_free(&canvas);
    }
    CGImageRelease(image);

    // Not premultiplied: what is stored after premultiplying.
    {
        static const uint8_t plain[2][64] = {
            {255, 128, 64,  128, 255, 255, 255, 1,   255, 255, 255, 2,   255, 255, 255, 127,
             255, 255, 255, 128, 255, 255, 255, 129, 255, 255, 255, 254, 255, 255, 255, 255,
             1,   1,   1,   255, 1,   1,   1,   254, 1,   1,   1,   128, 1,   1,   1,   127,
             2,   2,   2,   128, 3,   3,   3,   128, 254, 254, 254, 254, 128, 128, 128, 128},
            {127, 127, 127, 127, 129, 129, 129, 129, 200, 100, 50,  200, 10, 20, 30, 40,
             255, 0,   0,   64,  0,   255, 0,   191, 64,  64,  64,  64,  1,  2,  3,  4,
             253, 253, 253, 1,   253, 253, 253, 3,   100, 100, 100, 100, 50, 50, 50, 250,
             255, 128, 64,  0,   128, 128, 128, 0,   77,  77,  77,  77,  33, 66, 99, 133},
        };
        static const uint32_t infos[2] = {(uint32_t)kCGImageAlphaLast | kCGBitmapByteOrder32Big,
                                          (uint32_t)kCGImageAlphaFirst | kCGBitmapByteOrder32Big};
        static const char *const names[2][3] = {
            {"alpha-last", "alpha-last-source0", "alpha-last-source1"},
            {"alpha-first", "alpha-first-source0", "alpha-first-source1"}};
        // Alpha-first reads the same bytes as A, R, G, B.
        for (size_t i = 0; i < 2; i++) {
            struct cg_canvas canvas = cg_canvas_rgba(16, 2);
            CGImageRef other = image_of(16, 2, 8, 32, 64, srgb, infos[i], plain[0]);
            probe_note("draw-exact", "case=%s-made made=%d", names[i][0], other != NULL);
            note_row("draw-exact", names[i][1], plain[0], 64);
            note_row("draw-exact", names[i][2], plain[1], 64);
            if (other != NULL) {
                draw(&canvas, other, rect_of(&canvas), kCGInterpolationDefault);
                cg_canvas_rows("draw-exact", names[i][0], &canvas);
            }
            CGImageRelease(other);
            cg_canvas_free(&canvas);
        }
    }

    // The skipped byte holds other values than 255.
    {
        static const uint8_t skip[16] = {255, 128, 64, 0,  255, 128, 64, 128,
                                         10,  20,  30, 77, 0,   0,   0,  255};
        struct cg_canvas canvas = cg_canvas_rgba(4, 1);
        CGImageRef other =
            image_of(4, 1, 8, 32, 16, srgb,
                     (uint32_t)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big, skip);
        probe_note("draw-exact", "case=skip-last-made made=%d", other != NULL);
        note_row("draw-exact", "skip-last-source", skip, 16);
        if (other != NULL) {
            draw(&canvas, other, rect_of(&canvas), kCGInterpolationDefault);
            cg_canvas_rows("draw-exact", "skip-last", &canvas);
        }
        CGImageRelease(other);
        cg_canvas_free(&canvas);
    }

    // Gray 2.2 and device gray into sRGB.
    {
        static const uint8_t values[8] = {0, 1, 64, 127, 128, 200, 254, 255};
        CGColorSpaceRef device = CGColorSpaceCreateDeviceGray();
        CGColorSpaceRef spaces[2] = {gray, device};
        static const char *const names[2] = {"gray22-to-rgba", "device-gray-to-rgba"};
        note_row("draw-exact", "gray-source", values, 8);
        for (size_t i = 0; i < 2; i++) {
            struct cg_canvas canvas = cg_canvas_rgba(8, 1);
            CGImageRef other =
                image_of(8, 1, 8, 8, 8, spaces[i], (uint32_t)kCGImageAlphaNone, values);
            if (other != NULL) {
                draw(&canvas, other, rect_of(&canvas), kCGInterpolationDefault);
                cg_canvas_rows("draw-exact", names[i], &canvas);
            }
            else {
                probe_note("draw-exact", "case=%s made=0", names[i]);
            }
            CGImageRelease(other);
            cg_canvas_free(&canvas);
        }
        CGColorSpaceRelease(device);
    }

    // One bit a pixel: 1, 0, 1, 1, 0, 0, 1, 0.
    {
        static const uint8_t bits[1] = {0xb2};
        struct cg_canvas canvas = gray_canvas(8, 1);
        CGImageRef other = image_of(8, 1, 1, 1, 1, gray, (uint32_t)kCGImageAlphaNone, bits);
        probe_note("draw-exact", "case=gray1-made made=%d", other != NULL);
        if (other != NULL) {
            draw(&canvas, other, rect_of(&canvas), kCGInterpolationDefault);
            cg_canvas_rows("draw-exact", "gray1", &canvas);
        }
        CGImageRelease(other);
        cg_canvas_free(&canvas);
    }

    // Sixteen bits to eight.
    {
        static const uint16_t words[16] = {0x0000, 0x00ff, 0x0100, 0x7fff, 0x8000, 0xffff,
                                           0x0080, 0x0081, 0x017f, 0x0180, 0x0181, 0x80ff,
                                           0xfeff, 0xff00, 0xff7f, 0xff80};
        static const struct {
            uint32_t order;
            bool little;
            const char *name;
        } orders[3] = {
            {kCGBitmapByteOrder16Little, true, "gray16-little"},
            {kCGBitmapByteOrder16Big, false, "gray16-big"},
            {kCGBitmapByteOrderDefault, false, "gray16-default-order-big-bytes"},
        };
        probe_note("draw-exact",
                   "case=gray16-source words=0000,00ff,0100,7fff,8000,ffff,0080,0081,017f,0180,"
                   "0181,80ff,feff,ff00,ff7f,ff80");
        for (size_t o = 0; o < 3; o++) {
            uint8_t raw[32];
            struct cg_canvas canvas = gray_canvas(16, 1);
            for (size_t i = 0; i < 16; i++) {
                raw[2 * i + (orders[o].little ? 0 : 1)] = (uint8_t)(words[i] & 255);
                raw[2 * i + (orders[o].little ? 1 : 0)] = (uint8_t)(words[i] >> 8);
            }
            CGImageRef other = image_of(16, 1, 16, 16, 32, gray,
                                        (uint32_t)kCGImageAlphaNone | orders[o].order, raw);
            if (other != NULL) {
                draw(&canvas, other, rect_of(&canvas), kCGInterpolationDefault);
                cg_canvas_rows("draw-exact", orders[o].name, &canvas);
            }
            else {
                probe_note("draw-exact", "case=%s made=0", orders[o].name);
            }
            CGImageRelease(other);
            cg_canvas_free(&canvas);
        }
    }

    // Five bits a component: red<<10 | green<<5 | blue, in little-endian 16-bit words.
    // The ramp has blue = k for pixel k; the list is 0000, 7fff, 001f, 03e0, 7c00, 0421,
    // 4210, 8000.
    {
        static const uint16_t list[8] = {0x0000, 0x7fff, 0x001f, 0x03e0,
                                         0x7c00, 0x0421, 0x4210, 0x8000};
        const uint32_t info = (uint32_t)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder16Little;
        uint8_t raw[64];
        for (unsigned k = 0; k < 32; k++) {
            raw[2 * k] = (uint8_t)k;
            raw[2 * k + 1] = 0;
        }
        for (int pass = 0; pass < 2; pass++) {
            const size_t width = pass == 0 ? 32 : 8;
            const char *name = pass == 0 ? "rgb555-blue-ramp" : "rgb555-list";
            struct cg_canvas canvas = cg_canvas_rgba(width, 1);
            if (pass == 1)
                for (size_t i = 0; i < 8; i++) {
                    raw[2 * i] = (uint8_t)(list[i] & 255);
                    raw[2 * i + 1] = (uint8_t)(list[i] >> 8);
                }
            CGImageRef other = image_of(width, 1, 5, 16, width * 2, srgb, info, raw);
            if (other != NULL) {
                draw(&canvas, other, rect_of(&canvas), kCGInterpolationDefault);
                cg_canvas_rows("draw-exact", name, &canvas);
            }
            else {
                probe_note("draw-exact", "case=%s made=0", name);
            }
            CGImageRelease(other);
            cg_canvas_free(&canvas);
        }
    }
}

// ---- decode ----

static void decode(void)
{
    static const uint8_t values[4] = {0, 64, 128, 255};
    static const CGFloat arrays[4][2] = {{0, 1}, {1, 0}, {0, 0.5}, {0.25, 0.75}};
    static const char *const names[5] = {"decode-0-1", "decode-1-0", "decode-0-half",
                                         "decode-quarter-three-quarters", "decode-null"};
    note_row("decode", "source", values, 4);
    for (size_t i = 0; i < 5; i++) {
        struct cg_canvas canvas = gray_canvas(4, 1);
        CGImageRef image = image_full(4, 1, 8, 8, 4, gray, (uint32_t)kCGImageAlphaNone, values, 4,
                                      i < 4 ? arrays[i] : NULL, kCGRenderingIntentDefault);
        if (image != NULL) {
            draw(&canvas, image, rect_of(&canvas), kCGInterpolationDefault);
            cg_canvas_rows("decode", names[i], &canvas);
        }
        else {
            probe_note("decode", "case=%s made=0", names[i]);
        }
        CGImageRelease(image);
        cg_canvas_free(&canvas);
    }
}

// ---- mask ----

static CGImageRef mask_of(const uint8_t values[4], const CGFloat *decode_array)
{
    CFDataRef data = CFDataCreate(NULL, values, 4);
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    CGImageRef mask = CGImageMaskCreate(4, 1, 8, 8, 4, provider, decode_array, false);
    CGDataProviderRelease(provider);
    CFRelease(data);
    return mask;
}

static void mask_draw(const char *name, CGImageRef image, bool white)
{
    static const CGFloat red[4] = {1, 0, 0, 1};
    struct cg_canvas canvas = cg_canvas_rgba(4, 1);
    CGColorRef color = CGColorCreate(srgb, red);

    if (image == NULL) {
        probe_note("mask", "case=%s made=0", name);
    }
    else {
        if (white)
            memset(canvas.bytes, 255, 16);
        CGContextSetFillColorWithColor(canvas.context, color);
        draw(&canvas, image, rect_of(&canvas), kCGInterpolationDefault);
        cg_canvas_rows("mask", name, &canvas);
    }
    CGColorRelease(color);
    cg_canvas_free(&canvas);
}

static void mask(void)
{
    static const uint8_t values[4] = {0, 64, 128, 255};
    static const CGFloat inverted[2] = {1, 0};
    static const uint8_t blue[16] = {0, 0, 255, 255, 0, 0, 255, 255,
                                     0, 0, 255, 255, 0, 0, 255, 255};
    static const uint8_t colours[16] = {255, 0,  0,  255, 0,   255, 0,   255,
                                        10,  20, 30, 255, 200, 200, 200, 255};
    static const CGFloat range[6] = {0, 20, 0, 40, 0, 40};
    CGColorSpaceRef device = CGColorSpaceCreateDeviceGray();
    CGImageRef stencil = mask_of(values, NULL);
    CGImageRef stencil_inverted = mask_of(values, inverted);
    CGImageRef gray_mask = image_of(4, 1, 8, 8, 4, device, (uint32_t)kCGImageAlphaNone, values);
    CGImageRef image = image_of(
        4, 1, 8, 32, 16, srgb, (uint32_t)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big, blue);
    CGImageRef plain =
        image_of(4, 1, 8, 32, 16, srgb,
                 (uint32_t)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big, colours);
    CGImageRef with_alpha = rgba_image(4, 1, colours);

    note_row("mask", "mask-source", values, 4);
    if (stencil != NULL)
        probe_note("mask",
                   "case=mask-getters is-mask=%d bits-per-pixel=%zu bitmap-info=0x%x "
                   "alpha-info=%u space=%d",
                   CGImageIsMask(stencil), CGImageGetBitsPerPixel(stencil),
                   (unsigned)CGImageGetBitmapInfo(stencil), (unsigned)CGImageGetAlphaInfo(stencil),
                   CGImageGetColorSpace(stencil) != NULL);
    // A mask drawn with a red fill colour.
    mask_draw("stencil-red-over-white", stencil, true);
    mask_draw("stencil-red-over-clear", stencil, false);
    mask_draw("stencil-decode-1-0-red-over-white", stencil_inverted, true);

    // An opaque blue image with a mask, and with a gray image used as the mask.
    if (image != NULL && stencil != NULL) {
        CGImageRef masked = CGImageCreateWithMask(image, stencil);
        mask_draw("image-with-mask-over-white", masked, true);
        mask_draw("image-with-mask-over-clear", masked, false);
        if (masked != NULL)
            probe_note("mask", "case=image-with-mask-getters alpha-info=%u is-mask=%d",
                       (unsigned)CGImageGetAlphaInfo(masked), CGImageIsMask(masked));
        CGImageRelease(masked);
    }
    if (image != NULL && gray_mask != NULL) {
        CGImageRef masked = CGImageCreateWithMask(image, gray_mask);
        mask_draw("image-with-gray-image-over-white", masked, true);
        mask_draw("image-with-gray-image-over-clear", masked, false);
        CGImageRelease(masked);
    }

    // Masking colours: red 0..20, green 0..40, blue 0..40 on pixels (255,0,0),
    // (0,255,0), (10,20,30), (200,200,200).
    if (plain != NULL) {
        CGImageRef masked = CGImageCreateWithMaskingColors(plain, range);
        mask_draw("masking-colors-over-clear", masked, false);
        mask_draw("masking-colors-over-white", masked, true);
        CGImageRelease(masked);
    }
    {
        CGImageRef masked = CGImageCreateWithMaskingColors(with_alpha, range);
        probe_note("mask", "case=masking-colors-image-with-alpha made=%d", masked != NULL);
        CGImageRelease(masked);
    }

    CGImageRelease(with_alpha);
    CGImageRelease(plain);
    CGImageRelease(image);
    CGImageRelease(gray_mask);
    CGImageRelease(stencil_inverted);
    CGImageRelease(stencil);
    CGColorSpaceRelease(device);
}

// ---- crop ----

// An 8x8 opaque image: the pixel in column x of row y (row 0 first in memory) is
// (16x, 16y, x + 8y, 255).
static CGImageRef grid_image(void)
{
    uint8_t bytes[256];
    for (unsigned y = 0; y < 8; y++)
        for (unsigned x = 0; x < 8; x++) {
            uint8_t *pixel = bytes + 4 * (y * 8 + x);
            pixel[0] = (uint8_t)(16 * x);
            pixel[1] = (uint8_t)(16 * y);
            pixel[2] = (uint8_t)(x + 8 * y);
            pixel[3] = 255;
        }
    return rgba_image(8, 8, bytes);
}

static void crop_one(CGImageRef image, const char *name, CGRect rect)
{
    char text[256], first[9] = "none";
    CGImageRef part = CGImageCreateWithImageInRect(image, rect);

    if (part == NULL) {
        probe_note("crop", "case=%s rect=%s made=0", name, cg_rect(text, rect));
        return;
    }
    const size_t width = CGImageGetWidth(part), height = CGImageGetHeight(part);
    if (width >= 1 && width <= 64 && height >= 1 && height <= 64) {
        struct cg_canvas canvas = cg_canvas_rgba(width, height);
        draw(&canvas, part, rect_of(&canvas), kCGInterpolationNone);
        cg_hex(first, canvas.bytes, 4);
        cg_canvas_free(&canvas);
    }
    probe_note("crop",
               "case=%s rect=%s made=1 same-image=%d width=%zu height=%zu bytes-per-row=%zu "
               "bits-per-pixel=%zu provider=%s top-left-pixel=%s",
               name, cg_rect(text, rect), part == image, width, height, CGImageGetBytesPerRow(part),
               CGImageGetBitsPerPixel(part),
               CGImageGetDataProvider(part) == CGImageGetDataProvider(image) ? "same" : "different",
               first);
    CGImageRelease(part);
}

// Rectangles that are not ordinary, asked in a child.
static void crop_odd(void)
{
    CGImageRef image = grid_image();
    crop_one(image, "negative-size", CGRectMake(4, 4, -2, -2));
    crop_one(image, "empty", CGRectMake(2, 2, 0, 0));
    crop_one(image, "null", CGRectNull);
    crop_one(image, "infinite", CGRectInfinite);
    crop_one(image, "nan-origin", CGRectMake(NAN, 0, 2, 2));
    crop_one(image, "huge", CGRectMake(-1e300, -1e300, 2e300, 2e300));
    CGImageRelease(image);
}

static void crop(void)
{
    CGImageRef image = grid_image();
    crop_one(image, "inside-integer", CGRectMake(2, 3, 4, 2));
    crop_one(image, "fraction-1.5-1.5-3.2-3.7", CGRectMake(1.5, 1.5, 3.2, 3.7));
    crop_one(image, "fraction-0.5-0.5-1-1", CGRectMake(0.5, 0.5, 1, 1));
    crop_one(image, "fraction-0.4-0.4-1.2-1.2", CGRectMake(0.4, 0.4, 1.2, 1.2));
    crop_one(image, "fraction-0.6-0.6-0.3-0.3", CGRectMake(0.6, 0.6, 0.3, 0.3));
    crop_one(image, "fraction-2-2-0.5-0.5", CGRectMake(2, 2, 0.5, 0.5));
    crop_one(image, "fraction-2.5-2.5-2-2", CGRectMake(2.5, 2.5, 2, 2));
    crop_one(image, "fraction-2.49-2.51-2-2", CGRectMake(2.49, 2.51, 2, 2));
    crop_one(image, "partly-outside-low", CGRectMake(-1, -1, 4, 4));
    crop_one(image, "partly-outside-high", CGRectMake(6, 6, 4, 4));
    crop_one(image, "fully-outside", CGRectMake(10, 10, 2, 2));
    crop_one(image, "whole", CGRectMake(0, 0, 8, 8));
    crop_one(image, "larger-than-whole", CGRectMake(-2, -2, 12, 12));
    CGImageRelease(image);
    cg_child("crop", "odd-rects", crop_odd);
}

// ---- copy ----

// Re-tagging an RGB image with a space of another model, asked in a child.
static void copy_other_model(void)
{
    static const uint8_t bytes[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 9, 9, 9, 255};
    CGImageRef image = rgba_image(2, 2, bytes);
    CGColorSpaceRef cmyk = CGColorSpaceCreateDeviceCMYK();
    CGImageRef as_gray = CGImageCreateCopyWithColorSpace(image, gray);
    probe_note("copy", "case=with-space-gray made=%d", as_gray != NULL);
    CGImageRef as_cmyk = CGImageCreateCopyWithColorSpace(image, cmyk);
    probe_note("copy", "case=with-space-cmyk made=%d", as_cmyk != NULL);
    CGImageRef as_null = CGImageCreateCopyWithColorSpace(image, NULL);
    probe_note("copy", "case=with-space-null made=%d", as_null != NULL);
    CGImageRelease(as_null);
    CGImageRelease(as_cmyk);
    CGImageRelease(as_gray);
    CGColorSpaceRelease(cmyk);
    CGImageRelease(image);
}

static void copy(void)
{
    uint8_t bytes[17 * 4];
    for (unsigned k = 0; k < 17; k++) {
        bytes[4 * k] = (uint8_t)(k * 15);
        bytes[4 * k + 1] = (uint8_t)(255 - k * 15);
        bytes[4 * k + 2] = (uint8_t)((k * 37) % 256);
        bytes[4 * k + 3] = 255;
    }
    CGImageRef image = rgba_image(17, 1, bytes);
    CGImageRef same = CGImageCreateCopy(image);
    CGImageRef tagged = CGImageCreateCopyWithColorSpace(image, p3);
    CGImageRef as_same = CGImageCreateCopyWithColorSpace(image, srgb);
    struct cg_canvas canvas = cg_canvas_rgba(17, 1);

    probe_note("copy", "case=create-copy made=%d pointer=%s provider=%s", same != NULL,
               same == image ? "same" : "different",
               same != NULL && CGImageGetDataProvider(same) == CGImageGetDataProvider(image)
                   ? "same"
                   : "different");
    probe_note("copy", "case=with-space-display-p3 made=%d pointer=%s", tagged != NULL,
               tagged == image ? "same" : "different");
    probe_note("copy", "case=with-space-same-srgb made=%d pointer=%s", as_same != NULL,
               as_same == image ? "same" : "different");
    note_row("copy", "source", bytes, sizeof(bytes));
    draw(&canvas, image, rect_of(&canvas), kCGInterpolationDefault);
    cg_canvas_rows("copy", "srgb-image-into-srgb", &canvas);
    if (tagged != NULL) {
        cg_canvas_clear(&canvas);
        draw(&canvas, tagged, rect_of(&canvas), kCGInterpolationDefault);
        cg_canvas_rows("copy", "retagged-display-p3-into-srgb", &canvas);
    }
    cg_canvas_free(&canvas);
    CGImageRelease(as_same);
    CGImageRelease(tagged);
    CGImageRelease(same);
    CGImageRelease(image);
    cg_child("copy", "other-model", copy_other_model);
}

// ---- scaling ----

// Draws a gray image over the whole of a gray bitmap, once for each quality.
static void scaled(const char *check, const char *name, CGImageRef image, size_t width,
                   size_t height, CGRect rect)
{
    for (size_t q = 0; q < COUNT(qualities); q++) {
        char label[96];
        struct cg_canvas canvas = gray_canvas(width, height);
        snprintf(label, sizeof(label), "%s-%s", name, qualities[q].name);
        draw(&canvas, image, rect, qualities[q].quality);
        cg_canvas_rows(check, label, &canvas);
        cg_canvas_free(&canvas);
    }
}

static void scale_up(void)
{
    static const uint8_t impulse[5] = {0, 0, 255, 0, 0};
    static const uint8_t step[6] = {0, 0, 0, 255, 255, 255};
    static const uint8_t checker[4] = {0, 255, 255, 0};
    CGImageRef a = gray_image(5, 1, impulse);
    CGImageRef b = gray_image(6, 1, step);
    CGImageRef c = gray_image(2, 2, checker);

    scaled("scale-up", "impulse-8x", a, 40, 1, CGRectMake(0, 0, 40, 1));
    scaled("scale-up", "impulse-2x", a, 10, 1, CGRectMake(0, 0, 10, 1));
    scaled("scale-up", "step-8x", b, 48, 1, CGRectMake(0, 0, 48, 1));
    scaled("scale-up", "checker-4x", c, 8, 8, CGRectMake(0, 0, 8, 8));
    CGImageRelease(c);
    CGImageRelease(b);
    CGImageRelease(a);
}

static void scale_down(void)
{
    static const size_t widths[3] = {16, 8, 21};
    static const char *const names[3] = {"impulse", "alternating", "ramp"};
    uint8_t bytes[3][64];

    memset(bytes[0], 0, 64);
    bytes[0][31] = 255;
    for (unsigned x = 0; x < 64; x++) {
        bytes[1][x] = x % 2 ? 255 : 0;
        bytes[2][x] = (uint8_t)(4 * x);
    }
    for (size_t i = 0; i < 3; i++) {
        CGImageRef image = gray_image(64, 1, bytes[i]);
        for (size_t w = 0; w < 3; w++) {
            char name[64];
            snprintf(name, sizeof(name), "%s-to-%zu", names[i], widths[w]);
            scaled("scale-down", name, image, widths[w], 1,
                   CGRectMake(0, 0, (CGFloat)widths[w], 1));
        }
        CGImageRelease(image);
    }
}

static void subpixel(void)
{
    static const uint8_t bar[4] = {0, 255, 255, 0};
    static const int quarters[4] = {0, 1, 2, 3};
    CGImageRef image = gray_image(4, 1, bar);

    for (size_t i = 0; i < 4; i++) {
        char name[64];
        snprintf(name, sizeof(name), "offset-%d-quarters", quarters[i]);
        scaled("subpixel", name, image, 6, 1, CGRectMake(1 + quarters[i] / 4.0, 0, 4, 1));
    }
    scaled("subpixel", "half-wider", image, 6, 1, CGRectMake(1, 0, 4.5, 1));
    scaled("subpixel", "offset-y-half", image, 6, 3, CGRectMake(1, 0.5, 4, 1));
    CGImageRelease(image);
}

// A 2x1 opaque white image over x = 1.5..5.5 of a cleared 8x1 bitmap.
static void edge(void)
{
    static const uint8_t white[8] = {255, 255, 255, 255, 255, 255, 255, 255};
    CGImageRef image = rgba_image(2, 1, white);

    for (size_t q = 0; q < COUNT(qualities); q++)
        for (int antialias = 1; antialias >= 0; antialias--) {
            char name[64];
            struct cg_canvas canvas = cg_canvas_rgba(8, 1);
            snprintf(name, sizeof(name), "%s-antialias%d", qualities[q].name, antialias);
            CGContextSetShouldAntialias(canvas.context, antialias != 0);
            draw(&canvas, image, CGRectMake(1.5, 0, 4, 1), qualities[q].quality);
            cg_canvas_rows("edge", name, &canvas);
            cg_canvas_free(&canvas);
        }
    CGImageRelease(image);
}

static void rotate(void)
{
    static const struct {
        CGFloat angle;
        const char *name;
    } turns[2] = {{M_PI / 2, "quarter-turn"}, {M_PI / 6, "pi-sixth"}};
    uint8_t bytes[64];
    sample(bytes);
    for (size_t i = 0; i < 16; i++)
        bytes[4 * i + 3] = 255;
    CGImageRef image = rgba_image(4, 4, bytes);

    for (size_t t = 0; t < 2; t++)
        for (size_t q = 0; q < 2; q++) {
            char name[64];
            struct cg_canvas canvas = cg_canvas_rgba(8, 8);
            snprintf(name, sizeof(name), "%s-%s", turns[t].name, qualities[q].name);
            CGContextTranslateCTM(canvas.context, 4, 4);
            CGContextRotateCTM(canvas.context, turns[t].angle);
            draw(&canvas, image, CGRectMake(-2, -2, 4, 4), qualities[q].quality);
            cg_canvas_rows("rotate", name, &canvas);
            cg_canvas_free(&canvas);
        }
    for (size_t y = 0; y < 4; y++) {
        char name[32];
        snprintf(name, sizeof(name), "source-row%zu", y);
        note_row("rotate", name, bytes + 16 * y, 16);
    }
    CGImageRelease(image);
}

// The 4x4 image of `draw-exact` over a bitmap filled with (64,128,192,255) or cleared.
static void alpha(void)
{
    static const struct {
        const char *name;
        bool filled;
        CGFloat alpha;
        CGBlendMode mode;
    } cases[] = {
        {"alpha-half-over-opaque", true, 0.5, kCGBlendModeNormal},
        {"alpha-half-over-clear", false, 0.5, kCGBlendModeNormal},
        {"alpha-one-over-opaque", true, 1, kCGBlendModeNormal},
        {"multiply-over-opaque", true, 1, kCGBlendModeMultiply},
        {"multiply-over-clear", false, 1, kCGBlendModeMultiply},
        {"multiply-alpha-half-over-opaque", true, 0.5, kCGBlendModeMultiply},
    };
    uint8_t bytes[64];
    sample(bytes);
    CGImageRef image = rgba_image(4, 4, bytes);

    for (size_t i = 0; i < COUNT(cases); i++) {
        struct cg_canvas canvas = cg_canvas_rgba(4, 4);
        for (size_t k = 0; cases[i].filled && k < 16; k++)
            memcpy(canvas.bytes + 4 * k, (const uint8_t[4]){64, 128, 192, 255}, 4);
        CGContextSetAlpha(canvas.context, cases[i].alpha);
        CGContextSetBlendMode(canvas.context, cases[i].mode);
        draw(&canvas, image, rect_of(&canvas), kCGInterpolationDefault);
        cg_canvas_rows("alpha", cases[i].name, &canvas);
        cg_canvas_free(&canvas);
    }
    CGImageRelease(image);
}

// A 2x2 image, memory order red, green / blue, white.
static void tiled(void)
{
    static const uint8_t bytes[16] = {255, 0, 0,   255, 0,   255, 0,   255,
                                      0,   0, 255, 255, 255, 255, 255, 255};
    static const struct {
        CGRect rect;
        const char *name;
    } cases[3] = {
        {{{0, 0}, {2, 2}}, "rect-0-0-2-2"},
        {{{0.5, 0.5}, {3, 3}}, "rect-0.5-0.5-3-3"},
        {{{1, 1}, {2, 2}}, "rect-1-1-2-2"},
    };
    CGImageRef image = rgba_image(2, 2, bytes);

    for (size_t i = 0; i < 3; i++) {
        struct cg_canvas canvas = cg_canvas_rgba(8, 8);
        CGContextDrawTiledImage(canvas.context, cases[i].rect, image);
        cg_canvas_rows("tiled", cases[i].name, &canvas);
        cg_canvas_free(&canvas);
    }
    CGImageRelease(image);
}

// ---- colorspace ----

static void matched(const char *name, CGImageRef image, struct cg_canvas canvas,
                    CGColorRenderingIntent context_intent)
{
    if (image == NULL || canvas.context == NULL) {
        probe_note("colorspace", "case=%s image=%d context=%d", name, image != NULL,
                   canvas.context != NULL);
    }
    else {
        CGContextSetRenderingIntent(canvas.context, context_intent);
        draw(&canvas, image, rect_of(&canvas), kCGInterpolationDefault);
        cg_canvas_rows("colorspace", name, &canvas);
    }
    CGImageRelease(image);
    cg_canvas_free(&canvas);
}

static void colorspace(void)
{
    uint8_t colours[17 * 4], ramp[17];
    CGColorSpaceRef device = CGColorSpaceCreateDeviceRGB();
    const CGColorRenderingIntent normal = kCGRenderingIntentDefault;
    const CGColorRenderingIntent perceptual = kCGRenderingIntentPerceptual;

    for (unsigned k = 0; k < 17; k++) {
        colours[4 * k] = (uint8_t)(k * 15);
        colours[4 * k + 1] = (uint8_t)(255 - k * 15);
        colours[4 * k + 2] = (uint8_t)((k * 37) % 256);
        colours[4 * k + 3] = 255;
        ramp[k] = (uint8_t)(k * 15 + (k == 16 ? 15 : 0));
    }
    note_row("colorspace", "colour-source", colours, sizeof(colours));
    note_row("colorspace", "gray-source", ramp, sizeof(ramp));

#define COLOURS(space, intent)                                                                     \
    image_full(17, 1, 8, 32, 68, (space), RGBA_LAST, colours, sizeof(colours), NULL, (intent))
#define INTO(space) cg_canvas_make(17, 1, 4, (space), RGBA_LAST)
    matched("srgb-into-display-p3", COLOURS(srgb, normal), INTO(p3), normal);
    matched("srgb-into-display-p3-image-perceptual", COLOURS(srgb, perceptual), INTO(p3), normal);
    matched("srgb-into-display-p3-context-perceptual", COLOURS(srgb, normal), INTO(p3), perceptual);
    matched("display-p3-into-srgb", COLOURS(p3, normal), INTO(srgb), normal);
    matched("display-p3-into-srgb-image-perceptual", COLOURS(p3, perceptual), INTO(srgb), normal);
    matched("display-p3-into-srgb-context-perceptual", COLOURS(p3, normal), INTO(srgb), perceptual);
    matched("srgb-into-gray22", COLOURS(srgb, normal),
            cg_canvas_make(17, 1, 1, gray, (uint32_t)kCGImageAlphaNone), normal);
    matched("gray22-into-srgb",
            image_full(17, 1, 8, 8, 17, gray, (uint32_t)kCGImageAlphaNone, ramp, sizeof(ramp), NULL,
                       normal),
            INTO(srgb), normal);
    matched("device-rgb-into-srgb", COLOURS(device, normal), INTO(srgb), normal);
    matched("srgb-into-srgb", COLOURS(srgb, normal), INTO(srgb), normal);
#undef INTO
#undef COLOURS
    CGColorSpaceRelease(device);
}

// ---- from-context ----

static void from_context(void)
{
    uint8_t bytes[64];
    sample(bytes);
    CGImageRef image = rgba_image(4, 4, bytes);
    struct cg_canvas first = cg_canvas_rgba(4, 4);
    struct cg_canvas second = cg_canvas_rgba(4, 4);
    struct cg_canvas third = cg_canvas_rgba(4, 4);
    uint8_t before[64];

    draw(&first, image, rect_of(&first), kCGInterpolationDefault);
    memcpy(before, first.bytes, 64);
    CGImageRef made = CGBitmapContextCreateImage(first.context);
    probe_note("from-context", "case=create made=%d", made != NULL);
    if (made != NULL) {
        probe_note("from-context",
                   "case=getters width=%zu height=%zu bits-per-component=%zu bits-per-pixel=%zu "
                   "bytes-per-row=%zu bitmap-info=0x%x alpha-info=%u",
                   CGImageGetWidth(made), CGImageGetHeight(made), CGImageGetBitsPerComponent(made),
                   CGImageGetBitsPerPixel(made), CGImageGetBytesPerRow(made),
                   (unsigned)CGImageGetBitmapInfo(made), (unsigned)CGImageGetAlphaInfo(made));
        draw(&second, made, rect_of(&second), kCGInterpolationDefault);
        probe_note("from-context", "case=draw-back equal=%d",
                   memcmp(second.bytes, before, 64) == 0);
        // Does the image keep the pixels it was made from when the bitmap changes later,
        // through the context and through the memory?
        CGContextSetBlendMode(first.context, kCGBlendModeClear);
        CGContextFillRect(first.context, rect_of(&first));
        draw(&third, made, rect_of(&third), kCGInterpolationDefault);
        probe_note("from-context", "case=after-context-clear equal-to-before=%d",
                   memcmp(third.bytes, before, 64) == 0);
        memset(first.bytes, 0x55, 64);
        cg_canvas_clear(&third);
        draw(&third, made, rect_of(&third), kCGInterpolationDefault);
        probe_note("from-context", "case=after-memory-write equal-to-before=%d",
                   memcmp(third.bytes, before, 64) == 0);
    }
    CGImageRelease(made);
    cg_canvas_free(&third);
    cg_canvas_free(&second);
    cg_canvas_free(&first);
    CGImageRelease(image);
}

// ---- getters ----

static void getters(void)
{
    static const struct {
        const char *name;
        size_t component, pixel;
        uint32_t info;
    } formats[] = {
        {"rgba8", 8, 32, (uint32_t)kCGImageAlphaPremultipliedLast},
        {"rgba8-32big", 8, 32, (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big},
        {"bgra8-32little", 8, 32,
         (uint32_t)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little},
        {"rgb555-16little", 5, 16,
         (uint32_t)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder16Little},
        {"rgb555-flag", 5, 16,
         (uint32_t)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder16Little |
             kCGImagePixelFormatRGB555},
        {"rgb565-flag", 5, 16,
         (uint32_t)kCGImageAlphaNone | kCGBitmapByteOrder16Little | kCGImagePixelFormatRGB565},
        {"rgb101010-flag", 10, 32,
         (uint32_t)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little |
             kCGImagePixelFormatRGB101010},
        {"rgba16-16little", 16, 64,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder16Little},
        {"rgba-float", 32, 128,
         (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Little |
             kCGBitmapFloatComponents},
    };
    static const uint8_t zeros[64];
    CGImageRef image = grid_image();
    CGImageRef part = CGImageCreateWithImageInRect(image, CGRectMake(2, 3, 4, 2));

    {
        CFDataRef whole = CGDataProviderCopyData(CGImageGetDataProvider(image));
        probe_note("getters", "case=whole-provider-data length=%ld",
                   whole != NULL ? (long)CFDataGetLength(whole) : -1L);
        if (whole != NULL)
            CFRelease(whole);
    }
    if (part != NULL) {
        CFDataRef data = CGDataProviderCopyData(CGImageGetDataProvider(part));
        char first[9] = "none";
        if (data != NULL && CFDataGetLength(data) >= 4)
            cg_hex(first, CFDataGetBytePtr(data), 4);
        probe_note("getters",
                   "case=cropped-provider-data length=%ld first-pixel=%s width=%zu height=%zu "
                   "bytes-per-row=%zu",
                   data != NULL ? (long)CFDataGetLength(data) : -1L, first, CGImageGetWidth(part),
                   CGImageGetHeight(part), CGImageGetBytesPerRow(part));
        if (data != NULL)
            CFRelease(data);
    }
    else {
        probe_note("getters", "case=cropped-provider-data made=0");
    }
    {
        char text[128];
        probe_note("getters", "case=ut-type-created-image value=%s",
                   cg_string(text, sizeof(text), CGImageGetUTType(image)));
    }
    for (size_t i = 0; i < COUNT(formats); i++) {
        CGImageRef other = image_of(2, 2, formats[i].component, formats[i].pixel,
                                    exact_row(2, formats[i].pixel), srgb, formats[i].info, zeros);
        if (other == NULL) {
            probe_note("getters", "case=format-%s asked=0x%x made=0", formats[i].name,
                       formats[i].info);
            continue;
        }
        probe_note("getters",
                   "case=format-%s asked=0x%x made=1 bitmap-info=0x%x alpha-info=%u "
                   "byte-order-info=0x%x pixel-format-info=0x%x",
                   formats[i].name, formats[i].info, (unsigned)CGImageGetBitmapInfo(other),
                   (unsigned)CGImageGetAlphaInfo(other), (unsigned)CGImageGetByteOrderInfo(other),
                   (unsigned)CGImageGetPixelFormatInfo(other));
        CGImageRelease(other);
    }
    CGImageRelease(part);
    CGImageRelease(image);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    gray = CGColorSpaceCreateWithName(kCGColorSpaceGenericGrayGamma2_2);
    p3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
    must(srgb != NULL && gray != NULL && p3 != NULL, "colour spaces");

    cg_child("create", "matrix", create_body);
    cg_child("create", "provider-null", create_null_provider);
    provider_short();
    draw_exact();
    decode();
    mask();
    crop();
    copy();
    scale_up();
    scale_down();
    subpixel();
    edge();
    rotate();
    alpha();
    tiled();
    colorspace();
    from_context();
    getters();

    CGColorSpaceRelease(p3);
    CGColorSpaceRelease(gray);
    CGColorSpaceRelease(srgb);
    return 0;
}
