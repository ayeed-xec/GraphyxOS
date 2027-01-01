// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "blend.h"

#include <math.h>

#include "kernels.h"

static bool four_bytes(enum pixel_format format)
{
    return format == PIXEL_RGBA8 || format == PIXEL_RGBX8;
}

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
    case PIXEL_RGBA8:
    case PIXEL_RGBX8:
        for (int c = 0; c < 3; c++)
            source.pixel[surface->position[c] & 3] = to_byte(limit(color[c]) * a);
        source.pixel[surface->position[3] & 3] =
            surface->format == PIXEL_RGBA8 ? source.alpha : 255;
        break;
    }
    return source;
}

static uint8_t *first_pixel(const struct surface *surface, const struct span *span)
{
    size_t size = four_bytes(surface->format) ? 4 : 1;
    return surface->bytes + (size_t)span->y * surface->row + (size_t)span->x * size;
}

// The definition: blend.h's formulas as they stand there.
void blend_span_scalar(void *context, const struct span *span)
{
    const struct blend_paint *paint = context;
    const struct surface *surface = paint->surface;
    const struct blend_source *source = &paint->source;
    size_t size = four_bytes(surface->format) ? 4 : 1;
    uint8_t *pixel;

    if (span->length <= 0)
        return;
    pixel = first_pixel(surface, span);
    for (int32_t i = 0; i < span->length; i++, pixel += size) {
        uint8_t k = span->mask ? span->mask[i] : span->coverage;

        for (size_t c = 0; c < size; c++) {
            uint8_t s = blend_mul(source->pixel[c], k), d = pixel[c];

            switch (paint->mode) {
            case BLEND_NORMAL:
                pixel[c] = blend_sum(s, blend_mul(d, 255u - blend_mul(source->alpha, k)));
                break;
            case BLEND_COPY:
                pixel[c] = blend_sum(s, blend_mul(d, 255u - k));
                break;
            case BLEND_CLEAR:
                pixel[c] = blend_mul(d, 255u - k);
                break;
            }
        }
        if (surface->format == PIXEL_RGBX8)
            pixel[surface->position[3] & 3] = 255;
    }
}

void blend_span_with(const struct blend_kernels *kernels, const struct blend_paint *paint,
                     const struct span *span)
{
    const struct surface *surface = paint->surface;
    bool four = four_bytes(surface->format);
    struct blend_pattern pattern = {{0}, 255, {0}};
    uint8_t *bytes;
    size_t length, count;

    if (span->length <= 0)
        return;
    bytes = first_pixel(surface, span);
    length = (size_t)span->length;
    count = four ? 4 * length : length;

    if (paint->mode != BLEND_CLEAR)
        for (int c = 0; c < 4; c++)
            pattern.source[c] = paint->source.pixel[four ? c : 0];
    if (paint->mode == BLEND_NORMAL)
        pattern.alpha = paint->source.alpha;
    if (surface->format == PIXEL_RGBX8)
        pattern.set[surface->position[3] & 3] = 255;

    if (span->mask) {
        (four ? kernels->mask4 : kernels->mask1)(bytes, length, span->mask, &pattern);
        return;
    }
    if (span->coverage != 255) {
        for (int c = 0; c < 4; c++)
            pattern.source[c] = blend_mul(pattern.source[c], span->coverage);
        pattern.alpha = blend_mul(pattern.alpha, span->coverage);
    }
    if (pattern.alpha == 255) {
        for (int c = 0; c < 4; c++)
            pattern.source[c] |= pattern.set[c];
        kernels->fill(bytes, count, pattern.source);
    }
    else {
        kernels->constant(bytes, count, &pattern);
    }
}

void blend_span(void *context, const struct span *span)
{
    const struct blend_kernels *kernels = blend_kernels_best();

    if (kernels)
        blend_span_with(kernels, context, span);
    else
        blend_span_scalar(context, span);
}
