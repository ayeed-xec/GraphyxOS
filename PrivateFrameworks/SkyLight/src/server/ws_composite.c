// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Works in two steps. The first walks the layers front to back and lists what is to be
// drawn; it makes every allocation, so running out of memory leaves the target as it
// was. The second only draws, and cannot fail.
//
// The list has the pieces that the layers cut each other into. That is fast for windows as people
// have them. When it takes too much, no list is made: ws_cover finds what to draw band by band,
// with a bound that no arrangement of windows gets past (ADR-596).

#include "ws_composite.h"

#include "ws_cover.h"

#include <stdlib.h>
#include <string.h>

#define FULL_ALPHA 0xff000000u
#define PAIR_MASK 0x00ff00ffu // two channels, each with 8 free bits above it

// Every layer is drawn for this many rows before the next rows start, so that blending
// finds the target still in the processor's cache.
#define BAND_ROWS 32

// Stretched rows are gathered in pieces of this many pixels, on the stack.
#define GATHER_PIXELS 256

// The pieces are given up for the sweep past this many uncovered ones, this many planned for one
// damage rectangle, or this many comparisons of a layer with an uncovered piece in all.
#define UNCOVERED_MAX 1024
#define PIECES_MAX 2048
#define COMPARED_MAX (1ul << 20)

// The caller's pause comes about once for this much work, counted in pixels stored: a few ms. The
// rest of the work is counted as so many pixels.
#ifndef PAUSE_PIXELS // the fuzzers have small displays
#define PAUSE_PIXELS (1ul << 20)
#endif
#define STEP_COST 4u // a layer, a column or an uncovered piece gone through
#define ROW_COST 64u
#define STRETCHED_COST 4u // for each pixel

#ifndef WS_WORK
#define WS_WORK(n) ((void)(n))
#else
void ws_test_work(unsigned long n);
#endif

#define NO_LAYER SIZE_MAX // the background

// A part of one layer, in global points, inside one damage rectangle.
struct piece {
    struct ws_rect rect;
    size_t damage;
    size_t layer;
    bool blend;
};

struct plan {
    struct piece *pieces;
    size_t count;
    size_t capacity;
    size_t compared;
    bool too_much; // the pieces are given up
};

// Where a rectangle lies in the target, in pixels.
struct span {
    uint32_t left;
    uint32_t top;
    uint32_t width;
    uint32_t height;
};

// Counts towards the next pause.
struct progress {
    const struct ws_composite_pause *pause;
    uint64_t pixels;
};

struct canvas {
    const struct ws_image *target;
    struct ws_rect display;
    uint32_t scale;
    const struct ws_layer *layers;
    uint32_t background;
    bool plain;
    struct progress *progress;
    struct ws_composite_stats *stats;
};

// The host test composes scenes twice, once on the plain kernels, to prove that the vector
// kernels paint the same bytes. Only its own build has the switch.
#ifdef WS_COMPOSITE_TEST
static bool plain_requested;
void ws_composite_force_plain(int enable);
void ws_composite_force_plain(int enable)
{
    plain_requested = enable != 0;
}

// And a third time by the sweep, which else only the largest scenes reach.
static bool sweep_requested;
void ws_composite_force_sweep(int enable);
void ws_composite_force_sweep(int enable)
{
    sweep_requested = enable != 0;
}
#else
static const bool plain_requested = false;
static const bool sweep_requested = false;
#endif

static uint32_t alpha_byte(float alpha)
{
    return (uint32_t)((double)alpha * 255.0 + 0.5);
}

bool ws_layer_draws(const struct ws_layer *layer)
{
    return layer->image.pixels != NULL && alpha_byte(layer->alpha) > 0 &&
           !ws_rect_empty(layer->bounds);
}

