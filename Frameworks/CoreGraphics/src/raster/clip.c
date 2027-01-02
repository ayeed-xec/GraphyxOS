// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Clips (ADR-896). Every way to make one goes through a builder that receives spans by rising
// row and column; the shape times the old clip is clip_span itself with the builder behind it.

#include "clip.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

enum {
    // A run ends at a column, kept with its coverage in one word. Ends are easier to search
    // than lengths, and a clip can lose columns on the left without a change to its runs.
    COLUMN_BIAS = RASTER_MAX_SIZE,
    COVERAGE_BITS = 8,
    // A run of full or constant coverage is passed on by itself from this length on; a shorter
    // one between others is written into the mask.
    PASS_MIN = 16,
};

struct clip {
    atomic_size_t count;
    struct pixel_box box;
    // NULL for a box. Else for each row of the box its place in `runs`. Equal rows that follow
    // each other have the same place.
    const uint32_t *rows;
    // A row is the number of its runs and then the runs. They start at the smallest column, 0
    // coverage included, and end with one of coverage 0 that reaches the largest column.
    const uint32_t *runs;
    // The rectangle that is left of those that were clipped to, and what clip_outline gives.
    struct box rect, outline;
    // The clip is the product of the rectangle and the other shapes. `shapes` is the product of
    // those alone; NULL when there are none, or when the rectangle lies on pixel sides and takes
    // no coverage away, so that this clip is that product as well.
    struct clip *shapes;
    bool has_shapes;
};

// ---- rectangles ----

static const struct box no_box = {INFINITY, INFINITY, -INFINITY, -INFINITY};

// NaN is none.
static struct box box_ordered(struct box b)
{
    if (isnan(b.x0) || isnan(b.y0) || isnan(b.x1) || isnan(b.y1))
        return no_box;
    return (struct box){fmin(b.x0, b.x1), fmin(b.y0, b.y1), fmax(b.x0, b.x1), fmax(b.y0, b.y1)};
}

static struct box box_cut(struct box a, struct box b)
{
    const struct box c = {fmax(a.x0, b.x0), fmax(a.y0, b.y0), fmin(a.x1, b.x1), fmin(a.y1, b.y1)};
    return c.x0 <= c.x1 && c.y0 <= c.y1 ? c : no_box;
}

static bool box_has_area(struct box b)
{
    return b.x0 < b.x1 && b.y0 < b.y1;
}

static struct box box_of_pixels(struct pixel_box b)
{
    return (struct box){b.x0, b.y0, b.x1, b.y1};
}

static int32_t run_end(uint32_t run)
{
    return (int32_t)(run >> COVERAGE_BITS) - COLUMN_BIAS;
}

static uint8_t run_coverage(uint32_t run)
{
    return (uint8_t)run;
}

static uint32_t make_run(int32_t end, uint8_t coverage)
{
    return (uint32_t)(end + COLUMN_BIAS) << COVERAGE_BITS | coverage;
}

// a * b / 255 to the nearest, for all bytes.
static inline uint8_t product(uint32_t a, uint32_t b)
{
    const uint32_t t = a * b + 128;
    return (uint8_t)((t + (t >> 8)) >> 8);
}

// ---- the object ----

struct clip *clip_create(struct pixel_box box)
{
    const struct pixel_box allowed = {-RASTER_MAX_SIZE, -RASTER_MAX_SIZE, RASTER_MAX_SIZE,
                                      RASTER_MAX_SIZE};
    struct clip *clip = malloc(sizeof *clip);
    if (clip == NULL)
        return NULL;
    box = pixel_box_intersect(box, allowed);
    if (pixel_box_is_empty(box))
        box = (struct pixel_box){0, 0, 0, 0};
    atomic_init(&clip->count, 1);
    clip->box = box;
    clip->rows = NULL;
    clip->runs = NULL;
    clip->rect = clip->outline = box_of_pixels(box);
    clip->shapes = NULL;
    clip->has_shapes = false;
    return clip;
}

struct clip *clip_retain(struct clip *clip)
{
    atomic_fetch_add_explicit(&clip->count, 1, memory_order_relaxed);
    return clip;
}

void clip_release(struct clip *clip)
{
    if (clip == NULL)
        return;
    if (atomic_fetch_sub_explicit(&clip->count, 1, memory_order_release) == 1) {
        // Everything other threads did with the clip comes before the free.
        atomic_thread_fence(memory_order_acquire);
        clip_release(clip->shapes); // which has none itself
        free(clip);
    }
}

