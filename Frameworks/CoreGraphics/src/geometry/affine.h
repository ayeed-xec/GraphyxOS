// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Points, boxes and transforms of the engine. The layouts are those of CGPoint, CGRect's
// corners and CGAffineTransform, so the API layer copies them field by field.

#ifndef GEOMETRY_AFFINE_H
#define GEOMETRY_AFFINE_H

#include <stdbool.h>
#include <stdint.h>

struct point {
    double x, y;
};

// x0 <= x1 and y0 <= y1. Functions that may find no points say so in their result.
struct box {
    double x0, y0, x1, y1;
};

// Pixels x0 <= x < x1, y0 <= y < y1. Empty when x0 >= x1 or y0 >= y1.
struct pixel_box {
    int32_t x0, y0, x1, y1;
};

// x' = a x + c y + tx, y' = b x + d y + ty.
struct affine {
    double a, b, c, d, tx, ty;
};

static const struct affine affine_identity = {1, 0, 0, 1, 0, 0};

static inline struct point affine_apply(const struct affine *m, struct point p)
{
    struct point q = {m->a * p.x + m->c * p.y + m->tx, m->b * p.x + m->d * p.y + m->ty};
    return q;
}

// The transform that applies `first` and then `second`.
static inline struct affine affine_concat(const struct affine *first, const struct affine *second)
{
    struct affine r = {
        first->a * second->a + first->b * second->c,
        first->a * second->b + first->b * second->d,
        first->c * second->a + first->d * second->c,
        first->c * second->b + first->d * second->d,
        first->tx * second->a + first->ty * second->c + second->tx,
        first->tx * second->b + first->ty * second->d + second->ty,
    };
    return r;
}

// affine_concat with a scale and with a translation as `first`, without the products that are 0
// but for their sign.
static inline struct affine affine_scale(struct affine m, double sx, double sy)
{
    struct affine r = {m.a * sx, m.b * sx, m.c * sy, m.d * sy, m.tx, m.ty};
    return r;
}

static inline struct affine affine_translate(struct affine m, double tx, double ty)
{
    m.tx = m.tx + m.a * tx + m.c * ty;
    m.ty = m.ty + m.b * tx + m.d * ty;
    return m;
}

static inline bool pixel_box_is_empty(struct pixel_box b)
{
    return b.x0 >= b.x1 || b.y0 >= b.y1;
}

static inline struct pixel_box pixel_box_intersect(struct pixel_box a, struct pixel_box b)
{
    struct pixel_box r = {a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0,
                          a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1};
    return r;
}

#endif