uint64_t ws_layer_cost(const struct ws_layer *layer, struct ws_rect display, uint32_t scale)
{
    struct ws_rect part = ws_rect_intersect(layer->bounds, display);
    if (!ws_layer_draws(layer) || ws_rect_empty(part))
        return 0;
    const struct ws_image *image = &layer->image;
    uint64_t width = (uint64_t)part.width * scale;
    uint64_t height = (uint64_t)part.height * scale;
    uint64_t drawn_width = (uint64_t)layer->bounds.width * scale;
    uint64_t drawn_height = (uint64_t)layer->bounds.height * scale;
    uint64_t rows = (height * image->height + drawn_height - 1) / drawn_height;
    uint64_t lines = 1 + (width * image->width + drawn_width - 1) / drawn_width / 16;
    rows = rows < height ? rows : height;
    lines = lines < width ? lines : width;
    uint64_t each = image->width == drawn_width ? 1 : 2;
    return height * (32 + each * width) + rows * (224 + 16 * lines);
}

static bool layer_covers(const struct ws_layer *layer)
{
    return layer->opaque && alpha_byte(layer->alpha) == 255;
}

// --- checking what the caller gave -------------------------------------------------

static bool rows_valid(const struct ws_image *image)
{
    if (image->pixels == NULL || (uintptr_t)image->pixels % sizeof(uint32_t) != 0)
        return false;
    if (image->row_bytes % 4 != 0 || image->row_bytes / 4 < image->width)
        return false;
    return image->height == 0 || image->row_bytes <= SIZE_MAX / image->height;
}

static bool layer_valid(const struct ws_layer *layer)
{
    // Written so that not-a-number is refused.
    if (!(layer->alpha >= 0.0f && layer->alpha <= 1.0f) || !ws_rect_valid(layer->bounds))
        return false;
    if (layer->image.pixels == NULL)
        return true;
    return layer->image.width > 0 && layer->image.height > 0 && rows_valid(&layer->image);
}

static bool arguments_valid(const struct ws_image *target, struct ws_rect display, uint32_t scale,
                            const struct ws_layer *layers, size_t count,
                            const struct ws_region *damage)
{
    if (target == NULL || damage == NULL || (layers == NULL && count > 0) ||
        (damage->rects == NULL && damage->count > 0))
        return false;
    if (scale < 1 || scale > 4 || !ws_rect_valid(display) || !rows_valid(target))
        return false;
    if (target->width != (uint32_t)display.width * scale ||
        target->height != (uint32_t)display.height * scale)
        return false;
    for (size_t i = 0; i < damage->count; i++) {
        // A region's rectangles may be larger than ws_rect_valid allows; only their edges
        // must fit. They are cut to the display later.
        struct ws_rect r = damage->rects[i];
        if (r.width < 0 || r.height < 0 || r.x > INT32_MAX - r.width || r.y > INT32_MAX - r.height)
            return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!layer_valid(&layers[i]))
            return false;
    }
    return true;
}

// --- deciding what to draw ---------------------------------------------------------

static enum ws_status plan_add(struct plan *plan, struct piece piece)
{
    if (plan->count == plan->capacity) {
        size_t capacity = plan->capacity ? plan->capacity : 32;
        if (capacity > SIZE_MAX / 2 / sizeof(piece))
            return WS_ERR_NO_MEMORY;
        capacity *= 2;
        struct piece *pieces = realloc(plan->pieces, capacity * sizeof(*pieces));
        if (pieces == NULL)
            return WS_ERR_NO_MEMORY;
        plan->pieces = pieces;
        plan->capacity = capacity;
    }
    WS_WORK(1);
    plan->pieces[plan->count++] = piece;
    return WS_OK;
}

static void progress_add(struct progress *progress, uint64_t pixels)
{
    progress->pixels += pixels;
    if (progress->pause == NULL || progress->pixels < PAUSE_PIXELS)
        return;
    progress->pixels = 0;
    progress->pause->call(progress->pause->context);
}