struct pixel_box clip_box(const struct clip *clip)
{
    return clip->box;
}

bool clip_is_box(const struct clip *clip)
{
    return clip->rows == NULL;
}

bool clip_outline(const struct clip *clip, struct box *outline)
{
    *outline = clip->outline;
    return outline->x0 <= outline->x1;
}

bool clip_cut_rect(const struct clip *clip, struct box *box)
{
    const struct box all = clip->rect, cut = box_cut(box_ordered(*box), all);

    if (!box_has_area(cut) || pixel_box_is_empty(clip->box))
        return false;
    *box = cut;
    if (cut.x0 == all.x0 && cut.y0 == all.y0 && cut.x1 == all.x1 && cut.y1 == all.y1)
        *box = box_of_pixels(clip->box);
    return true;
}

// ---- building ----

struct builder {
    struct pixel_box limits; // spans are cut to this
    uint32_t *rows;          // one for each row of `limits`, the first `done` are filled
    int32_t done;
    uint32_t *runs;
    size_t count, capacity;
    size_t previous, current; // where the runs of the last two rows start
    int32_t column;           // how far the current row is filled
    bool row_open, failed;
    struct pixel_box seen; // the smallest box around everything that is not 0
};

static bool builder_init(struct builder *b, struct pixel_box limits)
{
    *b = (struct builder){.limits = limits, .seen = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN}};
    b->rows = malloc((size_t)(limits.y1 - limits.y0) * sizeof *b->rows);
    return b->rows != NULL;
}

static void builder_destroy(struct builder *b)
{
    free(b->rows);
    free(b->runs);
}

static bool builder_grow(struct builder *b, size_t more)
{
    if (b->count + more <= b->capacity)
        return true;
    size_t capacity = b->capacity == 0 ? 256 : b->capacity;
    while (capacity < b->count + more) {
        // Rows name a run with 32 bits.
        if (capacity > UINT32_MAX / 2 || capacity > SIZE_MAX / 2 / sizeof *b->runs) {
            b->failed = true;
            return false;
        }
        capacity *= 2;
    }
    uint32_t *runs = realloc(b->runs, capacity * sizeof *runs);
    if (runs == NULL) {
        b->failed = true;
        return false;
    }
    b->runs = runs;
    b->capacity = capacity;
    return true;
}

// Fills the current row up to column `end`. There is room for it.
static inline void builder_put(struct builder *b, int32_t end, uint8_t coverage)
{
    if (b->count > b->current + 1 && run_coverage(b->runs[b->count - 1]) == coverage)
        b->runs[b->count - 1] = make_run(end, coverage);
    else
        b->runs[b->count++] = make_run(end, coverage);
    b->column = end;
}

static void builder_close_row(struct builder *b)
{
    if (!b->row_open)
        return;
    b->row_open = false;
    if (!builder_grow(b, 1))
        return;
    builder_put(b, RASTER_MAX_SIZE, 0);
    const size_t length = b->count - b->current;
    b->runs[b->current] = (uint32_t)(length - 1);
    if (b->done > 0 && b->current - b->previous == length &&
        memcmp(b->runs + b->previous, b->runs + b->current, length * sizeof *b->runs) == 0) {
        b->count = b->current;
        b->current = b->previous;
    }
    b->rows[b->done++] = (uint32_t)b->current;
    b->previous = b->current;
}

static void builder_open_row(struct builder *b)
{
    if (!builder_grow(b, 1))
        return;
    b->current = b->count;
    b->runs[b->count++] = 0; // the number comes when the row is closed
    b->column = -RASTER_MAX_SIZE;
    b->row_open = true;
}

// Closes the rows before `y`; those that no span came for are empty.
static void builder_go_to(struct builder *b, int32_t y)
{
    while (!b->failed && b->limits.y0 + b->done < y) {
        if (!b->row_open)
            builder_open_row(b);
        builder_close_row(b);
    }
}

