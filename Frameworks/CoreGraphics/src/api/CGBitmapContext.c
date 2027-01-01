// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Contexts that draw into memory. Claims 50 to 54 of Docs/spec/CoreGraphics.md. Phase 1 has the
// formats of 8 bits a component: grey, alpha alone, and RGB with every place of the alpha and
// every byte order.

#include <stdlib.h>
#include <string.h>

#include "../blend/blend.h"
#include "context.h"

// The pixels, counted, because an image may share them with the context.
struct pixels {
    atomic_uint references;
    uint8_t *bytes;
    size_t size;
    bool owned; // allocated here, not given by the caller
};

struct bitmap {
    struct surface surface;
    struct pixels *pixels;
    // The caller has the address of the pixels and may write there at any time, so that an image
    // must have its own.
    bool address_known;
    size_t bits_per_pixel;
    CGColorSpaceRef space; // NULL for alpha alone
    CGBitmapInfo info;
    CGBitmapContextReleaseDataCallback release;
    void *release_info;
    uint8_t *scratch; // a row of coverage, for clip_span
};

static void pixels_release(struct pixels *pixels)
{
    if (pixels != NULL &&
        atomic_fetch_sub_explicit(&pixels->references, 1, memory_order_acq_rel) == 1) {
        if (pixels->owned)
            free(pixels->bytes);
        free(pixels);
    }
}

// Takes `bytes` when they are not NULL, else allocates and clears. NULL without memory.
static struct pixels *pixels_create(uint8_t *bytes, size_t size)
{
    struct pixels *pixels = malloc(sizeof(*pixels));

    if (pixels == NULL)
        return NULL;
    atomic_init(&pixels->references, 1);
    pixels->owned = bytes == NULL;
    pixels->bytes = bytes != NULL ? bytes : calloc(1, size);
    pixels->size = size;
    if (pixels->bytes == NULL) {
        free(pixels);
        return NULL;
    }
    return pixels;
}

static void bitmap_destroy(struct bitmap *bitmap)
{
    void *given;

    if (bitmap == NULL)
        return;
    given = bitmap->pixels != NULL && !bitmap->pixels->owned ? bitmap->pixels->bytes : NULL;
    pixels_release(bitmap->pixels);
    if (bitmap->release != NULL)
        bitmap->release(bitmap->release_info, given);
    CGColorSpaceRelease(bitmap->space);
    free(bitmap->scratch);
    free(bitmap);
}

// ---- drawing ----

// Gives the context pixels of its own when an image still has these. False without memory: then
// nothing may be drawn, because the image would change.
static bool bitmap_make_writable(struct bitmap *bitmap)
{
    struct pixels *copy;

    if (atomic_load_explicit(&bitmap->pixels->references, memory_order_acquire) == 1)
        return true;
    copy = malloc(sizeof(*copy));
    if (copy != NULL && (copy->bytes = malloc(bitmap->pixels->size)) != NULL) {
        atomic_init(&copy->references, 1);
        copy->owned = true;
        copy->size = bitmap->pixels->size;
        memcpy(copy->bytes, bitmap->pixels->bytes, copy->size);
        pixels_release(bitmap->pixels);
        bitmap->pixels = copy;
        bitmap->surface.bytes = copy->bytes;
        return true;
    }
    free(copy);
    REPORT_MISUSE("no memory for the pixels");
    return false;
}

// One operation: its colour, and the clip on the way to the pixels.
struct painting {
    struct blend_paint blend;
    const struct clip *clip;
    uint8_t *scratch;
};

static void paint_clipped(void *context, const struct span *span)
{
    struct painting *painting = context;

    clip_span(painting->clip, span, painting->scratch, blend_span, &painting->blend);
}

// `paint` NULL: clears.
static struct painting painting_start(CGContextRef context, const struct paint *paint)
{
    struct bitmap *bitmap = context->kind;
    const struct state *state = context->state;
    struct painting painting = {
        .blend = {.surface = &bitmap->surface, .mode = BLEND_CLEAR},
        .clip = state->clip,
        .scratch = bitmap->scratch,
    };
    double color[COLOR_MAX_COMPONENTS] = {0};

