// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Contexts that draw into memory. Claims 50 to 54 of Docs/spec/CoreGraphics.md. Phase 1 has the
// formats of 8 bits a component: grey, grey and alpha, alpha alone, and RGB with every place of
// the alpha and every byte order. Which ones there are is measured (coregraphics/bitmap:format).

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../blend/blend.h"
#include "../paint/dither.h"
#include "../paint/ramp.h"
#include "context.h"
#include "tiles.h"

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
    if (bitmap == NULL)
        return;
    // The callback gets the address of the pixels also when they were allocated here.
    if (bitmap->release != NULL)
        bitmap->release(bitmap->release_info, bitmap->pixels->bytes);
    pixels_release(bitmap->pixels);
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

static enum blend_mode mode_of(const struct state *state)
{
    return state->blend_mode == kCGBlendModeClear  ? BLEND_CLEAR
           : state->blend_mode == kCGBlendModeCopy ? BLEND_COPY
                                                   : BLEND_NORMAL;
}

struct blend_source bitmap_source(CGContextRef context, const struct paint *paint, double alpha)
{
    const struct bitmap *bitmap = context->kind;
    double color[COLOR_MAX_COMPONENTS] = {0};

    if (bitmap->space != NULL)
        color_convert(paint->space->space, paint->components, bitmap->space->space, color);
    return blend_source_make(&bitmap->surface, color,
                             paint->components[color_component_count(paint->space->space)] * alpha);
}

// One operation: its colour or its tiles, and the clip on the way to the pixels.
struct painting {
    struct blend_paint blend;
    struct tiles *tiles; // instead of blend.source, or NULL
    struct clip *clip;   // retained
    uint8_t *scratch;
};

// What gives a shape to a span_function. It may be asked more than once.
typedef bool (*shape_function)(const void *shape, span_function function, void *context);

enum { TAKEN_MOST = 256 }; // pixels of tiles that are made at once

static void paint_tiled(void *context, const struct span *span)
{
    const struct painting *painting = context;
    uint8_t pixels[TAKEN_MOST * 4], alpha[TAKEN_MOST];
    const struct blend_row row = {pixels, alpha, painting->tiles->opaque};

    for (int32_t at = 0; at < span->length; at += TAKEN_MOST) {
        struct span part = *span;

        part.x += at;
        part.length = span->length - at < TAKEN_MOST ? span->length - at : TAKEN_MOST;
        if (span->mask != NULL)
            part.mask += at;
        tiles_take(painting->tiles, part.y, part.x, part.length, pixels, alpha);
        blend_row(painting->blend.surface, painting->blend.mode, &part, &row);
    }
}

static void paint_clipped(void *context, const struct span *span)
{
    struct painting *painting = context;

    if (painting->tiles != NULL)
        clip_span(painting->clip, span, painting->scratch, paint_tiled, painting);
    else
        clip_span(painting->clip, span, painting->scratch, blend_span, &painting->blend);
}

static void box_add(void *context, const struct span *span)
{
    struct pixel_box *box = context;

    box->x0 = span->x < box->x0 ? span->x : box->x0;
    box->x1 = span->x + span->length > box->x1 ? span->x + span->length : box->x1;
    box->y0 = span->y < box->y0 ? span->y : box->y0;
    box->y1 = span->y + 1 > box->y1 ? span->y + 1 : box->y1;
}

// The tiles for a shape. The pattern's code may draw into this very context, so it gets other
// rasters than those that hold the shape.
static struct tiles *shape_tiles(CGContextRef context, const struct paint *paint, double alpha,
                                 shape_function shape, const void *of)
{
    struct pixel_box box = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
    struct raster *raster = context->raster;
    struct thin *thin = context->thin;
    struct paint held = *paint;
    struct tiles *tiles = NULL;

    if (!shape(of, box_add, &box) || pixel_box_is_empty(box))
        return NULL;
    context->raster = raster_create();
    context->thin = NULL;
    if (context->raster != NULL) {
        // The code may also set another paint.
        CGColorSpaceRetain(held.space);
        CGPatternRetain(held.pattern);
        tiles = tiles_create(context, &held, alpha, box);
        CGPatternRelease(held.pattern);
        CGColorSpaceRelease(held.space);
    }
    raster_destroy(context->raster);
    thin_destroy(context->thin);
    context->raster = raster;
    context->thin = thin;
    return tiles;
}