// Lists the visible parts of the layers inside `clip`, front to back. `uncovered` is
// working space, kept by the caller so that its memory serves every damage rectangle.
static enum ws_status plan_rect(struct plan *plan, struct ws_region *uncovered, struct ws_rect clip,
                                size_t damage, const struct ws_layer *layers, size_t count,
                                struct progress *progress)
{
    size_t start = plan->count;
    ws_region_clear(uncovered);
    enum ws_status status = ws_region_add(uncovered, clip);
    for (size_t i = 0; i < count && uncovered->count > 0 && status == WS_OK; i++) {
        const struct ws_layer *layer = &layers[i];
        if (!ws_layer_draws(layer) || ws_rect_empty(ws_rect_intersect(clip, layer->bounds)))
            continue;
        plan->compared += uncovered->count;
        progress_add(progress, (uint64_t)uncovered->count * STEP_COST);
        plan->too_much = uncovered->count > UNCOVERED_MAX ||
                         uncovered->count > PIECES_MAX - (plan->count - start) ||
                         plan->compared > COMPARED_MAX;
        if (plan->too_much)
            return WS_OK;
        bool covers = layer_covers(layer);
        for (size_t r = 0; r < uncovered->count && status == WS_OK; r++) {
            struct ws_rect rect = ws_rect_intersect(uncovered->rects[r], layer->bounds);
            if (!ws_rect_empty(rect))
                status = plan_add(plan, (struct piece){rect, damage, i, !covers});
        }
        if (covers && status == WS_OK)
            status = ws_region_subtract(uncovered, layer->bounds);
    }
    plan->too_much = uncovered->count > PIECES_MAX - (plan->count - start);
    for (size_t r = 0; r < uncovered->count && status == WS_OK && !plan->too_much; r++)
        status = plan_add(plan, (struct piece){uncovered->rects[r], damage, NO_LAYER, false});
    return status;
}

// --- rows --------------------------------------------------------------------------

// round(channel * by / 255) for two channels at once. The sum is exact for every product
// of two bytes, and neither half can carry into the other.
static inline uint32_t scale_pair(uint32_t pair, uint32_t by)
{
    uint32_t t = pair * by + 0x00800080u;
    return ((t + ((t >> 8) & PAIR_MASK)) >> 8) & PAIR_MASK;
}

// Adds two channels at once, each limited to 255: a colour larger than its alpha is
// wrong, but must not wrap round to a dark one.
static inline uint32_t add_pair(uint32_t a, uint32_t b)
{
    uint32_t sum = a + b;
    uint32_t over = (sum >> 8) & 0x00010001u;
    return (sum | over * 255u) & PAIR_MASK;
}

static inline uint32_t blend_pixel(uint32_t under, uint32_t rb, uint32_t ag)
{
    uint32_t rest = 255u - (ag >> 16);
    return add_pair(rb, scale_pair(under & PAIR_MASK, rest)) |
           add_pair(ag, scale_pair((under >> 8) & PAIR_MASK, rest)) << 8;
}

// The plain kernels are the reference and the fallback, always compiled: a composition
// can be forced onto them, and the host test requires the vector kernels to paint
// byte-identical pixels. A run shorter than one vector also takes the plain road, where
// the vector constants would cost more than they save.

static void blend_row_plain(uint32_t *restrict to, const uint32_t *restrict from, size_t count,
                            uint32_t alpha, uint32_t fill)
{
    if (alpha == 255) {
        for (size_t i = 0; i < count; i++) {
            uint32_t s = from[i] | fill;
            to[i] = blend_pixel(to[i], s & PAIR_MASK, (s >> 8) & PAIR_MASK);
        }
        return;
    }
    for (size_t i = 0; i < count; i++) {
        uint32_t s = from[i] | fill;
        to[i] = blend_pixel(to[i], scale_pair(s & PAIR_MASK, alpha),
                            scale_pair((s >> 8) & PAIR_MASK, alpha));
    }
}

static void copy_row_plain(uint32_t *restrict to, const uint32_t *restrict from, size_t count)
{
    for (size_t i = 0; i < count; i++)
        to[i] = from[i] | FULL_ALPHA;
}

static void fill_row_plain(uint32_t *to, uint32_t value, size_t count)
{
    for (size_t i = 0; i < count; i++)
        to[i] = value;
}

// The same scale and add over four pixels at once, with the eight 8-bit channels in
// eight 16-bit lanes. A product of two bytes plus rounding stays below 0x10000, so no
// lane carries into the next one.
typedef uint16_t v8u16 __attribute__((vector_size(16)));
typedef uint32_t v4u32 __attribute__((vector_size(16)));

