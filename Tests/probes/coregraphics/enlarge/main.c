// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How are images enlarged?
//
// The check scale-up of coregraphics/image printed only zeros, whatever the quality, where the one
// that makes images smaller printed what was expected. Its images had 2 to 6 pixels, one or two
// rows, and bytes that the program holds as constants. `seen` changes these one at a time, to
// find what makes an image vanish. The others ask for the filter: one bright pixel, an edge and a
// ramp, enlarged by whole and broken factors, along x and along y, moved by parts of a pixel, and
// where the filter reads beyond the image. `direct` draws images whose provider only reads at
// a position, which ended the arm64 program in coregraphics/data.

#include "../cg.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const struct {
    const char *name;
    CGInterpolationQuality quality;
} qualities[] = {{"default", kCGInterpolationDefault},
                 {"none", kCGInterpolationNone},
                 {"low", kCGInterpolationLow},
                 {"medium", kCGInterpolationMedium},
                 {"high", kCGInterpolationHigh}};

enum source { CONSTANT, COPIED, FROM_CONTEXT };

// Gray, or the same value in R, G and B with alpha 255.
static CGImageRef image_of(const uint8_t *gray, size_t width, size_t height, bool rgba,
                           enum source source, bool interpolate)
{
    const size_t pixel = rgba ? 4 : 1, size = width * height * pixel;
    CGColorSpaceRef space =
        rgba ? CGColorSpaceCreateWithName(kCGColorSpaceSRGB) : CGColorSpaceCreateDeviceGray();
    const CGBitmapInfo info =
        rgba ? (CGBitmapInfo)kCGImageAlphaPremultipliedLast : (CGBitmapInfo)kCGImageAlphaNone;
    uint8_t *bytes = malloc(size);
    must(bytes != NULL && space != NULL, "image bytes");
    for (size_t i = 0; i < size; i++)
        bytes[i] = rgba && i % 4 == 3 ? 255 : gray[i / pixel];
    CGImageRef image;
    if (source == FROM_CONTEXT) {
        CGContextRef c = CGBitmapContextCreate(NULL, width, height, 8, 0, space, info);
        must(c != NULL, "source context");
        uint8_t *to = CGBitmapContextGetData(c);
        for (size_t y = 0; y < height; y++)
            memcpy(to + y * CGBitmapContextGetBytesPerRow(c), bytes + y * width * pixel,
                   width * pixel);
        image = CGBitmapContextCreateImage(c);
        CGContextRelease(c);
    }
    else {
        CGDataProviderRef provider;
        if (source == CONSTANT && !rgba) {
            provider = CGDataProviderCreateWithData(NULL, gray, size, NULL);
        }
        else {
            CFDataRef data = CFDataCreate(NULL, bytes, (CFIndex)size);
            provider = CGDataProviderCreateWithCFData(data);
            CFRelease(data);
        }
        image = CGImageCreate(width, height, 8, 8 * pixel, width * pixel, space, info, provider,
                              NULL, interpolate, kCGRenderingIntentDefault);
        CGDataProviderRelease(provider);
    }
    free(bytes);
    CGColorSpaceRelease(space);
    must(image != NULL, "image");
    return image;
}

static void draw(const char *check, const char *name, CGImageRef image, size_t width, size_t height,
                 bool rgba, CGRect rect, int first, int last)
{
    char text[2 * 4 * 64 + 1];
    for (int q = first; q <= last; q++) {
        struct cg_canvas c;
        if (rgba) {
            c = cg_canvas_rgba(width, height);
        }
        else {
            CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
            c = cg_canvas_make(width, height, 1, gray, kCGImageAlphaNone);
            CGColorSpaceRelease(gray);
            must(c.context != NULL, "gray context");
        }
        CGContextSetInterpolationQuality(c.context, qualities[q].quality);
        CGContextDrawImage(c.context, rect, image);
        must(c.row <= 4 * 64, "a canvas of at most 64 pixels");
        for (size_t y = 0; y < height; y++)
            if (y == 0 || memcmp(c.bytes + y * c.row, c.bytes + (y - 1) * c.row, c.row) != 0)
                probe_note(check, "case=%s quality=%s row=%zu hex=%s", name, qualities[q].name, y,
                           cg_hex(text, c.bytes + y * c.row, c.row));
        cg_canvas_free(&c);
    }
}

// An edge in the middle, drawn twice as large, with one thing changed at a time.
static void seen(void)
{
    static const size_t widths[] = {2, 4, 5, 6, 8, 16, 32};
    static const size_t heights[] = {1, 2, 4, 16};
    static uint8_t edge[32 * 16];
    for (size_t w = 0; w < COUNT(widths); w++)
        for (size_t h = 0; h < COUNT(heights); h++)
            for (int rgba = 0; rgba < 2; rgba++)
                for (int source = CONSTANT; source <= FROM_CONTEXT; source++) {
                    const size_t width = widths[w], height = heights[h];
                    char name[96];
                    for (size_t i = 0; i < width * height; i++)
                        edge[i] = i % width >= width / 2 ? 255 : 0;
                    CGImageRef image =
                        image_of(edge, width, height, rgba, (enum source)source, true);
                    snprintf(name, sizeof(name), "%zux%zu-%s-%s", width, height,
                             rgba ? "rgba" : "gray",
                             source == CONSTANT ? "constant"
                             : source == COPIED ? "copied"
                                                : "context");
                    // Of the larger ones the first 64 pixels hold the edge.
                    draw("seen", name, image, 2 * width, 2 * height, rgba,
                         CGRectMake(0, 0, 2 * width, 2 * height), 0, 1);
                    CGImageRelease(image);
                }
}