static void builder_add(void *context, const struct span *span)
{
    struct builder *b = context;
    const int32_t from = span->x > b->limits.x0 ? span->x : b->limits.x0;
    const int32_t end = span->x + span->length;
    const int32_t to = end < b->limits.x1 ? end : b->limits.x1;
    if (b->failed || from >= to || span->y < b->limits.y0 || span->y >= b->limits.y1)
        return;
    builder_go_to(b, span->y);
    if (!b->failed && !b->row_open)
        builder_open_row(b);
    if (b->failed || !builder_grow(b, span->mask != NULL ? (size_t)(to - from) + 1 : 2))
        return;
    if (from > b->column)
        builder_put(b, from, 0);

    int32_t first = from, last = to;
    if (span->mask == NULL) {
        builder_put(b, to, span->coverage);
    }
    else {
        const uint8_t *mask = span->mask + (from - span->x); // of column `from`
        while (first < last && mask[first - from] == 0)
            first++;
        while (last > first && mask[last - 1 - from] == 0)
            last--;
        for (int32_t x = from; x < to; x++)
            builder_put(b, x + 1, mask[x - from]);
    }
    if (first < last) {
        if (b->seen.y0 > span->y)
            b->seen.y0 = span->y;
        b->seen.y1 = span->y + 1;
        if (b->seen.x0 > first)
            b->seen.x0 = first;
        if (b->seen.x1 < last)
            b->seen.x1 = last;
    }
}

// True when all rows of `seen` are the same and full from side to side.
static bool builder_is_full(const struct builder *b)
{
    const uint32_t *rows = b->rows + (b->seen.y0 - b->limits.y0);
    const int32_t height = b->seen.y1 - b->seen.y0;
    if (rows[0] != rows[height - 1])
        return false;
    for (int32_t i = 1; i < height; i++)
        if (rows[i] != rows[0])
            return false;
    const uint32_t *run = b->runs + rows[0] + 1;
    if (run_end(*run) <= b->seen.x0)
        run++;
    return run_coverage(*run) == 255 && run_end(*run) == b->seen.x1;
}

// The finished clip, NULL without memory. The builder's memory is given back.
static struct clip *builder_finish(struct builder *b)
{
    struct clip *clip = NULL;
    builder_close_row(b);
    if (b->failed) {
        builder_destroy(b);
        return NULL;
    }
    if (pixel_box_is_empty(b->seen) || builder_is_full(b)) {
        clip = clip_create(b->seen);
        builder_destroy(b);
        return clip;
    }

    // Empty rows above and below are left out, with the runs of those above.
    const size_t skipped = (size_t)(b->seen.y0 - b->limits.y0);
    const size_t height = (size_t)(b->seen.y1 - b->seen.y0);
    const uint32_t base = b->rows[skipped];
    const size_t runs = b->count - base;
    const size_t words = height + runs;
    if (words <= (SIZE_MAX - sizeof *clip) / sizeof *b->runs)
        clip = malloc(sizeof *clip + words * sizeof *b->runs);
    if (clip != NULL) {
        uint32_t *to = (uint32_t *)(void *)(clip + 1);
        atomic_init(&clip->count, 1);
        clip->box = b->seen;
        clip->rows = to;
        clip->runs = to + height;
        clip->rect = clip->outline = box_of_pixels(b->seen);
        clip->shapes = NULL;
        clip->has_shapes = false;
        for (size_t i = 0; i < height; i++)
            to[i] = b->rows[skipped + i] - base;
        memcpy(to + height, b->runs + base, runs * sizeof *b->runs);
    }
    builder_destroy(b);
    return clip;
}

// ---- intersections ----

// A shape's spans on their way through the old clip into the new one.
struct narrowing {
    const struct clip *clip;
    struct builder builder;
    uint8_t *scratch;
};

static void narrow_span(void *context, const struct span *span)
{
    struct narrowing *n = context;
    const struct pixel_box box = n->clip->box;
    const int32_t from = span->x > box.x0 ? span->x : box.x0;
    const int32_t end = span->x + span->length;
    const int32_t to = end < box.x1 ? end : box.x1;
    if (from >= to || span->y < box.y0 || span->y >= box.y1)
        return;
    struct span inside = *span;
    inside.x = from;
    inside.length = to - from;
    if (span->mask != NULL)
        inside.mask = span->mask + (from - span->x);
    clip_span(n->clip, &inside, n->scratch, builder_add, &n->builder);
}

static bool narrowing_init(struct narrowing *n, const struct clip *clip)
{
    n->clip = clip;
    n->scratch = malloc((size_t)(clip->box.x1 - clip->box.x0));
    if (n->scratch == NULL)
        return false;
    if (!builder_init(&n->builder, clip->box)) {
        free(n->scratch);
        return false;
    }
    return true;
}

static struct clip *narrowing_finish(struct narrowing *n)
{
    free(n->scratch);
    return builder_finish(&n->builder);
}