static inline v8u16 splat16(uint16_t v)
{
    return (v8u16){v, v, v, v, v, v, v, v};
}

static inline v8u16 as_u16(v4u32 v)
{
    v8u16 r;
    memcpy(&r, &v, sizeof r);
    return r;
}

static inline v4u32 as_u32(v8u16 v)
{
    v4u32 r;
    memcpy(&r, &v, sizeof r);
    return r;
}

static inline v8u16 scale16(v8u16 x, v8u16 by)
{
    v8u16 t = x * by + splat16(128);
    return (t + (t >> 8)) >> 8;
}

static inline v8u16 sat16(v8u16 x)
{
#if defined(__clang__)
    return __builtin_elementwise_min(x, splat16(255));
#else
    return (x | (splat16(0) - (x >> 8))) & splat16(255);
#endif
}

// `fill` is FULL_ALPHA for a layer whose own alpha is ignored, else 0. With full layer
// alpha the first scaling changes nothing, and the vector loop leaves it in: scaling by
// 255 is the identity for every byte, so one body serves both.
static void blend_row_vector(uint32_t *restrict to, const uint32_t *restrict from, size_t count,
                             uint32_t alpha, uint32_t fill)
{
    if (count < 4) {
        blend_row_plain(to, from, count, alpha, fill);
        return;
    }
    v4u32 pair_mask = {PAIR_MASK, PAIR_MASK, PAIR_MASK, PAIR_MASK};
    v4u32 fill_mask = {fill, fill, fill, fill};
    v4u32 lim = {255u, 255u, 255u, 255u};
    v8u16 alpha_v = splat16((uint16_t)alpha);
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        v4u32 s;
        memcpy(&s, from + i, sizeof s);
        s |= fill_mask;
        v8u16 rb = scale16(as_u16(s & pair_mask), alpha_v);
        v8u16 ag = scale16(as_u16((s >> 8) & pair_mask), alpha_v);
        v4u32 rest = lim - (as_u32(ag) >> 16);
        rest |= rest << 16;
        v4u32 under;
        memcpy(&under, to + i, sizeof under);
        v8u16 scaled_rb = scale16(as_u16(under & pair_mask), as_u16(rest));
        v8u16 scaled_ag = scale16(as_u16((under >> 8) & pair_mask), as_u16(rest));
        v8u16 out_rb = sat16(rb + scaled_rb);
        v8u16 out_ag = sat16(ag + scaled_ag);
        v4u32 out = (as_u32(out_rb) & pair_mask) | ((as_u32(out_ag) & pair_mask) << 8);
        memcpy(to + i, &out, sizeof out);
    }
    blend_row_plain(to + i, from + i, count - i, alpha, fill);
}

// The unused alpha byte of an opaque image may hold anything, and the target's must be
// full, so the copy sets it on the way.
static void copy_row_vector(uint32_t *restrict to, const uint32_t *restrict from, size_t count)
{
    if (count < 4) {
        copy_row_plain(to, from, count);
        return;
    }
    const v4u32 full = {FULL_ALPHA, FULL_ALPHA, FULL_ALPHA, FULL_ALPHA};
    size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        v4u32 s;
        memcpy(&s, from + i, sizeof s);
        s |= full;
        memcpy(to + i, &s, sizeof s);
    }
    copy_row_plain(to + i, from + i, count - i);
}

static void fill_row_vector(uint32_t *to, uint32_t value, size_t count)
{
    if (count < 4) {
        fill_row_plain(to, value, count);
        return;
    }
    const v4u32 value_v = {value, value, value, value};
    size_t i = 0;
    for (; i + 4 <= count; i += 4)
        memcpy(to + i, &value_v, sizeof value_v);
    fill_row_plain(to + i, value, count - i);
}

static void blend_row(uint32_t *restrict to, const uint32_t *restrict from, size_t count,
                      uint32_t alpha, uint32_t fill, bool plain)
{
    if (plain)
        blend_row_plain(to, from, count, alpha, fill);
    else
        blend_row_vector(to, from, count, alpha, fill);
}