// Paints a shape. `paint` NULL: clears. False without memory for the shape. The caller holds the
// context.
static bool paint_shape(CGContextRef context, const struct paint *paint, shape_function shape,
                        const void *of)
{
    struct bitmap *bitmap = context->kind;
    const struct state *state = context->state;
    struct painting painting = {
        .blend = {.surface = &bitmap->surface,
                  .mode = paint != NULL ? mode_of(state) : BLEND_CLEAR},
        .clip = state->clip,
        .scratch = bitmap->scratch,
    };
    span_function function = blend_span;
    void *to = &painting.blend;
    bool drawn = true;

    if (paint != NULL && paint->space->is_pattern) {
        if (paint->pattern == NULL)
            return true;
        clip_retain(painting.clip);
        painting.tiles = shape_tiles(context, paint, state->alpha, shape, of);
        if (painting.tiles == NULL) {
            clip_release(painting.clip);
            return true;
        }
        function = paint_tiled;
        to = &painting;
    }
    else if (paint != NULL) {
        painting.blend.source = bitmap_source(context, paint, state->alpha);
    }
    if (!clip_is_box(painting.clip)) {
        function = paint_clipped;
        to = &painting;
    }
    // After the pattern's code, which may have made an image of these pixels.
    if (bitmap_make_writable(bitmap))
        drawn = shape(of, function, to);
    if (painting.tiles != NULL) {
        tiles_destroy(painting.tiles);
        clip_release(painting.clip);
    }
    return drawn;
}

struct raster_shape {
    struct raster *raster;
    enum fill_rule rule;
};

static bool raster_shape(const void *shape, span_function function, void *context)
{
    const struct raster_shape *of = shape;

    return raster_sweep(of->raster, of->rule, function, context);
}

static bool thin_shape(const void *shape, span_function function, void *context)
{
    struct thin *const *of = shape;

    return thin_sweep(*of, function, context);
}

struct box_shape {
    struct box box;
    struct pixel_box limits;
    bool antialias;
};

static bool box_shape(const void *shape, span_function function, void *context)
{
    const struct box_shape *of = shape;

    raster_rect(of->box, of->limits, of->antialias, function, context);
    return true;
}

static void bitmap_paint_raster(CGContextRef context, enum fill_rule rule,
                                const struct paint *paint)
{
    const struct raster_shape shape = {context->raster, rule};

    if (!paint_shape(context, paint, raster_shape, &shape))
        REPORT_MISUSE("no memory to draw the shape");
}

static void bitmap_paint_thin(CGContextRef context, const struct paint *paint)
{
    struct thin *thin = context->thin;

    if (!paint_shape(context, paint, thin_shape, &thin))
        REPORT_MISUSE("no memory to draw the stroke");
}

static void bitmap_clear_raster(CGContextRef context)
{
    bitmap_paint_raster(context, FILL_WINDING, NULL);
}

static void bitmap_paint_box(CGContextRef context, struct box box, const struct paint *paint,
                             bool clear)
{
    struct box_shape shape = {box, clip_box(context->state->clip), context_antialiases(context)};

    // Without anti-aliasing it is not measured how a part of the clip is painted.
    if (shape.antialias && !clip_cut_rect(context->state->clip, &shape.box))
        return;
    (void)paint_shape(context, clear ? NULL : paint, box_shape, &shape);
}

enum { SHADED_MOST = 256 }; // pixels of a row that are made at once

// The colours of a ramp as the surface has them, with 16 bits a channel.
struct shades {
    size_t size;
    bool opaque;
    struct blend_deep colors[RAMP_MOST];
};