    if (paint == NULL)
        return painting;
    if (state->blend_mode != kCGBlendModeClear)
        painting.blend.mode = state->blend_mode == kCGBlendModeCopy ? BLEND_COPY : BLEND_NORMAL;
    if (bitmap->space != NULL)
        color_convert(paint->space->space, paint->components, bitmap->space->space, color);
    painting.blend.source = blend_source_make(
        &bitmap->surface, color,
        paint->components[color_component_count(paint->space->space)] * state->alpha);
    return painting;
}

static void bitmap_sweep(CGContextRef context, enum fill_rule rule, const struct paint *paint)
{
    struct painting painting;
    bool drawn;

    if (!bitmap_make_writable(context->kind))
        return;
    painting = painting_start(context, paint);
    if (clip_is_box(painting.clip))
        drawn = raster_sweep(context->raster, rule, blend_span, &painting.blend);
    else
        drawn = raster_sweep(context->raster, rule, paint_clipped, &painting);
    if (!drawn)
        REPORT_MISUSE("no memory to draw the shape");
}

static void bitmap_paint_raster(CGContextRef context, enum fill_rule rule,
                                const struct paint *paint)
{
    bitmap_sweep(context, rule, paint);
}

static void bitmap_clear_raster(CGContextRef context)
{
    bitmap_sweep(context, FILL_WINDING, NULL);
}

static void bitmap_paint_box(CGContextRef context, struct box box, const struct paint *paint,
                             bool clear)
{
    struct painting painting;
    struct pixel_box limits = clip_box(context->state->clip);

    if (!bitmap_make_writable(context->kind))
        return;
    painting = painting_start(context, clear ? NULL : paint);
    if (clip_is_box(painting.clip))
        raster_rect(box, limits, context_antialiases(context), blend_span, &painting.blend);
    else
        raster_rect(box, limits, context_antialiases(context), paint_clipped, &painting);
}

static void bitmap_context_destroy(CGContextRef context)
{
    bitmap_destroy(context->kind);
}

static const struct context_ops bitmap_ops = {
    .paint_raster = bitmap_paint_raster,
    .paint_box = bitmap_paint_box,
    .clear_raster = bitmap_clear_raster,
    .destroy = bitmap_context_destroy,
};

struct bitmap *context_bitmap(CGContextRef context)
{
    return context != NULL && context->ops == &bitmap_ops ? context->kind : NULL;
}

// ---- making ----

// How the pixels of a format lie in memory. False when it is not one of phase 1.
static bool surface_format(size_t bits_per_component, CGColorSpaceRef space, CGBitmapInfo info,
                           struct surface *surface, size_t *bits_per_pixel)
{
    CGImageAlphaInfo alpha = (CGImageAlphaInfo)(info & kCGBitmapAlphaInfoMask);
    CGBitmapInfo order = info & kCGBitmapByteOrderMask;
    CGBitmapInfo known = kCGBitmapAlphaInfoMask | kCGBitmapByteOrderMask;
    bool alpha_first;

