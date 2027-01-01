// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Painting spans of one colour into 8-bit pixels (ADR-895). Each kernel has a scalar form, which
// is the definition, and SIMD forms that give the same bytes.

#ifndef BLEND_BLEND_H
#define BLEND_BLEND_H

#include <stddef.h>
#include <stdint.h>

#include "../raster/raster.h"

// Phase 1 has three of the 28 modes.
enum blend_mode { BLEND_NORMAL, BLEND_COPY, BLEND_CLEAR };

// How a pixel lies in memory. In the four-byte formats `position` of a surface says which byte
// holds which channel.
enum pixel_format {
    PIXEL_ALPHA8, // coverage alone
    PIXEL_GRAY8,  // no alpha: the destination is opaque
    PIXEL_RGBA8,  // premultiplied, with alpha
    PIXEL_RGBX8,  // no alpha: the destination is opaque; the fourth byte is stored as 255
};

struct surface {
    uint8_t *bytes; // of row 0
    size_t row;     // bytes from one row to the next
    int32_t width, height;
    enum pixel_format format;
    uint8_t position[4]; // byte offset of R, G, B and A or X; only in four-byte formats
};

// a times b / 255 to the nearest, for a, b <= 255; exact.
static inline uint8_t blend_mul(uint32_t a, uint32_t b)
{
    uint32_t t = a * b + 128;
    return (uint8_t)((t + (t >> 8)) >> 8);
}

// One colour, ready for a surface: premultiplied bytes in memory order.
struct blend_source {
    uint8_t pixel[4]; // 1 byte used in one-byte formats
    uint8_t alpha;
};

// `color` is R, G, B or gray, encoded in the surface's own space, not premultiplied; each value
// and alpha are limited to 0 .. 1, NaN is 0, and round(value * alpha * 255) is stored.
struct blend_source blend_source_make(const struct surface *surface, const double *color,
                                      double alpha);

// With k = coverage and s' = mul(s, k):
//   normal: d = s' + mul(d, 255 - mul(alpha, k))
//   copy:   d = s' + mul(d, 255 - k)
//   clear:  d = mul(d, 255 - k)
// In formats without alpha copy stores the colour times its alpha and clear stores 0.
// Sums are limited to 255. The span lies inside the surface.
struct blend_paint {
    const struct surface *surface;
    struct blend_source source;
    enum blend_mode mode;
};
// A span_function; `context` is a struct blend_paint.
void blend_span(void *context, const struct span *span);
// The same through the scalar forms only, for tests.
void blend_span_scalar(void *context, const struct span *span);

#endif