// One shading on its way to the pixels.
struct shaded {
    const struct surface *surface;
    const struct place *place;
    const struct clip *clip;
    enum blend_mode mode;
    const struct shades *shades;
    uint8_t *scratch;
    // The pixels that are painted now.
    int32_t x; // of the first
    struct blend_row row;
};

// The colours are mixed in their own space and then converted (coregraphics/gradient:space).
static void shades_fill(struct shades *shades, const struct ramp_table *ramp,
                        const struct bitmap *bitmap, const struct color_space *from, double alpha)
{
    shades->size = ramp->size;
    shades->opaque = true;
    for (size_t i = 0; i < ramp->size; i++) {
        const float *numbers = ramp->numbers + i * ramp->parts;
        double components[COLOR_MAX_COMPONENTS] = {0}, color[COLOR_MAX_COMPONENTS] = {0};
        double own = numbers[ramp->parts - 1] * alpha;

        for (size_t part = 0; part + 1 < ramp->parts; part++)
            components[part] = numbers[part];
        if (bitmap->space != NULL)
            color_convert(from, components, bitmap->space->space, color);
        shades->colors[i] = blend_deep_make(&bitmap->surface, color, own);
        shades->opaque = shades->opaque && own >= 1;
    }
}

static void paint_shaded(void *context, const struct span *span)
{
    const struct shaded *shaded = context;
    size_t skip = (size_t)(span->x - shaded->x);
    struct blend_row row = shaded->row;

    row.pixels += skip * blend_pixel_size(shaded->surface->format);
    row.alpha += skip;
    blend_row(shaded->surface, shaded->mode, span, &row);
}

// The pixels of `count` steps, none of them -1, the first in column x. `thresholds` has one for
// each of DITHER_SIDE columns.
static void shades_take(const struct shades *shades, enum pixel_format format, const int32_t *steps,
                        const uint8_t *thresholds, int32_t x, int32_t count, uint8_t *pixels,
                        uint8_t *alpha)
{
    const size_t size = blend_pixel_size(format);

    if (size == 4) {
        uint16_t deep[SHADED_MOST * 4];

        for (int32_t i = 0; i < count; i++)
            memcpy(deep + 4 * i, &shades->colors[steps[i]], sizeof(shades->colors[0]));
        dither_pixels(deep, thresholds, x, (size_t)count, pixels);
        return;
    }
    for (int32_t i = 0; i < count; i++) {
        const uint16_t *color = shades->colors[steps[i]].channel;
        const uint8_t threshold = thresholds[(x + i) % DITHER_SIDE];

        for (size_t c = 0; c < size; c++)
            pixels[size * (size_t)i + c] = dither_byte(color[c], threshold);
        alpha[i] = format == PIXEL_GRAY8 ? dither_byte(color[1], threshold) : 0;
    }
}

static void shade_part(struct shaded *shaded, int32_t y, int32_t x, int32_t count)
{
    int32_t steps[SHADED_MOST];
    uint8_t pixels[SHADED_MOST * 4], alpha[SHADED_MOST];
    const uint8_t *thresholds;

    shaded->row = (struct blend_row){pixels, alpha, shaded->shades->opaque};
    // Around a point macOS does not dither (coregraphics/gradient:conic).
    thresholds = shaded->place->kind == PLACE_AROUND ? dither_none : dither_matrix[y % DITHER_SIDE];
    place_steps(shaded->place, y, x, (size_t)count, shaded->shades->size, steps);
    for (int32_t at = 0, end; at < count; at = end) {
        struct span span;

        for (end = at; end < count && steps[end] >= 0;)
            end++;
        if (end == at) {
            end++;
            continue;
        }
        shaded->x = x + at;
        span = (struct span){y, x + at, end - at, 255, NULL};
        shades_take(shaded->shades, shaded->surface->format, steps + at, thresholds, x + at,
                    end - at, pixels, alpha);
        if (clip_is_box(shaded->clip))
            paint_shaded(shaded, &span);
        else
            clip_span(shaded->clip, &span, shaded->scratch, paint_shaded, shaded);
    }
}