static void copy_row(uint32_t *restrict to, const uint32_t *restrict from, size_t count, bool plain)
{
    if (plain)
        copy_row_plain(to, from, count);
    else
        copy_row_vector(to, from, count);
}

static void fill_row(uint32_t *to, uint32_t value, size_t count, bool plain)
{
    if (plain)
        fill_row_plain(to, value, count);
    else
        fill_row_vector(to, value, count);
}

// One row of a piece, with the layer's alpha and fill already worked out: computing them
// here once per span, not once per row, matters when a span is one 2-pixel line repeated
// over two thousand rows.
static void draw_pixels(uint32_t *to, const uint32_t *from, size_t count, uint32_t alpha,
                        uint32_t fill, bool blend, bool plain)
{
    if (blend)
        blend_row(to, from, count, alpha, fill, plain);
    else
        copy_row(to, from, count, plain);
}

// Which source pixel each target pixel takes, stepped without a division per pixel:
// `at` and `rest` are the quotient and remainder of (2 * d + 1) * image / (2 * drawn).
struct sampler {
    uint64_t at;
    uint64_t rest;
    uint64_t step_at;
    uint64_t step_rest;
    uint64_t divisor;
};

static struct sampler sampler_start(uint64_t d, uint32_t image, uint64_t drawn)
{
    // d < 2^22 and image < 2^32, so the product stays below 2^55.
    uint64_t divisor = 2 * drawn;
    uint64_t first = (2 * d + 1) * image;
    uint64_t step = 2 * (uint64_t)image;
    return (struct sampler){first / divisor, first % divisor, step / divisor, step % divisor,
                            divisor};
}

static inline void sampler_next(struct sampler *s)
{
    s->at += s->step_at;
    s->rest += s->step_rest;
    if (s->rest >= s->divisor) {
        s->rest -= s->divisor;
        s->at++;
    }
}

static void draw_stretched_row(uint32_t *to, const uint32_t *from, size_t count,
                               struct sampler columns, uint32_t alpha, uint32_t fill, bool blend,
                               bool plain)
{
    uint32_t gathered[GATHER_PIXELS];
    while (count > 0) {
        size_t n = count < GATHER_PIXELS ? count : GATHER_PIXELS;
        for (size_t i = 0; i < n; i++) {
            gathered[i] = from[columns.at];
            sampler_next(&columns);
        }
        draw_pixels(to, gathered, n, alpha, fill, blend, plain);
        to += n;
        count -= n;
    }
}

// --- drawing the plan --------------------------------------------------------------

static uint32_t *target_row(const struct ws_image *target, uint32_t x, uint32_t y)
{
    return (uint32_t *)(void *)((char *)target->pixels + (size_t)y * target->row_bytes) + x;
}

static void fill_span(const struct canvas *canvas, struct span span)
{
    for (uint32_t y = 0; y < span.height; y++) {
        uint32_t *to = target_row(canvas->target, span.left, span.top + y);
        fill_row(to, canvas->background, span.width, canvas->plain);
    }
}

static void draw_span(const struct canvas *canvas, struct span span, const struct ws_layer *layer,
                      bool blend)
{
    const struct ws_image *image = &layer->image;
    int64_t scale = canvas->scale;
    uint64_t drawn_width = (uint64_t)(layer->bounds.width * scale);
    uint64_t drawn_height = (uint64_t)(layer->bounds.height * scale);
    // Never negative: the span lies inside the layer.
    int64_t dx = span.left - ((int64_t)layer->bounds.x - canvas->display.x) * scale;
    int64_t dy = span.top - ((int64_t)layer->bounds.y - canvas->display.y) * scale;
    bool stretched = image->width != drawn_width;
    struct sampler columns = sampler_start((uint64_t)dx, image->width, drawn_width);
    struct sampler rows = sampler_start((uint64_t)dy, image->height, drawn_height);
    uint64_t last_row = UINT64_MAX;
    // Once for the whole span, not once per row: the kernels take numbers, not layers.
    uint32_t alpha = alpha_byte(layer->alpha);
    uint32_t fill = layer->opaque ? FULL_ALPHA : 0;

    for (uint32_t y = 0; y < span.height; y++, sampler_next(&rows)) {
        uint32_t *to = target_row(canvas->target, span.left, span.top + y);
        const uint32_t *from = (const uint32_t *)(const void *)((const char *)image->pixels +
                                                                (size_t)rows.at * image->row_bytes);
        if (!stretched)
            draw_pixels(to, from + dx, span.width, alpha, fill, blend, canvas->plain);
        else if (!blend && rows.at == last_row)
            // An enlarged image repeats rows, and the one above is already complete.
            memcpy(to, target_row(canvas->target, span.left, span.top + y - 1),
                   span.width * sizeof(*to));
        else
            draw_stretched_row(to, from, span.width, columns, alpha, fill, blend, canvas->plain);
        last_row = rows.at;
    }
}