static void filter(void)
{
    static const double factors[] = {1.25, 1.5, 2, 2.5, 3, 4, 8};
    static const char *const shapes[] = {"impulse", "edge", "ramp", "first", "last"};
    enum { SIDE = 8 };
    for (int down = 0; down < 2; down++)
        for (size_t s = 0; s < COUNT(shapes); s++) {
            uint8_t bytes[SIDE * SIDE];
            for (int i = 0; i < SIDE * SIDE; i++) {
                const int at = down ? i / SIDE : i % SIDE;
                bytes[i] = (uint8_t)(s == 0   ? (at == 3 ? 255 : 0)
                                     : s == 1 ? (at >= 4 ? 255 : 0)
                                     : s == 2 ? at * 30
                                     : s == 3 ? (at == 0 ? 255 : 0)
                                              : (at == SIDE - 1 ? 255 : 0));
            }
            for (int rgba = 0; rgba < 2; rgba++) {
                CGImageRef image = image_of(bytes, SIDE, SIDE, rgba, COPIED, true);
                for (size_t f = 0; f < COUNT(factors); f++) {
                    char name[96];
                    const double size = SIDE * factors[f];
                    if (down && (f == 1 || f == 5)) // enough along x
                        continue;
                    snprintf(name, sizeof(name), "%s-%s-%s-%gx", shapes[s],
                             down ? "down" : "across", rgba ? "rgba" : "gray", factors[f]);
                    draw("filter", name, image, (size_t)ceil(size), down ? (size_t)ceil(size) : 2,
                         rgba, CGRectMake(0, 0, size, size), 0, 4);
                }
                CGImageRelease(image);
            }
        }
}

// Moved by parts of a pixel, cut by the context's edge, and mirrored.
static void moved(void)
{
    static const uint8_t bytes[8] = {0, 0, 0, 255, 0, 0, 255, 255};
    static const struct {
        const char *name;
        CGRect rect;
    } cases[] = {
        {"quarter", {{0.25, 0}, {24, 4}}}, {"half", {{0.5, 0}, {24, 4}}},
        {"cut", {{-5, 0}, {24, 4}}},       {"wider-by-half", {{0, 0}, {24.5, 4}}},
        {"inside", {{4, 1}, {24, 2}}},     {"inside-half", {{4.5, 1}, {23.5, 2}}},
    };
    uint8_t rows[8 * 8];
    for (int i = 0; i < 64; i++)
        rows[i] = bytes[i % 8];
    CGImageRef image = image_of(rows, 8, 8, true, COPIED, true);
    CGImageRef plain = image_of(rows, 8, 8, true, COPIED, false);
    for (size_t i = 0; i < COUNT(cases); i++)
        draw("moved", cases[i].name, image, 32, 4, true, cases[i].rect, 0, 4);
    draw("moved", "should-not-interpolate", plain, 32, 4, true, CGRectMake(0, 0, 24, 4), 0, 4);
    CGImageRelease(plain);
    CGImageRelease(image);
}

// ---- a provider that only reads at a position ----

static size_t read_at(void *info, void *buffer, off_t position, size_t count)
{
    const size_t size = 8 * 8 * 4;
    if (position < 0 || (size_t)position >= size)
        return 0;
    if (count > size - (size_t)position)
        count = size - (size_t)position;
    memcpy(buffer, (const uint8_t *)info + position, count);
    return count;
}

static size_t at_width, at_size;

static void direct_body(void)
{
    static uint8_t bytes[8 * 8 * 4];
    static const CGDataProviderDirectCallbacks callbacks = {0, NULL, NULL, read_at, NULL};
    for (size_t i = 0; i < sizeof(bytes); i++)
        bytes[i] = (uint8_t)(i % 4 == 3 ? 255 : i / 2);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef provider =
        CGDataProviderCreateDirect(bytes, (off_t)sizeof(bytes), &callbacks);
    must(provider != NULL, "direct provider");
    CGImageRef image =
        CGImageCreate(at_width, 8, 8, 32, 32, space, (CGBitmapInfo)kCGImageAlphaPremultipliedLast,
                      provider, NULL, false, kCGRenderingIntentDefault);
    must(image != NULL, "direct image");
    char name[64];
    snprintf(name, sizeof(name), "image-%zu-to-%zu", at_width, at_size);
    draw("direct", name, image, at_size, at_size, true, CGRectMake(0, 0, at_size, at_size), 0, 0);
}

static void direct(void)
{
    static const size_t cases[][2] = {{8, 8}, {8, 16}, {8, 4}, {7, 7}};
    for (size_t i = 0; i < COUNT(cases); i++) {
        char name[64];
        at_width = cases[i][0];
        at_size = cases[i][1];
        snprintf(name, sizeof(name), "image-%zu-to-%zu", at_width, at_size);
        cg_child("direct", name, direct_body);
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    cg_child("seen", "all", seen);
    cg_child("filter", "all", filter);
    cg_child("moved", "all", moved);
    direct();
    return 0;
}
