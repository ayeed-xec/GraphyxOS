// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "tiling.h"

#include <math.h>

// So large that a double still has the parts of a pixel.
static const double farthest = 1e12;

// The sine of the angle between two steps that are one line.
static const double flat = 1e-9;

static double length_of(struct point step)
{
    return sqrt(step.x * step.x + step.y * step.y);
}

static bool is_near(double value)
{
    return fabs(value) <= farthest; // false for what is not a number
}

static struct box box_mapped(const struct affine *m, struct box box)
{
    struct point p = affine_apply(m, (struct point){box.x0, box.y0});
    double width = box.x1 - box.x0, height = box.y1 - box.y0;
    double ax = m->a * width, ay = m->b * width, bx = m->c * height, by = m->d * height;

    return (struct box){p.x + fmin(ax, 0) + fmin(bx, 0), p.y + fmin(ay, 0) + fmin(by, 0),
                        p.x + fmax(ax, 0) + fmax(bx, 0), p.y + fmax(ay, 0) + fmax(by, 0)};
}

static double nearest(double value)
{
    return floor(value + 0.5);
}

static void make_straight(struct tiling *t, struct box bounds, bool distort)
{
    double x = 1, y = 1;

    t->straight = true;
    // Steps below a pixel have no whole pixels to go to.
    t->constant = distort || t->across.x < 1 || t->up.y < 1 ||
                  (nearest(t->across.x) == t->across.x && nearest(t->up.y) == t->up.y);
    if (t->constant) {
        x = fmax(nearest(t->across.x), 1);
        y = fmax(nearest(t->up.y), 1);
        t->cell.a *= x / t->across.x;
        t->cell.c *= x / t->across.x;
        t->cell.b *= y / t->up.y;
        t->cell.d *= y / t->up.y;
        t->across.x = x;
        t->up.y = y;
    }
    t->bounds = box_mapped(&t->cell, bounds);
    x = nearest(t->bounds.x0) - t->bounds.x0;
    y = nearest(t->bounds.y1) - t->bounds.y1;
    t->cell.tx += x;
    t->cell.ty += y;
    // The whole numbers themselves and not a sum that is almost one.
    t->bounds = (struct box){nearest(t->bounds.x0), t->bounds.y0 + y, t->bounds.x1 + x,
                             nearest(t->bounds.y1)};
}

// Draws every n-th cell n times as large along one of the cell's axes when they are less than a
// pixel apart.
static double thin_out(struct point *step)
{
    double length = length_of(*step), times;

    if (length >= 1)
        return 1;
    times = ceil(1 / length);
    step->x *= times;
    step->y *= times;
    return times;
}

static bool is_near_box(struct box box)
{
    return is_near(box.x0) && is_near(box.y0) && is_near(box.x1) && is_near(box.y1);
}

bool tiling_make(struct tiling *tiling, const struct affine *m, struct box bounds, double x_step,
                 double y_step, bool distort)
{
    struct tiling t = {.cell = *m};
    double area;

    x_step = fabs(x_step);
    y_step = fabs(y_step);
    if (!(x_step > 0 && y_step > 0 && bounds.x1 > bounds.x0 && bounds.y1 > bounds.y0))
        return false;
    t.across = (struct point){m->a * x_step, m->b * x_step};
    t.up = (struct point){m->c * y_step, m->d * y_step};
    t.bounds = box_mapped(m, bounds);
    area = t.across.x * t.up.y - t.across.y * t.up.x;
    if (!is_near_box(t.bounds) || !is_near(t.across.x) || !is_near(t.across.y) ||
        !is_near(t.up.x) || !is_near(t.up.y) ||
        !(fabs(area) > flat * length_of(t.across) * length_of(t.up)))
        return false;
    if (m->b == 0 && m->c == 0) {
        t.across = (struct point){fabs(t.across.x), 0};
        t.up = (struct point){0, fabs(t.up.y)};
        make_straight(&t, bounds, distort);
    }
    else if (m->a == 0 && m->d == 0) {
        double across = fabs(t.up.x), up = fabs(t.across.y);

        t.across = (struct point){across, 0};
        t.up = (struct point){0, up};
        make_straight(&t, bounds, distort);
    }
    else {
        struct point corner = {bounds.x0, bounds.y0}, at = affine_apply(m, corner);
        double x = thin_out(&t.across), y = thin_out(&t.up);

        if (x > 1 || y > 1) {
            t.cell = affine_scale(t.cell, x, y);
            t.cell.tx = at.x - t.cell.a * corner.x - t.cell.c * corner.y;
            t.cell.ty = at.y - t.cell.b * corner.x - t.cell.d * corner.y;
            t.bounds = box_mapped(&t.cell, bounds);
        }
    }
    // Stretching can have made it larger.
    if (!is_near_box(t.bounds) || !is_near(t.cell.tx) || !is_near(t.cell.ty))
        return false;
    *tiling = t;
    return true;
}

struct point tiling_offset(const struct tiling *tiling, int64_t i, int64_t j)
{
    double x = (double)i, y = (double)j;

    if (tiling->straight)
        return (struct point){nearest(x * tiling->across.x), nearest(y * tiling->up.y)};
    return (struct point){x * tiling->across.x + y * tiling->up.x,
                          x * tiling->across.y + y * tiling->up.y};
}

bool tiling_range(const struct tiling *tiling, struct pixel_box box, int64_t most,
                  struct tile_range *range)
{
    const struct point across = tiling->across, up = tiling->up;
    const double area = across.x * up.y - across.y * up.x;
    // Where the cell 0, 0 would have to be moved to touch the box.
    const double x[2] = {box.x0 - tiling->bounds.x1, box.x1 - tiling->bounds.x0};
    const double y[2] = {box.y0 - tiling->bounds.y1, box.y1 - tiling->bounds.y0};
    double i0 = INFINITY, i1 = -INFINITY, j0 = INFINITY, j1 = -INFINITY;

    for (int corner = 0; corner < 4; corner++) {
        double dx = x[corner & 1], dy = y[corner >> 1];
        double i = (dx * up.y - dy * up.x) / area, j = (dy * across.x - dx * across.y) / area;

        i0 = fmin(i0, i);
        i1 = fmax(i1, i);
        j0 = fmin(j0, j);
        j1 = fmax(j1, j);
    }
    // One more on each side, for what was rounded.
    i0 = floor(i0) - 1;
    j0 = floor(j0) - 1;
    i1 = ceil(i1) + 2;
    j1 = ceil(j1) + 2;
    if (!(fabs(i0) < 1e15 && fabs(i1) < 1e15 && fabs(j0) < 1e15 && fabs(j1) < 1e15) ||
        (i1 - i0) * (j1 - j0) > (double)most)
        return false;
    *range = (struct tile_range){(int64_t)i0, (int64_t)j0, (int64_t)i1, (int64_t)j1};
    return true;
}
