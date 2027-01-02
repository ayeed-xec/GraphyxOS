// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "blend.h"

#include <math.h>
#include <string.h>

#include "kernels.h"

static double limit(double x)
{
    return x > 0 ? x < 1 ? x : 1 : 0; // NaN too is 0
}

static uint8_t to_byte(double x)
{
    return (uint8_t)round(x * 255);
}

struct blend_source blend_source_make(const struct surface *surface, const double *color,
                                      double alpha)
{
    struct blend_source source = {{0}, 0};
    double a = limit(alpha);

    source.alpha = to_byte(a);
    switch (surface->format) {
    case PIXEL_ALPHA8:
        source.pixel[0] = source.alpha;
        break;
    case PIXEL_GRAY8:
        source.pixel[0] = to_byte(limit(color[0]) * a);
        break;
    case PIXEL_GRAYA8:
        source.pixel[surface->position[0] & 1] = to_byte(limit(color[0]) * a);
        source.pixel[surface->position[3] & 1] = source.alpha;
        break;
    case PIXEL_RGBA8:
        for (int c = 0; c < 3; c++)
            source.pixel[surface->position[c] & 3] = to_byte(limit(color[c]) * a);
        source.pixel[surface->position[3] & 3] = source.alpha;
        break;
    }
    return source;
}

static uint16_t to_deep(double x)
{
    return (uint16_t)round(x * (255 * 256));
}

struct blend_deep blend_deep_make(const struct surface *surface, const double *color, double alpha)
{
    struct blend_deep deep = {{0}};
    double a = limit(alpha);

    switch (surface->format) {
    case PIXEL_ALPHA8:
        deep.channel[0] = to_deep(a);
        break;
    case PIXEL_GRAY8:
        deep.channel[0] = to_deep(limit(color[0]) * a);
        deep.channel[1] = to_deep(a);
        break;
    case PIXEL_GRAYA8:
        deep.channel[surface->position[0] & 1] = to_deep(limit(color[0]) * a);
        deep.channel[surface->position[3] & 1] = to_deep(a);
        break;
    case PIXEL_RGBA8:
        for (int c = 0; c < 3; c++)
            deep.channel[surface->position[c] & 3] = to_deep(limit(color[c]) * a);
        deep.channel[surface->position[3] & 3] = to_deep(a);
        break;
    }
    return deep;
}

static uint8_t *first_pixel(const struct surface *surface, const struct span *span)
{
    size_t size = blend_pixel_size(surface->format);
    return surface->bytes + (size_t)span->y * surface->row + (size_t)span->x * size;
}

// The definition: blend.h's formulas as they stand there.
static uint8_t paint_byte(enum blend_mode mode, size_t size, uint32_t s, uint32_t a, uint32_t k,
                          uint32_t d)
{
    if (mode == BLEND_CLEAR)
        return blend_mul(d, 255 - k);
    if (mode == BLEND_NORMAL && size == 1)
        return (uint8_t)(blend_mul_up(s, k) + blend_div255(d * (255 - blend_mul_up(a, k))));
    if (mode == BLEND_NORMAL && a < 255)
        return blend_div255(s * k + d * (255 - blend_mul(a, k)) + 127);
    return blend_div255(s * k + d * (255 - k));
}

void blend_span_scalar(void *context, const struct span *span)
{
    const struct blend_paint *paint = context;
    const struct surface *surface = paint->surface;
    const struct blend_source *source = &paint->source;
    size_t size = blend_pixel_size(surface->format);
    uint32_t a = source->alpha;
    uint8_t *pixel;

    if (span->length <= 0)
        return;
    pixel = first_pixel(surface, span);
    for (int32_t i = 0; i < span->length; i++, pixel += size) {
        uint32_t k = span->mask ? span->mask[i] : span->coverage;

        for (size_t c = 0; c < size; c++)
            pixel[c] = paint_byte(paint->mode, size, source->pixel[c], a, k, pixel[c]);
    }
}

// Each coverage twice, then it is a mask of bytes.
static void mask2(const struct blend_kernels *kernels, uint8_t *bytes, size_t pixels,
                  const uint8_t *mask, const struct blend_pattern *pattern)
{
    uint8_t twice[256];

    while (pixels > 0) {
        size_t count = pixels < sizeof(twice) / 2 ? pixels : sizeof(twice) / 2;

        for (size_t i = 0; i < count; i++)
            twice[2 * i] = twice[2 * i + 1] = mask[i];
        kernels->mask1(bytes, 2 * count, twice, pattern);
        bytes += 2 * count;
        mask += count;
        pixels -= count;
    }
}