    if (bits_per_component != 8 || (info & ~known) != 0)
        return false;
    *bits_per_pixel = 8;
    if (alpha == kCGImageAlphaOnly) {
        surface->format = PIXEL_ALPHA8;
        return order == kCGBitmapByteOrderDefault;
    }
    switch (CGColorSpaceGetModel(space)) {
    case kCGColorSpaceModelMonochrome:
        surface->format = PIXEL_GRAY8;
        return alpha == kCGImageAlphaNone && order == kCGBitmapByteOrderDefault;
    case kCGColorSpaceModelRGB:
        break;
    default:
        return false;
    }
    switch (alpha) {
    case kCGImageAlphaPremultipliedFirst:
    case kCGImageAlphaPremultipliedLast:
        surface->format = PIXEL_RGBA8;
        break;
    case kCGImageAlphaNoneSkipFirst:
    case kCGImageAlphaNoneSkipLast:
        surface->format = PIXEL_RGBX8;
        break;
    default:
        return false;
    }
    alpha_first = alpha == kCGImageAlphaPremultipliedFirst || alpha == kCGImageAlphaNoneSkipFirst;
    for (uint8_t channel = 0; channel < 4; channel++) // R, G, B, alpha
        surface->position[channel] = alpha_first ? (channel + 1) % 4 : channel;
    if (order == kCGBitmapByteOrder32Little) {
        for (int channel = 0; channel < 4; channel++)
            surface->position[channel] = (uint8_t)(3 - surface->position[channel]);
    }
    else if (order != kCGBitmapByteOrderDefault && order != kCGBitmapByteOrder32Big) {
        return false;
    }
    *bits_per_pixel = 32;
    return true;
}

// Rows that we allocate begin 64 bytes apart or a multiple of it, the size of a cache line. Ours:
// pending-probe coregraphics/bitmap:row.
enum { ROW_ALIGNMENT = 64 };

CGContextRef CGBitmapContextCreateWithData(void *data, size_t width, size_t height,
                                           size_t bitsPerComponent, size_t bytesPerRow,
                                           CGColorSpaceRef space, CGBitmapInfo bitmapInfo,
                                           CGBitmapContextReleaseDataCallback releaseCallback,
                                           void *releaseInfo)
{
    struct surface surface = {0};
    struct bitmap *bitmap;
    size_t bits_per_pixel, least;

    if (!surface_format(bitsPerComponent, space, bitmapInfo, &surface, &bits_per_pixel)) {
        REPORT_MISUSE("no bitmap context has this pixel format");
        return NULL;
    }
    if (width == 0 || height == 0 || width > RASTER_MAX_SIZE || height > RASTER_MAX_SIZE) {
        REPORT_MISUSE("the size is 0 or too large");
        return NULL;
    }
    least = width * (bits_per_pixel / 8);
    if (data == NULL && bytesPerRow == 0)
        bytesPerRow = (least + ROW_ALIGNMENT - 1) / ROW_ALIGNMENT * ROW_ALIGNMENT;
    if (bytesPerRow < least || bytesPerRow > PTRDIFF_MAX / height) {
        REPORT_MISUSE("the rows are too short or too long");
        return NULL;
    }
    bitmap = calloc(1, sizeof(*bitmap));
    if (bitmap == NULL)
        return NULL;
    bitmap->pixels = pixels_create(data, bytesPerRow * height);
    bitmap->scratch = malloc(width);
    if (bitmap->pixels == NULL || bitmap->scratch == NULL) {
        bitmap_destroy(bitmap);
        return NULL;
    }
    surface.bytes = bitmap->pixels->bytes;
    surface.row = bytesPerRow;
    surface.width = (int32_t)width;
    surface.height = (int32_t)height;
    bitmap->surface = surface;
    bitmap->address_known = data != NULL;
    bitmap->bits_per_pixel = bits_per_pixel;
    bitmap->space = surface.format != PIXEL_ALPHA8 ? CGColorSpaceRetain(space) : NULL;
    bitmap->info = bitmapInfo;
    CGContextRef context = context_create(&bitmap_ops, bitmap, (int32_t)width, (int32_t)height);
    // Only a context that exists gives the caller's memory back.
    if (context != NULL) {
        bitmap->release = releaseCallback;
        bitmap->release_info = releaseInfo;
    }
    return context;
}

CGContextRef CGBitmapContextCreate(void *data, size_t width, size_t height, size_t bitsPerComponent,
                                   size_t bytesPerRow, CGColorSpaceRef space,
                                   CGBitmapInfo bitmapInfo)
{
    return CGBitmapContextCreateWithData(data, width, height, bitsPerComponent, bytesPerRow, space,
                                         bitmapInfo, NULL, NULL);
}