static void bitmap_paint_shading(CGContextRef context, const struct shader *shader)
{
    struct bitmap *bitmap = context->kind;
    // The state is that of the call, whatever the shader's code does to it.
    struct clip *clip = clip_retain(context->state->clip);
    const enum blend_mode mode = mode_of(context->state);
    const double alpha = context->state->alpha;
    const struct pixel_box box = clip_box(clip);
    const struct color_space *space = shader->space->space;
    struct shades *shades = NULL;
    struct ramp_table *ramp = NULL;

    if (pixel_box_is_empty(box))
        goto done;
    ramp = ramp_table_get(shader->store, ramp_size(shader->place.length),
                          color_component_count(space) + 1, shader->color, shader->info);
    shades = malloc(sizeof(*shades));
    if (ramp == NULL || shades == NULL) {
        REPORT_MISUSE("no memory for the colours");
        goto done;
    }
    shades_fill(shades, ramp, bitmap, space, alpha);
    if (bitmap_make_writable(bitmap)) {
        struct shaded shaded = {.surface = &bitmap->surface,
                                .place = &shader->place,
                                .clip = clip,
                                .mode = mode,
                                .shades = shades,
                                .scratch = bitmap->scratch};

        for (int32_t y = box.y0; y < box.y1; y++)
            for (int32_t x = box.x0; x < box.x1; x += SHADED_MOST)
                shade_part(&shaded, y, x, box.x1 - x < SHADED_MOST ? box.x1 - x : SHADED_MOST);
    }
done:
    free(shades);
    ramp_table_release(ramp);
    clip_release(clip);
}

static void bitmap_context_destroy(CGContextRef context)
{
    bitmap_destroy(context->kind);
}

// Word for word as measured (coregraphics/types:description), spaces at the ends of lines too.
static CFStringRef bitmap_describe(CGContextRef context)
{
    const struct bitmap *bitmap = context->kind;
    struct format_names names = format_names_of(bitmap->info);
    CFStringRef space = bitmap->space != NULL ? CFCopyDescription(bitmap->space) : NULL;
    CFStringRef text = CFStringCreateWithFormat(
        NULL, NULL,
        CFSTR("<CGContext %p> (kCGContextTypeBitmap)\n\t<%@>\n"
              "\t\tEDR target headroom = 1.000000\n"
              "\t\twidth = %lu, height = %lu, bpc = 8, bpp = %lu, row bytes = %lu, \n"
              "\t\t%s | %s | %s (default) "),
        (const void *)context, space != NULL ? space : CFSTR("(null)"),
        (unsigned long)bitmap->surface.width, (unsigned long)bitmap->surface.height,
        (unsigned long)bitmap->bits_per_pixel, (unsigned long)bitmap->surface.row, names.alpha,
        names.order, names.packing);

    if (space != NULL)
        CFRelease(space);
    return text;
}

static const struct context_ops bitmap_ops = {
    .paint_raster = bitmap_paint_raster,
    .paint_thin = bitmap_paint_thin,
    .paint_box = bitmap_paint_box,
    .clear_raster = bitmap_clear_raster,
    .paint_shading = bitmap_paint_shading,
    .destroy = bitmap_context_destroy,
    .describe = bitmap_describe,
};

struct bitmap *context_bitmap(CGContextRef context)
{
    return context != NULL && context->ops == &bitmap_ops ? context->kind : NULL;
}

// ---- making ----

// How the pixels of a format lie in memory. False when it is not one of phase 1. What a format
// says about the byte of the alpha, whether it is used or skipped, changes nothing in drawing.
static bool surface_format(size_t bits_per_component, CGColorSpaceRef space, CGBitmapInfo info,
                           struct surface *surface, size_t *bits_per_pixel)
{
    CGImageAlphaInfo alpha = (CGImageAlphaInfo)(info & kCGBitmapAlphaInfoMask);
    bool alpha_last = alpha == kCGImageAlphaPremultipliedLast || alpha == kCGImageAlphaNoneSkipLast;
    bool alpha_first =
        alpha == kCGImageAlphaPremultipliedFirst || alpha == kCGImageAlphaNoneSkipFirst;
    CGBitmapInfo order = info & kCGBitmapByteOrderMask;
    CGBitmapInfo known = kCGBitmapAlphaInfoMask | kCGBitmapByteOrderMask;