void blend_span_with(const struct blend_kernels *kernels, const struct blend_paint *paint,
                     const struct span *span)
{
    const struct surface *surface = paint->surface;
    size_t size = blend_pixel_size(surface->format);
    bool up = size == 1 && paint->mode == BLEND_NORMAL;
    struct blend_pattern pattern = {{0}, 255, 0};
    uint16_t add[4];
    uint32_t k = span->coverage;
    uint8_t *bytes, keep;
    size_t length, count;

    if (span->length <= 0)
        return;
    bytes = first_pixel(surface, span);
    length = (size_t)span->length;
    count = size * length;

    if (paint->mode != BLEND_CLEAR)
        for (size_t c = 0; c < 4; c++)
            pattern.source[c] = paint->source.pixel[c % size];
    if (paint->mode == BLEND_NORMAL)
        pattern.alpha = paint->source.alpha;
    if (paint->mode == BLEND_CLEAR || (!up && pattern.alpha < 255))
        pattern.bias = 127;

    if (span->mask) {
        if (size == 4)
            kernels->mask4(bytes, length, span->mask, &pattern);
        else if (size == 2)
            mask2(kernels, bytes, length, span->mask, &pattern);
        else
            (up ? kernels->mask1_up : kernels->mask1)(bytes, length, span->mask, &pattern);
        return;
    }
    for (int c = 0; c < 4; c++)
        add[c] = (uint16_t)(up ? 255u * blend_mul_up(pattern.source[c], k)
                               : pattern.source[c] * k + pattern.bias);
    keep = 255 - (up ? blend_mul_up(pattern.alpha, k) : blend_mul(pattern.alpha, k));
    if (keep == 0) {
        for (int c = 0; c < 4; c++)
            pattern.source[c] = blend_div255(add[c]);
        kernels->fill(bytes, count, pattern.source);
    }
    else
        kernels->constant(bytes, count, add, keep);
}

void blend_span(void *context, const struct span *span)
{
    const struct blend_kernels *kernels = blend_kernels_best();

    if (kernels)
        blend_span_with(kernels, context, span);
    else
        blend_span_scalar(context, span);
}

// Where the alpha of the first pixel of a row is; the next is a pixel further.
static const uint8_t *first_alpha(const struct surface *surface, const struct blend_row *row)
{
    switch (surface->format) {
    case PIXEL_ALPHA8:
        return row->pixels;
    case PIXEL_GRAY8:
        return row->alpha;
    case PIXEL_GRAYA8:
        return row->pixels + (surface->position[3] & 1);
    case PIXEL_RGBA8:
        break;
    }
    return row->pixels + (surface->position[3] & 3);
}

void blend_row_scalar(const struct surface *surface, enum blend_mode mode, const struct span *span,
                      const struct blend_row *row)
{
    size_t size = blend_pixel_size(surface->format);
    const uint8_t *source = row->pixels, *alpha = first_alpha(surface, row);
    uint8_t *pixel;

    if (span->length <= 0)
        return;
    pixel = first_pixel(surface, span);
    for (size_t i = 0; i < (size_t)span->length; i++) {
        uint32_t k = span->mask ? span->mask[i] : span->coverage;
        uint32_t a = mode == BLEND_NORMAL ? alpha[i * size] : 255;

        for (size_t c = 0; c < size; c++, pixel++, source++)
            *pixel = paint_byte(mode, size, *source, a, k, *pixel);
    }
}

// Values that are `step` bytes apart, each `size` times.
static void spread(uint8_t *bytes, size_t pixels, size_t size, const uint8_t *values, size_t step)
{
    if (size == 4)
        for (size_t i = 0; i < pixels; i++) {
            uint32_t four = values[i * step] * 0x01010101u;
            memcpy(bytes + 4 * i, &four, 4);
        }
    else
        for (size_t i = 0; i < pixels; i++)
            bytes[2 * i] = bytes[2 * i + 1] = values[i * step];
}

void blend_row_with(const struct blend_kernels *kernels, const struct surface *surface,
                    enum blend_mode mode, const struct span *span, const struct blend_row *row)
{
    enum { BLOCK = 256 };
    size_t size = blend_pixel_size(surface->format), length, pixels = BLOCK / size;
    bool solid = mode == BLEND_COPY || row->opaque;
    const uint8_t *source = row->pixels, *alpha = first_alpha(surface, row), *mask = span->mask;
    uint8_t alphas[BLOCK], coverage[BLOCK], *bytes;

    if (span->length <= 0)
        return;
    if (mode == BLEND_CLEAR) { // no colour is used
        struct blend_paint paint = {surface, {{0}, 0}, mode};
        blend_span_with(kernels, &paint, span);
        return;
    }
    bytes = first_pixel(surface, span);
    length = (size_t)span->length;
    if (solid && !mask && span->coverage == 255) {
        memcpy(bytes, source, length * size);
        return;
    }
    if (solid)
        memset(alphas, 255, sizeof alphas);
    if (!mask)
        memset(coverage, span->coverage, sizeof coverage);
    for (size_t count; length > 0; length -= count) {
        const uint8_t *a = alphas, *k = coverage;

        count = length < pixels ? length : pixels;
        if (!solid && size == 1)
            a = alpha;
        else if (!solid)
            spread(alphas, count, size, alpha, size);
        if (mask && size == 1)
            k = mask;
        else if (mask)
            spread(coverage, count, size, mask, 1);
        (size == 1 && mode == BLEND_NORMAL ? kernels->row_up : kernels->row)(bytes, count * size,
                                                                             source, a, k);
        bytes += count * size;
        source += count * size;
        if (!solid)
            alpha += count * size;
        if (mask)
            mask += count;
    }
}

void blend_row(const struct surface *surface, enum blend_mode mode, const struct span *span,
               const struct blend_row *row)
{
    const struct blend_kernels *kernels = blend_kernels_best();

    if (kernels)
        blend_row_with(kernels, surface, mode, span, row);
    else
        blend_row_scalar(surface, mode, span, row);
}