// A rectangle that lies on pixel sides: its box. It lies inside what a clip may be.
static bool whole_pixels(struct box box, struct pixel_box *pixels)
{
    *pixels =
        (struct pixel_box){(int32_t)box.x0, (int32_t)box.y0, (int32_t)box.x1, (int32_t)box.y1};
    return pixels->x0 == box.x0 && pixels->y0 == box.y0 && pixels->x1 == box.x1 &&
           pixels->y1 == box.y1;
}

static struct clip *clip_empty(struct box rect, struct box outline)
{
    struct clip *clip = clip_create((struct pixel_box){0, 0, 0, 0});
    if (clip != NULL) {
        clip->rect = rect;
        clip->outline = outline;
    }
    return clip;
}

// The product of `shapes`, NULL for none, and `rect`, which are both given up to the result.
// `limits` holds all that can be left.
static struct clip *combine(struct clip *shapes, struct box rect, struct pixel_box limits,
                            struct box outline)
{
    struct narrowing n;
    struct pixel_box pixels;
    struct clip *result = NULL;
    const bool whole = box_has_area(rect) && whole_pixels(rect, &pixels);

    if (!box_has_area(rect) || pixel_box_is_empty(limits) ||
        (shapes != NULL && pixel_box_is_empty(shapes->box))) {
        clip_release(shapes);
        return clip_empty(rect, outline);
    }
    if (whole && shapes == NULL) {
        result = clip_create(pixels);
    }
    else if (whole && shapes->box.x0 >= pixels.x0 && shapes->box.y0 >= pixels.y0 &&
             shapes->box.x1 <= pixels.x1 && shapes->box.y1 <= pixels.y1 &&
             atomic_load_explicit(&shapes->count, memory_order_relaxed) == 1) {
        // Nobody else has it yet.
        result = shapes;
        shapes = NULL;
        result->has_shapes = true;
    }
    else {
        struct clip *all = shapes != NULL ? shapes : clip_create(limits);
        if (all != NULL && narrowing_init(&n, all)) {
            raster_rect(rect, all->box, true, narrow_span, &n);
            result = narrowing_finish(&n);
        }
        if (all != shapes)
            clip_release(all);
        if (result != NULL) {
            result->has_shapes = shapes != NULL;
            if (!whole) {
                result->shapes = shapes;
                shapes = NULL;
            }
        }
    }
    clip_release(shapes);
    if (result != NULL) {
        result->rect = rect;
        result->outline = outline;
    }
    return result;
}

struct clip *clip_intersect_raster(const struct clip *clip, struct raster *raster,
                                   enum fill_rule rule, struct box outline)
{
    const struct clip *shapes = clip->shapes != NULL ? clip->shapes : clip;
    struct clip *all = NULL, *result = NULL;
    struct narrowing n;

    outline = box_cut(clip->outline, box_ordered(outline));
    if (pixel_box_is_empty(clip->box))
        return clip_empty(clip->rect, outline);
    if (!clip->has_shapes) {
        all = clip_create(clip->box);
        shapes = all;
    }
    if (shapes != NULL && narrowing_init(&n, shapes)) {
        if (!raster_sweep(raster, rule, narrow_span, &n))
            n.builder.failed = true;
        result = narrowing_finish(&n);
    }
    clip_release(all);
    return result != NULL ? combine(result, clip->rect, clip->box, outline) : NULL;
}

struct clip *clip_intersect_rect(const struct clip *clip, struct box box, bool antialias)
{
    struct clip *shapes = clip->shapes;

    box = box_ordered(box);
    if (!antialias && box_has_area(box))
        box = box_of_pixels(raster_rect_pixels(box));
    if (shapes != NULL)
        clip_retain(shapes);
    else if (clip->has_shapes)
        shapes = clip_retain((struct clip *)(uintptr_t)clip); // only counted
    return combine(shapes, box_cut(clip->rect, box), clip->box, box_cut(clip->outline, box));
}

static bool send_rect(const struct path_sink *sink, struct box b)
{
    return sink->move(sink->context, (struct point){b.x0, b.y0}) &&
           sink->line(sink->context, (struct point){b.x1, b.y0}) &&
           sink->line(sink->context, (struct point){b.x1, b.y1}) &&
           sink->line(sink->context, (struct point){b.x0, b.y1}) && sink->close(sink->context);
}

