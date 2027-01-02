// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Painting with patterns. The cell is drawn into a bitmap of its own, a canvas, in one of three
// ways:
//   - The canvas is one step wide and high and repeats. Then the program's code is called once.
//   - The canvas is as large as what is painted, and a picture of one cell is put at every place.
//     That is for cells that are not the same number of pixels apart. One call too.
//   - The canvas is as large as what is painted, and the code is called for each cell. That is for
//     turned cells, and for cells much larger than what is painted.

#include "tiles.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../blend/blend.h"
#include "../paint/tiling.h"

enum { PATTERNS_DEEPEST = 8 }; // patterns in cells of patterns

// One pattern and where its cells are drawn.
struct drawing {
    CGContextRef context; // that is painted
    const struct CGPattern *pattern;
    struct pattern_frame frame;
    struct tiling tiling;
    struct pixel_box box; // what is painted
};

static int64_t box_area(struct pixel_box box)
{
    return (int64_t)(box.x1 - box.x0) * (box.y1 - box.y0);
}

// Calls the program's code for the cell that is `by` from the first, into a canvas that shows `at`
// and what is right of it and below.
static void draw_cell(const struct drawing *drawing, CGContextRef canvas, struct point by,
                      struct point at)
{
    const struct CGPattern *pattern = drawing->pattern;
    const struct pattern_frame *outer = drawing->context->patterns;
    struct affine cell = drawing->tiling.cell, up = {1, 0, 0, -1, 0, canvas->bounds.y1};

    cell.tx += by.x - at.x;
    cell.ty += by.y - at.y;
    context_restart(canvas, affine_concat(&cell, &up));
    CGContextClipToRect(canvas, pattern->bounds);
    drawing->context->patterns = canvas->patterns = &drawing->frame;
    pattern->callbacks.drawPattern(pattern->info, canvas);
    // The code may have kept the canvas.
    canvas->patterns = NULL;
    drawing->context->patterns = outer;
}

// Puts a picture on a canvas with its first pixel at x, y. What is outside is left out, or goes on
// at the other side.
static void put(const struct surface *canvas, const struct surface *picture, int64_t x, int64_t y,
                bool around)
{
    const size_t pixel = blend_pixel_size(canvas->format);

    for (int32_t row = 0; row < picture->height; row++) {
        int64_t to = y + row;

        if (around)
            to = (to % canvas->height + canvas->height) % canvas->height;
        if (to < 0 || to >= canvas->height)
            continue;
        for (int64_t from = 0, next; from < picture->width; from = next) {
            int64_t left = x + from, length;
            struct blend_row pixels = {NULL, NULL, false};
            struct span span;

            if (around)
                left = (left % canvas->width + canvas->width) % canvas->width;
            if (left >= canvas->width)
                break;
            if (left < 0) {
                next = from - left;
                continue;
            }
            length = picture->width - from;
            if (length > canvas->width - left)
                length = canvas->width - left;
            next = from + length;
            pixels.pixels = picture->bytes + (size_t)row * picture->row + (size_t)from * pixel;
            span = (struct span){(int32_t)to, (int32_t)left, (int32_t)length, 255, NULL};
            blend_row(canvas, BLEND_NORMAL, &span, &pixels);
        }
    }
}

// The pixels that the first cell touches. False when they are too many to keep: much more than
// what is painted.
static bool cell_pixels(const struct drawing *drawing, struct pixel_box *pixels)
{
    const struct box bounds = drawing->tiling.bounds;
    const double noise = 1.0 / 4096; // a part of a pixel that leaves no coverage
    const double x0 = floor(bounds.x0 + noise), y0 = floor(bounds.y0 + noise);
    const double width = ceil(bounds.x1 - noise) - x0, height = ceil(bounds.y1 - noise) - y0;

    if (!(fabs(x0) < INT32_MAX / 2 && fabs(y0) < INT32_MAX / 2 && width >= 1 && height >= 1 &&
          width <= (double)RASTER_MAX_SIZE && height <= (double)RASTER_MAX_SIZE &&
          width * height <= 4 * (double)box_area(drawing->box) + 65536))
        return false;
    *pixels =
        (struct pixel_box){(int32_t)x0, (int32_t)y0, (int32_t)(x0 + width), (int32_t)(y0 + height)};
    return true;
}

static CGContextRef draw_first(const struct drawing *drawing, struct pixel_box cell, int32_t width,
                               int32_t height)
{
    CGContextRef canvas =
        bitmap_canvas(drawing->context, !drawing->pattern->colored, width, height);

    if (canvas != NULL)
        draw_cell(drawing, canvas, (struct point){0, 0}, (struct point){cell.x0, cell.y0});
    return canvas;
}

