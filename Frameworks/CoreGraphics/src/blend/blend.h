// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Painting spans of one colour, or of a row of pixels, into 8-bit pixels (ADR-895). Each kernel has
// a scalar form, which is the definition, and SIMD forms that give the same bytes.

#ifndef BLEND_BLEND_H
#define BLEND_BLEND_H

#include <stddef.h>
#include <stdint.h>

#include "../raster/raster.h"

// Phase 1 has three of the 28 modes.
enum blend_mode { BLEND_NORMAL, BLEND_COPY, BLEND_CLEAR };

// How a pixel lies in memory: premultiplied, where there is alpha. In the formats with more than
// one byte `position` of a surface says which byte holds which channel. A format that skips the
// byte of the alpha is one of these too, because the alpha is stored there all the same.
enum pixel_format {
    PIXEL_ALPHA8, // coverage alone
    PIXEL_GRAY8,  // no alpha: the destination is opaque
    PIXEL_GRAYA8, // gray and alpha
    PIXEL_RGBA8,
};

static inline size_t blend_pixel_size(enum pixel_format format)
{
    return format == PIXEL_RGBA8 ? 4 : format == PIXEL_GRAYA8 ? 2 : 1;
}

struct surface {
    uint8_t *bytes; // of row 0
    size_t row;     // bytes from one row to the next
    int32_t width, height;
    enum pixel_format format;
    uint8_t position[4]; // byte offset of R, G, B and A; of gray, -, - and A
};

// x / 255 without its fraction, for x <= 65279; exact, and every sum below is within that.
static inline uint8_t blend_div255(uint32_t x)
{
    return (uint8_t)((x + 1 + (x >> 8)) >> 8);
}

// a times b / 255 to the nearest, for a, b <= 255; exact, as there are no ties.
static inline uint8_t blend_mul(uint32_t a, uint32_t b)
{
    return blend_div255(a * b + 127);
}

// The same to the next whole number above.
static inline uint8_t blend_mul_up(uint32_t a, uint32_t b)
{
    return blend_div255(a * b + 254);
}

// One colour, ready for a surface: premultiplied bytes in memory order.
struct blend_source {
    uint8_t pixel[4]; // as many bytes as a pixel has, none above `alpha`
    uint8_t alpha;
};

// `color` is R, G, B or gray, encoded in the surface's own space, not premultiplied; each value
// and alpha are limited to 0 .. 1, NaN is 0, and round(value * alpha * 255) is stored.
struct blend_source blend_source_make(const struct surface *surface, const double *color,
                                      double alpha);

// The same colour with 16 bits a channel, 255 * 256 for 1, in the order of a pixel's bytes; for
// PIXEL_GRAY8 the second is the alpha. None is above the alpha.
struct blend_deep {
    uint16_t channel[4];
};
struct blend_deep blend_deep_make(const struct surface *surface, const double *color, double alpha);

// With k = coverage, s and a = the source's byte and alpha, and / without the fraction:
//   normal, a < 255:  d = (s k + d (255 - mul(a, k)) + 127) / 255
//   normal, a = 255:  d = (s k + d (255 - k)) / 255
//   copy:             d = (s k + d (255 - k)) / 255
//   clear:            d = mul(d, 255 - k)
// and in the formats of one byte
//   normal:           d = mul_up(s, k) + d (255 - mul_up(a, k)) / 255
// The roundings differ because they do on macOS (coregraphics/blend:over-gray, over-rgba,
// over-table, cover-alpha, copy-clear and coregraphics/fill:alpha). Not measured: partial coverage
// in gray, in gray with alpha, and for copy and clear in one byte.
// In formats without alpha copy stores the colour times its alpha and clear stores 0.
// The span lies inside the surface.
struct blend_paint {
    const struct surface *surface;
    struct blend_source source;
    enum blend_mode mode;
};
// A span_function; `context` is a struct blend_paint.
void blend_span(void *context, const struct span *span);
// The same through the scalar forms only, for tests.
void blend_span_scalar(void *context, const struct span *span);

// A colour for each pixel of a span, as the bytes the surface would hold: premultiplied and in
// its order. Each pixel is painted as if it were the one colour of a span. That is a choice: what
// macOS does with the pixels of a gradient or an image under partial coverage is not measured.
struct blend_row {
    const uint8_t *pixels; // the first belongs to span->x; no byte is above its pixel's alpha
    const uint8_t *alpha;  // of each pixel, for PIXEL_GRAY8 in normal mode, else not read
    bool opaque;           // every alpha is 255; false is always right, only slower
};
void blend_row(const struct surface *surface, enum blend_mode mode, const struct span *span,
               const struct blend_row *row);
void blend_row_scalar(const struct surface *surface, enum blend_mode mode, const struct span *span,
                      const struct blend_row *row);

#endif