// Draws the part of a piece that lies in the target rows from `top` up to `bottom`.
static void draw_piece(const struct canvas *canvas, const struct piece *piece, uint32_t top,
                       uint32_t bottom)
{
    uint32_t scale = canvas->scale;
    uint32_t first = (uint32_t)(piece->rect.y - canvas->display.y) * scale;
    uint32_t end = first + (uint32_t)piece->rect.height * scale;
    first = first > top ? first : top;
    end = end < bottom ? end : bottom;
    if (first >= end)
        return;
    struct span span = {(uint32_t)(piece->rect.x - canvas->display.x) * scale, first,
                        (uint32_t)piece->rect.width * scale, end - first};
    if (piece->layer == NO_LAYER)
        fill_span(canvas, span);
    else
        draw_span(canvas, span, &canvas->layers[piece->layer], piece->blend);
    uint64_t pixels = (uint64_t)span.width * span.height;
    canvas->stats->pixels_written += pixels;
    canvas->stats->pixels_blended += piece->blend ? pixels : 0;
    const struct ws_layer *layer = piece->layer == NO_LAYER ? NULL : &canvas->layers[piece->layer];
    bool stretched = layer != NULL && layer->image.width != (uint64_t)layer->bounds.width * scale;
    progress_add(canvas->progress,
                 pixels * (stretched ? STRETCHED_COST : 1) + (uint64_t)span.height * ROW_COST);
}

// Draws the pieces of one damage rectangle. Those that store go first; they do not
// overlap and together fill it. The list is front to back, so the ones that blend are
// taken from its end.
static void draw_rect(const struct canvas *canvas, const struct piece *pieces, size_t count,
                      struct ws_rect clip)
{
    uint32_t top = (uint32_t)(clip.y - canvas->display.y) * canvas->scale;
    uint32_t bottom = top + (uint32_t)clip.height * canvas->scale;
    while (top < bottom) {
        uint32_t next = bottom - top > BAND_ROWS ? top + BAND_ROWS : bottom;
        for (size_t i = 0; i < count; i++) {
            if (!pieces[i].blend)
                draw_piece(canvas, &pieces[i], top, next);
        }
        for (size_t i = count; i-- > 0;) {
            if (pieces[i].blend)
                draw_piece(canvas, &pieces[i], top, next);
        }
        top = next;
    }
}

static void draw_plan(const struct canvas *canvas, const struct plan *plan,
                      const struct ws_region *damage)
{
    size_t start = 0;
    while (start < plan->count) {
        size_t d = plan->pieces[start].damage;
        size_t end = start;
        while (end < plan->count && plan->pieces[end].damage == d)
            end++;
        draw_rect(canvas, plan->pieces + start, end - start,
                  ws_rect_intersect(damage->rects[d], canvas->display));
        start = end;
    }
}

// --- drawing by the sweep ----------------------------------------------------------

// The first column that ends after `x`.
static size_t column_at(const struct ws_cover *cover, int32_t x)
{
    size_t low = 0;
    size_t high = cover->column_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (cover->columns[middle].right > x)
            high = middle;
        else
            low = middle + 1;
    }
    return low;
}