    if (bits_per_component != 8 || (info & ~known) != 0)
        return false;
    *bits_per_pixel = 8;
    if (alpha == kCGImageAlphaOnly) {
        surface->format = PIXEL_ALPHA8;
        return order == kCGBitmapByteOrderDefault &&
               (space == NULL || CGColorSpaceGetModel(space) == kCGColorSpaceModelMonochrome);
    }
    // 8 bits have no room for values outside 0 to 1.
    if (CGColorSpaceUsesExtendedRange(space))
        return false;
    switch (CGColorSpaceGetModel(space)) {
    case kCGColorSpaceModelMonochrome:
        surface->format = alpha_last ? PIXEL_GRAYA8 : PIXEL_GRAY8;
        surface->position[3] = 1;
        *bits_per_pixel = alpha_last ? 16 : 8;
        return (alpha == kCGImageAlphaNone || alpha_last) && order == kCGBitmapByteOrderDefault;
    case kCGColorSpaceModelRGB:
        break;
    default:
        return false;
    }
    if (!alpha_first && !alpha_last)
        return false;
    surface->format = PIXEL_RGBA8;
    for (uint8_t channel = 0; channel < 4; channel++) // R, G, B, alpha
        surface->position[channel] = (uint8_t)(alpha_first ? (channel + 1) % 4 : channel);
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

// Rows that we allocate begin 32 bytes apart or a multiple of it, as measured
// (coregraphics/bitmap:row).
enum { ROW_ALIGNMENT = 32 };

CGContextRef CGBitmapContextCreateWithData(void *data, size_t width, size_t height,
                                           size_t bitsPerComponent, size_t bytesPerRow,
                                           CGColorSpaceRef space, uint32_t bitmapInfo,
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
    if (bytesPerRow < least || bytesPerRow % (bits_per_pixel / 8) != 0 ||
        bytesPerRow > PTRDIFF_MAX / height) {
        REPORT_MISUSE("the rows are too short or too long, or end inside a pixel");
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
                                   size_t bytesPerRow, CGColorSpaceRef space, uint32_t bitmapInfo)
{
    return CGBitmapContextCreateWithData(data, width, height, bitsPerComponent, bytesPerRow, space,
                                         bitmapInfo, NULL, NULL);
}

CGContextRef bitmap_canvas(CGContextRef like, bool stencil, int32_t width, int32_t height)
{
    const struct bitmap *bitmap = like->kind;
    CGColorSpaceRef space = bitmap->space;
    CGBitmapInfo info = bitmap->info;

    if (stencil || bitmap->surface.format == PIXEL_ALPHA8) {
        space = NULL;
        info = (CGBitmapInfo)kCGImageAlphaOnly;
    }
    else if (bitmap->surface.format == PIXEL_GRAY8) {
        info = (CGBitmapInfo)kCGImageAlphaPremultipliedLast;
    }
    return CGBitmapContextCreate(NULL, (size_t)width, (size_t)height, 8, 0, space, info);
}

const struct surface *bitmap_surface(CGContextRef context)
{
    struct bitmap *bitmap = context_bitmap(context);

    return bitmap != NULL && bitmap_make_writable(bitmap) ? &bitmap->surface : NULL;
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
    // Alpha alone has no colour, and an image needs a space: grey, which is ours.
    space = bitmap->space != NULL ? bitmap->space : color_space_shared(COLOR_DEVICE_GRAY);
    image = image_create((size_t)bitmap->surface.width, (size_t)bitmap->surface.height, 8,
                         bitmap->bits_per_pixel, bitmap->surface.row, space, bitmap->info, provider,
                         NULL, true, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    return image;
}