// A canvas of one step.
static CGContextRef draw_repeating(const struct drawing *drawing, struct pixel_box cell)
{
    const int32_t width = (int32_t)drawing->tiling.across.x;
    const int32_t height = (int32_t)drawing->tiling.up.y;
    CGContextRef picture, canvas;
    const struct surface *from, *to;

    if (cell.x1 - cell.x0 <= width && cell.y1 - cell.y0 <= height)
        return draw_first(drawing, cell, width, height);
    // The cells lie on each other.
    picture = draw_first(drawing, cell, cell.x1 - cell.x0, cell.y1 - cell.y0);
    canvas = bitmap_canvas(drawing->context, !drawing->pattern->colored, width, height);
    from = bitmap_surface(picture);
    to = bitmap_surface(canvas);
    if (from != NULL && to != NULL) {
        put(to, from, 0, 0, true);
    }
    else {
        CGContextRelease(canvas);
        canvas = NULL;
    }
    CGContextRelease(picture);
    return canvas;
}

// A canvas of all that is painted. `cell` is NULL when the code is to be called for each.
static CGContextRef draw_all(const struct drawing *drawing, const struct pixel_box *cell,
                             const struct tile_range *range)
{
    const struct pixel_box box = drawing->box;
    const struct box bounds = drawing->tiling.bounds;
    CGContextRef picture = NULL, canvas;
    const struct surface *from = NULL, *to;

    canvas = bitmap_canvas(drawing->context, !drawing->pattern->colored, box.x1 - box.x0,
                           box.y1 - box.y0);
    to = bitmap_surface(canvas);
    if (to != NULL && cell != NULL) {
        picture = draw_first(drawing, *cell, cell->x1 - cell->x0, cell->y1 - cell->y0);
        from = bitmap_surface(picture);
    }
    if (to == NULL || (cell != NULL && from == NULL)) {
        CGContextRelease(picture);
        CGContextRelease(canvas);
        return NULL;
    }
    // Rows count down: from the lowest row of cells up.
    for (int64_t j = range->j0; j < range->j1; j++)
        for (int64_t i = range->i0; i < range->i1; i++) {
            struct point by = tiling_offset(&drawing->tiling, i, j);

            if (bounds.x1 + by.x <= box.x0 || bounds.x0 + by.x >= box.x1 ||
                bounds.y1 + by.y <= box.y0 || bounds.y0 + by.y >= box.y1)
                continue;
            if (cell != NULL)
                put(to, from, cell->x0 + (int64_t)by.x - box.x0, cell->y0 + (int64_t)by.y - box.y0,
                    false);
            else
                draw_cell(drawing, canvas, by, (struct point){box.x0, box.y0});
        }
    CGContextRelease(picture);
    return canvas;
}

static uint8_t byte_of(double part)
{
    return part >= 1 ? 255 : part > 0 ? (uint8_t)(part * 255 + 0.5) : 0;
}

// Gives the canvas's pixels the surface's format, the colour of a stencil, and the alpha.
static bool tiles_finish(struct tiles *tiles, CGContextRef context, const struct paint *paint,
                         double alpha)
{
    const struct surface *from = bitmap_surface(tiles->canvas);
    const struct surface *to = bitmap_surface(context);
    const bool stencil = !paint->pattern->colored;
    struct blend_source source = {{0}, 0};
    size_t size, count;
    uint8_t whole;

    if (from == NULL || to == NULL)
        return false;
    size = blend_pixel_size(from->format);
    tiles->pixel = blend_pixel_size(to->format);
    whole = byte_of(paint->components[CGColorSpaceGetNumberOfComponents(paint->space)] * alpha);
    if (stencil)
        source = bitmap_source(context, paint, alpha);
    tiles->opaque = true;
    if (!stencil && to->format != PIXEL_GRAY8) {
        const size_t alpha_at = from->format == PIXEL_ALPHA8 ? 0 : from->position[3];

        for (int32_t y = 0; y < tiles->height; y++) {
            uint8_t *row = from->bytes + (size_t)y * from->row;

            count = (size_t)tiles->width * size;
            for (size_t i = 0; whole < 255 && i < count; i++)
                row[i] = blend_mul(row[i], whole);
            for (size_t i = alpha_at; tiles->opaque && i < count; i += size)
                tiles->opaque = row[i] == 255;
        }
        tiles->pixels = from->bytes;
        tiles->row = from->row;
        return true;
    }
    count = (size_t)tiles->width * (size_t)tiles->height;
    tiles->made = malloc(count * tiles->pixel);
    if (to->format == PIXEL_GRAY8)
        tiles->alpha = malloc(count);
    if (tiles->made == NULL || (to->format == PIXEL_GRAY8 && tiles->alpha == NULL))
        return false;
    for (size_t i = 0; i < count; i++) {
        const uint8_t *pixel =
            from->bytes + i / (size_t)tiles->width * from->row + i % (size_t)tiles->width * size;
        uint8_t own;

        if (stencil) {
            own = blend_mul(source.alpha, pixel[0]);
            for (size_t c = 0; c < tiles->pixel; c++)
                tiles->made[i * tiles->pixel + c] = blend_mul(source.pixel[c], pixel[0]);
        }
        else {
            own = blend_mul(pixel[from->position[3]], whole);
            tiles->made[i] = blend_mul(pixel[from->position[0]], whole);
        }
        if (tiles->alpha != NULL)
            tiles->alpha[i] = own;
        tiles->opaque = tiles->opaque && own == 255;
    }
    tiles->pixels = tiles->made;
    tiles->row = (size_t)tiles->width * tiles->pixel;
    CGContextRelease(tiles->canvas);
    tiles->canvas = NULL;
    return true;
}