// `area` is the damage inside the display. Everything is painted from back to front, a layer that
// covers only where it is seen.
static enum ws_status draw_swept(const struct canvas *canvas, size_t count,
                                 const struct ws_region *area)
{
    struct ws_cover cover;
    struct ws_cover_layer *layers = NULL;
    if (count > 0) {
        if (count > SIZE_MAX / sizeof *layers || (layers = malloc(count * sizeof *layers)) == NULL)
            return WS_ERR_NO_MEMORY;
    }
    for (size_t i = 0; i < count; i++) {
        const struct ws_layer *layer = &canvas->layers[i];
        layers[i] = (struct ws_cover_layer){.covers = layer_covers(layer)};
        if (ws_layer_draws(layer))
            layers[i].bounds = layer->bounds;
    }
    uint32_t rows = BAND_ROWS / canvas->scale;
    enum ws_status status = ws_cover_start(&cover, area->rects, area->count, layers, count, rows);
    free(layers);
    if (status != WS_OK)
        return status;
    while (ws_cover_next(&cover)) {
        progress_add(canvas->progress, (uint64_t)cover.steps * STEP_COST);
        for (size_t i = cover.span_count; i-- > 0;) {
            const struct ws_cover_span *span = &cover.spans[i];
            WS_WORK(1);
            size_t layer = span->layer == WS_COVER_NOTHING ? NO_LAYER : span->layer;
            bool blend = layer != NO_LAYER && !layer_covers(&canvas->layers[layer]);
            struct piece piece = {.damage = 0, .layer = layer, .blend = blend};
            // What covers lies in the area already, in one column. The rest is cut to the columns.
            for (size_t k = blend ? column_at(&cover, span->left) : 0; k < cover.column_count;
                 k++) {
                int32_t left = span->left;
                int32_t right = span->right;
                if (blend) {
                    left = left > cover.columns[k].left ? left : cover.columns[k].left;
                    right = right < cover.columns[k].right ? right : cover.columns[k].right;
                }
                if (left >= right)
                    break;
                piece.rect =
                    (struct ws_rect){left, cover.top, right - left, cover.bottom - cover.top};
                draw_piece(canvas, &piece, 0, canvas->target->height);
                if (!blend)
                    break;
            }
        }
    }
    ws_cover_end(&cover);
    return WS_OK;
}

enum ws_status ws_composite(const struct ws_image *target, struct ws_rect display, uint32_t scale,
                            const struct ws_layer *layers, size_t count,
                            const struct ws_region *damage, uint32_t background,
                            struct ws_composite_stats *stats,
                            const struct ws_composite_pause *pause)
{
    struct ws_composite_stats done = {0, 0};
    if (stats != NULL)
        *stats = done;
    if (!arguments_valid(target, display, scale, layers, count, damage))
        return WS_ERR_INVALID;

    struct progress progress = {pause, 0};
    struct plan plan = {.too_much = sweep_requested};
    struct ws_region space = {NULL, 0, 0};
    enum ws_status status = WS_OK;
    for (size_t d = 0; d < damage->count && status == WS_OK && !plan.too_much; d++) {
        struct ws_rect clip = ws_rect_intersect(damage->rects[d], display);
        if (!ws_rect_empty(clip))
            status = plan_rect(&plan, &space, clip, d, layers, count, &progress);
    }

    const struct canvas canvas = {
        .target = target,
        .display = display,
        .scale = scale,
        .layers = layers,
        .background = background | FULL_ALPHA,
        .plain = plain_requested,
        .progress = &progress,
        .stats = &done,
    };
    if (status == WS_OK && !plan.too_much) {
        draw_plan(&canvas, &plan, damage);
    }
    else if (status == WS_OK) {
        // Its rectangles may reach outside the display, or lie over each other.
        ws_region_clear(&space);
        for (size_t d = 0; d < damage->count && status == WS_OK; d++) {
            struct ws_rect clip = ws_rect_intersect(damage->rects[d], display);
            if (!ws_rect_empty(clip))
                status = ws_region_add(&space, clip);
        }
        if (status == WS_OK)
            status = draw_swept(&canvas, count, &space);
    }
    if (status == WS_OK && stats != NULL)
        *stats = done;
    free(plan.pieces);
    ws_region_free(&space);
    return status;
}