// ---- asking ----

void *CGBitmapContextGetData(CGContextRef context)
{
    struct bitmap *bitmap = context_bitmap(context);

    if (bitmap == NULL || !bitmap_make_writable(bitmap))
        return NULL;
    bitmap->address_known = true;
    return bitmap->surface.bytes;
}

size_t CGBitmapContextGetWidth(CGContextRef context)
{
    const struct bitmap *bitmap = context_bitmap(context);

    return bitmap != NULL ? (size_t)bitmap->surface.width : 0;
}

size_t CGBitmapContextGetHeight(CGContextRef context)
{
    const struct bitmap *bitmap = context_bitmap(context);

    return bitmap != NULL ? (size_t)bitmap->surface.height : 0;
}

size_t CGBitmapContextGetBitsPerComponent(CGContextRef context)
{
    return context_bitmap(context) != NULL ? 8 : 0;
}

size_t CGBitmapContextGetBitsPerPixel(CGContextRef context)
{
    const struct bitmap *bitmap = context_bitmap(context);

    return bitmap != NULL ? bitmap->bits_per_pixel : 0;
}

size_t CGBitmapContextGetBytesPerRow(CGContextRef context)
{
    const struct bitmap *bitmap = context_bitmap(context);

    return bitmap != NULL ? bitmap->surface.row : 0;
}

CGColorSpaceRef CGBitmapContextGetColorSpace(CGContextRef context)
{
    const struct bitmap *bitmap = context_bitmap(context);

    return bitmap != NULL ? bitmap->space : NULL;
}

CGImageAlphaInfo CGBitmapContextGetAlphaInfo(CGContextRef context)
{
    return (CGImageAlphaInfo)(CGBitmapContextGetBitmapInfo(context) & kCGBitmapAlphaInfoMask);
}

CGBitmapInfo CGBitmapContextGetBitmapInfo(CGContextRef context)
{
    const struct bitmap *bitmap = context_bitmap(context);

    return bitmap != NULL ? bitmap->info : 0;
}

static void image_release_pixels(void *info, const void *data, size_t size)
{
    (void)data;
    (void)size;
    pixels_release(info);
}

// The image shares the pixels until the next drawing call, when the caller cannot reach them.
CGImageRef CGBitmapContextCreateImage(CGContextRef context)
{
    struct bitmap *bitmap = context_bitmap(context);
    CGDataProviderRef provider = NULL;
    CGColorSpaceRef space;
    CGImageRef image = NULL;
    struct pixels *pixels;

    if (bitmap == NULL)
        return NULL;
    if (bitmap->address_known) {
        pixels = pixels_create(NULL, bitmap->pixels->size);
        if (pixels == NULL)
            return NULL;
        // Row by row: what lies between the rows is the caller's.
        for (int32_t y = 0; y < bitmap->surface.height; y++)
            memcpy(pixels->bytes + (size_t)y * bitmap->surface.row,
                   bitmap->surface.bytes + (size_t)y * bitmap->surface.row,
                   (size_t)bitmap->surface.width * (bitmap->bits_per_pixel / 8));
    }
    else {
        pixels = bitmap->pixels;
        atomic_fetch_add_explicit(&pixels->references, 1, memory_order_relaxed);
    }
    provider =
        CGDataProviderCreateWithData(pixels, pixels->bytes, pixels->size, image_release_pixels);
    if (provider == NULL) {
        pixels_release(pixels);
        return NULL;
    }
    // Alpha alone has no colour, and an image needs a space: grey. Ours: pending-probe
    // coregraphics/bitmap:image.
    space = bitmap->space != NULL ? bitmap->space : color_space_shared(COLOR_DEVICE_GRAY);
    image = CGImageCreate((size_t)bitmap->surface.width, (size_t)bitmap->surface.height, 8,
                          bitmap->bits_per_pixel, bitmap->surface.row, space, bitmap->info,
                          provider, NULL, true, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    return image;
}