static bool may_draw(CGContextRef context, const struct CGPattern *pattern)
{
    int depth = 0;

    for (const struct pattern_frame *at = context->patterns; at != NULL; at = at->outer)
        if (at->pattern == pattern || ++depth >= PATTERNS_DEEPEST) {
            REPORT_MISUSE("a pattern is painted with itself, or patterns are too deep in others");
            return false;
        }
    return pattern->callbacks.drawPattern != NULL;
}

// Chooses one of the three ways.
static bool tiles_draw(struct tiles *tiles, struct drawing *drawing, const struct affine *rows)
{
    const struct CGPattern *pattern = drawing->pattern;
    const CGRect b = pattern->bounds;
    const struct box bounds = {b.origin.x, b.origin.y, b.origin.x + b.size.width,
                               b.origin.y + b.size.height};
    const struct pixel_box box = drawing->box;
    const int64_t area = box_area(box);
    bool distort = pattern->tiling != kCGPatternTilingNoDistortion;
    struct tile_range range;
    struct pixel_box cell;

    for (;; distort = true) {
        const struct tiling *t = &drawing->tiling;
        bool kept;

        if (!tiling_make(&drawing->tiling, rows, bounds, pattern->x_step, pattern->y_step, distort))
            return false;
        kept = t->straight && cell_pixels(drawing, &cell);
        if (kept && t->constant && t->across.x * t->up.y <= (double)area) {
            tiles->canvas = draw_repeating(drawing, cell);
            tiles->repeats = true;
            tiles->x0 = cell.x0;
            tiles->y0 = cell.y0;
            tiles->width = (int32_t)t->across.x;
            tiles->height = (int32_t)t->up.y;
            return true;
        }
        if (tiling_range(t, box, 4 * area + 4096, &range)) {
            double cells = (double)(range.i1 - range.i0) * (double)(range.j1 - range.j0);

            // Cells that lie on each other many times over can wait for the repeating canvas.
            if (!kept || t->constant ||
                cells * (double)box_area(cell) <= 64 * (double)area + (1 << 20)) {
                tiles->canvas = draw_all(drawing, kept ? &cell : NULL, &range);
                tiles->x0 = box.x0;
                tiles->y0 = box.y0;
                tiles->width = box.x1 - box.x0;
                tiles->height = box.y1 - box.y0;
                return true;
            }
        }
        if (!t->straight || t->constant) {
            REPORT_MISUSE("the cells of the pattern are too many");
            return false;
        }
    }
}

struct tiles *tiles_create(CGContextRef context, const struct paint *paint, double alpha,
                           struct pixel_box box)
{
    const struct CGPattern *pattern = paint->pattern;
    const CGSize phase = context->state->pattern_phase;
    struct affine rows = context_rows(context), base = context->pattern_space;
    struct drawing drawing = {
        context, pattern, {pattern, context->patterns}, {.straight = false}, box};
    struct tiles *tiles;

    if (pixel_box_is_empty(box) || !may_draw(context, pattern))
        return NULL;
    tiles = calloc(1, sizeof(*tiles));
    if (tiles == NULL)
        return NULL;
    base.tx += phase.width;
    base.ty += phase.height;
    rows = affine_concat(&base, &rows);
    rows = affine_concat(&pattern->matrix, &rows);
    if (tiles_draw(tiles, &drawing, &rows) && tiles->canvas != NULL &&
        tiles_finish(tiles, context, paint, alpha))
        return tiles;
    tiles_destroy(tiles);
    return NULL;
}

void tiles_destroy(struct tiles *tiles)
{
    if (tiles == NULL)
        return;
    CGContextRelease(tiles->canvas);
    free(tiles->made);
    free(tiles->alpha);
    free(tiles);
}

static int32_t around(int32_t value, int32_t from, int32_t size)
{
    int64_t part = ((int64_t)value - from) % size;

    return (int32_t)(part < 0 ? part + size : part);
}

void tiles_take(const struct tiles *tiles, int32_t y, int32_t x, int32_t count, uint8_t *pixels,
                uint8_t *alpha)
{
    int32_t row, column;

    if (!tiles->repeats) {
        // The program's code cannot make what is painted larger than the box was.
        row = y - tiles->y0;
        column = x - tiles->x0;
    }
    else {
        row = around(y, tiles->y0, tiles->height);
        column = around(x, tiles->x0, tiles->width);
    }
    while (count > 0) {
        int32_t length = tiles->width - column < count ? tiles->width - column : count;

        memcpy(pixels, tiles->pixels + (size_t)row * tiles->row + (size_t)column * tiles->pixel,
               (size_t)length * tiles->pixel);
        pixels += (size_t)length * tiles->pixel;
        if (tiles->alpha != NULL) {
            memcpy(alpha, tiles->alpha + (size_t)row * (size_t)tiles->width + (size_t)column,
                   (size_t)length);
            alpha += length;
        }
        count -= length;
        column = 0;
    }
}