// Rectangles that all run the same way: the winding rule gives their union.
struct clip *clip_intersect_rects(const struct clip *clip, const struct box *boxes, size_t count,
                                  bool antialias)
{
    if (count == 1)
        return clip_intersect_rect(clip, boxes[0], antialias);
    struct raster *raster = raster_create();
    if (raster == NULL)
        return NULL;
    bool sent = raster_begin(raster, clip->box, antialias);
    const struct path_sink sink = raster_sink(raster);
    const double far = 2 * (double)RASTER_MAX_SIZE; // beyond every clip, in place of infinity
    struct box outline = no_box;
    for (size_t i = 0; i < count && sent; i++) {
        const struct box b = boxes[i];
        if (isnan(b.x0) || isnan(b.y0) || isnan(b.x1) || isnan(b.y1))
            continue;
        const struct box ordered = {fmax(fmin(b.x0, b.x1), -far), fmax(fmin(b.y0, b.y1), -far),
                                    fmin(fmax(b.x0, b.x1), far), fmin(fmax(b.y0, b.y1), far)};
        outline = (struct box){fmin(outline.x0, ordered.x0), fmin(outline.y0, ordered.y0),
                               fmax(outline.x1, ordered.x1), fmax(outline.y1, ordered.y1)};
        if (ordered.x0 < ordered.x1 && ordered.y0 < ordered.y1)
            sent = send_rect(&sink, ordered);
    }
    struct clip *result = sent ? clip_intersect_raster(clip, raster, FILL_WINDING, outline) : NULL;
    raster_destroy(raster);
    return result;
}

// ---- use ----

// Short pieces that grow in the scratch memory until something else has to be sent. As long as
// they all have one coverage they need no mask.
struct pending {
    const struct span *span;
    uint8_t *bytes; // the byte of column x is bytes[x - span->x]
    int32_t from, to;
    bool uniform;
    uint8_t coverage;
    span_function function;
    void *context;
};

static void send_pending(struct pending *p)
{
    if (p->from == p->to)
        return;
    struct span out = {p->span->y, p->from, p->to - p->from, p->coverage, NULL};
    if (!p->uniform) {
        out.coverage = 255;
        out.mask = p->bytes + (p->from - p->span->x);
    }
    p->function(p->context, &out);
    p->from = p->to;
}

// The run that holds column x. `row` is the number of runs and the runs.
static const uint32_t *find_run(const uint32_t *row, int32_t x)
{
    const uint32_t *run = row + 1;
    size_t count = row[0];
    while (count > 8) {
        const size_t half = count / 2;
        if (run_end(run[half - 1]) <= x) {
            run += half;
            count -= half;
        }
        else {
            count = half;
        }
    }
    while (run_end(*run) <= x)
        run++;
    return run;
}

void clip_span(const struct clip *clip, const struct span *span, uint8_t *scratch,
               span_function function, void *context)
{
    if (clip_is_box(clip)) {
        function(context, span);
        return;
    }
    const int32_t end = span->x + span->length;
    const uint32_t *run = find_run(clip->runs + clip->rows[span->y - clip->box.y0], span->x);
    if (run_coverage(*run) == 255 && run_end(*run) >= end) {
        function(context, span);
        return;
    }
    struct pending pending = {.span = span,
                              .bytes = scratch,
                              .from = span->x,
                              .to = span->x,
                              .function = function,
                              .context = context};
    for (int32_t x = span->x; x < end; run++) {
        const int32_t to = run_end(*run) < end ? run_end(*run) : end;
        const int32_t length = to - x;
        const uint8_t coverage = run_coverage(*run);
        const uint8_t *mask = span->mask != NULL ? span->mask + (x - span->x) : NULL;
        const uint8_t constant = product(span->coverage, coverage);

        if (coverage == 0 || (mask == NULL && constant == 0)) {
            send_pending(&pending);
            pending.from = pending.to = to;
        }
        else if (length >= PASS_MIN && (mask == NULL || coverage == 255)) {
            send_pending(&pending);
            pending.from = pending.to = to;
            const struct span out = {span->y, x, length, mask == NULL ? constant : 255, mask};
            function(context, &out);
        }
        else {
            uint8_t *bytes = scratch + (x - span->x);
            if (mask == NULL)
                memset(bytes, constant, (size_t)length);
            else if (coverage == 255)
                memcpy(bytes, mask, (size_t)length);
            else
                for (int32_t i = 0; i < length; i++)
                    bytes[i] = product(mask[i], coverage);
            if (pending.from == pending.to) {
                pending.uniform = mask == NULL;
                pending.coverage = constant;
            }
            else if (mask != NULL || constant != pending.coverage) {
                pending.uniform = false;
            }
            pending.to = to;
        }
        x = to;
    }
    send_pending(&pending);
}
